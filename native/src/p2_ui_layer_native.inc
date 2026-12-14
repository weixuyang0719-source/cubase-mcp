#pragma once
// P2 in-process UI layer (thirteenth build). Host UI thread only. Win32 calls only on the UI lane.
//
// WHY A SECOND MAILBOX LANE. Measured live on build 51a02178 (pid 63864): `open_native_project` on a
// copied .cpr raised Cubase's "project file was moved / confirm working directory" dialog INSIDE the
// handler. The dialog's modal loop kept dispatching the bridge's thread timer (`bridge.busy_budget_exceeded`
// was logged from bridgeTick while the dialog was up), but bridgeTick returns early while `bridgeBusy`, and
// the main request file stays occupied by the unanswered request -- so the bridge looked dead and the only
// way out was a human click. The same dialog family raised OUTSIDE a handler (WM_CLOSE on a project window ->
// "save changes?") left the bridge fully responsive (`inspect_host_dialogs` answered, `press_host_control_handle`
// pressed "Don't Save", the project closed). So the cure is not a new thread: it is a second, tiny lane with
// its own request/response files, served by the SAME UI-thread tick even while the main lane is busy, and
// restricted to Win32 window operations that are safe inside a nested modal loop.
//
// Wire (one whitespace-free token; `<h>` = hexadecimal HWND; paths and text are UTF-16 code-unit hex, 4 digits each):
//   ui_status                                      READ ONLY  lane + main-lane busy state + last deferred command
//   ui_windows[:all=1]                             READ ONLY  top-level windows of THIS process, buttons/edits/statics
//   ui_press:<window_h>:<button_h>                 MUTATING   PostMessage(BM_CLICK) to a Button child of a visible top-level window
//   ui_set_text:<window_h>:<edit_h>:<utf16hex>     MUTATING   WM_SETTEXT on an Edit child, read back with WM_GETTEXT
//   ui_close:<window_h>                            MUTATING   PostMessage(WM_SYSCOMMAND,SC_CLOSE): what the window's X does
//   ui_capture:<window_h>:<bmp_path_utf16hex>      READ ONLY on the host; writes one caller-named .bmp (PrintWindow)
//   ui_input:<window_h>:<kind>:<a>:<b>:enable=1    MUTATING   opt-in posted input; kind=click (client x,y) | key (vk) | char (code unit)
//   ui_command:<category|command percent-encoded>  MUTATING   deferred UI-thread dispatch for a CLOSED list (lifecycle / track types / zones)
//   ui_activate:<window_h>                          MUTATING   SetActiveWindow on this UI thread (deploy 17): makes a Cubase window Cubase's active one
//                                                              while Cubase is in the background (no foreground change); used to make the Project window the
//                                                              command recipient and to restore the previous active window afterwards.
//
// Nothing here moves focus, z-order or the foreground window: no SetForegroundWindow, no SendInput, no
// SetFocus. Clicks and keys are POSTED to one window of this process; capture uses PrintWindow into a
// memory DC.
#pragma comment(lib,"gdi32.lib")

namespace p2_ui {
// Build 39 (P2): the host-fault taint gate for the UI lane. Installed by bridge-runtime-d30.inc (after
// bridge-transaction.inc); true = refused and the refusal body written. A standalone build of this file has no gate.
static bool (*&uiTaintGate())(FILE*, const char*) { static bool (*g)(FILE*, const char*) = nullptr; return g; }

static unsigned long long lastUiRequest=0;
static bool laneActive=false;
static const UINT commandMessage=WM_APP+0x5a;
static HWND commandWindow=nullptr;
struct DeferredCommand {
    char category[128]; char command[192]; unsigned long long request; int state; // 0 none 1 queued 2 running 3 returned 4 refused
    DWORD queuedAt,startedAt,returnedAt; int stateBefore; int result;
};
static DeferredCommand deferred={};

static void emitWide(FILE* f,const wchar_t* text,int cap=512){
    fputc('"',f);
    for(int i=0;text&&text[i]&&i<cap;++i){
        const unsigned int c=(unsigned short)text[i];
        if(c=='"'||c=='\\'){fputc('\\',f);fputc((int)c,f);}
        else if(c<0x20||c>=0x7f)fprintf(f,"\\u%04x",c);
        else fputc((int)c,f);
    }
    fputc('"',f);
}
static bool parseHandle(const char*& p,HWND& out){
    char* end=nullptr;unsigned long long v=_strtoui64(p,&end,16);
    if(end==p||!v)return false;out=(HWND)(uintptr_t)v;p=end;if(*p==':')++p;else if(*p)return false;return true;
}
static bool decodeUtf16Hex(const char* text,size_t length,std::wstring& out){
    out.clear();if(length%4||length>4*4096)return false;
    for(size_t i=0;i<length;i+=4){unsigned v=0;for(unsigned k=0;k<4;++k){char c=text[i+k];unsigned n=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:99;if(n>15)return false;v=v*16+n;}out.push_back((wchar_t)v);}
    return true;
}
static bool ownProcess(HWND h){DWORD pid=0;return h&&IsWindow(h)&&GetWindowThreadProcessId(h,&pid)&&pid==GetCurrentProcessId();}
static bool ownTopLevel(HWND h){return ownProcess(h)&&GetAncestor(h,GA_ROOT)==h;}
static bool classIs(HWND h,const wchar_t* name){wchar_t c[64]={0};GetClassNameW(h,c,64);return !_wcsicmp(c,name);}
static void journal(const char* phase,unsigned long long id,HWND window,HWND target,const char* detail){
    wchar_t path[1024];swprintf_s(path,L"%lsui-layer-journal.jsonl",bridgeDir);
    FILE* j=nullptr;_wfopen_s(&j,path,L"ab");if(!j)return;
    fprintf(j,"{\"request\":%llu,\"phase\":\"%s\",\"window\":\"%p\",\"target\":\"%p\",\"tick_ms\":%llu,\"detail\":",id,phase,(void*)window,(void*)target,GetTickCount64());
    jsonString(j,detail);fputs("}\n",j);fflush(j);_commit(_fileno(j));fclose(j);
}

// ---- census -------------------------------------------------------------------------------------
struct Census { HWND windows[96]; int count; bool truncated; bool all; };
static BOOL CALLBACK collectTop(HWND h,LPARAM p){
    auto* c=reinterpret_cast<Census*>(p);DWORD pid=0;GetWindowThreadProcessId(h,&pid);
    if(pid!=GetCurrentProcessId())return TRUE;
    if(!c->all&&!IsWindowVisible(h))return TRUE;
    if(c->count<96)c->windows[c->count++]=h;else c->truncated=true;
    return TRUE;
}
struct Children { FILE* f; int buttons,edits,statics,others; bool firstB,firstE,firstS; int pass; };
static BOOL CALLBACK eachChild(HWND h,LPARAM p){
    auto* c=reinterpret_cast<Children*>(p);
    wchar_t cls[64]={0};GetClassNameW(h,cls,64);
    const bool button=!_wcsicmp(cls,L"Button"),edit=!_wcsicmp(cls,L"Edit"),stat=!_wcsicmp(cls,L"Static");
    if(c->pass==0){if(button)++c->buttons;else if(edit)++c->edits;else if(stat)++c->statics;else ++c->others;return TRUE;}
    if((c->pass==1&&!button)||(c->pass==2&&!edit)||(c->pass==3&&!stat))return TRUE;
    bool& first=c->pass==1?c->firstB:c->pass==2?c->firstE:c->firstS;
    if(!first)fputc(',',c->f);first=false;
    wchar_t text[260]={0};
    if(edit)SendMessageTimeoutW(h,WM_GETTEXT,260,(LPARAM)text,SMTO_ABORTIFHUNG,200,nullptr);else GetWindowTextW(h,text,260);
    fprintf(c->f,"{\"handle\":\"%llx\",\"id\":%d,\"visible\":%s,\"enabled\":%s,\"text\":",(unsigned long long)(uintptr_t)h,GetDlgCtrlID(h),IsWindowVisible(h)?"true":"false",IsWindowEnabled(h)?"true":"false");
    emitWide(c->f,text,259);fputc('}',c->f);
    return TRUE;
}
static void windows(FILE* f,const char* arg){
    Census c={};c.all=arg&&!strcmp(arg,"all=1");
    if(arg&&*arg&&!c.all){controlError(f,"ui_windows_argument_must_be_all_1");return;}
    EnumWindows(collectTop,(LPARAM)&c);
    int disabledVisible=0;for(int i=0;i<c.count;++i)if(IsWindowVisible(c.windows[i])&&!IsWindowEnabled(c.windows[i]))++disabledVisible;
    fprintf(f,"\"ok\":true,\"read_only\":true,\"scope\":\"top_level_windows_of_this_process\",\"visible_only\":%s,\"truncated\":%s,\"disabled_visible_windows\":%d,\"windows\":[",c.all?"false":"true",c.truncated?"true":"false",disabledVisible);
    for(int i=0;i<c.count;++i){
        HWND h=c.windows[i];if(i)fputc(',',f);
        wchar_t cls[128]={0},title[512]={0};GetClassNameW(h,cls,128);GetWindowTextW(h,title,512);
        RECT r={};GetWindowRect(h,&r);DWORD pid=0;DWORD tid=GetWindowThreadProcessId(h,&pid);HWND owner=GetWindow(h,GW_OWNER);
        const bool visible=IsWindowVisible(h)!=FALSE,enabled=IsWindowEnabled(h)!=FALSE;
        fprintf(f,"{\"handle\":\"%llx\",\"class\":",(unsigned long long)(uintptr_t)h);emitWide(f,cls,127);
        fputs(",\"title\":",f);emitWide(f,title,511);
        fprintf(f,",\"visible\":%s,\"enabled\":%s,\"iconic\":%s,\"owner\":\"%llx\",\"thread\":%lu,\"ui_thread\":%s,\"rect\":[%ld,%ld,%ld,%ld]",
            visible?"true":"false",enabled?"true":"false",IsIconic(h)?"true":"false",(unsigned long long)(uintptr_t)owner,tid,tid==bridgeThread?"true":"false",r.left,r.top,r.right,r.bottom);
        // A window is reported as MODAL when it is the enabled one while other visible windows of this
        // process are disabled -- that is what a modal loop does to its owners. A label never decides it.
        fprintf(f,",\"likely_modal\":%s",visible&&enabled&&disabledVisible>0?"true":"false");
        Children ch={f,0,0,0,0,true,true,true,0};EnumChildWindows(h,eachChild,(LPARAM)&ch);
        fprintf(f,",\"standard_controls\":{\"buttons\":%d,\"edits\":%d,\"statics\":%d},\"other_children\":%d,\"custom_drawn_body\":%s",ch.buttons,ch.edits,ch.statics,ch.others,ch.statics==0?"true":"false");
        if(visible){
            fputs(",\"buttons\":[",f);ch.pass=1;EnumChildWindows(h,eachChild,(LPARAM)&ch);
            fputs("],\"edits\":[",f);ch.pass=2;EnumChildWindows(h,eachChild,(LPARAM)&ch);
            fputs("],\"statics\":[",f);ch.pass=3;EnumChildWindows(h,eachChild,(LPARAM)&ch);fputc(']',f);
        }
        fputc('}',f);
    }
    fputs("],\"text_note\":\"Steinberg-drawn dialog bodies are not standard controls; their message text is NOT readable here. Identify a dialog by its button set and title, or capture it with ui_capture.\"}",f);
}

// ---- dialog answers ----------------------------------------------------------------------------
static bool dialogTarget(FILE* f,HWND window,HWND control,const wchar_t* cls){
    if(!ownTopLevel(window)){controlError(f,"window_is_not_a_top_level_window_of_this_process");return false;}
    if(!IsWindowVisible(window)||!IsWindowEnabled(window)){controlError(f,"window_not_visible_and_enabled");return false;}
    if(!IsChild(window,control)||!classIs(control,cls)){controlError(f,"control_is_not_a_matching_child_of_the_window");return false;}
    if(!IsWindowVisible(control)||!IsWindowEnabled(control)){controlError(f,"control_not_visible_and_enabled");return false;}
    return true;
}
static void press(FILE* f,unsigned long long id,const char* arg){
    const char* p=arg;HWND window=nullptr,button=nullptr;
    if(!parseHandle(p,window)||!parseHandle(p,button)||*p){controlError(f,"ui_press_expects_window_and_button_handles");return;}
    if(!dialogTarget(f,window,button,L"Button"))return;
    wchar_t text[260]={0};GetWindowTextW(button,text,260);
    journal("press_before",id,window,button,"BM_CLICK");
    const bool posted=PostMessageW(button,BM_CLICK,0,0)!=FALSE;
    fprintf(f,"\"ok\":%s,\"queued\":%s,\"press_via\":\"PostMessageW(BM_CLICK)\",\"effect_verified\":false,\"verify_with\":\"ui_windows (the dialog is gone) plus an independent state read\",\"button_text\":",posted?"true":"false",posted?"true":"false");
    emitWide(f,text,259);fputc('}',f);
}
static void setText(FILE* f,unsigned long long id,const char* arg){
    const char* p=arg;HWND window=nullptr,edit=nullptr;
    if(!parseHandle(p,window)||!parseHandle(p,edit)){controlError(f,"ui_set_text_expects_window_edit_and_text");return;}
    std::wstring value;if(!decodeUtf16Hex(p,strlen(p),value)){controlError(f,"text_must_be_utf16_code_unit_hex");return;}
    if(!dialogTarget(f,window,edit,L"Edit"))return;
    journal("set_text_before",id,window,edit,"WM_SETTEXT");
    SendMessageW(edit,WM_SETTEXT,0,(LPARAM)value.c_str());
    std::wstring back(value.size()+8,L'\0');
    LRESULT n=SendMessageW(edit,WM_GETTEXT,(WPARAM)back.size(),(LPARAM)&back[0]);back.resize(n>0?(size_t)n:0);
    fprintf(f,"\"ok\":%s,\"readback_matches\":%s,\"characters\":%zu}",back==value?"true":"false",back==value?"true":"false",value.size());
}
static void closeWindow(FILE* f,unsigned long long id,const char* arg){
    const char* p=arg;HWND window=nullptr;
    if(!parseHandle(p,window)||*p){controlError(f,"ui_close_expects_one_window_handle");return;}
    if(!ownTopLevel(window)||!IsWindowVisible(window)){controlError(f,"window_is_not_a_visible_top_level_window_of_this_process");return;}
    journal("close_before",id,window,window,"WM_SYSCOMMAND_SC_CLOSE");
    const bool posted=PostMessageW(window,WM_SYSCOMMAND,SC_CLOSE,0)!=FALSE;
    fprintf(f,"\"ok\":%s,\"queued\":%s,\"close_via\":\"PostMessageW(WM_SYSCOMMAND,SC_CLOSE)\",\"effect_verified\":false,\"note\":\"a save prompt may follow; read ui_windows\"}",posted?"true":"false",posted?"true":"false");
}

// ---- capture -----------------------------------------------------------------------------------
static void capture(FILE* f,const char* arg){
    const char* p=arg;HWND window=nullptr;
    if(!parseHandle(p,window)){controlError(f,"ui_capture_expects_window_and_path");return;}
    std::wstring path;if(!decodeUtf16Hex(p,strlen(p),path)||path.size()<8||path[1]!=L':'||_wcsicmp(path.c_str()+path.size()-4,L".bmp")){controlError(f,"absolute_bmp_path_utf16_hex_required");return;}
    if(!ownTopLevel(window)){controlError(f,"window_is_not_a_top_level_window_of_this_process");return;}
    RECT r={};GetWindowRect(window,&r);const int w=r.right-r.left,h=r.bottom-r.top;
    if(w<=0||h<=0||w>8192||h>8192){controlError(f,"window_size_out_of_range");return;}
    if(IsIconic(window)){controlError(f,"window_is_minimized_nothing_to_capture");return;}
    HDC screen=GetDC(nullptr);HDC mem=CreateCompatibleDC(screen);
    BITMAPINFO bi={};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=w;bi.bmiHeader.biHeight=-h;bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr;HBITMAP dib=CreateDIBSection(screen,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!dib||!bits){if(dib)DeleteObject(dib);DeleteDC(mem);ReleaseDC(nullptr,screen);controlError(f,"dib_allocation_failed");return;}
    HGDIOBJ old=SelectObject(mem,dib);
    // PW_RENDERFULLCONTENT (2) asks DWM for the composed surface, which is what GPU-drawn Steinberg and
    // plug-in windows need; flag 0 is measured to return a white body for them.
    const BOOL printed=PrintWindow(window,mem,2);GdiFlush();
    const uint32_t* px=(const uint32_t*)bits;size_t total=(size_t)w*h;uint32_t first=px[0];size_t differing=0;
    for(size_t i=0;i<total;i+=7)if((px[i]&0xffffff)!=(first&0xffffff))++differing;
    SelectObject(mem,old);
    bool written=false;DWORD error=0;
    if(printed){
        HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file!=INVALID_HANDLE_VALUE){
            BITMAPFILEHEADER fh={};fh.bfType=0x4d42;fh.bfOffBits=sizeof(fh)+sizeof(BITMAPINFOHEADER);fh.bfSize=fh.bfOffBits+(DWORD)(total*4);
            DWORD done=0;written=WriteFile(file,&fh,sizeof(fh),&done,nullptr)&&WriteFile(file,&bi.bmiHeader,sizeof(BITMAPINFOHEADER),&done,nullptr)&&WriteFile(file,bits,(DWORD)(total*4),&done,nullptr)&&done==(DWORD)(total*4);
            if(!written)error=GetLastError();CloseHandle(file);
        }else error=GetLastError();
    }
    DeleteObject(dib);DeleteDC(mem);ReleaseDC(nullptr,screen);
    fprintf(f,"\"ok\":%s,\"read_only\":true,\"printwindow\":%s,\"flags\":\"PW_RENDERFULLCONTENT\",\"width\":%d,\"height\":%d,\"written\":%s,\"write_error\":%lu,\"uniform_image\":%s,\"sampled_pixels_differing\":%zu,"
              "\"focus_or_zorder_changed\":false,\"note\":\"content is the window's last composed frame; a fully occluded GPU window may not have repainted\"}",
        printed&&written?"true":"false",printed?"true":"false",w,h,written?"true":"false",error,differing==0?"true":"false",differing);
}

// For the MixConsole strip fallback. Coordinates refer to a full window capture, including
// the frame. Reject stale names/icons on the UI thread immediately before posting. No focus
// change, foreground input, cursor movement or automatic answers to native dialogs.
static bool stripReady(HWND window) {
    return ownProcess(window) && GetWindowThreadProcessId(window,nullptr)==GetCurrentThreadId() &&
           IsWindowVisible(window) && IsWindowEnabled(window) && !IsIconic(window) && !bridgeBusy &&
           !GetCapture() && GetAsyncKeyState(VK_LBUTTON)>=0 && GetAsyncKeyState(VK_CONTROL)>=0 &&
           GetAsyncKeyState(VK_SHIFT)>=0 && GetAsyncKeyState(VK_MENU)>=0;
}
static bool stripStillMatches(HWND window,unsigned pid,int w,int h,int l,int t,int r,int b,
                              unsigned long long expected,int& x,int& y) {
    RECT rect{};
    if(pid!=GetCurrentProcessId() || !ownTopLevel(window) || !stripReady(window) ||
       !GetWindowRect(window,&rect) || w!=rect.right-rect.left || h!=rect.bottom-rect.top ||
       w<=0 || w>8192 || h<=0 || h>8192 || l<0 || t<0 || r>w || b>h ||
       x<l || x>=r || y<t || y>=b) return false;
    HDC screen=GetDC(nullptr); if(!screen)return false;
    HDC mem=CreateCompatibleDC(screen);
    BITMAPINFO bi={};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=w;
    bi.bmiHeader.biHeight=-h;bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr;HBITMAP dib=mem?CreateDIBSection(screen,&bi,DIB_RGB_COLORS,&bits,nullptr,0):nullptr;
    bool valid=false;
    if(dib&&bits){
        HGDIOBJ old=SelectObject(mem,dib);
        if(old&&old!=HGDI_ERROR&&PrintWindow(window,mem,2)){
            GdiFlush();
            const auto* pixels=static_cast<const uint32_t*>(bits);
            unsigned long long hash=14695981039346656037ULL;
            for(int row=t;row<b;++row)for(int col=l;col<r;++col){
                hash^=pixels[row*w+col]&0xffffff;hash*=1099511628211ULL;
            }
            valid=hash==expected;
        }
        if(old&&old!=HGDI_ERROR)SelectObject(mem,old);
    }
    if(dib)DeleteObject(dib);if(mem)DeleteDC(mem);ReleaseDC(nullptr,screen);
    POINT pt={rect.left+x,rect.top+y};RECT fresh{};
    if(!valid||!stripReady(window)||!GetWindowRect(window,&fresh)||!EqualRect(&rect,&fresh)||
       !ScreenToClient(window,&pt))return false;
    x=pt.x;y=pt.y;return true;
}

// ---- posted input (opt-in) -----------------------------------------------------------------------
static void input(FILE* f,unsigned long long id,const char* arg){
    const char* p=arg;HWND window=nullptr;
    if(!parseHandle(p,window)){controlError(f,"ui_input_expects_window");return;}
    char kind[8]={0};int a=0,b=0,used=0;
    if(!strncmp(p,"strip:",6)){
        unsigned pid=0;int w=0,h=0,l=0,t=0,r=0,bottom=0;unsigned long long digest=0;
        if(sscanf_s(p,"strip:%u:%d:%d:%d:%d:%d:%d:%d:%d:%llx:enable=1%n",
            &pid,&w,&h,&l,&t,&r,&bottom,&a,&b,&digest,&used)!=10||p[used]||
            !stripStillMatches(window,pid,w,h,l,t,r,bottom,digest,a,b)){
            fputs("\"ok\":false,\"posted\":false,\"write_attempted\":false,\"error\":\"channel_strip_changed_or_window_not_ready\"}",f);return;
        }
        strcpy_s(kind,"click");
    }else if(sscanf_s(p,"%7[a-z]:%d:%d:enable=1%n",kind,(unsigned)sizeof(kind),&a,&b,&used)!=3||p[used]){controlError(f,"ui_input_requires_kind_a_b_and_explicit_enable_1");return;}
    if(!ownProcess(window)||!IsWindowVisible(window)){controlError(f,"input_target_must_be_a_visible_window_of_this_process");return;}
    HWND target=window;POINT pt={a,b};
    if(!strcmp(kind,"click")){
        RECT cr={};GetClientRect(window,&cr);if(a<0||b<0||a>=cr.right||b>=cr.bottom){controlError(f,"click_outside_client_area");return;}
        for(int depth=0;depth<16;++depth){HWND child=ChildWindowFromPointEx(target,pt,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT);if(!child||child==target)break;MapWindowPoints(target,child,&pt,1);target=child;}
        if(!strncmp(p,"strip:",6)&&(!stripReady(window)||!stripReady(target)||GetAncestor(target,GA_ROOT)!=window)){
            fputs("\"ok\":false,\"posted\":false,\"write_attempted\":false,\"error\":\"channel_strip_window_changed\"}",f);return;
        }
        journal("input_click_before",id,window,target,"posted WM_LBUTTONDOWN/UP");
        const LPARAM l=MAKELPARAM(pt.x,pt.y);
        const bool ok=PostMessageW(target,WM_MOUSEMOVE,0,l)&&PostMessageW(target,WM_LBUTTONDOWN,MK_LBUTTON,l)&&PostMessageW(target,WM_LBUTTONUP,0,l);
        fprintf(f,"\"ok\":%s,\"kind\":\"click\",\"target\":\"%llx\",\"target_point\":[%ld,%ld],\"posted\":%s,\"effect_verified\":false}",ok?"true":"false",(unsigned long long)(uintptr_t)target,pt.x,pt.y,ok?"true":"false");return;
    }
    if(!strcmp(kind,"key")){
        if(a<=0||a>0xfe){controlError(f,"virtual_key_out_of_range");return;}
        journal("input_key_before",id,window,target,"posted WM_KEYDOWN/UP");
        const UINT scan=MapVirtualKeyW((UINT)a,MAPVK_VK_TO_VSC);
        const bool ok=PostMessageW(target,WM_KEYDOWN,(WPARAM)a,1|(scan<<16))&&PostMessageW(target,WM_KEYUP,(WPARAM)a,1|(scan<<16)|(1u<<30)|(1u<<31));
        fprintf(f,"\"ok\":%s,\"kind\":\"key\",\"vk\":%d,\"posted\":%s,\"effect_verified\":false}",ok?"true":"false",a,ok?"true":"false");return;
    }
    if(!strcmp(kind,"char")){
        if(a<=0||a>0xffff){controlError(f,"code_unit_out_of_range");return;}
        journal("input_char_before",id,window,target,"posted WM_CHAR");
        const bool ok=PostMessageW(target,WM_CHAR,(WPARAM)a,1)!=FALSE;
        fprintf(f,"\"ok\":%s,\"kind\":\"char\",\"posted\":%s,\"effect_verified\":false}",ok?"true":"false",ok?"true":"false");return;
    }
    controlError(f,"unknown_input_kind");
}

// ---- activation (deploy 17) ----------------------------------------------------------------------
// Measured live on deploy 16: with a MixConsole or plug-in editor last active inside Cubase, the Project
// window is not the command recipient and Project/Remove Selected Tracks is refused. SetActiveWindow on the
// host UI thread changes Cubase's own active window; while Cubase is not the foreground application Windows
// does not bring it forward. The reply says whether Cubase was foreground (then z-order may change).
static void activate(FILE* f,unsigned long long id,const char* arg){
    const char* p=arg;HWND window=nullptr;
    if(!parseHandle(p,window)||*p){controlError(f,"ui_activate_expects_one_window_handle");return;}
    if(!ownTopLevel(window)||!IsWindowVisible(window)||!IsWindowEnabled(window)){controlError(f,"window_is_not_a_visible_enabled_top_level_window_of_this_process");return;}
    if(GetWindowThreadProcessId(window,nullptr)!=GetCurrentThreadId()){controlError(f,"window_not_on_host_ui_thread");return;}
    HWND before=GetActiveWindow();HWND fg=GetForegroundWindow();DWORD fgPid=0;if(fg)GetWindowThreadProcessId(fg,&fgPid);
    journal("activate_before",id,window,before,"SetActiveWindow");
    HWND previous=SetActiveWindow(window);HWND after=GetActiveWindow();
    fprintf(f,"\"ok\":%s,\"active_before\":\"%llx\",\"previous_returned\":\"%llx\",\"active_after\":\"%llx\",\"cubase_was_foreground\":%s,\"foreground_changed_by_call\":%s,\"effect_verified\":%s}",
        after==window?"true":"false",(unsigned long long)(uintptr_t)before,(unsigned long long)(uintptr_t)previous,(unsigned long long)(uintptr_t)after,
        fgPid==GetCurrentProcessId()?"true":"false",GetForegroundWindow()!=fg?"true":"false",after==window?"true":"false");
}
static void activeWindow(FILE* f){
    HWND a=GetActiveWindow();fprintf(f,"\"ok\":true,\"read_only\":true,\"active_window\":\"%llx\"}",(unsigned long long)(uintptr_t)a);
}

// ---- deferred UI-thread command -------------------------------------------------------------------
// The generic `dispatch_command` refuses lifecycle commands by name and runs the rest on a worker thread.
// These few run on the UI thread, from the host's OWN message loop (a posted message to a bridge-owned
// message-only window), never inside a mailbox handler: a save prompt they raise is then an ordinary modal
// loop the bridge keeps answering through. The list is closed and compiled in.
static bool deferredAllowed(const char* category,const char* command){
    static const char* const exact[]={"File|Close","File|Quit","AddTrack|Chord","AddTrack|Tempo","AddTrack|Signature",
        "AddTrack|VCA Fader","AddTrack|Sampler","AddTrack|Marker","AddTrack|Arranger","AddTrack|Ruler",
        "Devices|Mixer","Devices|MixConsole Lower Zone","Devices|VST Instruments"};
    char pair[330];_snprintf_s(pair,sizeof(pair),_TRUNCATE,"%s|%s",category,command);
    for(const char* e:exact)if(!strcmp(pair,e))return true;
    return !strcmp(category,"Window Zones");
}
static LRESULT CALLBACK commandProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==commandMessage&&deferred.state==1){
        deferred.state=2;deferred.startedAt=GetTickCount();
        using Lookup=Result(*)(void*,const unsigned char*,void**);using Command=Result(*)(void*,const char*,const char*);
        BridgeUnknown* service=nullptr;
        if(liveBroker&&slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service))==OK&&service){
            logEvent("ui.deferred_command_begin",0);
            deferred.result=(int)slot<Command>(service,7)(service,deferred.category,deferred.command);
            service->release();logEvent("ui.deferred_command_returned",deferred.result);
        }else deferred.result=-1;
        deferred.returnedAt=GetTickCount();deferred.state=3;return 0;
    }
    return DefWindowProcW(h,m,w,l);
}
static bool ensureCommandWindow(){
    if(commandWindow&&IsWindow(commandWindow))return true;
    HMODULE self=nullptr;GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)&commandProc,&self);
    WNDCLASSEXW wc={};wc.cbSize=sizeof(wc);wc.lpfnWndProc=commandProc;wc.hInstance=self;wc.lpszClassName=L"CodexMultiBridgeUiCommand";
    RegisterClassExW(&wc);
    commandWindow=CreateWindowExW(0,wc.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,self,nullptr);
    return commandWindow!=nullptr;
}
static void command(FILE* f,unsigned long long id,const char* payload){
    char category[128]={},cmd[192]={};
    if(!parseCommandPayload(payload,category,sizeof(category),cmd,sizeof(cmd))){controlError(f,"invalid_command_payload");return;}
    if(!deferredAllowed(category,cmd)){controlError(f,"command_not_in_ui_thread_list_use_dispatch_command");return;}
    if(bridgeBusy){controlError(f,"main_lane_busy_retry_after_it_answers");return;}
    if(deferred.state==1||deferred.state==2){controlError(f,"a_deferred_command_is_still_running");return;}
    using Lookup=Result(*)(void*,const unsigned char*,void**);using State=Result(*)(void*,const char*,const char*);
    BridgeUnknown* service=nullptr;
    if(!liveBroker||slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service))!=OK||!service){if(service)service->release();controlError(f,"command_service_unavailable");return;}
    const Result before=slot<State>(service,8)(service,category,cmd);service->release();
    if(before!=0){fprintf(f,"\"ok\":false,\"error\":\"command_not_enabled\",\"raw_state_before\":%d,\"queued\":false}",(int)before);return;}
    if(!ensureCommandWindow()){controlError(f,"ui_command_window_unavailable");return;}
    deferred={};memcpy(deferred.category,category,strlen(category)+1);memcpy(deferred.command,cmd,strlen(cmd)+1);
    deferred.request=id;deferred.state=1;deferred.queuedAt=GetTickCount();deferred.stateBefore=(int)before;
    journal("command_queued",id,commandWindow,nullptr,payload);
    if(!PostMessageW(commandWindow,commandMessage,0,0)){deferred.state=4;controlError(f,"post_failed_nothing_queued");return;}
    fputs("\"ok\":true,\"queued\":true,\"runs_on\":\"host_ui_thread_message_loop\",\"category\":",f);jsonString(f,category);
    fputs(",\"command\":",f);jsonString(f,cmd);
    fputs(",\"effect_verified\":false,\"confirmation_required\":\"ui_status (command state) and an independent read\"}",f);
}
static void status(FILE* f){
    const DWORD now=GetTickCount();
    fprintf(f,"\"ok\":true,\"read_only\":true,\"main_lane_busy\":%s,\"main_lane_busy_ms\":%lu,\"main_lane_last_request\":%llu,\"worker_dispatch_pending\":%s,",
        bridgeBusy?"true":"false",bridgeBusy?(unsigned long)(now-bridgeBusySince):0ul,lastRequest,pendingDispatchBusy()?"true":"false");
    static const char* const names[]={"none","queued","running","returned","refused"};
    fprintf(f,"\"deferred_command\":{\"request\":%llu,\"state\":\"%s\",\"category\":",deferred.request,names[deferred.state<0||deferred.state>4?0:deferred.state]);
    jsonString(f,deferred.category);fputs(",\"command\":",f);jsonString(f,deferred.command);
    fprintf(f,",\"running_ms\":%lu,\"result\":%d}}",deferred.state==2?(unsigned long)(now-deferred.startedAt):0ul,deferred.result);
}

static void route(FILE* f,unsigned long long id,const char* op){
    if(!strcmp(op,"ui_status")){status(f);return;}
    if(!strcmp(op,"ui_windows")){windows(f,nullptr);return;}
    if(!strncmp(op,"ui_windows:",11)){windows(f,op+11);return;}
    if(!strncmp(op,"ui_press:",9)){press(f,id,op+9);return;}
    if(!strncmp(op,"ui_set_text:",12)){setText(f,id,op+12);return;}
    if(!strncmp(op,"ui_close:",9)){closeWindow(f,id,op+9);return;}
    if(!strncmp(op,"ui_capture:",11)){capture(f,op+11);return;}
    if(!strncmp(op,"ui_input:",9)){input(f,id,op+9);return;}
    if(!strncmp(op,"ui_command:",11)){command(f,id,op+11);return;}
    if(!strncmp(op,"ui_activate:",12)){activate(f,id,op+12);return;}
    if(!strcmp(op,"ui_active_window")){activeWindow(f);return;}
    controlError(f,"unknown_ui_operation");
}

// Main-lane entry: the same handlers, for callers that are not blocked.
static void mainLane(FILE* f,unsigned long long id,const char* op){route(f,id,op);}

// Build 39 (P2): the UI lane honours the host-fault taint like writeSnapshot (defined in bridge-transaction.inc, later
// in this translation unit). ui_status/ui_windows/ui_capture/ui_active_window stay available; press/input/command/
// set_text/close/activate are refused until Cubase restarts.
// UI lane: bridge-ui-request.txt -> bridge-ui-response.json, served every tick, busy or not.
static void laneTick(){
    if(laneActive||GetCurrentThreadId()!=bridgeThread)return;
    wchar_t input[1024],output[1024],temp[1024];
    swprintf_s(input,L"%lsbridge-ui-request.txt",bridgeDir);
    FILE* req=nullptr;_wfopen_s(&req,input,L"rb");if(!req)return;
    char buffer[8300]={0};size_t n=fread(buffer,1,sizeof(buffer)-1,req);fclose(req);buffer[n]=0;
    unsigned long long id=0;char op[8200]={0};int used=0;
    if(sscanf_s(buffer,"%llu %8199s%n",&id,op,(unsigned)sizeof(op),&used)!=2||!id||id<=lastUiRequest)return;
    // Build 46: a request longer than the lane buffer used to be cut at 8199 bytes and served as the shorter text.
    // It is refused by name now (the file was larger than the read, or text follows the parsed token).
    bool tooLong=n>=sizeof(buffer)-1||(used>0&&buffer[used]&&!isspace((unsigned char)buffer[used]));
    for(int k=used;!tooLong&&k>0&&buffer[k];++k)if(!isspace((unsigned char)buffer[k]))tooLong=true;
    if(strncmp(op,"ui_",3)){lastUiRequest=id;return;}
    laneActive=true;struct Guard{~Guard(){laneActive=false;}}guard;
    lastUiRequest=id;
    swprintf_s(output,L"%lsbridge-ui-response.json",bridgeDir);swprintf_s(temp,L"%lsbridge-ui-response.tmp",bridgeDir);
    FILE* out=nullptr;_wfopen_s(&out,temp,L"wb");if(!out)return;
    fprintf(out,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,\"lane\":\"ui\",",id,GetCurrentProcessId(),GetCurrentThreadId());
    if(tooLong)fputs("\"ok\":false,\"error\":\"ui_request_too_long_refused_not_truncated\",\"ui_request_limit_bytes\":8199}",out);
    else if(uiTaintGate()&&uiTaintGate()(out,op)){}
    else try{route(out,id,op);}catch(...){fputs("\"ok\":false,\"error\":\"ui_handler_exception\"}",out);}
    const bool good=!ferror(out);fclose(out);
    if(!good||!MoveFileExW(temp,output,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))logEvent("ui.lane_publish_failed",(int)GetLastError());
}

} // namespace p2_ui
