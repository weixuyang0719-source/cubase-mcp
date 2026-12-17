// Patch Desk. Load one instrument in a private process, never inside the DAW.
// Windows x64 / Steinberg VST3 SDK. No ASIO, MIDI device, network or host IPC.
// The client provides a new working directory for each invocation. The only
// ongoing interaction is requesting immutable snapshots in that directory.
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/common/memorystream.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "panel127.hpp"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

#ifdef PATCH_DESK_PREVIEW
#include "preview127.hpp"
#endif

namespace {
using std::string;
namespace fs = std::filesystem;

const auto working=fs::current_path();
fs::path fileAt(const string& name){return working/fs::u8path(name);}
bool token(const string& s) {
    return s.size()==32 && s.find_first_not_of("0123456789abcdef")==string::npos;
}

bool bytes(const string& file, const char* p, std::streamsize n) {
    std::ofstream f(fileAt(file),std::ios::binary|std::ios::trunc);
    if(!f)return false;
    if(n > 0) f.write(p,n);
    f.close();
    return f.good();
}

bool mark(const string& file, const string& text) {
    const auto tmp=file+".tmp";
    return bytes(tmp,text.data(),static_cast<std::streamsize>(text.size())) &&
           MoveFileExW(fileAt(tmp).c_str(),fileAt(file).c_str(),MOVEFILE_WRITE_THROUGH)!=0;
}

struct Parameters final : IComponentHandler {
    DECLARE_FUNKNOWN_METHODS
public:
    Parameters(){FUNKNOWN_CTOR}
    tresult PLUGIN_API beginEdit(ParamID) override {return kResultOk;}
    tresult PLUGIN_API endEdit(ParamID) override {return kResultOk;}
    tresult PLUGIN_API performEdit(ParamID id,ParamValue value) override {
        std::lock_guard<std::mutex> lock(mutex);
        pending[id]=value;
        return kResultOk;
    }
    tresult PLUGIN_API restartComponent(int32 flags) override {
        std::lock_guard<std::mutex> lock(mutex);
        notifications|=flags;
        return kResultOk;
    }
    // Hosts without a running audio device can flush a controller edit at a
    // zero-length block. Never restore the old controller over a live edit.
    int flush(IComponent* c) {
        std::map<ParamID,ParamValue> batch;
        {
            std::lock_guard<std::mutex> lock(mutex);
            batch.swap(pending);
        }
        if(batch.empty())return 0;
        ParameterChanges changes(static_cast<int32>(batch.size()));
        for(auto &entry:batch) {
            int32 index=0;
            auto* q=changes.addParameterData(entry.first,index);
            if(!q||q->addPoint(0,entry.second,index)!=kResultOk) {++notFlushed;return -1;}
        }
        if(synth_panel127::flush(c,&changes)){++notFlushed;return -1;}
        return static_cast<int>(batch.size());
    }
    int notFlushed{};
    int flags(){
        std::lock_guard<std::mutex> lock(mutex);
        return notifications;
    }
private:
    std::mutex mutex;
    std::map<ParamID,ParamValue> pending;
    int32 notifications{};
};
IMPLEMENT_FUNKNOWN_METHODS(Parameters,IComponentHandler,IComponentHandler::iid)

struct Frame final : IPlugFrame {
    DECLARE_FUNKNOWN_METHODS
public:
    Frame(){FUNKNOWN_CTOR}
    HWND window{};
    IPlugView* editor{};
    bool sizing=false;
    tresult PLUGIN_API resizeView(IPlugView* v,ViewRect* r) override {
        if(!window||v!=editor||!r||r->getWidth()<=0||r->getHeight()<=0)return kInvalidArgument;
        if(sizing)return kResultFalse;
        RECT rect={0,0,r->getWidth(),r->getHeight()};
        if(!AdjustWindowRect(&rect,GetWindowLongW(window,GWL_STYLE),FALSE))return kResultFalse;
        sizing=true;
        const bool ok=SetWindowPos(window,nullptr,0,0,rect.right-rect.left,rect.bottom-rect.top,
                          SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=0;
        ViewRect old{};
        tresult rc=ok?kResultOk:kResultFalse;
        if(ok&&(v->getSize(&old)!=kResultOk||old.getWidth()!=r->getWidth()||old.getHeight()!=r->getHeight()))
            rc=v->onSize(r);
        sizing=false;
        return rc;
    }
};
IMPLEMENT_FUNKNOWN_METHODS(Frame,IPlugFrame,IPlugFrame::iid)

int loadState(IComponent* c,IEditController* ctrl,int& linked) {
    std::ifstream file(fileAt("input.comp"),std::ios::binary);
    if(!file)return 31;
    std::vector<char> data((std::istreambuf_iterator<char>(file)),{});
    if(file.bad()||data.empty())return 31;
    MemoryStream body(data.data(),data.size());
    if(c->setState(&body)!=kResultOk)return 32;
    body.seek(0,0,nullptr);
    linked=ctrl->setComponentState(&body);
    if(fs::exists(fileAt("input.cont"))) {
        std::ifstream ui(fileAt("input.cont"),std::ios::binary);
        if(!ui)return 33;
        std::vector<char> buf((std::istreambuf_iterator<char>(ui)),{});
        if(ui.bad())return 33;
        if(!buf.empty()){
            MemoryStream state(buf.data(),buf.size());
            if(ctrl->setState(&state)!=kResultOk)return 34;
        }
    }
    return 0;
}

// A small commit marker publishes all files from a capture, or none of them.
// A rejected request can be repeated with a fresh name after the user edits.
int take(IComponent* c,IEditController* ctrl,Parameters* params,const string& base,int linked) {
    params->flush(c);
    MemoryStream body,ui;
    if(c->getState(&body)!=kResultOk||body.getSize()<=0)return 40;
    if(!bytes(base+".comp",body.getData(),body.getSize()))return 41;
    const auto uiResult=ctrl->getState(&ui);
    const auto uiBytes=uiResult==kResultOk?ui.getSize():0;
    if(uiBytes>0 && !bytes(base+".cont",ui.getData(),uiBytes))return 42;
    const auto meta=std::to_string(body.getSize())+" "+std::to_string(uiBytes)+" "+
                    std::to_string(linked)+" "+std::to_string(uiResult)+" "+
                    std::to_string(params->notFlushed)+" "+std::to_string(params->flags());
    return mark(base+".ok",meta)?0:43;
}

static bool closing=false;
LRESULT CALLBACK windowProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if(msg==WM_CLOSE) { closing=true;return 0; }
    return DefWindowProcW(hwnd,msg,w,l);
}

void checkCapture(IComponent* c,IEditController* ctrl,Parameters* params,int linked){
    // No paths are parsed from files. A request carries only a random hex token.
    WIN32_FIND_DATAW d{};
    auto h=FindFirstFileW(fileAt("*.capture").c_str(),&d);
    if(h==INVALID_HANDLE_VALUE)return;
    do {
        std::wstring wide(d.cFileName);
        if(wide.size()!=40||wide.substr(32)!=L".capture"||
           wide.find_first_not_of(L"0123456789abcdef")!=32)continue;
        const string key(wide.begin(),wide.begin()+32);
        if(!MoveFileW(fileAt(key+".capture").c_str(),fileAt(key+".started").c_str()))continue;
        const auto code=take(c,ctrl,params,key,linked);
        if(code)mark(key+".error",std::to_string(code));
        break;
    }while(FindNextFileW(h,&d));
    FindClose(h);
}

int edit(IComponent* c,IEditController* ctrl,Parameters* params,const string& title,int linked) {
    auto view=owned(ctrl->createView(ViewType::kEditor));
    if(!view||view->isPlatformTypeSupported(kPlatformTypeHWND)!=kResultTrue)return 35;
    auto frame=owned(new Frame);
    const auto id=GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpszClassName=L"PatchDeskFrame";wc.hInstance=id;
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW);wc.lpfnWndProc=windowProc;
    if(!RegisterClassW(&wc))return 36;
    std::wstring label(title.begin(),title.end());
    auto hwnd=CreateWindowExW(0,wc.lpszClassName,label.c_str(),
       WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN,
       CW_USEDEFAULT,CW_USEDEFAULT,900,700,nullptr,nullptr,id,nullptr);
    if(!hwnd)return 37;
    frame->editor=view;frame->window=hwnd;
    view->setFrame(frame);
    ViewRect rect(0,0,980,710);
    view->getSize(&rect);frame->resizeView(view,&rect);
    int result=38;
    if(view->attached(hwnd,kPlatformTypeHWND)==kResultOk) {
        result=take(c,ctrl,params,"initial",linked);
        if(!result){
            ShowWindow(hwnd,SW_SHOWNOACTIVATE);
            if(!IsWindowVisible(hwnd))ShowWindow(hwnd,SW_SHOWNOACTIVATE);
            UpdateWindow(hwnd);
            const auto timer=SetTimer(hwnd,1,125,nullptr);
            MSG msg{};
            if(!timer||!mark("ready",std::to_string(GetCurrentProcessId()))) result=39;
            while(!result&&!closing&&GetMessageW(&msg,nullptr,0,0)>0){
                if(msg.hwnd==hwnd && msg.message==WM_TIMER && msg.wParam==timer){
                    checkCapture(c,ctrl,params,linked);
                    continue;
                }
                TranslateMessage(&msg);DispatchMessageW(&msg);
            }
            if(timer) KillTimer(hwnd,timer);
            if(!result)result=take(c,ctrl,params,"final",linked);
        }
        view->removed();
    }
    view->setFrame(nullptr);
    frame->window=nullptr;frame->editor=nullptr;
    view=nullptr;
    DestroyWindow(hwnd);UnregisterClassW(wc.lpszClassName,id);
    return result;
}

#ifdef PATCH_DESK_PREVIEW
// Phase Plant 2.3 hands asynchronously loaded tables back to this worker's
// STA through its own windows. Sleeping or padding the MIDI does not run
// these callbacks. Do not advance the processor or dispatch during process().
static int preparePhasePreview() {
    constexpr ULONGLONG minimumMs=260, quietMs=100, maximumMs=1500;
    const auto start=GetTickCount64();
    const auto stop=start+maximumMs;
    auto last=start;
    unsigned dispatched=0;
    bool budget=false;
    for (;;) {
        MSG event{};
        while(GetTickCount64()<stop && PeekMessageW(&event,nullptr,0,0,PM_REMOVE)) {
            if(event.message==WM_QUIT) {
                PostQuitMessage(static_cast<int>(event.wParam));
                return 87;
            }
            TranslateMessage(&event);
            DispatchMessageW(&event);
            if(event.message!=WM_TIMER && event.message!=WM_PAINT) {
                last=GetTickCount64();
                ++dispatched;
            }
        }
        const auto now=GetTickCount64();
        if(now>=stop) {budget=true;break;}
        // No readiness flag exists here. Wait for activity and a quiet
        // interval, without relying on any private message ID or window name.
        const auto goal=dispatched?
            std::min(stop,std::max(start+minimumMs,last+quietMs)):stop;
        if(now>=goal) break;
        const auto result=MsgWaitForMultipleObjectsEx(0,nullptr,
            static_cast<DWORD>(goal-now),QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(result==WAIT_FAILED) return 87;
    }
    // Diagnostic only. An idle queue does not certify that a layer sounds.
    std::ofstream(fileAt("phase-preview.tsv"))<<(GetTickCount64()-start)
        <<' '<<dispatched<<' '<<int(budget)<<'\n';
    return 0;
}
#endif

int run(IComponent* c,IEditController* ctl,const string& tag,const string& command,const string& cid) {
    auto handler=owned(new Parameters);
    ctl->setComponentHandler(handler);
    int linked=0;
    int code=0;
    if(command=="init"){
        MemoryStream body;
        if(c->getState(&body)!=kResultOk||body.getSize()<=0)code=31;
        else{
            body.seek(0,0,nullptr);
            linked=ctl->setComponentState(&body);
        }
    }else code=loadState(c,ctl,linked);
    if(!code){
        if(command=="view")code=edit(c,ctl,handler,tag,linked);
        else if(command=="panel" || command=="panel_write" || command=="check_panel"){
            const bool write=command=="panel_write";
            if(!(code=panel127(c,ctl,working,write))&&(write||command=="check_panel"))
                code=take(c,ctl,handler,"final",linked);
        }
        else if(command=="check"||command=="init")code=take(c,ctl,handler,"final",linked);
#ifdef PATCH_DESK_PREVIEW
        else if(command=="render"){
            if(cid=="EEB4229B003247D2007429F2006DAB52") code=preparePhasePreview();
            if(!code) code=preview127(c,ctl,working);
        }
#endif
        else code=30;
    }
    ctl->setComponentHandler(nullptr);
    return code;
}

int entry(const string& path,const string& cid,const string& session,const string& command) {
    std::string error;
    auto app=owned(new HostApplication);
    auto module=VST3::Hosting::Module::create(path,error);
    if(!module)return 2;
    auto& factory=module->getFactory();
    for(const auto& item:factory.classInfos()) {
        if(item.category()!=kVstAudioEffectClass||item.ID().toString()!=cid)continue;
        if(!mark("plugin",cid+"\n"+item.name()+"\n"+item.version()+"\n"))return 6;
        const auto label="Patch Desk "+session.substr(0,10)+" - "+item.name()+" - Close to save copy";
        auto comp=factory.createInstance<IComponent>(item.ID());
        if(!comp||comp->initialize(app)!=kResultOk)return 3;
        int code=4;
        {
            FUnknownPtr<IEditController> shared(comp);
            if(shared)code=run(comp,shared,label,command,cid);
            else {
                TUID ctlId{};
                if(comp->getControllerClassId(ctlId)==kResultOk){
                    auto ctl=factory.createInstance<IEditController>(VST3::UID::fromTUID(ctlId));
                    if(ctl && ctl->initialize(app)==kResultOk) {
                        {
                            FUnknownPtr<IConnectionPoint> a(comp);
                            FUnknownPtr<IConnectionPoint> b(ctl);
                            const bool sent=a&&b&&a->connect(b)==kResultOk;
                            const bool received=a&&b&&b->connect(a)==kResultOk;
                            code=run(comp,ctl,label,command,cid);
                            if(received)b->disconnect(a);
                            if(sent)a->disconnect(b);
                        }
                        ctl->terminate();
                    }
                }
            }
        }
        comp->terminate();
        return code;
    }
    return 5;
}
string asUtf8(const wchar_t* value) {
    int n=WideCharToMultiByte(CP_UTF8,0,value,-1,nullptr,0,nullptr,nullptr);
    if(n<1)return {};
    string data(n,'\0');
    WideCharToMultiByte(CP_UTF8,0,value,-1,data.data(),n,nullptr,nullptr);
    data.pop_back();return data;
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    if(argc!=5)return 1;
    const auto session=asUtf8(argv[3]);
    if(!token(session))return 1;
    const auto lease=CreateFileW(fileAt("running").c_str(),GENERIC_READ|GENERIC_WRITE,
                              FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,CREATE_NEW,
                              FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    if(lease==INVALID_HANDLE_VALUE)return 1;
    if(!mark("started",std::to_string(GetCurrentProcessId()))){CloseHandle(lease);return 45;}
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    SetProcessDPIAware();
    auto init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int code=1;
    try {code=entry(asUtf8(argv[1]),asUtf8(argv[2]),session,asUtf8(argv[4]));}
    catch (...) {code=44;}
    if(SUCCEEDED(init))CoUninitialize();
    if(!mark("exit",std::to_string(code))&&!code)code=45;
    CloseHandle(lease);
    return code;
}
