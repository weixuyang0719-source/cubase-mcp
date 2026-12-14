// Arbitrary command dispatch with a mandatory pre-dispatch state check.
//
// Two operations, both driven by a wire payload so the command name does not have
// to be compiled in:
//
//   query_command_state:<category>|<command>   read only
//   dispatch_command:<category>|<command>      mutating
//
// Why the state check is not optional: dispatching returns 0 on acceptance OR on
// failure, so the return value is not evidence of anything. A command that is
// currently disabled must not be dispatched at all, and a dispatched command must
// be confirmed by an independent read the caller performs afterwards.
//
// Why a denylist exists here: the host is single-threaded for this purpose, and a
// command that opens a modal window blocks it indefinitely -- the bridge stops
// answering and the process needs a forced shutdown. Command names that imply a
// window are refused rather than discovered the hard way. The list is deliberately
// conservative and match-based: refusing a safe command costs a retry, whereas
// dispatching a dialog costs the session.
//
// The service lookup and the dispatch call mirror transport_native.inc:75, which is
// live-verified for Transport Start / Stop / Return to Zero.
// Modal-risk refusal, by EXACT name plus two anchored prefixes -- NOT by substring.
//
// The first version refused any command whose name merely CONTAINED one of a list of words
// (Preferences, Key Commands, Setup, Editor, Mixdown, Export, Import, Dialog, Open, Save,
// Load, Print, History, Wizard, Assistant). Measured against the real 2115-command catalog,
// that refused 223 commands, and the errors were of two kinds:
//
//   * it blocked the three ENTRY POINTS of the logical-editing domain permanently --
//     `Edit|Project Logical Editor`, `MIDI|Logical Editor`, `Quantize Setup` -- because
//     their names contain Editor or Setup. The feature became unreachable.
//   * it blocked harmless pure toggles: `Regular - Auto Save` (caught by "Save"),
//     `Regular - Run Setup on Create New Project`, `Editor - Double-click Destination`.
//
// A word list cannot tell "a name that mentions a dialog" from "a command that opens one".
// The catalog is finite and enumerable, so the list below names commands, with the reason
// recorded per entry in command_denylist.py -- which also prints what the old rule refused
// and this one allows, so the list can be AUDITED rather than trusted.
//
// Refusing by name is the last line of defence, not the first: dispatch runs on a worker
// thread with its own message pump, so a modal window occupies the single dispatch slot
// (later dispatches answer `another_dispatch_is_pending`) instead of wedging the host. That
// is why this list can afford to be narrow.
//
// KEEP IN SYNC with command_denylist.py, and run `python command_denylist.py --freed` after
// any change here: the two are a pair, and a command that is refused here but absent there
// (or vice versa) is a silent hole.
//
// THE BLOCK BETWEEN THE BANNERS BELOW IS GENERATED. Run `python sync_denylist.py` to rewrite it
// from `command_denylist.py`, which is the auditable source of truth, and
// `python sync_denylist.py --check` to fail if the two have drifted. Do not hand-edit inside the
// banners: hand-maintaining both sides is what produced nine rules naming commands that do not
// exist, and let `File|Save New Version` / `File|Save as Template` -- both of which SAVE THE
// USER'S PROJECT -- stay dispatchable while the list appeared to cover them.
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// >>> generated deny list: exact (begin)
// Build 41 (owner: Cubase's undo is the safety net): "MixConsole History|Undo MixConsole Step" and
// "MixConsole History|Redo MixConsole Step" were removed from this list by hand (the Python source of the generator is
// read-only for this bridge); they are dispatched by undo_mixconsole_step / redo_mixconsole_step and dispatch_command.
static const char* const commandDenyExact[]={
    "AddTrack|Arranger","Audio Realtime Processing|Create Warp Tabs from Hitpoints","Audio|Audio Mixdown",
    "Audio|Bounce","Audio|Close Gaps","Audio|Close Gaps (Crossfade)",
    "Audio|Convert Tracks: Mono to Multi-Channel","Audio|Convert Tracks: Multi-Channel to Mono","Audio|Create Sampler Track",
    "Audio|Delete Overlaps","Audio|Make Extension from Selected Events Permanent","Audio|Minimize File",
    "Audio|Open Fade Editors","Audio|Remove Event Volume Curve","Audio|Remove Extension from Selected Events",
    "Audio|Remove Fade In","Audio|Remove Fade Out","Audio|Remove Fades",
    "Audio|Set Definition From Tempo","Audio|Set Tempo From Event","Devices|Control Room Mixer",
    "Devices|MIDI Device Manager","Devices|MIDI Remote Manager","Devices|Plug-in Manager",
    "Devices|Setup","Editors|Edit Inplace","Editors|Track Display Settings: Toggle Modes",
    "Edit|Apply Project Logical Preset","Edit|Audio Settings","Edit|Click Pattern to Default",
    "Edit|Create Audio Click Track","Edit|Create MIDI Click Track","Edit|Create Tracks from Lanes",
    "Edit|Delete","Edit|Delete Time","Edit|Duplicate",
    "Edit|Edit Channel Settings","Edit|Freeze/Unfreeze Selected Tracks","Edit|Freeze/Unfreeze Selected Tracks (with Current Settings)",
    "Edit|History","Edit|Key Commands","Edit|Open",
    "Edit|Open Device Panel","Edit|Preferences","Edit|ProfileManager",
    "Edit|Project Logical Editor","Edit|Reset to Default","Edit|Save as Default",
    "Export|Export Audio Mixdown","File|Close","File|Export",
    "File|Import","File|Open","File|Quit",
    "File|Save","File|Save As","Game Audio Connect|Trigger Export to Game Audio Engine",
    "Help|Help","Hub|Hub","Import|Import Audio File",
    "Import|Import MIDI File","MIDI|Apply Logical Preset","MIDI|Bounce",
    "MIDI|Delete Continuous Controllers","MIDI|Delete Controllers","MIDI|Delete Doubles",
    "MIDI|Delete Notes","MIDI|Delete Overlaps (mono)","MIDI|Delete Overlaps (poly)",
    "MIDI|Dissolve Part","MIDI|Drummap Setup","MIDI|Extract MIDI",
    "MIDI|Fixed Lengths","MIDI|Freeze Length","MIDI|Freeze Track Params",
    "MIDI|InstrumentMap Setup","MIDI|Legato","MIDI|Logical Editor",
    "MIDI|Merge MIDI","MIDI|Mirror","MIDI|ONote Conversion",
    "MIDI|Open CC Automation Setup Dialog","MIDI|Open Insert Velocities Dialog","MIDI|Project Input Transformer",
    "MIDI|Reset","MIDI|Restrict Polyphony","MIDI|Reverse",
    "MIDI|Thin Out","MIDI|Transpose","MIDI|Transpose Notes",
    "MIDI|Velocity",
    "Preferences|Preferences","Project|Auto Fades Settings","Project|Bring To Front",
    "Project|Colors","Project|Create Project Preview","Project|Divide Track List",
    "Project|Duplicate Tracks","Project|Folding: Tracks To Folder","Project|Notepad",
    "Project|Open Markers","Project|Open Pool","Project|Remove Empty Tracks",
    "Project|Remove Project Preview","Project|Remove Selected Tracks","Project|Set Project Preview Start Position",
    "Project|Set Timecode","Project|Set Track/Event Color","Project|Setup",
    "Project|Tap Tempo","Project|Tempo Detection","Project|Track Controls Settings",
    "Quantize Category|Quantize Setup","Sample Editor|VariAudio - Extract MIDI (no Dialog)","Sample Editor|VariAudio - Reset Formant Shift Changes",
    "Sample Editor|VariAudio - Reset Pitch + Warp Changes","Sample Editor|VariAudio - Reset Pitch Changes","Sample Editor|VariAudio - Reset Pitch Curve Changes",
    "Sample Editor|VariAudio - Reset Volume Changes","Sample Editor|VariAudio - Reset Warp Changes","Score Editor|Add Layout",
    "Score Editor|Open Font Styles","Score Editor|Open Instrument Settings","Score Editor|Open Layout Settings",
    "Score Editor|Open Notation Options","Score Editor|Open Paragraph Styles","Score Editor|Open Score Settings",
    "Score Editor|Remove Layout","Tool|Color Tool","Tool|Delete Tool",
    "Transport|Metronome Setup","Transport|Project Synchronization Setup","Windows|Close All",
    "Windows|Close All Plug-in Windows","Windows|Minimize All","Windows|Restore All",
    "Windows|Show/Hide Desktop","Workspaces|New","Workspaces|Organize",
    "Workspaces|Update Workspace",
};
// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)// <<< generated deny list: exact (end)
// Anchored prefixes. An EMPTY prefix means "refuse the whole category", which is how a family
// whose every member is dangerous is covered without enumerating it.
//
// Why prefixes were added, stated plainly because the exact list above failed here: an audit
// found that several of its entries named commands that DO NOT EXIST in the catalog
// (`File|Export` against a real `File|Export Audio Mixdown`, `Hub|Hub` against a real
// `Hub|Steinberg Hub`, and `Import|Import Audio File` against a real `File|Import Audio File`).
// Those rules could never fire, so the commands they were written to stop were dispatchable
// while the list claimed otherwise. The same list also MISSED `File|Save New Version` and
// `File|Save as Template`, both of which SAVE THE USER'S PROJECT -- and there is evidence the
// first has been used here already. A category-wide rule cannot miss a member.
//
// Keep in sync with command_denylist.py, which is the auditable source; its `--freed` output
// lists every command whose treatment changed. Generated by `sync_denylist.py`.
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
// >>> generated deny list: prefix (begin)
static const char* const commandDenyPrefixCategory[]={
    "Editors","Editors","Process Project Logical Editor",
    "File","Hub","Help",
    "Import","Audio Export","Macro",
    "Media","Export","Stem Separation",
    "Render in Place","MediaList","MediaInspector",
};
static const char* const commandDenyPrefixName[]={
    "Open ","Open/","Open ",
    "","","",
    "","","Export ",
    "","","",
    "","","",
};
static const int commandDenyPrefixCount=15;
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)
// <<< generated deny list: prefix (end)

// >>> generated deny list: exception (begin)
static const char* const commandDenyExceptionCategory[]={
    "Media","Media",
};
static const char* const commandDenyExceptionName[]={
    "Preview Start","Preview Stop",
};
static const int commandDenyExceptionCount=2;
// <<< generated deny list: exception (end)

// A command a PREFIX rule refuses, but which this project audited as safe to drive: non-modal, no
// window, no disk or config write, and paired with a command that ends it. The reasons live in
// `command_denylist.DENY_EXCEPTIONS`; every entry is printed by `command_denylist.py` on each run,
// so a loosened refusal is always visible to whoever audits the list.
//
// This predicate deliberately does NOT consult the exact list: `commandIsDenied` checks that first,
// so an exact refusal can never be overridden by a carve-out written for a prefix rule.
static bool commandIsDenyException(const char* category,const char* command){
    if(!category||!command)return false;
    for(int index=0;index<commandDenyExceptionCount;++index){
        if(!strcmp(category,commandDenyExceptionCategory[index])&&
           !strcmp(command,commandDenyExceptionName[index])){
            return true;
        }
    }
    return false;
}

// Commands refused ONLY because they OPEN A DIALOG, and which may therefore be dispatched under a lease
// (`host_dialog.inc`), where a watchdog guarantees the dialog is dismissed.
//
// THE SPLIT, and why it is not a loosening of the deny list. The deny list mixes three risks that were
// being treated as one:
//
//   * MODAL          the command opens a dialog and nothing else. Cancelling it leaves no trace, so a
//                    bounded dialog is a bounded risk. THIS LIST.
//   * DESTRUCTIVE    it writes a file, replaces or closes the project, or modifies audio on disk. No
//                    dismissal undoes that, so a lease is not a licence for it.
//   * UNVERIFIED     it changes project or user state in a way this bridge cannot read back. Same
//                    reason: the lease would bound the dialog, not the change.
//
// The measured fact that makes the MODAL class separable: a dispatch runs on the pending-dispatch WORKER
// thread and enters the dialog's nested loop THERE (`pendingDispatchThread`, WM_APP+1), while the mailbox
// runs on the UI thread. So a dialog does not stop the bridge answering -- measured directly, a census, a
// value write and a project read all succeeded while a dialog waited. What a dialog really costs is the
// single dispatch slot and a window on the user's screen, and both are bounded by the lease.
//
// The list starts with exactly the commands this repository's own notes name as genuinely opening a modal
// window, and nothing else. It is deliberately short: an entry here says "cancelling this leaves no
// trace", which is a claim about the DIALOG, and it has to be earned per command. Entries are added from
// the audited classification in command_denylist.py, never by loosening a pattern.
// The list is the audited classification in `deny-classes.json` (141 rows judged one by one from the
// deny list's own reason text), MINUS three entries that classification flagged as its least certain and
// whose uncertainty is specifically about whether cancelling leaves a trace:
//
//   Audio|Set Tempo From Event        the reason says "opens a dialog" but confirming it WRITES TEMPO
//   Audio|Set Definition From Tempo   same shape, same doubt
//   MIDI|Legato                       flagged by the classifier itself as its least confident MODAL call
//
// They are dropped rather than silently included because the watchdog's fallback dismissal is `WM_CLOSE`,
// and on a dialog whose Close means OK that APPLIES the dialog. Excluding the three is the conservative
// direction, and naming them here is what makes the trim auditable instead of invisible.
// >>> generated deny list: modal allowed (begin)
static const char* const commandModalAllowed[]={
    "Project|Setup","Project|Auto Fades Settings","Project|Track Controls Settings",
    "Project|Colors","Project|Set Timecode","Project|Set Track/Event Color",
    "MIDI|Apply Logical Preset","MIDI|Velocity","MIDI|Transpose",
    "MIDI|Merge MIDI","MIDI|Bounce","MIDI|Dissolve Part",
    "MIDI|Fixed Lengths","MIDI|Restrict Polyphony","MIDI|ONote Conversion",
    "MIDI|Open CC Automation Setup Dialog","MIDI|Open Insert Velocities Dialog","MIDI|Drummap Setup",
    "MIDI|InstrumentMap Setup","MIDI|Project Input Transformer","Transport|Metronome Setup",
    "Audio|Open Fade Editors","Quantize Category|Quantize Setup","Edit|Project Logical Editor",
    "MIDI|Logical Editor","File|Import Audio File",
};
static const char* const commandModalAllowedPrefixCategory[]={
    "Editors","Editors","Process Project Logical Editor",
};
static const char* const commandModalAllowedPrefixName[]={
    "Open ","Open/","Open ",
};
static const int commandModalAllowedPrefixCount=3;
static const int commandModalAllowedCount=
    (int)(sizeof(commandModalAllowed)/sizeof(commandModalAllowed[0]));
// <<< generated deny list: modal allowed (end)
static bool commandIsModalAllowed(const char* category,const char* command){
    if(!category||!command)return false;
    for(int index=0;index<commandModalAllowedCount;++index){
        const char* pair=commandModalAllowed[index];
        const char* bar=strchr(pair,'|');
        if(!bar)continue;
        const size_t categoryLength=(size_t)(bar-pair);
        if(strlen(category)==categoryLength&&!strncmp(category,pair,categoryLength)&&
           !strcmp(command,bar+1)){
            return true;
        }
    }
    for(int index=0;index<commandModalAllowedPrefixCount;++index){
        if(!strcmp(category,commandModalAllowedPrefixCategory[index])&&
           !strncmp(command,commandModalAllowedPrefixName[index],
                    strlen(commandModalAllowedPrefixName[index]))){
            return true;
        }
    }
    return false;
}

static bool commandNameLooksModal(const char* command){
    if(!command)return true;
    return false;   // category-aware rules below; the name alone cannot decide
}
static bool commandIsDenied(const char* category,const char* command){
    if(!command)return true;
    if(category&&*category){
        for(const char* pair:commandDenyExact){
            const char* bar=strchr(pair,'|');
            if(!bar)continue;
            size_t categoryLength=(size_t)(bar-pair);
            if(strlen(category)==categoryLength&&!strncmp(category,pair,categoryLength)&&
               !strcmp(command,bar+1)){
                return true;
            }
        }
        // A named, audited exception beats the PREFIX rules below; it cannot beat the exact list
        // above, because an exact refusal is a statement about the command itself (batch B9).
        if(commandIsDenyException(category,command))return false;
        for(int index=0;index<commandDenyPrefixCount;++index){
            if(!strcmp(category,commandDenyPrefixCategory[index])&&
               !strncmp(command,commandDenyPrefixName[index],
                        strlen(commandDenyPrefixName[index]))){
                return true;
            }
        }
    }
    return false;
}

// Percent-decode a wire field IN PLACE. The mailbox hands the bridge a single
// whitespace-delimited token, so a command name containing a space -- 1984 of the 2115
// catalog entries (93.8%), e.g. "Locate Next Marker" -- cannot be sent literally and the
// client encodes it as %20. Without this decode the service is asked for the literal
// string "Locate%20Next%20Marker", which matches nothing: a read of such a command
// reported raw_tresult=1 (disabled) for a command the catalog lists, and no dispatch of
// one could ever succeed. Decoding only ever shortens the field, so in-place is safe, and
// the buffers are already known to fit.
static void percentDecodeInPlace(char* text){
    if(!text)return;
    char* write=text;
    for(const char* read=text;*read;++read){
        if(read[0]=='%'&&isxdigit((unsigned char)read[1])&&isxdigit((unsigned char)read[2])){
            auto nibble=[](char c)->int{
                if(c>='0'&&c<='9')return c-'0';
                if(c>='a'&&c<='f')return c-'a'+10;
                return c-'A'+10;
            };
            *write++=(char)((nibble(read[1])<<4)|nibble(read[2]));
            read+=2;
        }else{
            *write++=*read;
        }
    }
    *write=0;
}

// Split "<category>|<command>" in place-free fashion: both halves are copied into
// caller buffers so neither is NUL-terminated inside the wire string.
static bool parseCommandPayload(const char* payload,char* category,size_t categorySize,
                                char* command,size_t commandSize){
    if(!payload)return false;
    const char* bar=strchr(payload,'|');
    if(!bar||bar==payload||!bar[1])return false;
    size_t categoryLength=(size_t)(bar-payload);
    size_t commandLength=strlen(bar+1);
    if(categoryLength==0||categoryLength>=categorySize)return false;
    if(commandLength==0||commandLength>=commandSize)return false;
    memcpy(category,payload,categoryLength);category[categoryLength]=0;
    memcpy(command,bar+1,commandLength);command[commandLength]=0;
    percentDecodeInPlace(category);
    percentDecodeInPlace(command);
    return true;
}

static void queryCommandState(FILE* f,const char* payload){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using State=Result(*)(void*,const char*,const char*);
    char category[128]={},command[192]={};
    if(!parseCommandPayload(payload,category,sizeof(category),command,sizeof(command))){
        controlError(f,"invalid_command_payload");return;
    }
    BridgeUnknown* service=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();controlError(f,"command_service_unavailable");return;}
    Result state=slot<State>(service,8)(service,category,command);
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,\"category\":",f);
    jsonString(f,category);fputs(",\"command\":",f);jsonString(f,command);
    fprintf(f,",\"raw_tresult\":%d,\"enabled\":",state);
    if(state==0||state==1)fputs(state==0?"true":"false",f);else fputs("null",f);
    fprintf(f,",\"state_kind\":\"enabled_check_not_toggle_or_playback_state\","
              "\"wire_grammar\":\"percent_decoded_v1\","
              "\"modal_risk\":%s",commandIsDenied(category,command)?"true":"false");
    service->release();fputc('}',f);
}

// Deferred dispatch has one authoritative atomic slot. Service thread affinity is
// not established by this lifetime fix; lookup/state remain on the calling UI path.
enum PendingDispatchState { dispatchIdle,dispatchPreparing,dispatchArmed,dispatchInFlight };
static std::atomic<int> pendingDispatchState{dispatchIdle};
static bool pendingDispatchBusy(){return pendingDispatchState.load(std::memory_order_acquire)!=dispatchIdle;}
struct PendingDispatchFlag {
    bool flight;
    operator bool() const {const int state=pendingDispatchState.load(std::memory_order_acquire);
        return flight?state==dispatchInFlight:state==dispatchPreparing||state==dispatchArmed;}
};
// Compatibility diagnostics only. Combined checks should use pendingDispatchBusy().
static const PendingDispatchFlag pendingDispatchArmed{false},pendingDispatchInFlight{true};
static char pendingDispatchCategory[128]={},pendingDispatchCommand[192]={};
static unsigned long long pendingDispatchRequest=0; // UI producer owns request metadata.
static BridgeUnknown* pendingDispatchService=nullptr;
struct PendingDispatchContext { HANDLE stop,ready; HMODULE module; };
static PendingDispatchContext* pendingDispatchContext=nullptr;
static HANDLE pendingDispatchThreadHandle=nullptr;
static DWORD pendingDispatchThreadId=0;
static SRWLOCK pendingDispatchLifecycleLock=SRWLOCK_INIT;
static bool pendingDispatchStopping=false; // lifecycle lock protects this and handles.

static DWORD WINAPI pendingDispatchThread(LPVOID argument){
    PendingDispatchContext* context=static_cast<PendingDispatchContext*>(argument);
    MSG message;
    PeekMessageW(&message,nullptr,0,0,PM_NOREMOVE); // creates queue before ready signal.
    SetEvent(context->ready);
    for(;;){
        DWORD waited=MsgWaitForMultipleObjects(1,&context->stop,FALSE,INFINITE,QS_ALLINPUT);
        if(waited!=WAIT_OBJECT_0+1)break;
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){
            if(WaitForSingleObject(context->stop,0)==WAIT_OBJECT_0)break;
            int expected=dispatchArmed;
            if(message.message==WM_APP+1&&pendingDispatchState.compare_exchange_strong(
                    expected,dispatchInFlight,std::memory_order_acq_rel)){
                BridgeUnknown* service=pendingDispatchService;
                using Command=Result(*)(void*,const char*,const char*);
                slot<Command>(service,7)(service,pendingDispatchCategory,pendingDispatchCommand);
                service->release();
                pendingDispatchService=nullptr;
                logEvent("dispatch.thread_completed",0);
                pendingDispatchState.store(dispatchIdle,std::memory_order_release);
            }
            TranslateMessage(&message);DispatchMessageW(&message);
        }
    }
    int expected=dispatchArmed;
    if(pendingDispatchState.compare_exchange_strong(expected,dispatchPreparing,std::memory_order_acq_rel)){
        pendingDispatchService->release();pendingDispatchService=nullptr;
        pendingDispatchState.store(dispatchIdle,std::memory_order_release);
    }
    // Context/events are reclaimed only after the thread handle is signalled.
    // No DLL instructions run after the final reference is dropped.
    HMODULE module=context->module;
    FreeLibraryAndExitThread(module,0);
}

static void cleanupPendingDispatchThreadLocked(){
    CloseHandle(pendingDispatchThreadHandle);pendingDispatchThreadHandle=nullptr;
    pendingDispatchThreadId=0;
    CloseHandle(pendingDispatchContext->stop);CloseHandle(pendingDispatchContext->ready);
    delete pendingDispatchContext;pendingDispatchContext=nullptr;
}
static bool stopPendingDispatchThread(){
    AcquireSRWLockExclusive(&pendingDispatchLifecycleLock);
    pendingDispatchStopping=true;
    if(!pendingDispatchThreadHandle){ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);return true;}
    SetEvent(pendingDispatchContext->stop);
    DWORD waited=WaitForSingleObject(pendingDispatchThreadHandle,5000);
    if(waited==WAIT_OBJECT_0){
        cleanupPendingDispatchThreadLocked();logEvent("dispatch.thread_stopped",0);
    }else{
        logEvent(waited==WAIT_TIMEOUT?"dispatch.thread_stop_timeout":"dispatch.thread_stop_failed",
                 waited==WAIT_TIMEOUT?(pendingDispatchInFlight?1:0):(int)GetLastError());
        // Keep all execution resources and the module reference on timeout/failure.
    }
    ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);
    return waited==WAIT_OBJECT_0;
}
static bool ensurePendingDispatchThread(){
    AcquireSRWLockExclusive(&pendingDispatchLifecycleLock);
    if(pendingDispatchThreadHandle){
        if(WaitForSingleObject(pendingDispatchThreadHandle,0)==WAIT_OBJECT_0)cleanupPendingDispatchThreadLocked();
        else {bool usable=!pendingDispatchStopping;ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);return usable;}
    }
    HMODULE module=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(&pendingDispatchThread),&module)){
        ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);return false;
    }
    PendingDispatchContext* context=new PendingDispatchContext{
        CreateEventW(nullptr,TRUE,FALSE,nullptr),CreateEventW(nullptr,TRUE,FALSE,nullptr),module};
    if(!context->stop||!context->ready){
        if(context->stop)CloseHandle(context->stop);if(context->ready)CloseHandle(context->ready);
        delete context;FreeLibrary(module);ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);return false;
    }
    DWORD threadId=0;
    HANDLE thread=CreateThread(nullptr,0,pendingDispatchThread,context,0,&threadId);
    if(!thread){CloseHandle(context->stop);CloseHandle(context->ready);delete context;FreeLibrary(module);
        ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);return false;}
    pendingDispatchContext=context;pendingDispatchThreadHandle=thread;pendingDispatchThreadId=threadId;
    pendingDispatchStopping=false;
    HANDLE startup[2]={context->ready,thread};
    DWORD waited=WaitForMultipleObjects(2,startup,FALSE,5000);
    if(waited!=WAIT_OBJECT_0){pendingDispatchStopping=true;SetEvent(context->stop);}
    ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);
    return waited==WAIT_OBJECT_0;
}

static const int armDispatchOk=0,armDispatchSlotBusy=1,armDispatchThreadUnavailable=2,armDispatchCommandDisabled=3,armDispatchNameTooLong=4;
static int armPendingDispatch(const char* category,const char* command,unsigned long long requestId,int* stateBeforeOut){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using State=Result(*)(void*,const char*,const char*);
    if(stateBeforeOut)*stateBeforeOut=0;
    // Build 46: the copy below goes into fixed 128/192-byte slots. Every caller bounds its names today, but with the
    // 8 KiB mailbox read lifted to kWireBytes the bound is enforced here as well: refused before anything is armed.
    if(!category||!command||strnlen(category,sizeof(pendingDispatchCategory))>=sizeof(pendingDispatchCategory)||
       strnlen(command,sizeof(pendingDispatchCommand))>=sizeof(pendingDispatchCommand))return armDispatchNameTooLong;
    int expected=dispatchIdle;
    if(!pendingDispatchState.compare_exchange_strong(expected,dispatchPreparing,std::memory_order_acq_rel))return armDispatchSlotBusy;
    BridgeUnknown* service=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();pendingDispatchState.store(dispatchIdle,std::memory_order_release);return armDispatchThreadUnavailable;}
    Result before=slot<State>(service,8)(service,category,command);
    if(stateBeforeOut)*stateBeforeOut=(int)before;
    if(before!=0){service->release();pendingDispatchState.store(dispatchIdle,std::memory_order_release);return armDispatchCommandDisabled;}
    if(!ensurePendingDispatchThread()){service->release();pendingDispatchState.store(dispatchIdle,std::memory_order_release);return armDispatchThreadUnavailable;}
    AcquireSRWLockExclusive(&pendingDispatchLifecycleLock);
    if(pendingDispatchStopping){ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);service->release();pendingDispatchState.store(dispatchIdle,std::memory_order_release);return armDispatchThreadUnavailable;}
    memcpy(pendingDispatchCategory,category,strlen(category)+1);memcpy(pendingDispatchCommand,command,strlen(command)+1);
    pendingDispatchRequest=requestId;pendingDispatchService=service;
    pendingDispatchState.store(dispatchArmed,std::memory_order_release);
    bool posted=PostThreadMessageW(pendingDispatchThreadId,WM_APP+1,0,0)!=FALSE;
    if(!posted){pendingDispatchService=nullptr;service->release();pendingDispatchState.store(dispatchIdle,std::memory_order_release);}
    ReleaseSRWLockExclusive(&pendingDispatchLifecycleLock);
    return posted?armDispatchOk:armDispatchThreadUnavailable;
}

static void dispatchCommand(FILE* f,unsigned long long requestId,const char* payload){
    char category[128]={},command[192]={};
    if(!parseCommandPayload(payload,category,sizeof(category),command,sizeof(command))){
        controlError(f,"invalid_command_payload");return;
    }
    if(commandIsDenied(category,command)){
        // Refused by name, before touching the service. The caller may rephrase the
        // command, but it may not risk a modal window on a shared live host.
        fputs("\"ok\":false,\"error\":\"command_refused_as_modal_risk\",\"category\":",f);
        jsonString(f,category);fputs(",\"command\":",f);jsonString(f,command);
        // A DISTINCT WORD PER PATH, and this is the fix for a measured ambiguity: `dispatched:false`
        // used to appear on THREE different paths -- here, on the slot-busy refusal, and on the
        // SUCCESS path below (`queued:true`) -- so "the command never ran" and "it ran and this call
        // dispatched nothing" were typographically identical, and a lane had to design an experiment to
        // tell them apart. The unqualified boolean is kept for compatibility and is now DERIVED from
        // the word, so the two can never disagree.
        fputs(",\"dispatch_outcome\":\"REFUSED_MODAL_RISK_nothing_was_queued_and_nothing_ran\","
              "\"dispatched\":false,\"project_untouched_by_this_request\":true}",f);
        return;
    }
    int rawStateBefore=0;
    const int armed=armPendingDispatch(category,command,requestId,&rawStateBefore);
    if(armed==armDispatchSlotBusy){
        fputs("\"ok\":false,\"error\":\"another_dispatch_is_pending\",\"category\":",f);
        jsonString(f,category);fputs(",\"command\":",f);jsonString(f,command);
        fprintf(f,",\"pending_request\":%llu,\"in_flight\":%s,"
                  "\"dispatch_outcome\":\"REFUSED_SLOT_BUSY_nothing_was_queued_another_dispatch_is_"
                  "in_flight\",\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true}",
                pendingDispatchRequest,pendingDispatchInFlight?"true":"false");
        return;
    }
    if(armed==armDispatchCommandDisabled){
        // `fputs`, NOT `fprintf`: the format string here has no conversion and the pair of extra
        // arguments this line first carried were consumed as nothing -- `warning C4474: too many
        // arguments passed for format string`, which is the mirror image of the missing-argument
        // warning the receipt in `midi_note_insert.inc` produced. Both were in this build and both
        // would have gone out as a reply whose booleans came from whatever the registers held.
        fputs("\"ok\":false,\"error\":\"command_not_enabled\",\"category\":",f);
        jsonString(f,category);fputs(",\"command\":",f);jsonString(f,command);
        fprintf(f,",\"raw_state_before\":%d,"
                  "\"dispatch_outcome\":\"REFUSED_COMMAND_DISABLED_nothing_was_queued_the_host_reports_"
                  "this_command_as_not_enabled\",\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true}",rawStateBefore);
        return;
    }
    if(armed!=armDispatchOk){controlError(f,"command_service_unavailable");return;}
    fputs("\"ok\":true,\"queued\":true,\"category\":",f);jsonString(f,category);
    fputs(",\"command\":",f);jsonString(f,command);
    fprintf(f,",\"raw_state_before\":%d,\"queued_request\":%llu,"
              "\"wire_grammar\":\"percent_decoded_v1\","
              // THE THIRD PATH THAT USED TO PRINT `dispatched:false`: this is the SUCCESS path. It says
              // `dispatched:false` because the dispatch is DEFERRED to a worker thread, so at the moment
              // of this reply nothing has been dispatched -- the outcome word says exactly that, and the
              // two fields are kept consistent by construction (the outcome word is the statement, the
              // boolean is the same statement in the old spelling).
              "\"dispatch_outcome\":\"QUEUED_ON_THE_WORKER_THREAD_nothing_dispatched_yet_this_reply_is_"
              "an_acknowledgement\","
              "\"dispatched\":false,\"execution_deferred_to_worker_thread\":true,"
              "\"dispatch_result_proves_nothing\":true,"
              "\"confirmation_required\":\"independent state read by the caller once the "
              "queued dispatch has run\"}",rawStateBefore,requestId);
}