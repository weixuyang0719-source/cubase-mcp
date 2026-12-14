#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
// EVERY value box the host owns: a census of the host's own controls, and a generic writer for them.
// Include after control_operations.inc (controlError, jsonString).
// Host UI thread. The census is read-only; the writer touches exactly ONE control it names first.
// The proof for the specific tempo case, and the limits of the route: tempo-solved.md §11.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_host_dialogs                  READ ONLY: this process's windows and their standard controls
//   inspect_host_dialogs:detail=1         READ ONLY: the same, with each control's current text
//   inspect_host_dialogs:window=<HWNDhex>[:detail=1] READ ONLY: one validated process-owned top-level window
//   set_host_control:<w>:<c>:<commit>:<text>   MUTATING: type <text> into one control and commit it
//   set_host_control_handle:<pid>:<windowhex>:<controlhex>:<commit>:<text>
//   press_host_control_handle:<pid>:<windowhex>:<buttonhex>:async=1
//   press_host_control:<w>:<b>                 MUTATING: press one button (the `b` index space)
//
// WHY BUTTONS ARE PART OF A VALUE-BOX CAPABILITY. A dialog that can be filled but not dismissed is not
// usable: several commit on OK rather than on Return, and the box has to close to free the host's single
// dispatch slot (command_dispatch.inc:41). So the census reports buttons in a SEPARATE index space, and
// `c` can never be used to press one.
//
// WHY GENERIC RATHER THAN ONE OPERATION PER FEATURE. The tempo write proved the shape: the host's OWN
// value box is a project edit, so filling it is native and undoable, while writing the field behind it
// is neither (tempo-solved.md §10 measures that, §11 measures this). The same shape recurs wherever a
// feature takes a number -- the box is a top-level window of THIS process whose child is a standard
// Win32 control. So the capability is not "set the tempo"; it is "type into the control the host
// itself would read from", and one census plus one writer covers every feature that has a box.
//
// THE CENSUS IS THE CONTRACT, and this is why the writer takes INDICES rather than a title. `w` and `c`
// are positions from a census taken moments earlier, never a guess about which window is which: the
// titles are localised ("在光标处插入节奏事件" on this host), so a title match would work in exactly one
// language. `c` counts ONLY writable controls, in enumeration order, so the writer cannot be talked
// into writing into a label, a container, or a slider.
//
// WHAT THE WRITER DOES NOT CLAIM. It cannot know what a control MEANS. Reading the text back proves the
// text landed; it does not prove the host accepted the value, and unlike `set_tempo_via_box` there is no
// domain field to re-resolve and compare. The reply therefore carries `domain_effect_verified:false`
// and names the readback that WOULD settle it. Treat a generic write as a faithful reproduction of a
// human typing into the box -- a precondition for a native edit, not a verified one.
//
// WHAT KEEPS THIS FROM DEADLOCKING, when opening a box from here would. Everything below runs while the host
// is already inside our call, on its UI thread, so `SetWindowTextW` and `SendMessageW` into our own
// process's controls are ordinary calls. OPENING a box is different: that needs a command dispatch,
// which is queued onto a worker thread that must hand the work back to this very UI thread. So the
// caller opens the box (`dispatch_command`), then calls this. Every operation here refuses by name when
// the target is not there, because "nothing happened" is indistinguishable from a host that ignored us.

static const int hostControlCap=256;      // writable controls retained for the writer, per census
// Declared here, DEFINED in host_dialog.inc, which is included after this file. The two files are
// mutually dependent: this one owns the census and the button press, that one owns the lease that those
// two actions have to renew. A forward declaration is the ordinary way to say that inside one translation
// unit, and it is deliberately not optional decoration -- if host_dialog.inc leaves the component list,
// this file stops linking, which is the correct outcome rather than a silent loss of the watchdog.
static void hostDialogLeaseTouch(HWND window);
static const int hostControlTextCap=1024;  // code units read from a control
static const int hostControlWindowsReported=256;
static const int hostControlControlsReported=24;
static const unsigned int hostControlCommitReturn=0x0D;  // VK_RETURN
static const unsigned int hostControlCommitTab=0x09;     // VK_TAB
static const unsigned int hostControlPressMessage=0x00F5;  // BM_CLICK
// CBS_SIMPLE and CBS_DROPDOWN are the editable combo styles; CBS_DROPDOWNLIST is not editable.
static const LONG hostControlComboEditableMask=0x000F;
static const LONG hostControlComboSimple=0x0001;
static const LONG hostControlComboDropDown=0x0002;

static_assert(sizeof(wchar_t)==2,"WM_GETTEXT returns UTF-16 code units; a 4-byte wchar_t would put the "
              "nul in the wrong place and every readback comparison below would be against garbage");
static_assert(hostControlCap>0&&hostControlCap<=4096,"the retained-control cap must be positive and "
              "bounded: it is a fixed array, and a census that overflows it would index out of bounds");
static_assert(hostControlTextCap>=2,"a text cap below 2 cannot hold a terminating nul");
static_assert(hostControlCommitReturn==0x0D&&hostControlCommitTab==0x09,"the commit keystrokes are VK "
              "codes, not characters; 0x0D as a character is a carriage return and would not commit");
// The press is sent as `BM_CLICK`, the message a real mouse press sends. Sending it (rather than
// synthesising input) is what lets a dialog be driven with no focus, no z-order and no foreground
// window -- the same property that made the value-box route work on a box nobody had clicked.
// The pin is asserted because a wrong message number would be a silent no-op that reads as "the host
// ignored the press": 0x00F5 is BM_CLICK, and 0x00F4 is BM_SETSTATE, which only draws the button down.
static_assert(hostControlPressMessage==0x00F5,"BM_CLICK is 0x00F5; BM_SETSTATE (0x00F4) merely draws "
              "the button pressed and would leave the dialog open with every guard below still passing");

struct HostControlCensus {
    FILE* f;
    bool detail;
    int controlReportLimit; // targeted census uses the full retained cap; global preserves its old cap
    bool quiet;             // MEASURED BUG, and the whole reason this flag exists. The writer needs the
                            // same enumeration the census uses -- that is what makes `w` and `c` mean
                            // the same thing in both -- but it must NOT emit into `f`, because `f` is
                            // the RESPONSE STREAM. Without this flag the writer's reply began with a
                            // bare list of window objects, the JSON was malformed, and the client,
                            // unable to parse it, reported `TimeoutError: multi-function bridge did not
                            // respond`. The write had in fact succeeded every time, in under a second;
                            // the only symptom was a parse failure wearing a timeout's clothes.
    int windowIndex;        // the `w` the writer expects
    int windowsReported;
    int windowsSkipped;
    int visibleSkipped;
    int controlsReported;   // per window, reset for each window
    int controlsSkipped;    // per window, reset for each window
    int buttonsReported;    // per window, reset for each window
    int buttonsSkipped;     // per window, reset for each window
    int writableIndex;      // the `c` the writer expects: writable controls only, enumeration order
    int writableStored;
    int writableOverflow;
    // Pressable controls are a SEPARATE index space from writable ones, and the separation is the
    // point: `c` must stay "a control text can be typed into", so a caller that resolved a `c` can
    // never accidentally press a button with it. A button is also what makes a dialog usable at all --
    // a box that can be filled but not dismissed is not a capability, and several dialogs commit on
    // OK rather than on Return.
    int buttonIndex;        // the `b` press_host_control expects
    int buttonStored;
    int buttonOverflow;
    HWND windowHandle[hostControlWindowsReported];   // index -> window, so the writer resolves `w` the
                                                     // same way the census assigned it
    HWND writableWindow[hostControlCap];
    HWND writableControl[hostControlCap];
    HWND buttonWindow[hostControlCap];
    HWND buttonControl[hostControlCap];
};
// One census at a time. The mailbox serves ONE request at a time, so a single instance is sufficient
// and is deliberate: the writer reuses the very census the caller just read.
static HostControlCensus hostCensusState;

static bool hostControlWritable(HWND control){
    wchar_t klass[64]={0};
    if(!control||!GetClassNameW(control,klass,64))return false;
    if(!wcscmp(klass,L"Edit"))return true;
    if(!wcsncmp(klass,L"RichEdit",8))return true;
    if(!wcscmp(klass,L"ComboBox")){
        const LONG type=GetWindowLongW(control,GWL_STYLE)&hostControlComboEditableMask;
        return type==hostControlComboSimple||type==hostControlComboDropDown;
    }
    return false;
}
// A standard button, plus the owner-drawn variants Cubase uses for its own dialogs. Identity is the
// CLASS, never the label: the labels are localised (`确定` / `取消` on this host), so a label match would
// work in exactly one language -- the same reason the census takes indices.
static bool hostControlPressable(HWND control){
    wchar_t klass[64]={0};
    if(!control||!GetClassNameW(control,klass,64))return false;
    if(!wcscmp(klass,L"Button"))return true;
    if(!wcsncmp(klass,L"Button",6)&&klass[6])return true;   // e.g. a subclassed "Button_…" window class
    return false;
}
static int hostControlText(HWND control,wchar_t* out,int capacity){
    if(out&&capacity>0)out[0]=0;
    if(!control||capacity<2)return -1;
    const LRESULT length=SendMessageW(control,WM_GETTEXT,(WPARAM)capacity,(LPARAM)out);
    out[capacity-1]=0;
    return (int)length;
}
// Emit UTF-16 code units as JSON Unicode escapes so localized text is not reinterpreted as bytes.
static void hostControlEmitText(FILE* f,const wchar_t* text){
    fputc('"',f);
    for(int i=0;text&&text[i];++i){
        const unsigned int c=(unsigned short)text[i];
        if(c=='"'||c=='\\'){fputc('\\',f);fputc((int)c,f);}
        else if(c<0x20||c>=0x7f)fprintf(f,"\\u%04x",c);
        else fputc((int)c,f);
    }
    fputc('"',f);
}
static BOOL CALLBACK hostControlEachChild(HWND control,LPARAM parameter){
    auto* census=reinterpret_cast<HostControlCensus*>(parameter);
    if(!census)return FALSE;
    if(!hostControlWritable(control))return TRUE;
    const int index=census->writableIndex++;
    if(census->writableStored<hostControlCap){
        census->writableWindow[census->writableStored]=GetParent(control);
        census->writableControl[census->writableStored]=control;
        ++census->writableStored;
    }else{
        ++census->writableOverflow;
    }
    if(census->controlsReported>=census->controlReportLimit){++census->controlsSkipped;return TRUE;}
    ++census->controlsReported;
    if(census->quiet)return TRUE;   // retained for the writer, not emitted: see HostControlCensus.quiet
    wchar_t klass[64]={0};GetClassNameW(control,klass,64);
    if(census->controlsReported>1)fputc(',',census->f);
    fprintf(census->f,"{\"c\":%d,\"handle\":\"%p\",\"class\":",index,(void*)control);
    hostControlEmitText(census->f,klass);
    fprintf(census->f,",\"id\":%d,\"enabled\":%s,\"visible\":%s",
            (int)GetDlgCtrlID(control),IsWindowEnabled(control)?"true":"false",
            IsWindowVisible(control)?"true":"false");
    if(census->detail){
        wchar_t text[hostControlTextCap]={0};
        hostControlText(control,text,hostControlTextCap);
        fputs(",\"text\":",census->f);
        hostControlEmitText(census->f,text);
    }
    fputc('}',census->f);
    return TRUE;
}
static BOOL CALLBACK hostControlEachButton(HWND control,LPARAM parameter){
    auto* census=reinterpret_cast<HostControlCensus*>(parameter);
    if(!census)return FALSE;
    if(!hostControlPressable(control))return TRUE;
    const int index=census->buttonIndex++;
    if(census->buttonStored<hostControlCap){
        census->buttonWindow[census->buttonStored]=GetParent(control);
        census->buttonControl[census->buttonStored]=control;
        ++census->buttonStored;
    }else{
        ++census->buttonOverflow;
    }
    if(census->buttonsReported>=census->controlReportLimit){++census->buttonsSkipped;return TRUE;}
    ++census->buttonsReported;
    if(census->quiet)return TRUE;   // retained, not emitted: see HostControlCensus.quiet
    wchar_t klass[64]={0},text[hostControlTextCap]={0};
    GetClassNameW(control,klass,64);
    hostControlText(control,text,hostControlTextCap);
    if(census->buttonsReported>1)fputc(',',census->f);
    // The LABEL is mandatory in the reply even though it is never matched: pressing a button whose
    // label the caller cannot read is pressing an unnamed control, and this repository's rule is that
    // a destructive action must be nameable by the thing that performs it.
    fprintf(census->f,"{\"b\":%d,\"handle\":\"%p\",\"class\":",index,(void*)control);
    hostControlEmitText(census->f,klass);
    fputs(",\"text\":",census->f);
    hostControlEmitText(census->f,text);
    fprintf(census->f,",\"id\":%d,\"enabled\":%s,\"visible\":%s",
            (int)GetDlgCtrlID(control),IsWindowEnabled(control)?"true":"false",
            IsWindowVisible(control)?"true":"false");
    // BM_GETCHECK is meaningful only for real standard checkbox/radio Button types.
    // Owner-drawn/custom Button_* and pushbuttons remain explicitly unknown.
    const LONG buttonType=GetWindowLongW(control,GWL_STYLE)&0x0f;
    const bool checkKnown=!wcscmp(klass,L"Button")&&
        (buttonType==2||buttonType==3||buttonType==4||buttonType==5||buttonType==6||buttonType==9);
    fprintf(census->f,",\"button_type\":%ld,\"check_state_known\":%s,\"check_state\":",
        (long)buttonType,checkKnown?"true":"false");
    if(checkKnown)fprintf(census->f,"%ld",(long)SendMessageW(control,BM_GETCHECK,0,0));
    else fputs("null",census->f);
    fputc('}',census->f);
    return TRUE;
}
// Deploy 30: set by plugin-file-drop-operation.inc (one ownership rule); null = not reported.
static bool (*hostControlPluginOwnedHook)(HWND)=nullptr;
static BOOL CALLBACK hostControlEachWindow(HWND window,LPARAM parameter){
    auto* census=reinterpret_cast<HostControlCensus*>(parameter);
    if(!census)return FALSE;
    DWORD owner=0;GetWindowThreadProcessId(window,&owner);
    if(owner!=GetCurrentProcessId())return TRUE;
    const int index=census->windowIndex++;
    if(index<hostControlWindowsReported)census->windowHandle[index]=window;
    if(census->windowsReported>=hostControlWindowsReported){++census->windowsSkipped;if(IsWindowVisible(window))++census->visibleSkipped;return TRUE;}
    ++census->windowsReported;
    if(census->quiet){
        // Still enumerate the children -- the window's writable controls and buttons have to be
        // RETAINED even though nothing is printed -- and reset the per-window counters exactly as the
        // loud path does, so a quiet run and a loud run assign identical `c` and `b` indices. A quiet
        // run that skipped this would hand the writer a differently-numbered census than the one the
        // caller just read, which is the one failure that types a value into the wrong control.
        census->controlsReported=0;census->controlsSkipped=0;
        census->buttonsReported=0;census->buttonsSkipped=0;
        EnumChildWindows(window,hostControlEachChild,parameter);
        EnumChildWindows(window,hostControlEachButton,parameter);
        return TRUE;
    }
    wchar_t klass[64]={0},title[192]={0};
    GetClassNameW(window,klass,64);
    GetWindowTextW(window,title,192);
    // The count was already incremented above, so the comma test is `>1`. It used to be a
    // post-increment here, and splitting the increment from the emit is exactly how a LEADING comma
    // gets printed in front of the first window -- malformed JSON that still looks plausible.
    if(census->windowsReported>1)fputc(',',census->f);
    fprintf(census->f,"{\"w\":%d,\"handle\":\"%p\",\"class\":",index,(void*)window);
    hostControlEmitText(census->f,klass);
    fputs(",\"title\":",census->f);
    hostControlEmitText(census->f,title);
    fprintf(census->f,",\"plugin_owned\":%s",hostControlPluginOwnedHook?(hostControlPluginOwnedHook(window)?"true":"false"):"null");
    fprintf(census->f,",\"visible\":%s,\"enabled\":%s,\"owned\":%s,\"owner\":\"%p\",\"controls\":[",
            IsWindowVisible(window)?"true":"false",IsWindowEnabled(window)?"true":"false",
            GetWindow(window,GW_OWNER)?"true":"false",(void*)GetWindow(window,GW_OWNER));
    census->controlsReported=0;census->controlsSkipped=0;
    EnumChildWindows(window,hostControlEachChild,parameter);
    fprintf(census->f,"],\"controls_truncated\":%s,\"buttons\":[",census->controlsSkipped?"true":"false");
    census->buttonsReported=0;census->buttonsSkipped=0;
    EnumChildWindows(window,hostControlEachButton,parameter);
    fprintf(census->f,"],\"buttons_truncated\":%s}",census->buttonsSkipped?"true":"false");
    return TRUE;
}
// One pass, shared by the census and the writer, so `w` and `c` mean the same thing in both.
// `quiet` means "retain the handles, emit nothing": the writer's reply is being written to `f`, and a
// census body spliced into it is not a cosmetic problem -- it is unparseable JSON, which the client
// reports as a timeout. Measured: `set_host_control` looked like a hang for two rounds because of this.
static void hostControlCensusRun(FILE* f,bool detail,bool quiet){
    HostControlCensus& census=hostCensusState;
    memset(bridgeTrivialBytes(&census),0,sizeof(census));
    census.f=f;census.detail=detail;census.quiet=quiet;census.windowIndex=0;
    census.controlReportLimit=hostControlControlsReported;
    EnumWindows(hostControlEachWindow,reinterpret_cast<LPARAM>(&census));
}

// READ ONLY. Enumerates this process's top-level windows and, inside each, every standard control.
static void inspectHostDialogs(FILE* f,const char* argument){
    bool detail=false,detailSeen=false,windowSeen=false;
    HWND target=nullptr;
    // Exact token parsing: duplicate/unknown options and malformed handles never fall back globally.
    const char* p=argument?argument:"";
    while(*p){
        const char* end=strchr(p,':');if(!end)end=p+strlen(p);
        const size_t length=(size_t)(end-p);
        if(length==8&&!strncmp(p,"detail=1",8)&&!detailSeen){detail=true;detailSeen=true;}
        else if(length>7&&!strncmp(p,"window=",7)&&!windowSeen){
            unsigned long long value=0;
            if(length-7>16){controlError(f,"invalid_dialog_window_handle");return;}
            for(const char* q=p+7;q<end;++q){
                int digit=*q>='0'&&*q<='9'?*q-'0':*q>='a'&&*q<='f'?*q-'a'+10:*q>='A'&&*q<='F'?*q-'A'+10:-1;
                if(digit<0){controlError(f,"invalid_dialog_window_handle");return;}
                value=value*16+(unsigned)digit;
            }
            if(!value||value>(unsigned long long)(UINT_PTR)-1){controlError(f,"invalid_dialog_window_handle");return;}
            target=(HWND)(UINT_PTR)value;windowSeen=true;
        }else{controlError(f,"invalid_dialog_census_option");return;}
        if(!*end)break;
        p=end+1;if(!*p){controlError(f,"invalid_dialog_census_option");return;}
    }
    if(windowSeen){
        if(!IsWindow(target)){controlError(f,"dialog_window_not_found");return;}
        DWORD pid=0;GetWindowThreadProcessId(target,&pid);
        if(pid!=GetCurrentProcessId()){controlError(f,"dialog_window_foreign_process");return;}
        if(GetAncestor(target,GA_ROOT)!=target){controlError(f,"dialog_window_not_top_level");return;}
        // A local census neither enumerates unrelated windows nor overwrites legacy index retention.
        HostControlCensus census={};census.f=f;census.detail=detail;
        census.controlReportLimit=hostControlCap;
        fprintf(f,"\"ok\":true,\"read_only\":true,\"scope\":\"explicit_top_level_window\",\"pid\":%lu,"
            "\"target_window\":\"%p\",\"indices_scope\":\"target_only_use_stable_handles\",\"windows\":[",
            (unsigned long)pid,(void*)target);
        hostControlEachWindow(target,(LPARAM)&census);
        fprintf(f,"],\"windows_seen\":%d,\"windows_reported\":%d,\"windows_truncated\":false,\"visible_census_completed\":true,"
            "\"writable_controls\":%d,\"buttons\":%d,\"detail\":%s}",
            census.windowIndex,census.windowsReported,census.writableIndex,census.buttonIndex,detail?"true":"false");
        return;
    }
    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"top_level_windows_of_this_process\","
          "\"why_indices\":\"w and c are positions for set_host_control; they are not stable across "
          "project changes, so take a census immediately before writing\","
          "\"writable_rule\":\"class Edit, class RichEdit*, or an editable ComboBox (CBS_SIMPLE or "
          "CBS_DROPDOWN); a CBS_DROPDOWNLIST has no text field and is excluded\","
          "\"button_rule\":\"class Button; `b` is a SEPARATE index space from `c` on purpose, so a "
          "resolved `c` can never be used to press a button\","
          "\"why_buttons\":\"a dialog that can be filled but not dismissed is not usable: several "
          "commit on OK rather than on Return, and the box has to be closed to free the host's single "
          "dispatch slot\","
          "\"windows\":[",f);
    hostControlCensusRun(f,detail,false);
    const HostControlCensus& census=hostCensusState;
    fprintf(f,"],\"windows_seen\":%d,\"windows_reported\":%d,\"windows_truncated\":%s,\"visible_census_completed\":%s,"
              "\"writable_controls\":%d,\"writable_retained\":%d,\"writable_overflow\":%d,"
              "\"buttons\":%d,\"buttons_retained\":%d,\"button_overflow\":%d,"
              "\"detail\":%s}",
            census.windowIndex,census.windowsReported,census.windowsSkipped?"true":"false",
            census.visibleSkipped?"false":"true",
            census.writableIndex,census.writableStored,census.writableOverflow,
            census.buttonIndex,census.buttonStored,census.buttonOverflow,
            detail?"true":"false");
}

// READ ONLY. Every descendant of ONE window, with NO class filter.
//
// WHAT THIS EXISTS FOR, and it corrects an over-claim I made from the census alone. The census counts
// only the classes it can WRITE to (`Edit`, `RichEdit*`, an editable `ComboBox`) and the classes it can
// PRESS (`Button`). So `controls: 0` means "no standard control", and I read it as "this window has no
// controls at all" -- which is not the same statement. The main Cubase window proves the difference: the
// census reports zero controls for it, and it demonstrably owns a
// `SteinbergChildWindowNoMouseHandlingClass` child. A Steinberg-drawn panel may well own custom-class
// children that are its buttons and fields; those would be pressable and clickable even though no
// standard message names them. This operation is the measurement that decides it, and it is read-only.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_host_children:<w>          READ ONLY: every descendant of window `w`, unfiltered
static const int hostChildReportCap=160;
static const int hostChildDepthCap=12;

struct HostChildCensus {
    FILE* f;
    int reported;
    int skipped;
    int total;
    int depthOverflow;
};
static HostChildCensus hostChildCensusState;

static int hostChildDepth(HWND window,HWND root){
    int depth=0;
    for(HWND walk=window;walk&&walk!=root;walk=GetParent(walk))++depth;
    return depth;
}
// WHICH CLASSES MAY BE ASKED FOR THEIR TEXT, and this is a safety boundary rather than tidiness.
// `WM_GETTEXT` is not a read: it runs the target window's own procedure. On a standard control that
// procedure is the system's and is known to answer; on a Cubase-drawn window it is HOST CODE, and this
// repository has already been killed once by calling into host code at a guessed address (a slot whose
// entry was `_purity`/`_purecall` terminated the process). Sending that message to every descendant of
// the main window -- which is what the first version of this callback did -- is the UI-message form of
// the same mistake: thousands of re-entrant calls into procedures whose identity is unknown.
//
// So text is read ONLY from classes whose window procedure the system owns. Everything else is reported
// by class, id, geometry, style and visibility, which is exactly what the enumeration is for: the
// question is whether a panel HAS addressable children, and that is answered without asking any of them
// a question.
static bool hostChildTextIsSafeToRead(HWND child){
    wchar_t klass[64]={0};
    if(!child||!GetClassNameW(child,klass,64))return false;
    if(!wcscmp(klass,L"Edit"))return true;
    if(!wcscmp(klass,L"Static"))return true;
    if(!wcscmp(klass,L"Button"))return true;
    if(!wcscmp(klass,L"ComboBox"))return true;
    if(!wcsncmp(klass,L"RichEdit",8))return true;
    if(!wcsncmp(klass,L"Button",6)&&klass[6])return true;
    return false;
}
static const int hostChildTotalCap=4000;   // an enumeration budget, so one deep window cannot run away

static BOOL CALLBACK hostChildEach(HWND child,LPARAM parameter){
    auto* census=reinterpret_cast<HostChildCensus*>(parameter);
    if(!census)return FALSE;
    ++census->total;
    // The budget stops the WALK, not just the reporting: a window with tens of thousands of descendants
    // would otherwise spend the whole request inside this callback, and a request that never returns
    // leaves the mailbox busy with no way to recover.
    if(census->total>hostChildTotalCap){++census->skipped;return FALSE;}
    if(census->reported>=hostChildReportCap){++census->skipped;return TRUE;}
    wchar_t klass[128]={0},text[hostControlTextCap]={0};
    GetClassNameW(child,klass,128);
    const bool textSafe=hostChildTextIsSafeToRead(child);
    if(textSafe)hostControlText(child,text,hostControlTextCap);
    RECT rect{};
    GetWindowRect(child,&rect);
    const HWND root=GetAncestor(child,GA_ROOT);
    const int depth=hostChildDepth(child,root);
    if(depth>hostChildDepthCap)++census->depthOverflow;
    ++census->reported;
    if(census->reported>1)fputc(',',census->f);
    fprintf(census->f,"{\"handle\":\"%p\",\"depth\":%d,\"class\":",(void*)child,depth);
    hostControlEmitText(census->f,klass);
    fputs(",\"text\":",census->f);
    hostControlEmitText(census->f,text);
    fprintf(census->f,",\"text_read\":%s,\"id\":%d,\"visible\":%s,\"enabled\":%s,"
                       "\"rect\":[%ld,%ld,%ld,%ld],\"size\":[%ld,%ld],"
                       "\"style\":\"0x%08lx\",\"exstyle\":\"0x%08lx\","
                       "\"standard_writable\":%s,\"standard_pressable\":%s}",
            textSafe?"true":"false",
            (int)GetDlgCtrlID(child),IsWindowVisible(child)?"true":"false",
            IsWindowEnabled(child)?"true":"false",
            (long)rect.left,(long)rect.top,(long)rect.right,(long)rect.bottom,
            (long)(rect.right-rect.left),(long)(rect.bottom-rect.top),
            (unsigned long)GetWindowLongW(child,GWL_STYLE),
            (unsigned long)GetWindowLongW(child,GWL_EXSTYLE),
            hostControlWritable(child)?"true":"false",hostControlPressable(child)?"true":"false");
    return TRUE;
}
static void inspectHostChildren(FILE* f,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_window_index");return;}
    int windowIndex=-1,consumed=0;
    if(sscanf_s(argument,"%d%n",&windowIndex,&consumed)!=1||argument[consumed]!=0){
        controlError(f,"invalid_window_index");return;
    }
    if(windowIndex<0){controlError(f,"negative_index");return;}
    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"every_descendant_of_one_window_no_class_filter\","
          "\"why\":\"the census counts only the classes it can write to or press, so controls:0 means "
          "no STANDARD control -- not an empty window. This is the measurement that distinguishes a "
          "custom-drawn panel whose children are pressable from one that is genuinely a single "
          "painted surface\",\"children\":[",f);
    HostChildCensus& census=hostChildCensusState;
    memset(bridgeTrivialBytes(&census),0,sizeof(census));
    census.f=f;
    // A FRESH quiet census rather than the retained one: relying on the state left behind by whatever
    // operation ran last would make this work only in the exact call order its documentation hoped for.
    // The index may have shifted since the caller read it, and that is what the stale check below catches.
    hostControlCensusRun(nullptr,false,true);
    HWND target=nullptr;
    const HostControlCensus& windowCensus=hostCensusState;
    if(windowIndex<hostControlWindowsReported)target=windowCensus.windowHandle[windowIndex];
    if(!target||!IsWindow(target)){
        fputs("],\"ok\":false,\"error\":\"host_window_index_stale_or_out_of_range\","
              "\"windows_seen\":",f);
        fprintf(f,"%d,\"how_to_fix\":\"run inspect_host_dialogs:detail=1 and pass one of its w values; "
                  "the index is a position in that listing and the window set can change\"}",
                windowCensus.windowIndex);
        return;
    }
    wchar_t title[192]={0};
    GetWindowTextW(target,title,192);
    EnumChildWindows(target,hostChildEach,reinterpret_cast<LPARAM>(&census));
    fprintf(f,"],\"total_descendants\":%d,\"reported\":%d,\"truncated\":%s,\"depth_capped\":%s,"
              "\"window\":\"%p\",\"title\":",
            census.total,census.reported,census.skipped?"true":"false",
            census.depthOverflow?"true":"false",(void*)target);
    hostControlEmitText(f,title);
    fputc('}',f);
}

// Accept legacy literal UTF-8 tokens and percent-encoded UTF-8. A literal percent
// followed by two hex digits must be sent as %25 to avoid intentional decoding.
static int hostControlHex(char c){
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
static bool hostControlDecodeText(const char* source,wchar_t* out,int capacity){
    char decoded[4096]={0};size_t used=0;
    for(size_t i=0;source[i];++i){
        unsigned char c=(unsigned char)source[i];
        if(c=='%'&&source[i+1]&&source[i+2]){
            int a=hostControlHex(source[i+1]),b=hostControlHex(source[i+2]);
            if(a>=0&&b>=0){c=(unsigned char)(a*16+b);i+=2;}
        }
        if(!c||c=='\r'||c=='\n'||used+1>=sizeof(decoded))return false;
        decoded[used++]=(char)c;
    }
    return used>0&&MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,decoded,-1,out,capacity)>0;
}

// MUTATING. Types `text` into the control a census just named, then commits it the way the box expects.

static bool hostControlValidateTarget(FILE* f,HWND named,HWND target,DWORD expectedPid,bool button){
    if(expectedPid!=GetCurrentProcessId()){controlError(f,"host_expected_pid_mismatch");return false;}
    if(!named||!IsWindow(named)||!target||!IsWindow(target)){
        controlError(f,"host_handle_is_not_a_current_window");return false;
    }
    DWORD windowPid=0,targetPid=0;
    GetWindowThreadProcessId(named,&windowPid);GetWindowThreadProcessId(target,&targetPid);
    if(windowPid!=expectedPid||targetPid!=expectedPid){controlError(f,"host_handle_process_mismatch");return false;}
    if(GetAncestor(target,GA_ROOT)!=named||!IsChild(named,target)){
        controlError(f,"host_handle_belongs_to_a_different_window");return false;
    }
    if(button?!hostControlPressable(target):!hostControlWritable(target)){
        controlError(f,button?"host_handle_is_not_a_pressable_button":"host_handle_is_not_a_writable_control");return false;
    }
    if(!IsWindowEnabled(target)){controlError(f,"host_handle_is_disabled");return false;}
    return true;
}
// Complete bounded parsing; no pointer dereference, enumeration, or mutation here.
static bool hostControlParseNumber(const char*& p,unsigned long long& value,unsigned base,unsigned maxDigits){
    value=0;unsigned digits=0;
    while(*p&&*p!=':'){
        int d=hostControlHex(*p);
        if(d<0||(unsigned)d>=base||++digits>maxDigits||value>(~0ULL-(unsigned)d)/base)return false;
        value=value*base+(unsigned)d;++p;
    }
    if(!digits||*p!=':'||!value)return false;
    ++p;return true;
}
static bool hostControlParseHandles(FILE* f,const char*& p,DWORD& pid,HWND& named,HWND& target){
    unsigned long long a=0,b=0,c=0;
    if(!p||!hostControlParseNumber(p,a,10,10)||a>0xffffffffULL||
       !hostControlParseNumber(p,b,16,16)||!hostControlParseNumber(p,c,16,16)){
        controlError(f,"invalid_pid_or_window_handles");return false;
    }
    pid=(DWORD)a;named=(HWND)(uintptr_t)b;target=(HWND)(uintptr_t)c;return true;
}

static void setHostControlResolved(FILE* f,unsigned long long requestId,HWND named,HWND control,
    DWORD expectedPid,int windowIndex,int controlIndex,unsigned int commitVk,const wchar_t* wanted){
    if(!hostControlValidateTarget(f,named,control,expectedPid,false))return;
    wchar_t targetClass[64]={0};GetClassNameW(control,targetClass,64);
    fprintf(f,"\"target_mode\":\"%s\",\"expected_pid\":%lu,\"target_handle\":\"%p\",\"window_handle\":\"%p\",\"control_id\":%d,\"current_class\":",
            windowIndex<0?"handle":"legacy_index",(unsigned long)expectedPid,(void*)control,(void*)named,GetDlgCtrlID(control));
    hostControlEmitText(f,targetClass);fputc(',',f);

    // Driving a leased dialog IS using it, so the watchdog must not fire underneath a caller that is
    // mid-sequence. This renews only when the control belongs to the leased window.
    hostDialogLeaseTouch(named);
    // 4. journal before the write, so a write that wedges or is killed still has a record.
    wchar_t journalPath[1024];
    swprintf_s(journalPath,L"%lshost-control-journal.jsonl",bridgeDir);
    FILE* journal=nullptr;_wfopen_s(&journal,journalPath,L"ab");
    if(!journal){controlError(f,"journal_unavailable");return;}
    wchar_t before[hostControlTextCap]={0};
    hostControlText(control,before,hostControlTextCap);
    fprintf(journal,"{\"request\":%llu,\"phase\":\"control_before\",\"w\":%d,\"c\":%d,\"handle\":\"%p\","
                    "\"commit_vk\":%u}\n",requestId,windowIndex,controlIndex,(void*)control,commitVk);
    fflush(journal);_commit(_fileno(journal));

    // 5. write, then READ BACK. A text that did not land is never committed, because the commit is what
    //    turns the text into an edit and an edit of the wrong value is worse than no edit.

    SetWindowTextW(control,wanted);
    wchar_t observed[hostControlTextCap]={0};
    hostControlText(control,observed,hostControlTextCap);
    const bool wroteBack=!wcscmp(observed,wanted);
    fprintf(journal,"{\"request\":%llu,\"phase\":\"control_written\",\"readback_ok\":%s}\n",
            requestId,wroteBack?"true":"false");
    fflush(journal);_commit(_fileno(journal));
    if(!wroteBack){
        fclose(journal);
        fprintf(f,"\"ok\":false,\"error\":\"control_write_did_not_read_back\",\"w\":%d,\"c\":%d,"
                  "\"requested_text\":",windowIndex,controlIndex);
        hostControlEmitText(f,wanted);
        fputs(",\"observed_text\":",f);
        hostControlEmitText(f,observed);
        fputs(",\"committed\":false}",f);
        return;
    }
    // 6. commit. `SendMessageW`, synchronously, so that the state AFTER the commit is observable rather
    //    than guessed: the host's own handler runs to completion inside this call.
    //
    //    THIS WAS CHANGED TO `PostMessageW` FOR TWO ROUNDS ON A FALSE PREMISE, and the correction is
    //    worth recording. The reply was not arriving, the client raised a 60 s TimeoutError, and the
    //    story written here was that a synchronous commit re-enters the host's modal commit path from
    //    the UI thread. The real cause was the census writing its window list into the response stream
    //    (`HostControlCensus.quiet`): the reply was malformed JSON, the client could not parse it, and
    //    a parse failure was reported as a timeout. Both request and response files carried the SAME
    //    mtime to the second. So the commit was never slow and never hung -- and with the send restored,
    //    the post-commit readback below is real evidence about the host's acceptance.
    if(commitVk){
        SendMessageW(control,WM_KEYDOWN,commitVk,0);
        SendMessageW(control,WM_CHAR,commitVk,0);
    }
    // 7. the honest readback: the same control's text, and whether the host closed the box. A box that
    //    closes itself on commit is evidence it accepted SOMETHING -- never evidence of what.
    wchar_t after[hostControlTextCap]={0};
    const bool stillThere=IsWindow(control)!=0;
    if(stillThere)hostControlText(control,after,hostControlTextCap);
    fprintf(journal,"{\"request\":%llu,\"phase\":\"control_complete\",\"still_open\":%s}\n",
            requestId,stillThere?"true":"false");
    fclose(journal);
    fprintf(f,"\"ok\":true,\"route\":\"host_control_value_box\",\"w\":%d,\"c\":%d,\"handle\":\"%p\","
              "\"parent\":\"%p\",\"commit_mode\":%u,\"commit_via\":\"SendMessageW\","
              "\"requested_text\":",
            windowIndex,controlIndex,(void*)control,(void*)named,commitVk);
    hostControlEmitText(f,wanted);
    fputs(",\"text_before\":",f);
    hostControlEmitText(f,before);
    fputs(",\"text_after_commit\":",f);
    hostControlEmitText(f,after);
    fprintf(f,",\"readback_ok\":true,\"commit_completed_before_reply\":%s,"
              "\"control_still_open_after_commit\":%s,"
              "\"domain_effect_verified\":false,"
              "\"why_domain_effect_is_not_verified\":\"a generic control has no field to re-resolve, so "
              "this operation proves the TEXT landed and that the host ran and returned from the commit. "
              "It proves nothing about what the host DID with the value. Re-read the domain value "
              "through its own inspect operation -- for the tempo box that is "
              "inspect_object_parameters:target=project:probe=qi, which re-derives seconds-per-beat "
              "from the project\","
              "\"undo_kind\":\"native_project_edit_expected_if_the_host_parsed_the_value\","
              "\"undo_with\":\"dispatch_command:Edit|Undo\","
              "\"cubase_history_undo_verified\":false,"
              "\"reproduce_a_human_typing\":true,\"project_saved\":false}",
            commitVk?"true":"false",stillThere?"true":"false");
}

static void pressHostControlResolved(FILE* f,unsigned long long requestId,HWND named,HWND button,
    DWORD expectedPid,int windowIndex,int buttonIndex,bool async){
    if(!hostControlValidateTarget(f,named,button,expectedPid,true))return;
    wchar_t targetClass[64]={0};GetClassNameW(button,targetClass,64);
    fprintf(f,"\"target_mode\":\"%s\",\"expected_pid\":%lu,\"target_handle\":\"%p\",\"window_handle\":\"%p\",\"control_id\":%d,\"current_class\":",
            windowIndex<0?"handle":"legacy_index",(unsigned long)expectedPid,(void*)button,(void*)named,GetDlgCtrlID(button));
    hostControlEmitText(f,targetClass);fputc(',',f);

    wchar_t text[hostControlTextCap]={0};
    hostControlText(button,text,hostControlTextCap);
    if(!IsWindowEnabled(button)){
        fprintf(f,"\"ok\":false,\"error\":\"host_button_is_disabled\",\"w\":%d,\"b\":%d,"
                  "\"button_text\":",windowIndex,buttonIndex);
        hostControlEmitText(f,text);
        fputs(",\"pressed\":false,\"why\":\"a disabled button cannot be pressed, and reporting a press "
              "that the host ignored would be a claim this operation has not earned\"}",f);
        return;
    }
    // 3. journal before the press: every control action in this repository leaves a record that
    //    survives a killed process, because a wedged host cannot be asked what it was doing.
    //    The lease is touched first: pressing a button on the leased window is the caller driving it,
    //    including the press that ENDS the lease, and a watchdog firing mid-sequence would race it.
    hostDialogLeaseTouch(named);
    wchar_t journalPath[1024];
    swprintf_s(journalPath,L"%lshost-control-journal.jsonl",bridgeDir);
    FILE* journal=nullptr;_wfopen_s(&journal,journalPath,L"ab");
    if(!journal){controlError(f,"journal_unavailable");return;}
    fprintf(journal,"{\"request\":%llu,\"phase\":\"button_before\",\"w\":%d,\"b\":%d,\"handle\":\"%p\","
                    "\"button_id\":%d}\n",
            requestId,windowIndex,buttonIndex,(void*)button,(int)GetDlgCtrlID(button));
    fflush(journal);_commit(_fileno(journal));

    // 4. press. `BM_CLICK` is the message a mouse press sends, so this is the host's own code path and
    //    not a synthesised input event: no focus, no z-order, no foreground window required -- which is
    //    what makes it work on a dialog the caller cannot see or activate.
    if(async){
        SetLastError(0);bool posted=PostMessageW(button,hostControlPressMessage,0,0)!=FALSE;
        DWORD error=posted?0:GetLastError();fclose(journal);
        fprintf(f,"\"ok\":%s,\"accepted\":%s,\"queued\":%s,\"completed\":false,"
                  "\"pressed\":false,\"effect_verified\":false,\"w\":%d,\"b\":%d,"
                  "\"post_error\":%lu,\"press_via\":\"PostMessageW(BM_CLICK)\",\"text\":",
                posted?"true":"false",posted?"true":"false",posted?"true":"false",windowIndex,buttonIndex,(unsigned long)error);
        hostControlEmitText(f,text);fputc('}',f);return;
    }
    SendMessageW(button,hostControlPressMessage,0,0);

    // 5. the honest readback: whether the button and its window survived. A dialog that closes itself on
    //    OK is evidence the host accepted something -- never evidence of what.
    const bool buttonAlive=IsWindow(button)!=0;
    const bool windowAlive=IsWindow(named)!=0;
    fprintf(journal,"{\"request\":%llu,\"phase\":\"button_complete\",\"button_alive\":%s,"
                    "\"window_alive\":%s}\n",
            requestId,buttonAlive?"true":"false",windowAlive?"true":"false");
    fclose(journal);
    fprintf(f,"\"ok\":true,\"route\":\"host_control_button\",\"w\":%d,\"b\":%d,\"handle\":\"%p\","
              "\"parent\":\"%p\",\"button_id\":%d,\"button_text\":",
            windowIndex,buttonIndex,(void*)button,(void*)named,(int)GetDlgCtrlID(button));
    hostControlEmitText(f,text);
    fprintf(f,",\"pressed\":true,\"press_via\":\"SendMessageW(BM_CLICK)\","
              "\"button_still_open_after_press\":%s,\"window_still_open_after_press\":%s,"
              "\"domain_effect_verified\":false,"
              "\"why_domain_effect_is_not_verified\":\"a button's meaning is not in its label and this "
              "operation deliberately does not interpret one. It reports WHAT it pressed and whether "
              "the window survived. Re-read the domain value through its own inspect operation to learn "
              "what the press did\","
              "\"how_to_choose_a_button\":\"read the buttons array of inspect_host_dialogs:detail=1 and "
              "pass the b whose text you intend; do not assume an index\","
              "\"undo_with\":\"dispatch_command:Edit|Undo\","
              "\"cubase_history_undo_verified\":false,\"project_saved\":false}",
            buttonAlive?"true":"false",windowAlive?"true":"false");
}
static void setHostControl(FILE* f,unsigned long long requestId,const char* argument){
    // 1. dry run: the whole payload is parsed and validated before any window is touched.
    if(!argument||!*argument){controlError(f,"missing_window_index");return;}
    const char* cursor=argument;
    int windowIndex=-1,controlIndex=-1,consumed=0;
    if(sscanf_s(cursor,"%d%n",&windowIndex,&consumed)!=1||consumed<=0){
        controlError(f,"invalid_window_index");return;
    }
    cursor+=consumed;
    if(*cursor!=':'){controlError(f,"missing_control_index");return;}
    ++cursor;
    if(sscanf_s(cursor,"%d%n",&controlIndex,&consumed)!=1||consumed<=0){
        controlError(f,"invalid_control_index");return;
    }
    cursor+=consumed;
    if(*cursor!=':'){controlError(f,"missing_commit_mode");return;}
    ++cursor;
    unsigned int commitVk=0;
    if(!strncmp(cursor,"return:",7)){commitVk=hostControlCommitReturn;cursor+=7;}
    else if(!strncmp(cursor,"tab:",4)){commitVk=hostControlCommitTab;cursor+=4;}
    else if(!strncmp(cursor,"none:",5)){commitVk=0;cursor+=5;}
    else{controlError(f,"invalid_commit_mode_expected_return_tab_or_none");return;}
    if(!*cursor){controlError(f,"missing_text");return;}
    if(windowIndex<0||controlIndex<0){controlError(f,"negative_index");return;}
    // The mailbox reads ONE whitespace-delimited token, so a space never arrives -- it is stripped before
    // this code runs. Refusing loudly beats writing a silently truncated value into a control.
    for(const char* p=cursor;*p;++p){
        if(*p==' '||*p=='\t'){controlError(f,"text_contains_whitespace_the_mailbox_cannot_carry");return;}
    }
    wchar_t wanted[hostControlTextCap]={0};
    if(!hostControlDecodeText(cursor,wanted,hostControlTextCap)){
        controlError(f,"text_is_not_valid_utf8_or_exceeds_control_capacity");return;
    }
    // 2. take the census now and resolve both indices against it. A stale index is the one failure that
    //    would write into the WRONG control, so it is refused rather than clamped.
    // QUIET: `f` is the response stream, and this pass exists only to resolve `w` and `c`.
    hostControlCensusRun(f,false,true);
    HostControlCensus& census=hostCensusState;
    if(windowIndex>=census.windowIndex){
        fprintf(f,"\"ok\":false,\"error\":\"host_window_index_out_of_range\",\"requested\":%d,"
                  "\"windows_seen\":%d,\"how_to_fix\":\"run inspect_host_dialogs and use a w from it\"}",
                windowIndex,census.windowIndex);
        return;
    }
    // The census stops RETAINING controls at the cap while still counting them, so an index inside the
    // count can still be outside the array. Bounded against the retained number, never the count.
    if(controlIndex>=census.writableStored){
        fprintf(f,"\"ok\":false,\"error\":\"host_control_index_out_of_range\",\"requested\":%d,"
                  "\"writable_controls_seen\":%d,\"writable_controls_retained\":%d,"
                  "\"writable_overflow\":%d,\"how_to_fix\":\"run inspect_host_dialogs:detail=1 and use "
                  "a c from it; c counts only writable controls, in enumeration order\"}",
                controlIndex,census.writableIndex,census.writableStored,census.writableOverflow);
        return;
    }
    // Same trap for windows: the census reports at most `hostControlWindowsReported` of them, so an index
    // past that is inside `windows_seen` but outside the retained handle array.
    if(windowIndex>=hostControlWindowsReported||!census.windowHandle[windowIndex]){
        fprintf(f,"\"ok\":false,\"error\":\"host_window_index_beyond_the_retained_census\","
                  "\"requested\":%d,\"windows_reported\":%d,\"windows_seen\":%d,"
                  "\"how_to_fix\":\"the report is capped; identify the target by its class and title in "
                  "inspect_host_dialogs:detail=1 rather than by a large index\"}",
                windowIndex,hostControlWindowsReported,census.windowIndex);
        return;
    }
    HWND named=census.windowHandle[windowIndex];
    HWND control=census.writableControl[controlIndex];
    if(!named||!IsWindow(named)){controlError(f,"host_window_disappeared_between_census_and_write");return;}
    if(!control||!IsWindow(control)){
        controlError(f,"host_control_disappeared_between_census_and_write");return;
    }
    // 3. the control must really belong to the window that was named. If the window set changed between
    //    the census and this call, `c` no longer means what the caller read, and writing anyway would
    //    type a value into an unrelated dialog.
    if(GetAncestor(control,GA_ROOT)!=named){
        fprintf(f,"\"ok\":false,\"error\":\"host_control_belongs_to_a_different_window\","
                  "\"control_root\":\"%p\",\"named_window\":\"%p\",\"writable_controls\":%d,"
                  "\"how_to_fix\":\"re-run inspect_host_dialogs:detail=1; the window set changed\"}",
                (void*)GetAncestor(control,GA_ROOT),(void*)named,census.writableIndex);
        return;
    }
    setHostControlResolved(f,requestId,named,control,GetCurrentProcessId(),windowIndex,controlIndex,commitVk,wanted);
}

// MUTATING. Presses the button a census just named, so a dialog that commits on OK can be used at all.
//
// THE LABEL IS REPORTED BEFORE IT IS PRESSED, AND THAT IS THE WHOLE SAFETY STORY. This operation cannot
// know what a button does, and the labels are localised, so it must not try to interpret them -- but a
// caller that presses an unnamed control has no way to notice it pressed the wrong one. The reply
// therefore carries `button_text` and `button_enabled`, the caller reads them from the census too, and
// the decision stays with the thing that can actually read. What is refused here is only the case that
// cannot mean anything: a button that is currently disabled.
static void pressHostControl(FILE* f,unsigned long long requestId,const char* argument){
    // 1. dry run.
    if(!argument||!*argument){controlError(f,"missing_window_index");return;}
    int windowIndex=-1,buttonIndex=-1,consumed=0;
    if(sscanf_s(argument,"%d%n",&windowIndex,&consumed)!=1||consumed<=0){
        controlError(f,"invalid_window_index");return;
    }
    const char* cursor=argument+consumed;
    if(*cursor!=':'){controlError(f,"missing_button_index");return;}
    ++cursor;
    if(sscanf_s(cursor,"%d%n",&buttonIndex,&consumed)!=1||consumed<=0){
        controlError(f,"invalid_button_index");return;
    }
    const bool async=!strcmp(cursor+consumed,":async=1");
    if(cursor[consumed]&&!async){controlError(f,"invalid_button_submission_mode");return;}
    if(windowIndex<0||buttonIndex<0){controlError(f,"negative_index");return;}
    // 2. the census, quiet, resolving `w` and `b` exactly as the read-only census assigned them.
    hostControlCensusRun(f,false,true);
    HostControlCensus& census=hostCensusState;
    if(windowIndex>=hostControlWindowsReported||!census.windowHandle[windowIndex]){
        fprintf(f,"\"ok\":false,\"error\":\"host_window_index_beyond_the_retained_census\","
                  "\"requested\":%d,\"windows_reported\":%d,\"windows_seen\":%d,"
                  "\"how_to_fix\":\"run inspect_host_dialogs:detail=1 and use a w from it\"}",
                windowIndex,hostControlWindowsReported,census.windowIndex);
        return;
    }
    if(buttonIndex>=census.buttonStored){
        fprintf(f,"\"ok\":false,\"error\":\"host_button_index_out_of_range\",\"requested\":%d,"
                  "\"buttons_seen\":%d,\"buttons_retained\":%d,\"button_overflow\":%d,"
                  "\"how_to_fix\":\"run inspect_host_dialogs:detail=1 and use a b from its buttons "
                  "array; b counts only class Button controls, in enumeration order\"}",
                buttonIndex,census.buttonIndex,census.buttonStored,census.buttonOverflow);
        return;
    }
    HWND named=census.windowHandle[windowIndex];
    HWND button=census.buttonControl[buttonIndex];
    if(!named||!IsWindow(named)){controlError(f,"host_window_disappeared_between_census_and_press");return;}
    if(!button||!IsWindow(button)){controlError(f,"host_button_disappeared_between_census_and_press");return;}
    if(GetAncestor(button,GA_ROOT)!=named){
        fprintf(f,"\"ok\":false,\"error\":\"host_button_belongs_to_a_different_window\","
                  "\"button_root\":\"%p\",\"named_window\":\"%p\",\"buttons_seen\":%d,"
                  "\"how_to_fix\":\"re-run inspect_host_dialogs:detail=1; the window set changed\"}",
                (void*)GetAncestor(button,GA_ROOT),(void*)named,census.buttonIndex);
        return;
    }
    pressHostControlResolved(f,requestId,named,button,GetCurrentProcessId(),windowIndex,buttonIndex,async);
}

// Stable targets from census handles. No dependence on enumeration position.
static void setHostControlHandle(FILE* f,unsigned long long requestId,const char* argument){
    const char* p=argument;DWORD pid=0;HWND named=nullptr,control=nullptr;
    if(!hostControlParseHandles(f,p,pid,named,control))return;
    unsigned int vk=0;
    if(!strncmp(p,"none:",5))p+=5;
    else if(!strncmp(p,"return:",7)){vk=hostControlCommitReturn;p+=7;}
    else if(!strncmp(p,"tab:",4)){vk=hostControlCommitTab;p+=4;}
    else{controlError(f,"invalid_commit_mode_expected_return_tab_or_none");return;}
    for(const char* q=p;*q;++q)if(*q==' '||*q=='\t'){
        controlError(f,"text_contains_whitespace_the_mailbox_cannot_carry");return;
    }
    wchar_t wanted[hostControlTextCap]={0};
    if(!hostControlDecodeText(p,wanted,hostControlTextCap)){
        controlError(f,"text_is_not_valid_utf8_or_exceeds_control_capacity");return;
    }
    setHostControlResolved(f,requestId,named,control,pid,-1,-1,vk,wanted);
}
static void pressHostControlHandle(FILE* f,unsigned long long requestId,const char* argument){
    const char* p=argument;DWORD pid=0;HWND named=nullptr,button=nullptr;
    if(!hostControlParseHandles(f,p,pid,named,button))return;
    if(strcmp(p,"async=1")){controlError(f,"invalid_button_submission_mode_expected_async_1");return;}
    pressHostControlResolved(f,requestId,named,button,pid,-1,-1,true);
}
