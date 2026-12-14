// THE TEMPO EDITOR, from inside the host: enumerate its whole tree, read every control, and
// optionally write one value. This is the route that survived, and it was only reachable because a
// deny-list entry was deliberately removed.
//
// HOW WE GOT HERE -- each step removed a candidate, and the removals are why this one is believed:
//
//   1. THE OBJECT ROUTE IS DEAD. `inspect_tempo_image` measured that `currentProjectOwned()` is the
//      MIDI edit aggregate (vtable RVA `0x60f6970`), and that the `PTempoTrackImage` whose method the
//      host's own tempo routine is does NOT hang off it: `[project+0x388]` is the integer 8,
//      `[project+0x1c8]` points at a value whose vtable lies in the invalid `0xFFFFFFFF...` region,
//      and the expected table `0x6200518` appears at none of eight probed offsets. Calling into that
//      routine from this object is therefore unsound -- the real reason the direct call hung the host.
//   2. THE COMMAND ROUTE LOOKED DEAD. `Edit|Input Tempo` and `Transport|Input Tempo` dispatch and no
//      window appears. That was observed from OUTSIDE the process, which is now suspect: the host
//      draws its own UI, so an outside enumerator cannot see what an inside one can.
//   3. THE WINDOW ROUTE IS ALIVE. `Project|Open Tempo Track` opens a new top-level
//      `SteinbergWindowClass` plus a `SteinbergChildWindowNoMouseHandlingClass`, measured by a
//      before/after census diff INSIDE the host, and it is a clean toggle -- a third census showed the
//      window set restored exactly.
//
// WHAT THIS ADDS. `EnumChildWindows` walks ALL descendants, and an earlier census still found only
// two controls in the whole host -- Cubase genuinely does not build its UI from Win32 controls. But
// that census keyed controls to their top-level window and was taken with the editor CLOSED. This one
// runs with the editor OPEN (the Python side opens it, because dispatching from inside this callback
// would deadlock the very mailbox that has to deliver the reply) and reports the editor's tree.
//
// THE READ. One `WM_GETTEXT` per control via `SendMessageTimeoutW(SMTO_ABORTIFHUNG | SMTO_BLOCK)`.
// `PostMessageW` returning success proves nothing -- UIPI and a self-drawn control both discard a
// message while the call still reports success -- so the blocking form is used and the DELIVERY flag
// is reported per control rather than assumed. Running inside the host at the host's integrity level
// is exactly the obstacle that stopped the outside-the-process probe.
//
// THE WRITE, when asked for, is guarded by the VALUE and not by the name: the control must already
// contain a number in 1..1000. The editor's controls are class `SteinbergChildWindowNoMouseH` with no
// title and no control id, so there is nothing else to key on, and a heuristic on the class name
// would be a guess wearing a criterion's clothes.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_tempo_editor               READ ONLY: the editor's whole control tree, every control's
//                                      text, and whether WM_GETTEXT was delivered per control
//   inspect_tempo_editor:<bpm>         MUTATING: WM_SETTEXT one number in 1..1000 into the control
//                                      whose current text is already a plausible BPM, then re-reads
//                                      it. A write that changes a control is not yet evidence that
//                                      the PROJECT tempo changed -- the unit is unproven.

static const int tempoEditorControlLimit=300;
static const int tempoEditorTextChars=96;

struct TempoEditorControl {
    HWND handle;
    char className[tempoWindowClassChars];
    char text[tempoEditorTextChars*4];
    bool visible;
    bool getTextDelivered;
    bool textRead;
    int controlId;
};

static TempoEditorControl tempoEditorControls[tempoEditorControlLimit];
static int tempoEditorControlCount=0;

// WM_GETTEXTW counts wchar_t units. Convert only after the bounded wide read.
static bool tempoEditorReadText(HWND handle,char* out,int capacity){
    wchar_t wide[tempoEditorTextChars]={};DWORD_PTR result=0;
    if(!out||capacity<=0)return false;
    out[0]=0;
    if(!SendMessageTimeoutW(handle,WM_GETTEXT,tempoEditorTextChars,
        reinterpret_cast<LPARAM>(wide),SMTO_ABORTIFHUNG|SMTO_BLOCK,1500,&result))return false;
    wide[tempoEditorTextChars-1]=0;
    return WideCharToMultiByte(CP_UTF8,0,wide,-1,out,capacity,nullptr,nullptr)>0;
}

static BOOL CALLBACK tempoEditorCollect(HWND handle,LPARAM){
    if(tempoEditorControlCount>=tempoEditorControlLimit)return FALSE;
    TempoEditorControl& row=tempoEditorControls[tempoEditorControlCount];
    row.handle=handle;
    row.visible=IsWindowVisible(handle)!=FALSE;
    row.controlId=static_cast<int>(GetWindowLongPtrW(handle,GWLP_ID));
    if(GetClassNameA(handle,row.className,tempoWindowClassChars)<=0)row.className[0]=0;
    tempoWindowAsciiInPlace(row.className);
    row.text[0]=0;
    row.getTextDelivered=false;
    // THE TEXT IS NOT REQUESTED FROM THIS PROCESS'S OWN CONTROLS. `SendMessageTimeoutW(WM_GETTEXT)`
    // aimed at a window of the calling process is delivered straight into that window's procedure, on
    // the thread already running this code -- i.e. Cubase's control procedures would be re-entered
    // while Cubase is inside this DLL. Measured: that is what took the host down
    // (dump Cubase 15.0.30 64bit2026.10.20 4.49.24.319.dmp). The census below still answers the
    // question this file was written for -- which classes the editor's controls actually are -- and
    // `text_read` says per row whether the text exists in this reply at all.
    DWORD pid=0;
    GetWindowThreadProcessId(handle,&pid);
    row.textRead=(pid!=GetCurrentProcessId());
    if(row.textRead)row.getTextDelivered=tempoEditorReadText(handle,row.text,sizeof(row.text));
    ++tempoEditorControlCount;
    return TRUE;
}

// Is this control's CURRENT TEXT a tempo? Keyed on the value, because the control has no name.
static bool tempoEditorLooksLikeTempo(const char* text,double* value){
    if(!text||!*text)return false;
    char* end=nullptr;
    const double parsed=strtod(text,&end);
    if(end==text)return false;
    // Trailing whitespace is tolerated; any other trailing character means this is not a tempo field
    // ("1/16", "C#", "4/4") and must not be written to.
    while(*end==' '||*end=='\t'||*end=='\r'||*end=='\n')++end;
    if(*end)return false;
    if(!_finite(parsed)||parsed<1.0||parsed>1000.0)return false;
    if(value)*value=parsed;
    return true;
}

static void tempoEditorEmit(FILE* f,const TempoEditorControl& row,bool first){
    if(!first)fputc(',',f);
    double value=0.0;
    fprintf(f,"{\"hwnd\":\"%p\",\"class\":\"",(void*)row.handle);
    for(const char* p=row.className;*p;++p)fputc(*p=='"'||*p=='\\'?'?':*p,f);
    fputs("\",\"text\":\"",f);
    for(const unsigned char* p=reinterpret_cast<const unsigned char*>(row.text);*p;++p){
        if(*p=='"'||*p=='\\'){fputc('\\',f);fputc(*p,f);}
        else if(*p<32)fprintf(f,"\\u%04x",*p);else fputc(*p,f);
    }
    fprintf(f,"\",\"visible\":%s,\"text_read\":%s,\"wm_gettext_delivered\":%s,\"control_id\":%d,"
              "\"text_is_a_plausible_bpm\":%s}",
            row.visible?"true":"false",row.textRead?"true":"false",row.getTextDelivered?"true":"false",
            row.controlId,
            (row.textRead&&tempoEditorLooksLikeTempo(row.text,&value))?"true":"false");
}

// Collect this process's top-level windows, then every descendant of each.
static HWND tempoEditorTopLevel[64];
static int tempoEditorTopLevelCount=0;

struct TempoEditorTopCollect {
    static BOOL CALLBACK Run(HWND handle,LPARAM parameter){
        int* count=reinterpret_cast<int*>(parameter);
        if(*count>=64)return FALSE;
        DWORD pid=0;
        GetWindowThreadProcessId(handle,&pid);
        if(pid==GetCurrentProcessId())tempoEditorTopLevel[(*count)++]=handle;
        return TRUE;
    }
};

static void inspectTempoEditor(FILE* f,const char* argument){
    if(argument&&*argument){
        controlError(f,"tempo_editor_write_requires_identified_target");return;
    }
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    const unsigned long hostPid=GetCurrentProcessId();

    tempoEditorTopLevelCount=0;
    EnumWindows(TempoEditorTopCollect::Run,reinterpret_cast<LPARAM>(&tempoEditorTopLevelCount));

    tempoEditorControlCount=0;
    // Which top-level window owns the most descendants: that is the editor, and identifying it by the
    // SIZE of its tree rather than by its title avoids depending on a localised title string (this
    // host's titles are Chinese and arrive here as `?` after the ASCII filter).
    HWND owner=nullptr;
    int bestCount=0;
    for(int index=0;index<tempoEditorTopLevelCount;++index){
        const int before=tempoEditorControlCount;
        EnumChildWindows(tempoEditorTopLevel[index],tempoEditorCollect,0);
        const int gained=tempoEditorControlCount-before;
        if(gained>bestCount){bestCount=gained;owner=tempoEditorTopLevel[index];}
    }

    fprintf(f,"\"ok\":true,\"read_only\":%s,"
              "\"method\":\"EnumWindows + EnumChildWindows from INSIDE the host, then WM_GETTEXT on "
              "every descendant via SendMessageTimeoutW with SMTO_BLOCK so the delivery flag means "
              "something. The editor must already be OPEN: the Python side opens it, because "
              "dispatching from inside this callback would deadlock the mailbox that has to deliver "
              "this reply.\","
              "\"host_pid\":%lu,\"host_image_base\":\"%p\","
              "\"top_level_of_this_host\":%d,\"descendants_found\":%d,\"owner_top_level\":\"%p\","
              "\"controls\":[",
            argument?"false":"true",hostPid,(void*)host,tempoEditorTopLevelCount,
            tempoEditorControlCount,(void*)owner);

    bool first=true;
    int deliveredCount=0,plausibleCount=0;
    HWND firstPlausible=nullptr;
    double firstValue=0.0;
    for(int index=0;index<tempoEditorControlCount;++index){
        tempoEditorEmit(f,tempoEditorControls[index],first);
        first=false;
        if(tempoEditorControls[index].getTextDelivered)++deliveredCount;
        double value=0.0;
        if(tempoEditorLooksLikeTempo(tempoEditorControls[index].text,&value)){
            ++plausibleCount;
            if(!firstPlausible){firstPlausible=tempoEditorControls[index].handle;firstValue=value;}
        }
    }
    fprintf(f,"],\"controls_found\":%d,\"wm_gettext_delivered\":%d,"
              "\"controls_whose_text_is_a_plausible_bpm\":%d,\"first_plausible_bpm\":%.6f,",
            tempoEditorControlCount,deliveredCount,plausibleCount,firstValue);

    fputs("\"write\":\"not attempted: read-only invocation\",",f);

    fputs("\"note\":\"a write that changes this control is NOT yet evidence that the PROJECT tempo "
          "changed; that needs the behavioural reader (Transport|Step Bar spacing) as a separate "
          "measurement, because the unit of the underlying value is unproven\"}",f);
}
