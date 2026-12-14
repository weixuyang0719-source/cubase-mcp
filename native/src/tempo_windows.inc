// Enumerate the host's windows FROM INSIDE THE HOST, and report every control it finds.
//
// WHY THIS IS THE RIGHT NEXT ROUTE, after the object route was measured to be unreachable.
//
// `inspect_tempo_image` established that `currentProjectOwned()` is the MIDI edit aggregate
// (vtable RVA `0x60f6970`) and that the `PTempoTrackImage` whose method the host's own tempo routine
// is, is NOT reachable from it: `[project+0x388]` holds the integer 8, `[project+0x1c8]` holds a
// value whose "vtable" lands in the invalid `0xFFFFFFFF...` region, and the expected table
// `0x6200518` appears at none of eight probed offsets. Calling into that routine's address space
// from this object is therefore unsound -- which is the real explanation of the hang, not merely a
// missing signature check.
//
// Two routes remain for an absolute tempo write, and BOTH need the tempo editor to exist:
//   * a window message into the tempo field, and
//   * the host's own `Edit|Input Tempo` / `Transport|Input Tempo` commands, which dispatch cleanly
//     and produce no window -- most plausibly because a dispatch runs on a worker thread with no
//     focus context to attach a dialog to.
//
// BOTH ARE BLOCKED BY A LIMITATION OF THE PYTHON SIDE, NOT OF THE HOST. `tempo_editor_probe.py` could
// only enumerate from an UNELEVATED process, and `window_census.py` already measured that Cubase's
// own controls are drawn by Cubase -- the tempo editor contains a single child of class
// `SteinbergChildWindowNoMouseH`. A control Cubase paints itself will not appear as an `Edit` child
// to an outside enumerator, and UIPI then blocks the messages regardless.
//
// This DLL is already INSIDE the host process at the host's own integrity level, so it can walk the
// window tree with neither obstacle. That is the measurement that decides whether the editor route
// exists at all.
//
// READ-ONLY: `EnumWindows`, `EnumChildWindows`, `GetWindowTextW`, `GetClassNameW`, `IsWindowVisible`,
// `GetWindowLongPtrW`, `GetWindowThreadProcessId`. **No message is sent to any control** -- no
// `SendMessage`, no `PostMessage`, no `WM_GETTEXT`. Reading a foreign window's text via `WM_GETTEXT`
// would be the next step, and it is deliberately not taken here because a read-back that fails
// silently looks identical to a control that is not there.

static const int tempoWindowLimit=400;
static const int tempoWindowChildLimit=120;
static const int tempoWindowClassChars=96;
static const int tempoWindowTitleChars=220;

struct TempoWindowRow {
    HWND handle;
    HWND owner;
    HWND parent;
    unsigned long pid;
    char className[tempoWindowClassChars];
    char title[tempoWindowTitleChars];
    bool visible;
    bool titleRead;
    int controlId;
};

static TempoWindowRow tempoWindowRows[tempoWindowLimit];
static int tempoWindowCount=0;
static TempoWindowRow tempoChildRows[tempoWindowChildLimit];
static int tempoChildCount=0;

// Wide to a bounded ASCII form. A window whose title STARTS with a non-ASCII character would report
// as empty under a naive truncation, and "empty title" is indistinguishable from "no window" -- a
// false negative of exactly the kind that has already cost this repository a whole investigation.
static void tempoWindowText(HWND handle,char* out,size_t count){
    if(!count)return;
    out[0]=0;
    wchar_t wide[tempoWindowTitleChars]={0};
    const int written=GetWindowTextW(handle,wide,
        static_cast<int>(sizeof(wide)/sizeof(wide[0])));
    if(written<=0)return;
    size_t index=0;
    for(int source=0;source<written&&index+1<count;++source){
        const unsigned int code=static_cast<unsigned int>(wide[source]);
        if(code<0x80){out[index++]=static_cast<char>(code);}
        else if(index+3<count){out[index++]='<';out[index++]='?';out[index++]='>';}
        else break;
    }
    out[index]=0;
}

// A window CLASS name comes back from `GetClassNameA` as bytes in the system ANSI code page, and on
// this machine that code page is GBK -- so the bytes are not valid UTF-8 and the mailbox reply is not
// valid JSON. That defect made the client's `json.loads` raise on this operation's own reply
// (`UnicodeDecodeError: invalid start byte 0x9d`), and because every reply failed at the SAME byte
// offset, a before/after diff silently compared two copies of the same unparseable file and reported
// an empty diff. The measurement was right; the transport was not, and the failure was invisible
// because it looked like a legitimate "nothing changed".
//
// The fix belongs HERE, at the source: emit printable ASCII only. The class name is the thing this
// probe exists to report, so it must survive; every byte outside 0x20..0x7e becomes '?'. Nothing
// downstream then has to guess an encoding, and a reply that is not valid UTF-8 becomes impossible
// rather than merely unlikely. Declared BEFORE its first use -- the first build of this fix failed
// with "identifier not found" for exactly that reason.
static void tempoWindowAsciiInPlace(char* text){
    for(char* p=text;*p;++p){
        const unsigned char byte=static_cast<unsigned char>(*p);
        if(byte<0x20||byte>0x7e)*p='?';
    }
}

// DO NOT ASK THIS PROCESS'S OWN WINDOWS FOR THEIR TEXT.
//
// GetWindowTextW is only a cached read for a window owned by ANOTHER process. For a window owned by
// the calling process, user32 sends WM_GETTEXT to that window's own procedure -- synchronously, on
// the thread already executing this code. This code runs inside the host's UI thread, so that message
// re-enters Cubase's window procedures while Cubase is inside our DLL. Measured consequence: the
// host dies. `inspect_tempo_windows` and `inspect_tempo_editor` both did this and both crashed,
// while the four tempo operations that never enumerate windows answered normally:
//
//     inspect_tempo_windows   dump Cubase 15.0.30 64bit2026.10.20 4.43.02.102.dmp
//     inspect_tempo_windows   dump Cubase 15.0.30 64bit2026.10.20 6.07.08.448.dmp  (single op, alone)
//     inspect_tempo_editor    dump Cubase 15.0.30 64bit2026.10.20 4.49.24.319.dmp
//
// So the title is read only for foreign windows. For our own windows the row says `title_read:false`
// and the census -- class, pid, visibility, owner, control id -- is still complete. That is an
// honest loss of one field rather than a crash, and `title_read` makes the difference visible so
// nobody reads an empty title as "this window has no title".
static void tempoWindowFill(TempoWindowRow& row,HWND handle){
    row.handle=handle;
    row.owner=GetWindow(handle,GW_OWNER);
    row.parent=GetParent(handle);
    row.pid=0;
    GetWindowThreadProcessId(handle,reinterpret_cast<DWORD*>(&row.pid));
    row.titleRead=(row.pid!=GetCurrentProcessId());
    if(row.titleRead)tempoWindowText(handle,row.title,sizeof(row.title));
    else row.title[0]=0;
    if(GetClassNameA(handle,row.className,tempoWindowClassChars)<=0)row.className[0]=0;
    tempoWindowAsciiInPlace(row.className);
    row.visible=IsWindowVisible(handle)!=FALSE;
    row.controlId=static_cast<int>(GetWindowLongPtrW(handle,GWLP_ID));
}

static BOOL CALLBACK tempoTopLevelCollect(HWND handle,LPARAM){
    if(tempoWindowCount>=tempoWindowLimit)return FALSE;
    tempoWindowFill(tempoWindowRows[tempoWindowCount],handle);
    ++tempoWindowCount;
    return TRUE;
}

static BOOL CALLBACK tempoChildCollect(HWND handle,LPARAM){
    if(tempoChildCount>=tempoWindowChildLimit)return FALSE;
    tempoWindowFill(tempoChildRows[tempoChildCount],handle);
    ++tempoChildCount;
    return TRUE;
}

// A window CLASS name comes back from `GetClassNameA` as bytes in the system ANSI code page, and on
// this machine that code page is GBK -- so the bytes are not valid UTF-8 and the mailbox reply is not
// valid JSON. That defect made the client's `json.loads` raise on this operation's own reply
// (`UnicodeDecodeError: invalid start byte 0x9d`), and because every reply failed at the SAME byte
// offset, a before/after diff silently compared two copies of the same unparseable file and reported
// an empty diff. The measurement was right; the transport was not, and the transport failure was
// invisible because it looked like a legitimate "nothing changed".
//
// The fix belongs HERE, at the source: emit printable ASCII only. A class name appears verbatim in
// the reply and is the thing this probe exists to report, so it must survive; every byte outside
// 0x20..0x7e becomes '?'. Nothing downstream then has to guess an encoding, and a reply that is not
// valid UTF-8 becomes impossible rather than merely unlikely.
static void tempoWindowEmitRow(FILE* f,const TempoWindowRow& row,bool first){
    if(!first)fputc(',',f);
    // `"` and `\` are legal ASCII and would break the JSON, so they are mapped too. This is why the
    // escaping happens on the already-sanitised string rather than inside the ASCII filter.
    fprintf(f,"{\"hwnd\":\"%p\",\"pid\":%lu,\"class\":\"",(void*)row.handle,row.pid);
    for(const char* p=row.className;*p;++p)fputc(*p=='"'||*p=='\\'?'?':*p,f);
    fputs("\",\"title\":\"",f);    for(const char* p=row.title;*p;++p)fputc(*p=='"'||*p=='\\'?'?':*p,f);
    fprintf(f,"\",\"title_read\":%s,\"visible\":%s,\"control_id\":%d,\"has_parent\":%s}",
            row.titleRead?"true":"false",
            row.visible?"true":"false",row.controlId,row.parent?"true":"false");
}

static void inspectTempoWindows(FILE* f,const char* argument){
    (void)argument;
    tempoWindowCount=0;
    tempoChildCount=0;
    EnumWindows(tempoTopLevelCollect,0);

    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    const unsigned long hostPid=GetCurrentProcessId();
    int hostWindows=0;
    for(int index=0;index<tempoWindowCount;++index)
        if(tempoWindowRows[index].pid==hostPid)++hostWindows;

    fprintf(f,"\"ok\":true,\"read_only\":true,\"virtual_calls_made\":0,\"messages_sent_to_controls\":0,"
              "\"method\":\"EnumWindows from INSIDE the host process at the host integrity level, "
              "reporting class, title, visibility, owner and control id; children are walked for the "
              "host windows in the second list\","
              "\"title_policy\":\"titles are read only for windows owned by ANOTHER process: "
              "GetWindowTextW on this process's own windows sends WM_GETTEXT to their procedures and "
              "re-enters the host's UI code while the host is inside this DLL, which crashed the host "
              "twice (dumps 4.43.02.102 and 6.07.08.448). Rows for our own windows say "
              "title_read:false and their empty title means NOT READ, not empty\","
              "\"host_pid\":%lu,\"host_image_base\":\"%p\","
              "\"top_level_total\":%d,\"top_level_of_this_host\":%d,"
              "\"windows\":[",
            hostPid,(void*)host,tempoWindowCount,hostWindows);
    bool first=true;
    for(int index=0;index<tempoWindowCount;++index){
        tempoWindowEmitRow(f,tempoWindowRows[index],first);
        first=false;
    }
    fputs("],\"children\":[",f);

    // Children only for this host's windows: another process's tree is not what this is measuring,
    // and walking every window's children would spend the budget on the wrong tree.
    first=true;
    int hostIndex=0;
    for(int index=0;index<tempoWindowCount;++index){
        if(tempoWindowRows[index].pid!=hostPid)continue;
        ++hostIndex;
        tempoChildCount=0;
        EnumChildWindows(tempoWindowRows[index].handle,tempoChildCollect,0);
        for(int child=0;child<tempoChildCount;++child){
            tempoWindowEmitRow(f,tempoChildRows[child],first);
            first=false;
        }
    }
    fprintf(f,"],\"children_of_host_windows\":%d}",hostIndex);
}
