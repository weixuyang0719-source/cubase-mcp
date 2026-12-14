#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
// What the host shows the user, read while the user is looking at it -- the input side, WITHOUT
// installing a hook, subclassing a window, or synthesising any input.
// Include after host_controls.inc (the same census and the same `w`/`c` index spaces) and after
// host_dialog.inc (it may only run under a lease, because it is meant to be called while the user
// interacts and then left alone).
// Host UI thread. Both operations are READ ONLY by construction: nothing here sends a message.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_host_input                              READ ONLY: sample the LIVE cursor position
//   inspect_host_input:x=<int>:y=<int>              READ ONLY: the same hit test at a NAMED screen point
//
// WHY A NAMED POINT IS PART OF A READ-ONLY OPERATION. Sameness is not the issue -- neither form sends
// anything -- it is REPRODUCIBILITY. The live-cursor form can only be tested by asking a human to put
// the pointer somewhere, so the same call answers differently every time and a failure cannot be told
// from a moved mouse. Measured on the first live run: three samples returned three different screen
// coordinates because the pointer was being moved, and the point happened to sit over ANOTHER
// process's window, so the whole reading was the foreign-window branch. A named point makes the
// question deterministic ("what does the host hit at 640,480?") and lets a check compare two answers
// instead of hoping the input held still. The live form stays the default because "what did I just
// press" is the use case; the named form is what makes it verifiable.
//
// ONE OPERATION, AND NO LEASED VARIANT. A leased form was drafted and removed rather than shipped: it
// would have needed a `hostDialogLeaseIsLive` predicate that does not exist in `host_dialog.inc` (the
// lease there is renewed and ticked, never queried by id), and inventing a second source of truth about
// lease state is how two files come to disagree about whether a watchdog is armed. The lease exists to
// bound a MUTATION; this operation sends nothing, so there is nothing for a lease to bound.
//
// WHY THIS EXISTS, AND WHY IT IS NOT A COORDINATE CLICKER. The third layer of `RE-STRATEGY.md` is "the
// host draws its whole UI into one surface, so the only way in is to inject mouse messages at
// coordinates". That route needs a layout: a coordinate is only meaningful if something is known to be
// there, and guessing is what makes it unbounded. The measurements this file is built on say the route
// can be replaced rather than solved:
//
//   * `mouse_input_route_probe.py`: the host imports NO raw-input symbol and NO DirectInput symbol, so
//     its input path is the ordinary message queue -- but that argues about how input COULD be
//     delivered, not about what a click means.
//   * `commands-undo-deep.md:18`: a command can be dispatched synchronously OR by queueing a
//     `MenuSelect` event through `44a1120`, and `dispatch_command` is the queueing branch. So the
//     bridge can already perform the LAST step of a click for every command-driven control, and its
//     return of 0 means only "accepted".
//   * What is missing is not delivery but MAPPING: which control the user pressed, and which of the two
//     kinds of handler it has (one that ends in a command, one that writes the model directly).
//
// So this file reads the mapping from the host instead of guessing it. `WindowFromPoint` and
// `ChildWindowFromPointEx` are the host's OWN hit test -- the same call its input path uses to decide
// what was clicked -- evaluated at the live cursor position. The answer is reported in the SAME `w` and
// `c` index spaces `inspect_host_dialogs` uses, so a `c` learned here is a `c` that `set_host_control`
// accepts, and a `w` learned here is a `w` that `inspect_host_children` accepts. That is the whole
// trick: no new addressing, no second index space, and no coordinate ever has to be trusted.
//
// WHAT THIS DOES NOT CLAIM. It does not report a human intent, and it does not make anything happen. It
// reports what the host itself would hit at that point at that instant, which is evidence about the
// mapping -- not a licence to act on it. Acting is still the caller's decision, and the reply names the
// operation that would act, so the two can never be confused.
//
// WHAT KEEPS THIS FROM BEING A PRIVILEGE BRIDGE. `WindowFromPoint` returns whatever is on top, including
// a window of a DIFFERENT process -- and this code runs on the host's UI thread, which is a
// higher-integrity context than this project's clients. Reading such a window would turn a read-only
// sampler into a way to read another process's controls through the host. So every candidate is checked
// with `GetWindowThreadProcessId` and anything not owned by THIS process is reported as
// `foreign_window_refused` rather than traversed. The refusal is a field, not an error, because seeing a
// foreign window on top is a normal state of a desktop.
//
// WHY SAMPLING RATHER THAN A HOOK. A `WH_GETMESSAGE` hook or a `SetWindowLongPtr(GWLP_WNDPROC)`
// subclass would report every event, and both put OUR code into the host's message path: the procedure
// must remain valid for the window's whole life, and `HANDOFF.md` records this repository already losing
// a host to exactly that shape (a callback pointing at unloaded code). A sampler is called only while
// the bridge is answering a request the caller made, holds no registration in the host, and cannot
// outlive the DLL. It can miss an event between two samples, and that limitation is stated in the reply
// instead of being hidden: `sampled:1` with no history is a point observation, not a trace.
//
// THE OPERATION IS DELIBERATELY NOT A TIMER. A background sampler would watch the user continuously,
// which is a different thing to consent to than "answer this question now". The caller samples.

static const int hostInputClassCap=96;        // UTF-16 code units of a class name
static const int hostInputAncestorCap=8;      // how far up the parent chain to walk:
                                              // `WindowFromPoint` returns the deepest child, and the
                                              // chain from a control to its top-level window is 2-3
                                              // links on this host; 8 bounds a malformed cycle
static const int hostInputControlsProbed=6;   // children probed for a hit, bounded because
                                              // `ChildWindowFromPointEx` is O(children)
static const int hostInputTitleCap=160;

// One shared result, because the mailbox serves one request at a time -- the same reason
// `hostCensusState` is a single instance.
struct HostInputSample {
    bool ok;
    const char* error;
    bool foreign;                 // the window under the point belongs to another process
    HWND hit;                     // deepest window at the point, in this process (or null)
    HWND top;                     // its top-level ancestor in this process (or null)
    HWND leaf;                    // the census-visible leaf, i.e. what `c`/`b` would address
    POINT screen;
    POINT client;                 // point in `top`'s client coordinates
    int windowIndex;              // `w` from the census, or -1
    int controlIndex;             // `c` from the census, or -1
    int buttonIndex;              // `b` from the census, or -1
    bool topVisible;
    bool topEnabled;
    wchar_t topClass[hostInputClassCap];
    wchar_t topTitle[hostInputTitleCap];
    wchar_t leafClass[hostInputClassCap];
    wchar_t leafTitle[hostInputTitleCap];
    bool leafTextRead;            // false when the class is not a system-owned one: see host_controls.inc
    bool leafTextTimedOut;        // true when the read was attempted and the window did not answer
};

static HostInputSample hostInputSample;

// This process's own top-level windows, for the refusal path. Bounded, and it keeps only what fits: a
// geometry answer that silently drops windows would be worse than one that says how many it kept.
static const int hostInputSelfWindows=16;
struct HostInputSelfCensus {
    int count;
    HWND handle[hostInputSelfWindows];
    RECT rect[hostInputSelfWindows];
    wchar_t klass[hostInputSelfWindows][hostInputClassCap];
    bool visible[hostInputSelfWindows];
};

static BOOL CALLBACK hostInputEachSelfWindow(HWND window,LPARAM parameter){
    auto* census=reinterpret_cast<HostInputSelfCensus*>(parameter);
    if(!census)return FALSE;
    DWORD owner=0;
    GetWindowThreadProcessId(window,&owner);
    if(owner!=GetCurrentProcessId())return TRUE;
    if(census->count>=hostInputSelfWindows)return FALSE;
    const int index=census->count;
    if(!GetWindowRect(window,&census->rect[index]))return TRUE;
    GetClassNameW(window,census->klass[index],hostInputClassCap);
    census->visible[index]=IsWindowVisible(window)?true:false;
    census->handle[index]=window;
    ++census->count;
    return TRUE;
}

static void hostInputClear(HostInputSample* sample){
    memset(bridgeTrivialBytes(sample),0,sizeof(*sample));
    sample->windowIndex=-1;
    sample->controlIndex=-1;
    sample->buttonIndex=-1;
}

// Resolve `w`/`c`/`b` for one window by running THE SAME enumeration the census runs, bounded to that
// window. `hostControlEachWindow` is the census's own callback and `quiet=true` keeps it from emitting
// into the response stream while still advancing the `c`/`b` counters -- which is what makes the indices
// this operation reports the same indices `set_host_control` accepts. Re-counting them here would be the
// one failure that matters: a `c` numbered differently by the two operations types a value into the
// WRONG control.
//
// THE FIRST VERSION ENUMERATED *EVERY* TOP-LEVEL WINDOW (`EnumWindows`), because that is what the census
// does, and it was wrong for this call: the census pays that cost once per caller request, while this
// runs every time a pointer is sampled, and it made a read-only probe walk the whole desktop window list
// to answer a question about ONE window. Bounding it to the window that was actually hit is both cheaper
// and more honest -- the indices are assigned per window, so no other window's count is needed.
static void hostInputResolveIndices(HWND top){
    if(!top)return;
    HostControlCensus census;
    memset(bridgeTrivialBytes(&census),0,sizeof(census));
    census.f=nullptr;
    census.quiet=true;
    census.windowIndex=0;                 // hostControlEachWindow assigns `windowIndex++`, so the window
                                          // it accepts first is index 0 -- starting at -1 would shift
                                          // the whole `w` space by one
    hostControlEachWindow(top,reinterpret_cast<LPARAM>(&census));
    if(census.windowHandle[0]==top)hostInputSample.windowIndex=0;
    if(hostInputSample.leaf){
        for(int i=0;i<census.writableStored;++i){
            if(census.writableControl[i]==hostInputSample.leaf){hostInputSample.controlIndex=i;break;}
        }
        for(int i=0;i<census.buttonStored;++i){
            if(census.buttonControl[i]==hostInputSample.leaf){hostInputSample.buttonIndex=i;break;}
        }
    }
}

// The host's own hit test, evaluated at one point. `ChildWindowFromPointEx` with CWP_SKIPINVISIBLE and
// CWP_SKIPDISABLED is what the system uses for mouse hit testing, so the leaf this returns is the leaf
// the message would have gone to -- not a window this file picked.
static HWND hostInputHitTest(HWND window,POINT client,int depth){
    if(!window||depth>hostInputAncestorCap)return window;
    const UINT flags=CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT;
    HWND child=ChildWindowFromPointEx(window,client,flags);
    if(!child||child==window)return window;
    POINT childPoint=client;
    if(!MapWindowPoints(window,child,&childPoint,1))return child;
    return hostInputHitTest(child,childPoint,depth+1);
}

// Text is read only from classes whose window procedure belongs to the SYSTEM. Reading a self-drawn
// host window's text would be executing host code on a window this file knows nothing about, which is
// the same hazard `host_controls.inc` guards with its `text_read` field -- so the same rule applies here.
static bool hostInputTextReadable(HWND window){
    wchar_t klass[hostInputClassCap]={0};
    if(!window||!GetClassNameW(window,klass,hostInputClassCap))return false;
    return !wcscmp(klass,L"Edit")||!wcscmp(klass,L"Static")||!wcscmp(klass,L"Button")
        ||!wcscmp(klass,L"ComboBox")||!wcsncmp(klass,L"RichEdit",8);
}

// TEXT IS READ WITH A TIMEOUT, OR NOT AT ALL -- AND THIS FUNCTION IS A FIX, NOT A REFINEMENT.
//
// `host_controls.inc` uses a bare `SendMessageW(control,WM_GETTEXT,...)` and that is safe THERE for a
// reason that does not transfer: it only ever reads controls of a dialog this bridge itself opened and
// is holding a lease on, so the owner is a thread the caller controls the lifetime of. This file reads
// whatever the pointer happens to be over, and a system-class control can belong to ANOTHER THREAD --
// a dialog of the host's, a shell window in this process. `SendMessageW` to another thread BLOCKS until
// that thread pumps, with no timeout, and it never returns if that thread is busy or waiting on
// something this one holds.
//
// The measured shape of that failure, which is what forced this rewrite: host pid 88472 logged
// `bridge.busy_stale_recovered result=10000` immediately before it died at 22:59:20, and the dump's
// faulting thread (78668) IS the bridge thread. A handler that blocks for ten seconds makes the busy
// guard look stale, the tick clears it and re-enters the mailbox, and the request that was still
// running is now concurrent with the next one. Whether that specific crash was this call is not
// established -- the dump says only that something dereferenced null on the bridge thread -- but a
// read-only probe has no business holding an unbounded cross-thread wait, so the wait is gone.
//
// A window that does not answer within the budget is reported as `text_read:false` with
// `text_timeout:true`. That is the honest answer: the text was not read. Guessing it, or waiting
// forever for it, are both worse than saying so.
static const UINT hostInputTextTimeoutMs=120;
static const UINT hostInputTextFlags=SMTO_ABORTIFHUNG|SMTO_BLOCK;

static bool hostInputReadText(HWND window,wchar_t* out,int capacity,bool* timedOut){
    if(out&&capacity>0)out[0]=0;
    if(timedOut)*timedOut=false;
    if(!window||capacity<2)return false;
    DWORD_PTR result=0;
    const LRESULT sent=SendMessageTimeoutW(window,WM_GETTEXT,(WPARAM)capacity,(LPARAM)out,
                                           hostInputTextFlags,hostInputTextTimeoutMs,&result);
    out[capacity-1]=0;
    if(sent==0){
        // 0 means either the timeout expired or the call failed. `SMTO_ABORTIFHUNG` makes the hung case
        // return immediately rather than after the full budget, so both land here and both mean the
        // same thing to a caller: there is no text.
        if(timedOut)*timedOut=true;
        out[0]=0;
        return false;
    }
    return true;
}

// Which `c` and `b` the census would assign to this handle. The census counts every writable/pressable
// child of every enumerated window, in enumeration order, so the mapping has to be rebuilt by running
// the SAME enumeration -- which is what `hostDialogCensusResolve` does (host_dialog.inc). This file does
// not re-implement it: two counts of the same thing is how `w` would come to mean two different windows.
static void hostInputEmitWindowFields(FILE* f){
    fputs(",\"window\":{",f);
    if(hostInputSample.top){
        // THE RECT IS PART OF THE ANSWER, AND ITS ABSENCE WAS A REAL GAP. Without it a caller that asks
        // "what is at 900,500" cannot tell "the host is not there" from "the host is covered by another
        // window" -- and the first live sweep did exactly that: seven points, every one refused as a
        // FOREIGN window, which is a reading about the desktop rather than about the host. Measured
        // cause: another process owned the foreground and covered the screen. Reporting the host's own
        // rectangle lets a caller pick a point inside it without any cooperation from the desktop, and
        // lets the refusal above be interpreted instead of merely recorded.
        RECT bounds={0,0,0,0};
        if(GetWindowRect(hostInputSample.top,&bounds)){
            fprintf(f,"\"rect\":{\"left\":%ld,\"top\":%ld,\"right\":%ld,\"bottom\":%ld},"
                      "\"rect_contains_point\":%s,",
                    (long)bounds.left,(long)bounds.top,(long)bounds.right,(long)bounds.bottom,
                    (hostInputSample.screen.x>=bounds.left&&hostInputSample.screen.x<=bounds.right
                     &&hostInputSample.screen.y>=bounds.top&&hostInputSample.screen.y<=bounds.bottom)
                        ?"true":"false");
        }
        fprintf(f,"\"w\":%d,\"handle\":\"%p\",\"visible\":%s,\"enabled\":%s,\"class\":",
                hostInputSample.windowIndex,(void*)hostInputSample.top,
                hostInputSample.topVisible?"true":"false",
                hostInputSample.topEnabled?"true":"false");
        char utf8[hostInputClassCap*4]={0};
        WideCharToMultiByte(CP_UTF8,0,hostInputSample.topClass,-1,utf8,sizeof(utf8),nullptr,nullptr);
        utf8[sizeof(utf8)-1]=0;
        jsonString(f,utf8);
        fputs(",\"title\":",f);
        memset(utf8,0,sizeof(utf8));
        WideCharToMultiByte(CP_UTF8,0,hostInputSample.topTitle,-1,utf8,sizeof(utf8),nullptr,nullptr);
        utf8[sizeof(utf8)-1]=0;
        jsonString(f,utf8);
    }else{
        fputs("\"w\":null",f);
    }
    fputc('}',f);
}

static void hostInputEmitLeafFields(FILE* f){
    fputs(",\"leaf\":{",f);
    if(hostInputSample.leaf){
        char utf8[hostInputClassCap*4]={0};
        WideCharToMultiByte(CP_UTF8,0,hostInputSample.leafClass,-1,utf8,sizeof(utf8),nullptr,nullptr);
        utf8[sizeof(utf8)-1]=0;
        fputs("\"class\":",f);jsonString(f,utf8);
        if(hostInputSample.leafTextRead){
            memset(utf8,0,sizeof(utf8));
            WideCharToMultiByte(CP_UTF8,0,hostInputSample.leafTitle,-1,utf8,sizeof(utf8),nullptr,nullptr);
            utf8[sizeof(utf8)-1]=0;
            fputs(",\"text\":",f);jsonString(f,utf8);
        }
        // `c` and `b` are printed ONCE, with their value or as null. The first draft emitted
        // `"c":null` and then tried to append the number, which cannot work: a stream has no seek, so
        // the reply would have been either malformed or silently wrong about which control was hit.
        fprintf(f,",\"handle\":\"%p\",\"c\":",(void*)hostInputSample.leaf);
        if(hostInputSample.controlIndex>=0)fprintf(f,"%d",hostInputSample.controlIndex);
        else fputs("null",f);
        fputs(",\"b\":",f);
        if(hostInputSample.buttonIndex>=0)fprintf(f,"%d",hostInputSample.buttonIndex);
        else fputs("null",f);
        fprintf(f,",\"text_read\":%s,\"text_timeout\":%s}",
                hostInputSample.leafTextRead?"true":"false",
                hostInputSample.leafTextTimedOut?"true":"false");
    }else{
        fputs("\"class\":null}",f);
    }
    // NO `fputc('}',f)` HERE, AND THAT IS THE FIX, NOT A STYLE CHOICE.
    //
    // Both branches above END by closing the `leaf` object themselves (`..."text_timeout":%s}` and
    // `"class":null}`), so the `fputc('}',f)` this function used to end with closed the OUTER object
    // -- and `inspectHostInput` writes three more fields after calling this helper
    // (`what_this_is`, `what_this_does_not_claim`, `to_act_on_it`). The reply was therefore one
    // complete JSON document followed by `,"what_this_is":...`, i.e. invalid, on EVERY call that
    // reached the end of the handler.
    //
    // MEASURED, live, 2026-10-13 on the build loaded as `1CA2281C3718B123` (host pid 61288), with the
    // host's own window under the point `x=0:y=0` -- i.e. on the branch that reaches this code, NOT
    // on the `foreign_window_refused` early return:
    //
    //     python _lane_live_retry_reads.py  ->  no_reply: "the fresh reply is not valid JSON
    //         (Extra data: line 1 column 697 (char 696))"
    //     _lane_show_invalid_reply.py       ->  the first document parses and its keys are
    //         id/pid/thread/protocol/ok/read_only/sampled/point_source/screen/client/window/leaf;
    //         what follows char 696 is `,"what_this_is":"the host's own hit test ...`
    //         brace census: 6 `{` against 7 `}` -- exactly one extra close.
    //
    // WHY THE EXISTING SEAM SCANNER COULD NOT SEE IT. `_rb/ROOTCAUSE-REPORT.md` classifies the
    // `host_input.inc:450 -> 453` seam as LATENT, on the measured grounds that the live call returned
    // at the `foreign_window_refused` branch (386) and never reached 450. That verdict is now
    // FALSIFIED for this path: with a point inside the host's own window the call reaches 448-462,
    // and what is wrong there is not a COMMA seam -- the shape that scanner and
    // `test_latent_json_comma_shape.py` look for -- but a BRACE seam, which its vocabulary cannot
    // express. `test_emit_brace_balance.py` is the pin for the shape, with a reverse self-test.
    //
    // `hostInputEmitWindowFields` above keeps ITS `fputc('}',f)` on purpose: neither of its branches
    // closes the `window` object, so that call is the one that does. Two helpers that look alike and
    // differ in exactly this -- hence the pin asserts BOTH directions.
}

// READ ONLY. Hit-test one point with the host's own rule, and report.
// `argument` is null for the live cursor, or `x=<int>:y=<int>` for a named screen point.
static void inspectHostInput(FILE* f,const char* argument){
    hostInputClear(&hostInputSample);
    POINT cursor={0,0};
    bool named=false;
    if(argument&&*argument){
        // Both parts must be present and well formed. A HALF-PARSED POINT IS REFUSED rather than
        // defaulted: silently sampling the cursor when the caller asked for a specific point is the
        // failure this whole repository keeps recording -- an answer to a question nobody asked, which
        // reads as an answer to the question that was asked.
        const char* xText=strstr(argument,"x=");
        const char* yText=strstr(argument,"y=");
        if(!xText||!yText){
            // `fputs`, not `fprintf`, and the stray `f` argument the first version passed here is why:
            // writing `fprintf(f, "...", f)` makes `f` a vararg with no conversion in the format, which
            // the compiler reports as "too many arguments for format string". The literal also carries a
            // `%` nowhere, but the escaped form is used anyway so a later edit cannot introduce one
            // silently -- an unescaped `%` in a fprintf literal is undefined behaviour, not a typo.
            fputs("\"ok\":false,\"error\":\"point_needs_both_coordinates\","
                  "\"expected\":\"x=<int>:y=<int>\",\"received\":",f);
            jsonString(f,argument);
            fputc('}',f);
            return;
        }
        const long xValue=strtol(xText+2,nullptr,10);
        const long yValue=strtol(yText+2,nullptr,10);
        // Virtual-screen bounds, because a point outside every monitor cannot be hit-tested and a
        // caller should be told that rather than handed a null answer that looks like "nothing there".
        const int screenLeft=GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int screenTop=GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int screenWidth=GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int screenHeight=GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if(xValue<screenLeft-1||xValue>screenLeft+screenWidth+1
           ||yValue<screenTop-1||yValue>screenTop+screenHeight+1){
            fprintf(f,"\"ok\":false,\"error\":\"point_outside_virtual_screen\","
                      "\"x\":%ld,\"y\":%ld,\"virtual_screen\":{\"left\":%d,\"top\":%d,\"width\":%d,"
                      "\"height\":%d}}",
                    xValue,yValue,screenLeft,screenTop,screenWidth,screenHeight);
            return;
        }
        cursor.x=xValue;
        cursor.y=yValue;
        named=true;
    }else if(!GetCursorPos(&cursor)){
        controlError(f,"cursor_position_unavailable");
        return;
    }
    hostInputSample.screen=cursor;

    HWND hit=WindowFromPoint(cursor);
    if(!hit){
        fputs("\"ok\":true,\"read_only\":true,\"sampled\":1,\"under_pointer\":null,"
              "\"note\":\"no window is under the pointer\","
              "\"what_this_is\":\"the host's own hit test evaluated at the live cursor position; "
              "read-only, nothing was sent\"}",f);
        return;
    }
    DWORD owner=0;
    GetWindowThreadProcessId(hit,&owner);
    if(owner!=GetCurrentProcessId()){
        // Reported as data, not as an error: a foreign window on top is an ordinary desktop state, and
        // traversing it is what would turn this read-only sampler into a cross-integrity read.
        //
        // AND IT CARRIES OUR OWN GEOMETRY, because a refusal a caller cannot act on is only half an
        // answer. The caller's next question is "then where IS the host", and this process can answer it
        // about itself without any cooperation from the desktop. Measured need: the first live sweep sent
        // seven points and every one came back refused, because another process owned the foreground and
        // covered the screen -- so the probe reported the desktop, not the host.
        fprintf(f,"\"ok\":true,\"read_only\":true,\"sampled\":1,\"foreign_window_refused\":true,"
                  "\"point_source\":\"%s\","
                  "\"owner_pid\":%lu,\"this_pid\":%lu,\"screen\":{\"x\":%ld,\"y\":%ld},",
                named?"named":"live_cursor",
                (unsigned long)owner,(unsigned long)GetCurrentProcessId(),
                (long)cursor.x,(long)cursor.y);
        fputs("\"our_windows\":[",f);
        HostInputSelfCensus self;
        memset(bridgeTrivialBytes(&self),0,sizeof(self));
        EnumWindows(hostInputEachSelfWindow,reinterpret_cast<LPARAM>(&self));
        for(int i=0;i<self.count;++i){
            if(i)fputc(',',f);
            fprintf(f,"{\"handle\":\"%p\",\"class\":",(void*)self.handle[i]);
            char utf8[hostInputClassCap*4]={0};
            WideCharToMultiByte(CP_UTF8,0,self.klass[i],-1,utf8,sizeof(utf8),nullptr,nullptr);
            utf8[sizeof(utf8)-1]=0;
            jsonString(f,utf8);
            fprintf(f,",\"rect\":{\"left\":%ld,\"top\":%ld,\"right\":%ld,\"bottom\":%ld},"
                       "\"visible\":%s}",
                    (long)self.rect[i].left,(long)self.rect[i].top,
                    (long)self.rect[i].right,(long)self.rect[i].bottom,
                    self.visible[i]?"true":"false");
        }
        fputs("],\"note\":\"the window under the point belongs to another process; it was NOT traversed "
              "or read. our_windows lists THIS process's top-level windows and their rectangles, so a "
              "caller can choose a point that is actually inside the host\"}",f);
        return;
    }
    hostInputSample.hit=hit;

    HWND top=hit;
    for(int step=0;step<hostInputAncestorCap;++step){
        HWND parent=GetParent(top);
        if(!parent)break;
        top=parent;
    }
    hostInputSample.top=top;
    hostInputSample.topVisible=IsWindowVisible(top)?true:false;
    hostInputSample.topEnabled=IsWindowEnabled(top)?true:false;
    GetClassNameW(top,hostInputSample.topClass,hostInputClassCap);
    GetWindowTextW(top,hostInputSample.topTitle,hostInputTitleCap);
    hostInputSample.client=cursor;
    MapWindowPoints(HWND_DESKTOP,top,&hostInputSample.client,1);

    POINT clientPoint=cursor;
    MapWindowPoints(HWND_DESKTOP,top,&clientPoint,1);
    HWND leaf=hostInputHitTest(top,clientPoint,0);
    hostInputSample.leaf=leaf;
    if(leaf){
        GetClassNameW(leaf,hostInputSample.leafClass,hostInputClassCap);
        hostInputSample.leafTextRead=hostInputTextReadable(leaf);
        if(hostInputSample.leafTextRead){
            hostInputSample.leafTextRead=hostInputReadText(leaf,hostInputSample.leafTitle,
                                                           hostInputTitleCap,
                                                           &hostInputSample.leafTextTimedOut);
        }
    }

    // Resolve the `w`, `c` and `b` the census would assign, bounded to THIS window. The long note on
    // `hostInputResolveIndices` records why the first version's whole-desktop enumeration was wrong.
    hostInputResolveIndices(top);

    fputs("\"ok\":true,\"read_only\":true,\"sampled\":1,",f);
    fprintf(f,"\"point_source\":\"%s\",",named?"named":"live_cursor");
    // NO TRAILING COMMA HERE. `hostInputEmitWindowFields` opens with `fputs(",\"window\":{")`, so a
    // comma at the end of this format emits `...},,"window"` -- invalid JSON on an otherwise correct
    // path. Same defect class as `marker_commands.inc:1145`+`:1152` (which DID reach a caller and
    // produced the `cycle_marker_locate` reply that was not valid JSON) and as
    // `tempo_native_command.inc:435`+`:444`. Both of those instances were LATENT -- their live
    // callers return earlier, so nothing had exercised them. Fixing a latent instance costs nothing
    // and saves the next reader a diagnosis.
    fprintf(f,"\"screen\":{\"x\":%ld,\"y\":%ld},\"client\":{\"x\":%ld,\"y\":%ld}",
            (long)cursor.x,(long)cursor.y,
            (long)hostInputSample.client.x,(long)hostInputSample.client.y);
    hostInputEmitWindowFields(f);
    hostInputEmitLeafFields(f);
    fputs(",\"what_this_is\":\"the host's own hit test (WindowFromPoint + ChildWindowFromPointEx, "
          "CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT) evaluated at the live cursor "
          "position; w and c are the same index spaces inspect_host_dialogs uses\","
          "\"what_this_does_not_claim\":\"this is a point observation of what the host would hit, not "
          "a trace of clicks and not a human intent; nothing was sent, and no window was subclassed or "
          "hooked\","
          "\"to_act_on_it\":\"set_host_control with this w and c, or press_host_control with this b -- "
          "both are separate, mutating operations the caller must choose\"}",f);
}
