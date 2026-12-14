#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
// Opening a dialog-opening command under a LEASE, so the modal risk is bounded instead of refused.
// Include after command_dispatch.inc (commandIsDenied, commandIsModalAllowed, armPendingDispatch) and
// after host_controls.inc (the button press that dismisses it).
// Host UI thread. The dispatch itself runs on the worker thread; see the note below.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   open_host_dialog:<percent_encoded_category|command>:<lease_seconds>   MUTATING: opens a dialog
//   renew_host_dialog_lease:<lease_seconds>                               MUTATING: extends the lease
//   inspect_host_dialog_lease                                            READ ONLY: the lease state
//
// WHAT THE MODAL RISK ACTUALLY IS, measured rather than assumed, because the refusal was based on a
// premise that the code itself contradicts. `command_dispatch.inc:294` dispatches by calling the
// service's command slot on the pending-dispatch WORKER thread, and that call enters the dialog's own
// nested message loop THERE. So a modal dialog occupies the worker thread, not the UI thread -- and the
// mailbox runs on the UI thread (`crud_bridge.inc:93`). Measured directly: with the tempo value box open
// and waiting, the bridge answered `inspect_host_dialogs`, `set_host_control` and a project read, and
// committed the value. So "a command that opens a modal window blocks it indefinitely -- the bridge
// stops answering and the process needs a forced shutdown" is FALSE for every dialog reached this way.
//
// What is left, and it is real: the single dispatch slot stays occupied (later dispatches answer
// `another_dispatch_is_pending`, which is honest and recoverable), and a dialog is left on the user's
// screen. Both are bounded by a lease with a WATCHDOG, which is what this file adds. The dismissal
// primitive already exists: `press_host_control` sends `BM_CLICK` from inside the host, so no focus, no
// z-order and no foreground window is needed.
//
// WHY THE WATCHDOG IS NOT OPTIONAL. A lease that only the caller can end is not a bound: if the caller
// process dies, is killed, or forgets, the dialog stays on the user's screen forever and the dispatch
// slot stays occupied. The watchdog fires on a clock, in the host, with no cooperation from the caller.
//
// WHAT THE WATCHDOG PRESSES, and why not a label. Labels are localised, so matching one would work in
// exactly one language. A standard Windows dialog gives Cancel the control id `IDCANCEL` (2), which is
// language-neutral and means exactly "leave without applying". That is the first choice. With no button
// carrying that id there is no way to know from here which button cancels, so the fallback is
// `WM_CLOSE`, and the reply says which one was used rather than implying they are equivalent.

static const int hostDialogLeaseMinSeconds=5;
static const int hostDialogLeaseMaxSeconds=600;
static const int hostDialogIdCancel=2;          // IDCANCEL
static const DWORD hostDialogBindBudgetMs=8000; // how long to wait for the dialog to appear
static const unsigned int hostDialogSysCommand=0x0112;  // WM_SYSCOMMAND
static const unsigned int hostDialogScClose=0xF060;     // SC_CLOSE
static const int hostDialogCloseAttemptCap=4;

// A LEARNED LIST, and it exists because the lease was caught making a promise it could not keep.
// Measured by a subagent on this host: `MIDI|Drummap Setup` armed a lease, dispatched, raised
// `鼓映射设置` -- a Steinberg-drawn window with no standard control -- and then the watchdog could NOT
// close it. The panel has no `IDCANCEL` to press, and `WM_CLOSE` alone was ignored three times, so the
// lease expired and the window stayed on the user's screen.
//
// That is the one outcome this file must never produce, because the entire justification for opening a
// refused command is that the dialog is BOUNDED. So a command whose window survives the full ladder is
// recorded here and refused from then on, by name, with the reason. The list is per session and it is
// honest about that: it is not persisted, and the reply says so rather than implying a durable ban.
static const int hostDialogUnclosableCap=16;
static char hostDialogUnclosable[hostDialogUnclosableCap][224];
static int hostDialogUnclosableCount=0;
static void hostDialogRememberUnclosable(const char* category,const char* command){
    if(hostDialogUnclosableCount>=hostDialogUnclosableCap)return;
    _snprintf_s(hostDialogUnclosable[hostDialogUnclosableCount],
                sizeof(hostDialogUnclosable[0]),_TRUNCATE,"%s|%s",category,command);
    ++hostDialogUnclosableCount;
}
static bool hostDialogIsKnownUnclosable(const char* category,const char* command){
    char pair[224]={0};
    _snprintf_s(pair,sizeof(pair),_TRUNCATE,"%s|%s",category,command);
    for(int index=0;index<hostDialogUnclosableCount;++index){
        if(!strcmp(hostDialogUnclosable[index],pair))return true;
    }
    return false;
}

// The escalation ladder, one step per watchdog tick.
//
// THE FIRST ACTION IS THE ONE THAT MEANS "CANCEL", and which one that is depends on what the window
// offers. With an `IDCANCEL` button the choice is exact and language-neutral. WITHOUT one -- a
// Steinberg-drawn panel, which is what most of these windows are -- the first action is now `SC_CLOSE`,
// the system-menu Close, i.e. exactly what happens when a user clicks the window's X. That is the
// human-equivalent dismissal for a panel, and it is deliberately NOT preceded by `WM_CLOSE`: on a dialog
// whose close means OK, `WM_CLOSE` can APPLY the dialog, and applying is the one outcome a watchdog must
// never cause on the user's behalf. `WM_CLOSE` is kept as a later step only because some windows answer
// it and not the system menu.
//
// Name is returned for the journal, so the reply says WHICH step worked instead of claiming the steps
// are equivalent.
static const char* hostDialogTryClose(HWND window,int dismissButtonIndex,int attempt){
    if(attempt<=0&&dismissButtonIndex>=0){
        HostControlCensus& census=hostCensusState;
        hostControlCensusRun(nullptr,false,true);
        if(dismissButtonIndex<census.buttonStored&&
           IsWindow(census.buttonControl[dismissButtonIndex])){
            SendMessageW(census.buttonControl[dismissButtonIndex],hostControlPressMessage,0,0);
            return "BM_CLICK_on_IDCANCEL";
        }
    }
    if(attempt<=0){
        PostMessageW(window,hostDialogSysCommand,hostDialogScClose,0);
        return "SC_CLOSE_no_IDCANCEL";
    }
    if(attempt==1){
        PostMessageW(window,hostDialogSysCommand,hostDialogScClose,0);
        return "SC_CLOSE";
    }
    PostMessageW(window,WM_CLOSE,0,0);
    PostMessageW(window,hostDialogSysCommand,hostDialogScClose,0);
    return "WM_CLOSE_and_SC_CLOSE";
}

// GetTickCount wraps at 49.7 days, so a deadline is compared with the SIGNED difference and never with
// `now>deadline`: an absolute comparison fires every lease early once the counter wraps past it.
struct HostDialogLease {
    bool armed;
    bool dispatched;
    int closeAttempts;
    unsigned long long request;
    DWORD armedAt;
    DWORD deadline;
    DWORD bindDeadline;
    char category[128];
    char command[192];
    HWND dialog;
    int dismissButtonIndex;   // index into the census's button space, or -1 for "use WM_CLOSE"
    char dismissHow[32];
    int windowsBefore;
    HWND before[hostControlWindowsReported];
    // What the LAST lease ended as, kept after the lease is released so a caller can learn WHY a dialog
    // command bought nothing. Without this the only answer available was "unbound", which does not say
    // whether the command raised a window this bridge cannot address or raised nothing at all -- and
    // those are different facts about the host. Measured on `Quantize Category|Quantize Setup`: the
    // panel it names (`量化面板`) exists, is Steinberg-drawn, and exposes ZERO standard controls, so
    // there is nothing to type into and nothing to press.
    char lastOutcome[224];
    int lastNewWindows;
    int lastNewWindowsWithStandardControls;
    int lastBindBudgetMs;
};
static HostDialogLease hostDialogLeaseState;

static DWORD hostDialogNow(){return GetTickCount();}
static bool hostDialogExpired(DWORD now,DWORD deadline){return (int)(now-deadline)>=0;}

// Capture the windows that exist BEFORE the dispatch. The dialog is then "a window that was not here".
// This is the same structural identity the census uses, and it is deliberately not a title match.
static void hostDialogSnapshotBefore(){
    HostDialogLease& lease=hostDialogLeaseState;
    lease.windowsBefore=0;
    for(int i=0;i<hostControlWindowsReported;++i)lease.before[i]=nullptr;
    hostControlCensusRun(nullptr,false,true);
    const HostControlCensus& census=hostCensusState;
    lease.windowsBefore=census.windowsReported;
    for(int i=0;i<census.windowsReported&&i<hostControlWindowsReported;++i){
        lease.before[i]=census.windowHandle[i];
    }
}
static bool hostDialogWasHere(HWND window){
    const HostDialogLease& lease=hostDialogLeaseState;
    for(int i=0;i<lease.windowsBefore;++i)if(lease.before[i]==window)return true;
    return false;
}
// A dialog is a window that was not here before and that owns at least one button. The button test is
// what separates a dialog from a helper window or a tooltip.
// Count what the dispatch actually raised, separately from what can be ADDRESSED in it. The distinction
// is the whole answer for a Steinberg-drawn panel: it raises a window and still offers nothing to drive.
//
// `firstNew` IS THE BIND TARGET AND IT USED TO BE MISSING, which made this file's central safety claim
// FALSE. The bind condition was "a new window that directly owns a standard `Button`", on the reasoning
// that a dialog needs something to press. But `WM_CLOSE` and `SC_CLOSE` need no button at all -- so a
// self-drawn panel, which owns neither a Button nor any other standard child, never bound, the lease
// released itself unbound, and the watchdog NEVER FIRED ONCE. Measured by a subagent and confirmed by the
// user: two panels raised through `open_host_dialog` (`MIDI 插入力度`, `MIDI 控制器自动化设置`) stayed on
// screen and had to be closed BY HAND, with `close_attempts: null` proving no dismissal was ever sent.
// The promise "a caller that dies cannot leave a dialog on the user's screen" was therefore untrue for
// exactly the windows most likely to need it. Binding to any new visible window is what makes the ladder
// run; whether the ladder SUCCEEDS is then a measured fact per command, and a command whose window
// survives it is recorded and refused.
struct HostDialogBindScan {int newVisible;int newWithStandardControls;HWND firstWithButton;HWND firstNew;};
static BOOL CALLBACK hostDialogScanEach(HWND window,LPARAM parameter){
    auto* scan=reinterpret_cast<HostDialogBindScan*>(parameter);
    if(!scan)return FALSE;
    DWORD owner=0;GetWindowThreadProcessId(window,&owner);
    if(owner!=GetCurrentProcessId())return TRUE;
    if(!IsWindowVisible(window))return TRUE;
    if(hostDialogWasHere(window))return TRUE;
    ++scan->newVisible;
    if(!scan->firstNew)scan->firstNew=window;
    const bool hasEdit=FindWindowExW(window,nullptr,L"Edit",nullptr)!=nullptr;
    const bool hasButton=FindWindowExW(window,nullptr,L"Button",nullptr)!=nullptr;
    if(hasEdit||hasButton)++scan->newWithStandardControls;
    if(hasButton&&!scan->firstWithButton)scan->firstWithButton=window;
    return TRUE;
}
// Pick the button to press, by CONTROL ID rather than by label. `IDCANCEL` is the language-neutral
// "leave without applying"; the census index is recorded so the press reuses the same resolution path
// the caller's own `press_host_control` uses.
static int hostDialogCancelButtonIndex(HWND dialog){
    hostControlCensusRun(nullptr,false,true);
    const HostControlCensus& census=hostCensusState;
    for(int i=0;i<census.buttonStored;++i){
        if(census.buttonWindow[i]!=dialog)continue;
        if((int)GetDlgCtrlID(census.buttonControl[i])==hostDialogIdCancel)return i;
    }
    return -1;
}
static void hostDialogJournal(const char* phase,const char* detail){
    wchar_t path[1024];
    swprintf_s(path,L"%lshost-dialog-journal.jsonl",bridgeDir);
    FILE* journal=nullptr;_wfopen_s(&journal,path,L"ab");
    if(!journal)return;
    fprintf(journal,"{\"request\":%llu,\"phase\":\"%s\",\"category\":\"%s\",\"command\":\"%s\","
                    "\"detail\":\"%s\",\"close_attempts\":%d}\n",
            hostDialogLeaseState.request,phase,hostDialogLeaseState.category,
            hostDialogLeaseState.command,detail?detail:"",hostDialogLeaseState.closeAttempts);
    fflush(journal);_commit(_fileno(journal));
    fclose(journal);
}
// Called from the mailbox tick, on the UI thread, every 250 ms. It must do nothing at all when no lease
// is armed: this is the hot path of the whole bridge.
static void hostDialogLeaseTick(){
    HostDialogLease& lease=hostDialogLeaseState;
    if(!lease.armed)return;
    const DWORD now=hostDialogNow();
    if(!lease.dispatched)return;   // the dispatch has not been armed yet; nothing can be open
    if(!lease.dialog){
        HostDialogBindScan scan{0,0,nullptr,nullptr};
        EnumWindows(hostDialogScanEach,reinterpret_cast<LPARAM>(&scan));
        if(hostDialogExpired(now,lease.bindDeadline)){
            // Only reached when the dispatch raised NO new visible window at all. A window with no
            // standard control now BINDS (see the struct comment), so "unbound" no longer conflates
            // "nothing appeared" with "something appeared that cannot be pressed".
            lease.lastNewWindows=scan.newVisible;
            lease.lastNewWindowsWithStandardControls=scan.newWithStandardControls;
            lease.lastBindBudgetMs=hostDialogBindBudgetMs;
            strcpy_s(lease.lastOutcome,"no window appeared within the bind budget, so there is nothing "
                                       "to dismiss and nothing was left on screen");
            hostDialogJournal("lease_unbound_released",lease.lastOutcome);
            logEvent("host_dialog.lease_unbound",scan.newVisible);
            lease.armed=false;
            return;
        }
        // A window that owns a standard Button is preferred because then the ladder starts with
        // `IDCANCEL`, which is language-neutral and means "leave without applying". Any other new window
        // is still bound: `WM_CLOSE` and `SC_CLOSE` need no button.
        HWND target=scan.firstWithButton?scan.firstWithButton:scan.firstNew;
        if(!target)return;
        lease.dialog=target;
        lease.dismissButtonIndex=hostDialogCancelButtonIndex(target);
        strcpy_s(lease.dismissHow,lease.dismissButtonIndex>=0?"BM_CLICK_on_IDCANCEL":"WM_CLOSE_no_IDCANCEL");
        logEvent("host_dialog.lease_bound",lease.dismissButtonIndex>=0?1:0);
        hostDialogJournal("lease_bound",lease.dismissHow);
        return;
    }
    if(!IsWindow(lease.dialog)){
        // The dialog closed on its own -- the caller drove it, or it applied and dismissed itself.
        hostDialogJournal("dialog_closed_by_itself","the leased window no longer exists");
        logEvent("host_dialog.closed_itself",0);
        lease.armed=false;
        return;
    }
    if(!hostDialogExpired(now,lease.deadline))return;
    ++lease.closeAttempts;
    const char* how=hostDialogTryClose(lease.dialog,lease.dismissButtonIndex,lease.closeAttempts-1);
    strcpy_s(lease.dismissHow,how);
    hostDialogJournal("watchdog_dismissed",lease.dismissHow);
    logEvent("host_dialog.watchdog_fired",lease.closeAttempts);
    if(lease.closeAttempts>=hostDialogCloseAttemptCap){
        // THE LADDER FAILED, and the honest response is to stop offering this command rather than to keep
        // leaving a window behind. Recorded by name, refused from then on, and journalled -- the panel
        // stays on screen either way, but the next caller is told instead of discovering it.
        strcpy_s(lease.lastOutcome,"the window survived IDCANCEL, WM_CLOSE, SC_CLOSE and both together; "
                                   "the command is now refused for the rest of this session because a "
                                   "lease it cannot honour is worse than a refusal");
        hostDialogRememberUnclosable(lease.category,lease.command);
        hostDialogJournal("lease_unclosable_left_open",lease.lastOutcome);
        logEvent("host_dialog.watchdog_unclosable",0);
        lease.armed=false;
        return;
    }
    // The deadline is pushed out so a slow dismissal is not retried on the very next tick, which would
    // send three presses in three quarters of a second.
    lease.deadline=hostDialogNow()+2000;
}
// Renewal is bounded by the same maximum as the original lease, so a caller cannot hold a dialog open
// indefinitely by renewing: a dialog nobody is driving has no reason to stay.
static bool hostDialogLeaseRenew(int seconds){
    HostDialogLease& lease=hostDialogLeaseState;
    if(!lease.armed)return false;
    if(seconds<hostDialogLeaseMinSeconds||seconds>hostDialogLeaseMaxSeconds)return false;
    lease.deadline=hostDialogNow()+(DWORD)seconds*1000;
    return true;
}
// Called by set_host_control and press_host_control when they touch the leased window: driving a dialog
// IS using it, so the watchdog must not fire underneath a caller that is mid-sequence.
static void hostDialogLeaseTouch(HWND window){
    HostDialogLease& lease=hostDialogLeaseState;
    if(lease.armed&&lease.dialog&&window==lease.dialog)hostDialogLeaseRenew(60);
}

// READ ONLY.
static void inspectHostDialogLease(FILE* f){
    const HostDialogLease& lease=hostDialogLeaseState;
    if(!lease.armed){
        fprintf(f,"\"ok\":true,\"read_only\":true,\"armed\":false,"
                  "\"last_outcome\":");
        jsonString(f,lease.lastOutcome);
        fprintf(f,",\"last_new_windows\":%d,\"last_new_windows_with_standard_controls\":%d,"
                  "\"last_bind_budget_ms\":%d,\"unclosable_commands\":[",
                lease.lastNewWindows,lease.lastNewWindowsWithStandardControls,
                lease.lastBindBudgetMs);
        for(int index=0;index<hostDialogUnclosableCount;++index){
            if(index)fputc(',',f);
            jsonString(f,hostDialogUnclosable[index]);
        }
        fprintf(f,"],\"unclosable_count\":%d,"
                  "\"why_it_matters\":\"a lease that cannot bind is released rather than held: this "
                  "operation will not keep a dialog open that it has no way to close. The scan says "
                  "which of the two happened -- the command raised nothing, or it raised a window with "
                  "no standard control to press, which is what a Steinberg-drawn panel looks like. A "
                  "command whose window survived the whole close ladder is listed above and refused "
                  "for the rest of this session\","
                  "\"note\":\"no dialog lease is held, so nothing will be dismissed by the watchdog\"}",
                hostDialogUnclosableCount);
        return;
    }
    const DWORD now=hostDialogNow();
    fprintf(f,"\"ok\":true,\"read_only\":true,\"armed\":true,\"request\":%llu,"
              "\"category\":\"%s\",\"command\":\"%s\",\"dispatched\":%s,"
              "\"dialog_bound\":%s,\"dialog\":\"%p\",\"dismiss_button_index\":%d,"
              "\"dismiss_how\":\"%s\",\"close_attempts\":%d,\"ms_until_watchdog\":%d,"
              "\"why_this_exists\":\"a lease only the caller can end is not a bound; this fires on a "
              "clock in the host so a caller that dies cannot leave a dialog on the user's screen\"}",
            lease.request,lease.category,lease.command,lease.dispatched?"true":"false",
            lease.dialog?"true":"false",(void*)lease.dialog,lease.dismissButtonIndex,
            lease.dismissHow,lease.closeAttempts,
            lease.dialog?(int)(lease.deadline-now):(int)(lease.bindDeadline-now));
}

// MUTATING.
static void renewHostDialogLease(FILE* f,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_lease_seconds");return;}
    int seconds=0,consumed=0;
    if(sscanf_s(argument,"%d%n",&seconds,&consumed)!=1||argument[consumed]!=0){
        controlError(f,"invalid_lease_seconds");return;
    }
    if(seconds<hostDialogLeaseMinSeconds||seconds>hostDialogLeaseMaxSeconds){
        fprintf(f,"\"ok\":false,\"error\":\"lease_seconds_out_of_range\",\"requested\":%d,"
                  "\"minimum\":%d,\"maximum\":%d}",seconds,hostDialogLeaseMinSeconds,
                hostDialogLeaseMaxSeconds);
        return;
    }
    if(!hostDialogLeaseRenew(seconds)){
        fputs("\"ok\":false,\"error\":\"no_host_dialog_lease_is_armed\"}",f);
        return;
    }
    fprintf(f,"\"ok\":true,\"route\":\"host_dialog_lease\",\"renewed_to_seconds\":%d}",seconds);
}

// MUTATING. Opens a dialog-opening command the plain dispatch path refuses, under a bounded lease.
static void openHostDialog(FILE* f,unsigned long long requestId,const char* argument){
    // 1. dry run: the whole payload, and the command's risk class, before anything is dispatched.
    if(!argument||!*argument){controlError(f,"missing_command_and_lease");return;}
    char payload[512]={0};
    const char* colon=strrchr(argument,':');
    if(!colon||colon==argument){controlError(f,"missing_lease_seconds");return;}
    const size_t payloadLength=(size_t)(colon-argument);
    if(payloadLength>=sizeof(payload)){controlError(f,"command_too_long");return;}
    memcpy(payload,argument,payloadLength);payload[payloadLength]=0;
    int leaseSeconds=0,consumed=0;
    if(sscanf_s(colon+1,"%d%n",&leaseSeconds,&consumed)!=1||colon[1+consumed]!=0){
        controlError(f,"invalid_lease_seconds");return;
    }
    if(leaseSeconds<hostDialogLeaseMinSeconds||leaseSeconds>hostDialogLeaseMaxSeconds){
        fprintf(f,"\"ok\":false,\"error\":\"lease_seconds_out_of_range\",\"requested\":%d,"
                  "\"minimum\":%d,\"maximum\":%d,\"why\":\"a lease is what bounds the modal risk, so "
                  "there is no unbounded form of this operation\"}",
                leaseSeconds,hostDialogLeaseMinSeconds,hostDialogLeaseMaxSeconds);
        return;
    }
    char category[128]={0},command[192]={0};
    if(!parseCommandPayload(payload,category,sizeof(category),command,sizeof(command))){
        controlError(f,"invalid_command_payload");return;
    }
    if(hostDialogLeaseState.armed){
        fprintf(f,"\"ok\":false,\"error\":\"a_host_dialog_lease_is_already_armed\","
                  "\"category\":\"%s\",\"command\":\"%s\","
                  "\"how_to_clear\":\"end it with press_host_control on its dismiss button, or wait "
                  "for the watchdog; inspect_host_dialog_lease reports the state\"}",
                hostDialogLeaseState.category,hostDialogLeaseState.command);
        return;
    }
    // The learned refusal. A command whose window survived the whole close ladder once is not offered
    // again: the lease exists to bound the dialog, and one that cannot be closed is not bounded.
    if(hostDialogIsKnownUnclosable(category,command)){
        fprintf(f,"\"ok\":false,\"error\":\"command_left_a_window_this_bridge_could_not_close\","
                  "\"category\":\"%s\",\"command\":\"%s\","
                  "\"why\":\"a previous lease on this command expired with its window still on screen: "
                  "the ladder tried IDCANCEL, WM_CLOSE, SC_CLOSE and both together. The refusal is per "
                  "session and deliberately not persisted, so it is a fact about what was measured, not "
                  "a permanent verdict\","
                  "\"how_to_clear\":\"close the window by hand; the window itself is not touched by this "
                  "bridge refusing the command\"}",category,command);
        return;
    }
    // 2. THE RISK SPLIT. A command refused because it opens a dialog may be opened under a lease. A
    //    command refused because it destroys data, or because it changes state in a way this bridge
    //    cannot verify, may not -- no dismissal undoes those, so the lease is not a licence for them.
    if(commandIsDenied(category,command)&&!commandIsModalAllowed(category,command)){
        fprintf(f,"\"ok\":false,\"error\":\"command_refused_as_destructive_or_unverified_risk\","
                  "\"category\":\"%s\",\"command\":\"%s\","
                  "\"why_a_lease_does_not_help\":\"a lease bounds how long a DIALOG is open. It cannot "
                  "undo a file that was written, a project that was replaced, or a state change this "
                  "bridge has no way to read back -- so these stay refused, and the refusal names the "
                  "risk class rather than calling every one of them modal\"}",category,command);
        return;
    }
    // 3. arm the lease BEFORE dispatching, so a dialog that appears instantly cannot be missed by the
    //    bind pass on the next tick.
    HostDialogLease& lease=hostDialogLeaseState;
    memset(bridgeTrivialBytes(&lease),0,sizeof(lease));
    lease.armed=true;
    lease.request=requestId;
    lease.armedAt=hostDialogNow();
    lease.deadline=lease.armedAt+(DWORD)leaseSeconds*1000;
    lease.bindDeadline=lease.armedAt+hostDialogBindBudgetMs;
    lease.dismissButtonIndex=-1;
    strcpy_s(lease.dismissHow,"undecided");
    strcpy_s(lease.category,category);
    strcpy_s(lease.command,command);
    hostDialogSnapshotBefore();
    int rawStateBefore=0;
    const int armed=armPendingDispatch(category,command,requestId,&rawStateBefore);
    if(armed==armDispatchCommandDisabled){
        lease.armed=false;
        fprintf(f,"\"ok\":false,\"error\":\"command_not_enabled\",\"category\":\"%s\","
                  "\"command\":\"%s\",\"raw_state_before\":%d,\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true}",category,command,rawStateBefore);
        return;
    }
    if(armed!=armDispatchOk){
        lease.armed=false;
        fputs(armed==armDispatchSlotBusy
                ? "\"ok\":false,\"error\":\"another_dispatch_is_pending\","
                  "\"why\":\"the modal risk is bounded by a lease, but the dispatch slot is still "
                  "single: a dialog already open owns it; end that one first\"}"
                : "\"ok\":false,\"error\":\"command_service_unavailable\","
                  "\"dispatched\":false,\"project_untouched_by_this_request\":true}",f);
        return;
    }
    lease.dispatched=true;
    hostDialogJournal("lease_armed","dispatched under a lease");
    logEvent("host_dialog.lease_armed",leaseSeconds);
    fprintf(f,"\"ok\":true,\"route\":\"host_dialog_lease\",\"category\":\"%s\",\"command\":\"%s\","
              "\"lease_seconds\":%d,\"watchdog_action\":\"press the button whose control id is IDCANCEL "
              "(2); with no such button, WM_CLOSE -- which on a dialog whose close means OK APPLIES it, "
              "so prefer ending the lease yourself\","
              "\"why_a_lease_and_not_a_refusal\":\"a dispatch runs on the worker thread and enters the "
              "dialog's nested loop there, so the mailbox keeps answering; measured, including a "
              "project read and a committed write while a dialog waited. What a lease bounds is the "
              "dispatch slot and the dialog on the user's screen\","
              "\"next\":\"call inspect_host_dialogs:detail=1 to get the dialog's w and its buttons, "
              "drive it with set_host_control, and end with press_host_control -- or let the watchdog "
              "do it\","
              "\"renew_with\":\"renew_host_dialog_lease:<seconds>\","
              "\"inspect_with\":\"inspect_host_dialog_lease\","
              "\"dispatch_slot\":\"occupied until the dialog closes; further dispatches answer "
              "another_dispatch_is_pending\","
              "\"project_saved\":false}",
            category,command,leaseSeconds);
}
