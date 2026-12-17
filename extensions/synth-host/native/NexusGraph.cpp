// NEXUS view and VST handlers for a separate local plug-in instance.
// Only the plugin editor owned by this instance can receive view operations.
// No global input, keys, borrowed HWND, network, DAW or external preset path.
// All filenames are fixed in a single new transient directory.
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/common/memorystream.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "panel127.hpp"

#include <windows.h>
#include <windowsx.h>
#include "pluginterfaces/vst/ivstplugview.h"
#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <shlobj.h>
#include <utility>
#include <limits>
#include <objbase.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;
namespace fs = std::filesystem;

namespace {

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
struct Parameters final : IComponentHandler {
    DECLARE_FUNKNOWN_METHODS
public:
    Parameters() { FUNKNOWN_CTOR }
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue value) override {
        std::lock_guard<std::mutex> lock(mutex);
        pending[id] = value;
        return kResultOk;
    }
    tresult PLUGIN_API restartComponent(int32 flags) override {
        std::lock_guard<std::mutex> lock(mutex);
        notifications |= flags;
        return kResultOk;
    }
    int flush(IComponent* c) {
        std::map<ParamID, ParamValue> batch;
        {
            std::lock_guard<std::mutex> lock(mutex);
            batch.swap(pending);
        }
        if (batch.empty()) return 0;
        ParameterChanges changes(static_cast<int32>(batch.size()));
        for (auto& entry : batch) {
            int32 idx = 0;
            auto* q = changes.addParameterData(entry.first, idx);
            if (!q || q->addPoint(0, entry.second, idx) != kResultOk) {
                ++notFlushed;
                return -1;
            }
        }
        if (synth_panel127::flush(c, &changes)) {
            ++notFlushed;
            return -1;
        }
        return static_cast<int>(batch.size());
    }
    int notFlushed{};
    int32 notifications{};
private:
    std::mutex mutex;
    std::map<ParamID, ParamValue> pending;
};
IMPLEMENT_FUNKNOWN_METHODS(Parameters, IComponentHandler, IComponentHandler::iid)

struct Frame final : IPlugFrame {
    DECLARE_FUNKNOWN_METHODS
public:
    Frame() { FUNKNOWN_CTOR }
    HWND window{};
    IPlugView* editor{};
    DWORD style{};
    DWORD exStyle{};
    bool sizing = false;
    tresult PLUGIN_API resizeView(IPlugView* v, ViewRect* r) override {
        if (!window || v != editor || !r || r->getWidth() <= 0 || r->getHeight() <= 0)
            return kInvalidArgument;
        if (sizing) return kResultFalse;
        sizing = true;
        RECT adj{ 0, 0, r->getWidth(), r->getHeight() };
        AdjustWindowRectEx(&adj, style, FALSE, exStyle);
        BOOL ok = SetWindowPos(window, nullptr, 0, 0, adj.right - adj.left, adj.bottom - adj.top,
                               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        ViewRect old{};
        tresult rc = ok ? kResultOk : kResultFalse;
        if (ok && (v->getSize(&old) != kResultOk || old.getWidth() != r->getWidth() || old.getHeight() != r->getHeight())) {
            rc = v->onSize(r);
        }
        sizing = false;
        return rc;
    }
};
IMPLEMENT_FUNKNOWN_METHODS(Frame, IPlugFrame, IPlugFrame::iid)

void pumpMessages(DWORD ms) {
    const ULONGLONG stop = GetTickCount64() + ms;
    for (;;) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_MOUSELEAVE || msg.message == WM_NCMOUSELEAVE) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= stop) break;
        DWORD wait = static_cast<DWORD>(std::min<ULONGLONG>(stop - now, 15));
        MsgWaitForMultipleObjects(0, nullptr, FALSE, wait, QS_ALLINPUT);
    }
}

HWND deepestChildAt(HWND root, POINT screenPt, POINT& clientPtOut) {
    HWND cur = root;
    for (int depth = 0; depth < 16; ++depth) {
        POINT pt = screenPt;
        if (!ScreenToClient(cur, &pt)) break;
        HWND child = ChildWindowFromPointEx(cur, pt, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
        if (!child || child == cur) {
            clientPtOut = pt;
            return cur;
        }
        cur = child;
    }
    POINT pt = screenPt;
    ScreenToClient(cur, &pt);
    clientPtOut = pt;
    return cur;
}
bool loadCompFile(IComponent* c, IEditController* ctl, const fs::path& p, int& linked) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::vector<char> data((std::istreambuf_iterator<char>(f)), {});
    if (data.empty()) return false;
    MemoryStream s(data.data(), data.size());
    if (c->setState(&s) != kResultOk) return false;
    s.seek(0, 0, nullptr);
    linked = ctl ? static_cast<int>(ctl->setComponentState(&s)) : 0;
    return !linked;
}

bool saveCompFile(IComponent* c, Parameters* params, const fs::path& p, size_t& outSize) {
    if (params->flush(c)<0 || params->notFlushed) return false;
    MemoryStream body;
    if (c->getState(&body) != kResultOk || body.getSize() <= 0) return false;
    outSize = static_cast<size_t>(body.getSize());
    fs::path tmp = p;
    tmp += L".tmp";
    if(fs::exists(p) || fs::exists(tmp))return false;
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(body.getData(), body.getSize());
    f.close();
    if (!f.good()) return false;
    return MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_WRITE_THROUGH) != 0;
}

LRESULT CALLBACK hostWndProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, w, l);
}
void replyOk(const std::string& extraJson = "") {
    std::cout << "{\"ok\":true" << (extraJson.empty() ? "" : ("," + extraJson)) << "}\n" << std::flush;
}

void replyErr(const std::string& msg) {
    std::cout << "{\"ok\":false,\"error\":\"" << jsonEscape(msg) << "\"}\n" << std::flush;
}


// The parent never supplies a window identifier. Every pointer operation starts
// from this one owned view. A dialog is a reason to stop, never a target.
bool ownWindow(HWND hwnd) {
    DWORD who = 0;
    auto thread = GetWindowThreadProcessId(hwnd,&who);
    return !!thread && who == GetCurrentProcessId();
}
bool otherWindow(HWND root) {
    struct Context { HWND root; bool found; } ctx{root,false};
    EnumThreadWindows(GetCurrentThreadId(),[](HWND x, LPARAM p)->BOOL {
        auto& c=*reinterpret_cast<Context*>(p);
        RECT rc{};
        if (x!=c.root && ownWindow(x) && IsWindowVisible(x) &&
            GetWindowRect(x,&rc) && rc.right>rc.left && rc.bottom>rc.top) {
            c.found=true; return FALSE;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

bool isolatedThread();
struct LocalView {
    HWND win{};
    IEditController* ctl;
    IPtr<IPlugView> v;
    IPtr<Frame> frame;
    bool attached=false;
    const HINSTANCE inst=GetModuleHandleW(nullptr);
    const std::wstring cls=L"PatchDeskNexusGraph_"+std::to_wstring(GetCurrentProcessId());
    explicit LocalView(IEditController* controller):ctl(controller),frame(owned(new Frame)) {}
    bool install() {
        WNDCLASSW wc{};
        wc.lpszClassName=cls.c_str();wc.hInstance=inst;
        wc.lpfnWndProc=hostWndProc;
        return !!RegisterClassW(&wc);
    }
    void detach() {
        if(v){
            if(attached) v->removed();
            attached=false;
            v->setFrame(nullptr);
            frame->editor=nullptr;frame->window=nullptr;
            v=nullptr;
        }
        if(win && ownWindow(win)) DestroyWindow(win);
        win=nullptr;
    }
    ~LocalView(){detach();UnregisterClassW(cls.c_str(),inst);}
    bool attach(bool first) {
        if (!first) {detach();pumpMessages(12);}
        v=owned(ctl->createView(ViewType::kEditor));
        if(!v || v->isPlatformTypeSupported(kPlatformTypeHWND)!=kResultTrue) return false;
        ViewRect size(0,0,0,0);
        if(v->getSize(&size)!=kResultOk || size.getWidth()<=0 || size.getHeight()<=0) return false;
        frame->exStyle=WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        frame->style=WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
        RECT adj{0,0,size.getWidth(),size.getHeight()};
        if (!AdjustWindowRectEx(&adj,frame->style,FALSE,frame->exStyle)) return false;
        if(!isolatedThread())return false;
        const int x=90, y=74;
        win=CreateWindowExW(frame->exStyle,cls.c_str(),L"Patch Desk NEXUS Graph",frame->style,x,y,
           adj.right-adj.left,adj.bottom-adj.top,nullptr,nullptr,inst,nullptr);
        if(!win) return false;
        frame->editor=v;frame->window=win;
        if(v->setFrame(frame)!=kResultOk || v->attached(win,kPlatformTypeHWND)!=kResultOk)return false;
        attached=true;
        if(!SetWindowPos(win,HWND_BOTTOM,x,y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW)) return false;
        UpdateWindow(win);
        pumpMessages(first?155:75);
        return ownWindow(win);
    }
    bool usable() const {
        RECT rect{};
        return attached && win && ownWindow(win) && IsWindowEnabled(win) &&
            GetWindowRect(win,&rect) && isolatedThread()
            && !otherWindow(win);
    }
    bool point(POINT pos) const {
        RECT rect{};return GetClientRect(win,&rect) && PtInRect(&rect,pos);
    }
    bool reorder(POINT start, POINT finish) {
        const int x=start.x, y=start.y, endX=finish.x, endY=finish.y;
        const int steps=16, ms=8;
        POINT p{x,y},end{endX,endY},a{},b{};
        if(!usable()||!point(p)||!point(end)||!ClientToScreen(win,&p))return false;
        HWND target=deepestChildAt(win,p,a);
        auto valid=[&](){return isolatedThread() && ownWindow(target) && IsChild(win,target);};
        if(!valid()||!ClientToScreen(win,&end)||!ScreenToClient(target,&end))return false;
        b=end;
        auto emit=[&](UINT key,WPARAM flags,POINT at,int interval) {
            if(!valid())return false;
            if(!PostMessageW(target,key,flags,MAKELPARAM(at.x,at.y)))return false;
            pumpMessages(interval);
            return valid();
        };
        POINT pre{std::max<LONG>(0,a.x-8),a.y};
        if(!emit(WM_MOUSEMOVE,0,pre,22)||!emit(WM_MOUSEMOVE,0,a,22))return false;
        bool ok=emit(WM_LBUTTONDOWN,MK_LBUTTON,a,45);
        for(int i=1;i<=steps && ok;++i){
            double frac=static_cast<double>(i)/steps;
            POINT m{LONG(std::lround(a.x+(b.x-a.x)*frac)),LONG(std::lround(a.y+(b.y-a.y)*frac))};
            ok=emit(WM_MOUSEMOVE,MK_LBUTTON,m,ms);
        }
        bool up=emit(WM_LBUTTONUP,0,b,82);
        return up && ok && usable();
    }
};


// Control IDs and bounds are the plugin's own accessibility data. The window
// never comes from a client. All COM interfaces live on one MTA worker, with
// the plug-in's STA free to serve it. No enumeration of the active desktop.

// Process-local session: editor thread is bound to this new non-input desktop.
// No changes to the user's desktop, no hardware input or foreground switch.
HDESK testingDesktop=nullptr;
struct LocalDesk {
    HDESK previous=GetThreadDesktop(GetCurrentThreadId());
    bool install(){
        GUID guid{};
        wchar_t suffix[48]{};
        if(!previous||FAILED(CoCreateGuid(&guid))||!StringFromGUID2(guid,suffix,48))return false;
        std::wstring title=std::wstring(L"NexusPatch-")+suffix;
        testingDesktop=CreateDesktopW(title.c_str(),nullptr,nullptr,0,DESKTOP_CREATEWINDOW|DESKTOP_READOBJECTS|DESKTOP_WRITEOBJECTS|DESKTOP_ENUMERATE,nullptr);
        return testingDesktop && SetThreadDesktop(testingDesktop);
    }
    ~LocalDesk(){
        if(testingDesktop) {
            SetThreadDesktop(previous);
            CloseDesktop(testingDesktop);
        }
    }
};


bool isolatedThread(){return testingDesktop && GetThreadDesktop(GetCurrentThreadId())==testingDesktop;}

namespace semantics {
using Microsoft::WRL::ComPtr;
struct Request {
    IUIAutomation* uia;
    HWND host;
    POINT origin;
    std::ostringstream rows;
    int count=0;
    std::vector<ComPtr<IUIAutomationElement>> elements;
    bool emit(IUIAutomationElement* e, int parent, int depth) {
        if (!e || depth>110 || count>100000) return false;
        int process=0;
        if (FAILED(e->get_CachedProcessId(&process)) || DWORD(process)!=GetCurrentProcessId())return false;
        int id=count++; elements.emplace_back(e);
        RECT r{};
        if (FAILED(e->get_CachedBoundingRectangle(&r)))return false;
        if(id) rows<<',';
        rows<<"{\"p\":"<<parent<<",\"x\":"<<r.left-origin.x<<",\"y\":"<<r.top-origin.y
            <<",\"w\":"<<r.right-r.left<<",\"h\":"<<r.bottom-r.top;
        for (auto& prop:fields) {
            VARIANT v{};
            if (SUCCEEDED(e->GetCachedPropertyValueEx(prop.first, TRUE,&v))) {
                const auto add=[&](){rows<<",\""<<prop.second<<"\":";};
                switch(v.vt) {
                    case VT_BSTR:
                        if(v.bstrVal && SysStringLen(v.bstrVal)) {
                            add();rows<<'"'<<jsonEscape(wideToUtf8(std::wstring(v.bstrVal,SysStringLen(v.bstrVal))))<<'"';
                        }break;
                    case VT_I4:add();rows<<v.lVal;break;
                    case VT_R8:if(std::isfinite(v.dblVal)){add();rows<<std::setprecision(17)<<v.dblVal;}break;
                    case VT_BOOL:
                        if(v.boolVal!=VARIANT_FALSE){add();rows<<"true";}
                        break;
                }
            }
            VariantClear(&v);
        }
        CONTROLTYPEID kind{};
        if(SUCCEEDED(e->get_CachedControlType(&kind)) && kind==UIA_EditControlTypeId){
            ComPtr<IUIAutomationTextPattern> text;
            ComPtr<IUIAutomationTextRange> doc;
            BSTR content=nullptr;
            if(SUCCEEDED(e->GetCurrentPatternAs(UIA_TextPatternId,IID_PPV_ARGS(&text))) && text &&
                SUCCEEDED(text->get_DocumentRange(&doc)) && doc && SUCCEEDED(doc->GetText(-1,&content)) && content) {
                rows<<",\"text\":\""<<jsonEscape(wideToUtf8(std::wstring(content,SysStringLen(content))))<<"\"";
            }
            SysFreeString(content);
        }
        rows<<'}';
        ComPtr<IUIAutomationElementArray> kids;
        if (FAILED(e->GetCachedChildren(&kids)))return false;
        if(kids){
            int n=0;if(FAILED(kids->get_Length(&n)))return false;
            for (int i=0;i<n;++i) {
                ComPtr<IUIAutomationElement> c;
                if(FAILED(kids->GetElement(i,&c))||!emit(c.Get(),id,depth+1)) return false;
            }
        }
        return true;
    }
    static constexpr std::pair<PROPERTYID,const char*> fields[]={
        {UIA_NamePropertyId, "name"},{UIA_LegacyIAccessibleStatePropertyId, "state"}, {UIA_AutomationIdPropertyId,"aid"},
        {UIA_ControlTypePropertyId,"kind"},{UIA_IsEnabledPropertyId,"enabled"},
        {UIA_IsOffscreenPropertyId,"offscreen"},
        {UIA_IsInvokePatternAvailablePropertyId,"invoke"},
        {UIA_ToggleToggleStatePropertyId,"toggle"},
        {UIA_ValueValuePropertyId,"value"},
        {UIA_RangeValueValuePropertyId,"range"},
        {UIA_RangeValueMinimumPropertyId,"min"},{UIA_RangeValueMaximumPropertyId,"max"},
        {UIA_RangeValueIsReadOnlyPropertyId,"fixed"},
        {UIA_SelectionItemIsSelectedPropertyId,"selected"},
    };
    std::string collect(){
        ComPtr<IUIAutomationCacheRequest> spec;
        ComPtr<IUIAutomationCondition> condition;
        ComPtr<IUIAutomationElement> root;
        if (FAILED(uia->CreateCacheRequest(&spec))||FAILED(uia->get_RawViewCondition(&condition))
            ||FAILED(spec->put_TreeFilter(condition.Get()))||FAILED(spec->put_TreeScope(TreeScope_Subtree))
            ||FAILED(spec->AddProperty(UIA_ProcessIdPropertyId))
            ||FAILED(spec->AddProperty(UIA_BoundingRectanglePropertyId))) return {};
        for (const auto& item:fields)if(FAILED(spec->AddProperty(item.first)))return {};
        if (!ownWindow(host)||FAILED(uia->ElementFromHandleBuildCache(host,spec.Get(),&root)))return {};
        if (!emit(root.Get(),-1,0))return {};
        return rows.str();
    }
};


struct Task {
    HWND root=nullptr;
    POINT origin{};
    std::string op;
    int index=-1;
    double value=0.;
};

struct Result {
    std::string nodes;
    HRESULT hr=E_FAIL;
    bool entered=false;
    POINT point{};
};

struct ControlWorker {
    HANDLE work=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE done=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    std::thread client;
    Task task;
    Result result;
    using Nodes=std::vector<ComPtr<IUIAutomationElement>>;

    static HRESULT dispatch(const Task& request, const Nodes& elements, Result& reply) {
        bool& entered=reply.entered;
        if (!ownWindow(request.root) || request.index<0 || size_t(request.index)>=elements.size())return E_INVALIDARG;
        auto e=elements[request.index];
        int pid=0; BOOL yes=FALSE;
        if(!e || FAILED(e->get_CurrentProcessId(&pid))||DWORD(pid)!=GetCurrentProcessId()||
            FAILED(e->get_CurrentIsEnabled(&yes))||!yes)return E_ACCESSDENIED;

        if(request.op=="handle"||request.op=="card"||request.op=="search"||request.op=="label"||request.op=="typing"||request.op=="arppreset"){
            CONTROLTYPEID kind{};
            if(FAILED(e->get_CurrentControlType(&kind)))return E_FAIL;
            BSTR id=nullptr;
            if(FAILED(e->get_CurrentAutomationId(&id))||!id)return E_FAIL;
            std::wstring aid(id,SysStringLen(id));
            SysFreeString(id);
            // The pipe accepts element indices, never HWNDs or coordinates.
            if(request.op=="handle"||request.op=="card"){
                if(aid.find(L".viewport.")==std::wstring::npos || kind!=UIA_CustomControlTypeId)return E_ACCESSDENIED;
                const bool card=request.op=="card";
                if(card){
                    if(!aid.starts_with(L"effects group") && !aid.starts_with(L"main effects."))return E_ACCESSDENIED;
                }else{
                    if(!aid.starts_with(L".") || (aid.find(L".<empty>.frame.effects group")==std::wstring::npos &&
                       aid.find(L".<empty>.frame.main effects.")==std::wstring::npos))return E_ACCESSDENIED;
                }
                RECT box{},old{};
                if(FAILED(e->get_CurrentBoundingRectangle(&box))||FAILED(e->get_CachedBoundingRectangle(&old))||
                   !EqualRect(&box,&old)||IsRectEmpty(&box))return E_FAIL;
                const long w=box.right-box.left,h=box.bottom-box.top;
                const int pos=int(request.value);
                if(pos<-1||pos>2)return E_INVALIDARG;
                long dy=card?LONG(.8*h):(pos==2?h+std::lround(.10*h):h/2+pos*std::lround(.35*h));
                reply.point={box.left-request.origin.x+w/2,box.top-request.origin.y+dy};
                return S_OK;
            }
            if(request.op=="arppreset"){
                RECT rc{},before{};
                if(kind!=UIA_ListItemControlTypeId||aid.find(L".presets.")==std::wstring::npos||
                   FAILED(e->get_CurrentBoundingRectangle(&rc))||FAILED(e->get_CachedBoundingRectangle(&before))||
                   !EqualRect(&before,&rc)||IsRectEmpty(&rc))return E_ACCESSDENIED;
                reply.point={(rc.left+rc.right)/2-request.origin.x,(rc.top+rc.bottom)/2-request.origin.y};
                return S_OK;
            }
            if(kind!=UIA_EditControlTypeId)return E_ACCESSDENIED;
            const bool label=request.op!="search";
            if(label){
                if(aid.find(L" label.macro")==std::wstring::npos || !aid.starts_with(L"macro") ||
                   aid.find(L".macros.footer.")==std::wstring::npos)return E_ACCESSDENIED;
            }else if(!aid.starts_with(L"Search.") || (aid.find(L".effects.")==std::wstring::npos &&
                     aid.find(L".samples.")==std::wstring::npos))return E_ACCESSDENIED;
            ComPtr<IUIAutomationTextPattern> p;
            ComPtr<IUIAutomationTextRange> doc;
            if(FAILED(e->GetCurrentPatternAs(UIA_TextPatternId,IID_PPV_ARGS(&p)))||!p||
                FAILED(p->get_DocumentRange(&doc))||!doc)return E_NOINTERFACE;
            if(label&&request.op=="label"){
                RECT rc{},before{};
                if(FAILED(e->get_CurrentBoundingRectangle(&rc))||FAILED(e->get_CachedBoundingRectangle(&before))||
                   !EqualRect(&before,&rc)||IsRectEmpty(&rc))return E_FAIL;
                reply.point={(rc.left+rc.right)/2-request.origin.x,(rc.top+rc.bottom)/2-request.origin.y};
                return S_OK;
            } else if(!label) {
                BSTR text=nullptr;
                HRESULT read=doc->GetText(-1,&text);
                int n=SysStringLen(text);
                SysFreeString(text);
                if(FAILED(read)||n!=0)return E_ACCESSDENIED;
            }
            ComPtr<IUIAutomationLegacyIAccessiblePattern> focused;
            DWORD state{};
            if(FAILED(e->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId,IID_PPV_ARGS(&focused)))||!focused||
               FAILED(focused->get_CurrentState(&state))||!(state&4))return E_ACCESSDENIED;
            return S_OK;
        }
        if(request.op=="invoke"){
            ComPtr<IUIAutomationInvokePattern> p;
            if(FAILED(e->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&p)))||!p)return E_NOINTERFACE;
            entered=true;return p->Invoke();
        }
        if(request.op=="toggle"){
            ComPtr<IUIAutomationTogglePattern> p;
            if(FAILED(e->GetCurrentPatternAs(UIA_TogglePatternId,IID_PPV_ARGS(&p)))||!p)return E_NOINTERFACE;
            ToggleState was;
            if(FAILED(p->get_CurrentToggleState(&was)) || (was!=ToggleState_On && was!=ToggleState_Off)
                ||(request.value!=0 && request.value!=1))return E_INVALIDARG;
            if(int(was)==int(request.value))return S_FALSE;
            entered=true;return p->Toggle();
        }

        if(request.op=="range"){
            ComPtr<IUIAutomationRangeValuePattern> p;
            if(FAILED(e->GetCurrentPatternAs(UIA_RangeValuePatternId,IID_PPV_ARGS(&p)))||!p)return E_NOINTERFACE;
            double lo=0.,hi=0.;
            BOOL fixed=TRUE;
            if(FAILED(p->get_CurrentMinimum(&lo))||FAILED(p->get_CurrentMaximum(&hi))||
                FAILED(p->get_CurrentIsReadOnly(&fixed))||fixed||
                !std::isfinite(request.value)||request.value<lo||request.value>hi)return E_INVALIDARG;
            entered=true;return p->SetValue(request.value);
        }
        return E_INVALIDARG;
    }
    void serve(){
        const auto co=SetThreadDesktop(testingDesktop)?CoInitializeEx(nullptr,COINIT_MULTITHREADED):E_FAIL;
        {
            ComPtr<IUIAutomation> uia;
            if(SUCCEEDED(co))CoCreateInstance(__uuidof(CUIAutomation),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&uia));
            Nodes elements;
            HWND origin=nullptr;
            while(WaitForSingleObject(work,INFINITE)==WAIT_OBJECT_0){
                if(task.op=="shutdown")break;
                Result reply;
                try{
                    if(task.op=="clear"){
                        elements.clear();origin=nullptr;reply.hr=S_OK;
                    } else if(uia && task.op=="list"){
                        elements.clear();origin=nullptr;
                        Request request{uia.Get(),task.root,task.origin};
                        reply.nodes=request.collect();
                        if(!reply.nodes.empty()){
                            elements.swap(request.elements);
                            origin=task.root;
                            reply.hr=S_OK;
                        }
                    } else if(uia && task.root==origin) {
                        reply.hr=dispatch(task,elements,reply);
                    }
                }catch(...){reply.hr=E_FAIL;}
                result=std::move(reply);
                SetEvent(done);
            }
        }
        if(SUCCEEDED(co))CoUninitialize();
        SetEvent(done);
    }

    void wait(){
        while(MsgWaitForMultipleObjectsEx(1,&done,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE)!=WAIT_OBJECT_0){
            MSG msg{};
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                if(msg.message==WM_MOUSELEAVE||msg.message==WM_NCMOUSELEAVE) continue;
                TranslateMessage(&msg);DispatchMessageW(&msg);
            }
        }
    }
    Result run(LocalView& view, std::string op, int k=-1, double value=0.){
        if(!work||!done||!view.usable())return {};
        if(!client.joinable())client=std::thread([this](){serve();});
        POINT origin{};
        if(!ClientToScreen(view.win,&origin))return {};
        task=Task{view.win,origin,op,k,value};
        if(!SetEvent(work))return {};
        wait();
        return std::move(result);
    }
    ~ControlWorker(){
        if(client.joinable()){
            task.op="shutdown";SetEvent(work);wait();client.join();
        }
        if(done)CloseHandle(done);
        if(work)CloseHandle(work);
    }
};
} // semantics


// A single pipe reader on the owning UI thread. Never block the plug-in on
// a full line or leave a detached worker behind on EOF, exceptions or quit.
int nextLine(std::string& buffer,std::string& line) {
    const HANDLE h=GetStdHandle(STD_INPUT_HANDLE);
    for(;;){
        auto cut=buffer.find('\n');
        if(cut!=std::string::npos){
            line=buffer.substr(0,cut);
            buffer.erase(0,cut+1);
            return 1;
        }
        DWORD bytes{},got{};
        if(!PeekNamedPipe(h,nullptr,0,nullptr,&bytes,nullptr))return 0;
        if(bytes){
            char data[192];
            if(!ReadFile(h,data,std::min<DWORD>(bytes,sizeof(data)),&got,nullptr)||!got)return 0;
            buffer.append(data,got);
            if(buffer.size()>2048)return -1;
        }else pumpMessages(8);
    }
}
int graphSession(IComponent* c,IEditController* ctl,const std::string& version){
    auto handler=owned(new Parameters);
    if(ctl->setComponentHandler(handler)!=kResultOk){replyErr("no_handler");return 30;}
    struct Reset {IEditController* p; ~Reset(){p->setComponentHandler(nullptr);}} reset{ctl};
    const auto dir=fs::current_path();
    int linked=-1;
    if(!loadCompFile(c,ctl,dir/"input.comp",linked)){
        replyErr("component_load_or_link_failed:"+std::to_string(linked));return 32;
    }
    LocalView window(ctl);
    if(!window.install()||!window.attach(true)){replyErr("view_attach_failed");return 33;}
    if(!window.usable()){replyErr("private_view_unavailable");return 34;}
    semantics::ControlWorker controls;
    std::string buf,line;

    auto ready=[&]()->bool{
        RECT r{};
        if(!window.usable()||!GetClientRect(window.win,&r)||IsRectEmpty(&r))return false;
        replyOk("\"version\":\""+jsonEscape(version)+"\",\"w\":"+std::to_string(r.right)+",\"h\":"+std::to_string(r.bottom));
        return true;
    };
    if(!ready()){replyErr("view_not_ready");return 35;}
    for(;;) {
        int read=nextLine(buf,line);
        if(read<=0)return read==0?0:38;
        std::istringstream row(line);
        std::string op,more;
        row>>op;
        if(op=="quit"){replyOk();return 0;}
        if(!window.usable()){replyErr("view_changed_or_modal");return 39;}
        if(op=="list" && !(row>>more)){
            auto t=GetTickCount64();
            auto nodes=controls.run(window,"list").nodes;
            if(nodes.empty()){replyErr("no_control_tree");return 46;}
            replyOk("\"elapsed\":"+std::to_string(GetTickCount64()-t)+",\"nodes\":["+nodes+"]");
            continue;
        }
        if(op=="invoke"||op=="toggle"||op=="range"){
            int idx=-1;double value=0.;
            if(!(row>>idx)||(op!="invoke"&&!(row>>value))||row>>more){replyErr("invalid_args");return 48;}
            auto result=controls.run(window,op,idx,value);
            pumpMessages(24);
            if(!window.usable()){replyErr("modal_after_action");return 49;}
            replyOk("\"hr\":"+std::to_string(result.hr));
            continue;
        }
        if(op=="search"||op=="label"||op=="arppreset"){
            int idx=-1;
            std::string data;
            if(!(row>>idx)||(op!="arppreset"&&!(row>>data))||row>>more||data.size()%2||data.find_first_not_of("0123456789abcdef")!=std::string::npos){
                replyErr("invalid_control_text");return 62;
            }
            std::wstring body;
            if(op!="arppreset"){
                std::string bytes;
                for(size_t i=0;i<data.size();i+=2)bytes+=char(std::stoi(data.substr(i,2),nullptr,16));
                int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0);
                if(n<1)return 63;
                body.resize(n);
                if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),body.data(),n))return 65;
                for(wchar_t ch:body)if(ch<32||ch==127){replyErr("unexpected_control_character");return 66;}
            }
            auto target=controls.run(window,op,idx);
            if(FAILED(target.hr)||!isolatedThread()||!window.usable()){
                replyErr("text_control_not_ready:"+std::to_string(target.hr));return 60;
            }
            if(op=="label"||op=="arppreset"){
                POINT pos=target.point,local{};
                if(!window.point(pos)||!ClientToScreen(window.win,&pos))return 78;
                HWND targetChild=deepestChildAt(window.win,pos,local);
                for (UINT msg: {WM_MOUSEMOVE,WM_LBUTTONDOWN,WM_LBUTTONUP,WM_LBUTTONDOWN,WM_LBUTTONUP}){
                    WPARAM held=(msg==WM_LBUTTONDOWN||msg==WM_LBUTTONDBLCLK)?MK_LBUTTON:0;
                    if(!ownWindow(targetChild)||!IsChild(window.win,targetChild)||!window.usable()||
                       !PostMessageW(targetChild,msg,held,MAKELPARAM(local.x,local.y)))return 79;
                    pumpMessages(23);
                }
                pumpMessages(80);
                if(op=="arppreset"){replyOk();continue;}
                auto editing=controls.run(window,"typing",idx);
                if(!window.usable()||FAILED(editing.hr)){replyErr("label_not_editable");return 69;}
            }
            HWND child=GetWindow(window.win,GW_CHILD);
            for(wchar_t ch:body){
                if(!child||!ownWindow(child)||!IsChild(window.win,child)||!window.usable()||
                    !PostMessageW(child,WM_CHAR,WPARAM(ch),1)){replyErr("inactive_edit_control");return 67;}
            }
            pumpMessages(182);
            replyOk();continue;
        }
        if(op=="movefx"){
            int from=-1,to=-1,mode=-9;
            if(!(row>>from>>to>>mode)||row>>more||mode < -1||mode>3){replyErr("invalid_move");return 43;}
            auto start=controls.run(window,"handle",from);
            auto end=controls.run(window,mode==3?"card":"handle",to,mode==3?0:mode);
            if(FAILED(start.hr)||FAILED(end.hr)||!window.reorder(start.point,end.point)){
                replyErr("effect_handle_unavailable_or_modal");return 41;
            }
            pumpMessages(48);replyOk();continue;
        }
        if(op=="reopen"&&!(row>>more)){
            controls.run(window,"clear");
            if(!window.attach(false)||!ready()){replyErr("refresh_failed");return 40;}
            continue;
        }
        if(op=="save"&&!(row>>more)){
            size_t size=0;
            if(!saveCompFile(c,handler,dir/"result.comp",size)){replyErr("flush_or_save_failed");return 42;}
            replyOk("\"bytes\":"+std::to_string(size));continue;
        }
        replyErr("invalid_control_command");return 43;
    }
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=2) return 1;
    PWSTR common=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFilesCommon,KF_FLAG_DEFAULT,nullptr,&common))||!common)return 1;
    fs::path vst=fs::path(common)/L"VST3"/L"Nexus.vst3";
    CoTaskMemFree(common);
    std::error_code pathError;
    if(!fs::equivalent(vst,fs::path(argv[1]),pathError)||pathError){replyErr("unexpected_module_path");return 1;}
    auto vstPath=wideToUtf8(vst.wstring());
    const std::string cid="ABCDEF019182FAEB726546584E455855";
    if(!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))return 1;
    LocalDesk quiet; if(!quiet.install()){replyErr("private_desktop_unavailable"); return 64;}
    SetProcessDPIAware();
    auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(hr)){replyErr("cannot_initialize_view");return 64;}


    int rc = 1;
    try {
        std::string err;
        auto app = owned(new HostApplication);
        auto mod = VST3::Hosting::Module::create(vstPath, err);
        if (!mod) {
            replyErr("module_load_failed:" + err);
            rc = 2;
        } else {
            auto& factory = mod->getFactory();
            bool found = false;
            for (const auto& item : factory.classInfos()) {
                if (item.category() != kVstAudioEffectClass || item.ID().toString() != cid) continue;
                found = true;
                auto comp = factory.createInstance<IComponent>(item.ID());
                if (!comp || comp->initialize(app) != kResultOk) {
                    replyErr("component_init_failed");
                    rc = 3;
                    break;
                }
                auto dispatch = [&](IComponent* cp, IEditController* ec)->int {
                    try { return graphSession(cp,ec,item.version()); }
                    catch (...) { replyErr("view_exception"); return 44; }
                };
                FUnknownPtr<IEditController> shared(comp);
                if (shared) {
                    rc = dispatch(comp, shared);
                } else {
                    TUID ctlId{};
                    if (comp->getControllerClassId(ctlId) == kResultOk) {
                        auto ctl = factory.createInstance<IEditController>(VST3::UID::fromTUID(ctlId));
                        if (ctl && ctl->initialize(app) == kResultOk) {
                            FUnknownPtr<Steinberg::Vst::IConnectionPoint> a(comp), b(ctl);
                            bool s1 = a && b && a->connect(b) == kResultOk;
                            bool s2 = a && b && b->connect(a) == kResultOk;
                        if ((a || b) && (!s1 || !s2)) {replyErr("controller_connect_failed"); rc=7;}
                        else rc = dispatch(comp, ctl);
                            if (s2) b->disconnect(a);
                            if (s1) a->disconnect(b);
                            ctl->terminate();
                        } else {
                            replyErr("controller_init_failed");
                            rc = 4;
                        }
                    }
                }
                comp->terminate();
                break;
            }
            if (!found) {
                replyErr("class_id_not_found");
                rc = 5;
            }
        }
    } catch (...) {
        replyErr("unhandled_exception");
        rc = 44;
    }

    if (SUCCEEDED(hr)) CoUninitialize();
    return rc;
}
