// Wire. Private, synchronous VST3 host. No UI or audio device.
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/common/memorystream.h"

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

#include <filesystem>

namespace wire_resources {
// Dispatch only this disposable worker's local STA messages. No editor is created.
// Loading file-backed Snapins schedules work outside process(). A fast offline
// pass can otherwise consume the entire phrase while the filter is still dry.
static void settle(const std::filesystem::path& dir, unsigned ms) {
    if(!std::filesystem::exists(dir/"has-assets"))return;
    const auto stop=GetTickCount64()+ms;
    for(;;){
        const auto now=GetTickCount64();
        if(now>=stop)break;
        MsgWaitForMultipleObjects(0,nullptr,FALSE,static_cast<DWORD>(stop-now),QS_ALLINPUT);
        MSG msg{};
        while(GetTickCount64()<stop && PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}
}
#include "wire_preview.hpp"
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

int loadState(IComponent* c,IEditController* ctrl,int& linked) {
    std::ifstream file(fileAt("input.comp"),std::ios::binary);
    if(!file)return 31;
    std::vector<char> data((std::istreambuf_iterator<char>(file)),{});
    if(file.bad()||data.empty())return 31;
    MemoryStream body(data.data(),data.size());
    if(c->setState(&body)!=kResultOk)return 32;
    body.seek(0,0,nullptr);
    if(!ctrl)return 0;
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

// Resolve a title against this very instance. Resolved IDs live for just
// this job. No persistent cache of IDs, param names or patched modules.
static string keyText(const string& text) {
    string k;
    for(unsigned char c:text){
        if(c==' '||c=='\t'||c=='_'||c=='-'||c=='.')continue;
        k+=char(c>='A' && c<='Z'? c+32 : c);
    }
    return k;
}
static string titleOf(const String128& b){
    int n=0;
    while(n<128 && b[n])++n;
    if(!n)return {};
    char text[4*128+1]{};
    const auto count=WideCharToMultiByte(CP_UTF8,0,reinterpret_cast<LPCWCH>(b),n,text,4*128,nullptr,nullptr);
    return string(text,count);
}
int resolveLanes(IEditController* ctl){
    if(!fs::exists(fileAt("targets.tsv")))return 0;
    std::map<string,std::vector<ParamID>> catalog;
    const auto n=ctl->getParameterCount();
    for(int32 i=0;i<n;++i){
        ParameterInfo f{};
        if(ctl->getParameterInfo(i,f)!=kResultOk)continue;
        catalog["#"+std::to_string(f.id)].push_back(f.id);
        const auto k=keyText(titleOf(f.title));
        if(!k.empty())catalog["="+k].push_back(f.id);
    }
    std::ifstream req(fileAt("targets.tsv"),std::ios::binary);
    std::vector<ParamID> ids;
    string line;
    std::ostringstream found;
    if(!req)return 91;
    while(std::getline(req,line)){
        string key=line.empty() ? string{} : line.substr(0,1)+keyText(line.substr(1));
        auto p=catalog.find(key);
        if(p==catalog.end() || p->second.size()!=1){
            mark("unresolved",std::to_string(ids.size()));
            return 97;
        }
        ids.push_back(p->second.front());
        found<<ids.back()<<'\n';
    }
    if(req.bad()||ids.empty())return 91;
    if(!mark("resolved.tsv",found.str()))return 43;
    if(fs::exists(fileAt("controls.in"))){
        std::ifstream src(fileAt("controls.in"),std::ios::binary);
        std::ofstream dst(fileAt("panel.tsv"),std::ios::binary);
        if(!src||!dst)return 91;
        while(std::getline(src,line)){
            const auto j=line.find('\t');
            if(j==string::npos||!j||line.substr(0,j).find_first_not_of("0123456789")!=string::npos)return 91;
            const auto index=std::stoull(line.substr(0,j));
            if(index>=ids.size())return 91;
            dst<<ids[size_t(index)]<<line.substr(j)<<'\n';
        }
        dst.close();
        if(src.bad()||!dst)return 91;
    }
    if(fs::exists(fileAt("motion.in"))){
        std::ifstream src(fileAt("motion.in"),std::ios::binary);
        std::ofstream dst(fileAt("motion.tsv"),std::ios::binary);
        dst.imbue(std::locale::classic());
        dst<<std::setprecision(17);
        if(!src||!dst)return 91;
        int64 frame=-1;
        std::map<ParamID,double> one;
        std::map<ParamID,size_t> owner;
        auto send=[&](){
            for(auto x:one)dst<<frame<<'\t'<<x.first<<'\t'<<x.second<<'\n';
            one.clear();
        };
        while(std::getline(src,line)){
            std::istringstream row(line); row.imbue(std::locale::classic());
            int64 pos{};
            size_t ix{};
            double v{};
            string extra;
            if(!(row>>pos>>ix>>v)||(row>>extra)||pos<0||pos<frame||ix>=ids.size())return 91;
            auto entry=owner.emplace(ids[ix],ix);
            if(entry.first->second!=ix){
                mark("conflict",std::to_string(entry.first->second)+" "+std::to_string(ix)+" "+std::to_string(ids[ix]));
                return 98;
            }
            if(frame!=pos){send();frame=pos;}
            if(!one.emplace(ids[ix],v).second)return 98;
        }
        send();
        dst.close();
        if(src.bad()||!dst)return 91;
    }
    return 0;
}
int run(IComponent* comp,IEditController* ctl,const string&,const string& command) {
    if(command!="render" && command!="check" && command!="init" && command!="probe")return 30;
    auto h=owned(new Parameters);
    ctl->setComponentHandler(h);
    int linked=-1;
    int code=(command=="init")?0:loadState(comp,ctl,linked);
    if(!code && command=="render")wire_resources::settle(working,390);
    if(!code)code=resolveLanes(ctl);
    if(!code&&fs::exists(fileAt("panel.tsv")))code=synth_panel127::apply(comp,ctl,working,true);
    if(!code&& (command=="init" || command=="probe"))code=synth_panel127::inspect(ctl,working);
    if(!code)code=take(comp,ctl,h,"final",linked);
    if(!code&&command=="render")code=preview127(comp,ctl,working);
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
        if(!mark("plugin",item.ID().toString()+"\n"+item.name()+"\n"+item.version()+"\n"))return 6;
        const string label=item.name();
        auto comp=factory.createInstance<IComponent>(item.ID());
        if(!comp||comp->initialize(app)!=kResultOk)return 3;
        int code=4;
        {
            FUnknownPtr<IEditController> shared(comp);
            if(shared)code=run(comp,shared,label,command);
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
                            code=run(comp,ctl,label,command);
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

    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    auto init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int code=1;
    try {code=entry(asUtf8(argv[1]),asUtf8(argv[2]),session,asUtf8(argv[4]));}
    catch (...) {code=44;}
    if(SUCCEEDED(init))CoUninitialize();
    if(!mark("exit",std::to_string(code))&&!code)code=45;
    CloseHandle(lease);
    return code;
}
