#pragma once
// Patch Desk. VST3 controller inspection and explicit edits, no editor view.
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace synth_panel127 {
using namespace Steinberg;
using namespace Steinberg::Vst;
namespace fs=std::filesystem;
using std::string;

inline int error(int code,const char* msg,int line=0) {
    std::fprintf(stderr,"panel127[%d] %s%s\n",code,msg,line?(" at line "+std::to_string(line)).c_str():"");
    return code;
}

// Every SDK String128 is bounded, even if a plug-in forgets its terminating NUL.
// Escape controls and lone surrogates without trusting the process locale.
inline void quote(std::ostream& o,const String128& buf) {
    static constexpr char hex[]="0123456789abcdef";
    auto escaped=[&](unsigned c) {
        o<<"\\u"<<hex[(c>>12)&15]<<hex[(c>>8)&15]<<hex[(c>>4)&15]<<hex[c&15];
    };
    o<<'"';
    for(size_t i=0;i<128 && buf[i];++i) {
        const auto c=unsigned(buf[i]);
        if(c>=0xd800 && c<=0xdbff && i+1<128 && unsigned(buf[i+1])>=0xdc00 && unsigned(buf[i+1])<=0xdfff) {
            escaped(c);escaped(unsigned(buf[++i]));
        } else if(c>=0xd800 && c<=0xdfff) escaped(0xfffd);
        else if(c>=0x20 && c<0x7f && c!='"' && c!='\\') o<<char(c);
        else escaped(c);
    }
    o<<'"';
}
inline void num(std::ostream& o,double v) {
    if(std::isfinite(v))o<<v;else o<<"null";
}
inline bool normalized(double v) {return std::isfinite(v) && v>=0.0 && v<=1.0;}
struct Value {
    double n=std::numeric_limits<double>::quiet_NaN();
    double plain=std::numeric_limits<double>::quiet_NaN();
    String128 text{};
    tresult rc=kNotInitialized;
    void describe(IEditController* ctl,ParamID id,double value) {
        n=value;
        if(normalized(n)){
            plain=ctl->normalizedParamToPlain(id,n);
            rc=ctl->getParamStringByValue(id,n,text);
        }
    }
    void read(IEditController* ctl,ParamID id){describe(ctl,id,ctl->getParamNormalized(id));}
    void fields(std::ostream& o)const{
        o<<"\"normalized\":";num(o,n);
        o<<",\"plain\":";num(o,plain);
        o<<",\"display\":";quote(o,text);
        o<<",\"display_result\":"<<rc;
    }
};
template<class Writer> int publish(const fs::path& dir,const char* name,Writer writer) {
    const auto dest=dir/name;
    auto tmp=dest;tmp+=".tmp";
    std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
    if(!out)return error(95,"cannot open report");
    out.imbue(std::locale::classic());out<<std::setprecision(std::numeric_limits<double>::max_digits10);
    const int code=writer(out);
    out.close();
    std::error_code ec;
    if(!code && out.good())fs::rename(tmp,dest,ec);
    if(code || !out || ec){
        fs::remove(tmp,ec);return code?code:error(95,"cannot publish report");
    }
    return 0;
}

inline int inspect(IEditController* ctl,const fs::path& dir) {
    const int32 count=ctl->getParameterCount();
    if(count<0)return error(90,"invalid parameter count");
    return publish(dir,"panel.jsonl",[&](std::ostream& o){
        for(int32 i=0;i<count;++i){
            ParameterInfo info{};
            const auto rc=ctl->getParameterInfo(i,info);
            o<<"{\"index\":"<<i<<",\"info_result\":"<<rc;
            if(rc==kResultOk) {
                o<<",\"id\":"<<info.id<<",\"title\":";quote(o,info.title);
                o<<",\"short_title\":";quote(o,info.shortTitle);
                o<<",\"units\":";quote(o,info.units);
                o<<",\"unit_id\":"<<info.unitId<<",\"flags\":"<<info.flags
                 <<",\"step_count\":"<<info.stepCount<<",\"default_normalized\":";
                num(o,info.defaultNormalizedValue);
                o<<',';
                Value v;v.read(ctl,info.id);v.fields(o);
            }
            o<<"}\n";
        }
        return 0;
    });
}

// SDK FlushParamTest sequence. One batch, no samples, no audio device.
// The component must be initialized, connected, and inactive at entry.
struct Active {
    IComponent* component;
    IAudioProcessor* processor;
    bool on=false,processing=false;
    int stop() noexcept {
        bool ok=true;
        if(processing){
            processing=false;
            try {
                const auto rc=processor->setProcessing(false);
                ok=rc==kResultOk||rc==kNotImplemented;
            }catch(...){ok=false;}
        }
        if(on){
            on=false;
            try {if(component->setActive(false)!=kResultOk)ok=false;}
            catch(...){ok=false;}
        }
        return ok?0:error(94,"flush cleanup failed");
    }
    ~Active(){stop();}
};
inline int flush(IComponent* comp,IParameterChanges* changes) {
    if(!changes||!changes->getParameterCount())return 0;
    FUnknownPtr<IAudioProcessor> ap(comp);
    if(!ap)return error(94,"missing audio processor");
    for(int32 mode:{int32(kRealtime),int32(kOffline)}){
        for(int32 bits:{int32(kSample32),int32(kSample64)}){
            const auto size=ap->canProcessSampleSize(bits);
            if(size!=kResultOk && size!=kNotImplemented)continue;
            ProcessSetup setup{mode,bits,256,44100.};
            if(ap->setupProcessing(setup)!=kResultOk)continue;
            Active guard{comp,ap};
            if(comp->setActive(true)!=kResultOk)return error(94,"flush activation failed");
            guard.on=true;
            const auto start=ap->setProcessing(true);
            if(start!=kResultOk && start!=kNotImplemented)return error(94,"flush start failed");
            guard.processing=true;
            ProcessData data{};
            data.inputParameterChanges=changes;
            data.processMode=mode;
            data.symbolicSampleSize=bits;
            if(ap->process(data)!=kResultOk)return error(94,"flush process failed");
            return guard.stop();
        }
    }
    return error(94,"flush setup failed");
}

struct Edit {
    int line=0;
    ParamID id{};
    int32 flags{};
    bool byText=false,parsed=false,set=false;
    tresult parseResult{},controllerResult{};
    Value before,target,after;
    const char* status="pending";
    void report(std::ostream& o)const{
        o<<"{\"line\":"<<line<<",\"id\":"<<id<<",\"flags\":"<<flags
         <<",\"input\":\""<<(byText?"text":"normalized")<<"\",\"parse_result\":";
        if(parsed)o<<parseResult;else o<<"null";
        o<<",\"controller_result\":";
        if(set)o<<controllerResult;else o<<"null";
        o<<",\"status\":\""<<status<<"\",\"before\":{";before.fields(o);
        o<<"},\"target\":{";target.fields(o);
        o<<"},\"after\":{";after.fields(o);o<<"}}\n";
    }
};
inline bool parseText(IEditController* ctl,Edit& e,const string& utf8,double& n){
    if(utf8.empty() || utf8.size()>size_t((std::numeric_limits<int>::max)()) ||
       utf8.find('\0')!=string::npos)return false;
    const auto length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8.data(),int(utf8.size()),nullptr,0);
    if(length<=0)return false;
    std::wstring wide(size_t(length),0);
    if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8.data(),int(utf8.size()),wide.data(),length)!=length)return false;
    std::vector<TChar> text(wide.begin(),wide.end());
    text.resize((std::max)(text.size()+1,size_t(128)),TChar{});
    e.parsed=true;
    e.parseResult=ctl->getParamValueByString(e.id,text.data(),n);
    return e.parseResult==kResultOk;
}

inline int plan(IEditController* ctl,const fs::path& file,std::vector<Edit>& edits,bool write) {
    std::ifstream in(file,std::ios::binary);
    if(!in)return error(91,"missing parameter input");
    const auto count=ctl->getParameterCount();
    if(count<0)return error(90,"invalid parameter count");
    std::map<ParamID,int32> flags;
    for(int32 i=0;i<count;++i){
        ParameterInfo info{};
        if(ctl->getParameterInfo(i,info)==kResultOk)flags[info.id]=info.flags;
    }
    std::map<ParamID,size_t> last;
    string row;
    int line=0;
    bool bad=false;
    while(std::getline(in,row)){
        ++line;
        if(!row.empty() && row.back()=='\r')row.pop_back();
        const auto first=row.find_first_not_of(" \t");
        if(first==string::npos)continue;
        const auto sep=row.find_first_of(" \t",first);
        const auto rest=sep==string::npos?string::npos:row.find_first_not_of(" \t",sep);
        if(rest==string::npos||row.find_first_not_of("0123456789",first)!=sep)
            return error(91,"expected unsigned ParamID and value",line);
        std::istringstream field(row.substr(first,sep-first));
        field.imbue(std::locale::classic());
        Edit e;e.line=line;
        if(!(field>>e.id))return error(91,"invalid ParamID",line);
        e.byText=row.compare(rest,5,"text\t")==0;
        auto f=flags.find(e.id);
        if(f==flags.end()){
            e.status="unknown_id";bad=true;
        }else{
            e.flags=f->second;
            e.before.read(ctl,e.id);
            double n=std::numeric_limits<double>::quiet_NaN();
            bool ok=false;
            if(e.byText)ok=parseText(ctl,e,row.substr(rest+5),n);
            else {
                field.clear();field.str(row.substr(rest));string trailing;
                ok=bool(field>>n)&&!(field>>trailing);
            }
            if(!ok || !normalized(n)){
                e.status=e.byText?"text_rejected":"invalid_normalized";bad=true;
            }else{
                e.target.describe(ctl,e.id,n);
                if(!write)e.status="queried";
                else if(e.flags&(ParameterInfo::kIsReadOnly|ParameterInfo::kIsHidden)){
                    e.status="native_read_only";bad=true;
                }else{
                    const auto old=last.find(e.id);
                    if(old!=last.end())edits[old->second].status="superseded";
                    last[e.id]=edits.size();
                }
            }
        }
        edits.push_back(e);
    }
    if(in.bad()||edits.empty())return error(91,"empty or invalid parameter input");
    if(bad && write){
        for(auto& e:edits)if(string(e.status)=="pending")e.status="not_submitted";
        return error(92,"see panel_edits.jsonl for invalid targets");
    }
    return 0;
}

inline int submit(IComponent* comp,IEditController* ctl,std::vector<Edit>& edits){
    if(edits.size()>size_t((std::numeric_limits<int32>::max)()))return error(91,"VST3 queue count overflow");
    ParameterChanges changes(static_cast<int32>(edits.size()));
    FUnknownPtr<IEditControllerHostEditing> helper(ctl);
    for(auto& e:edits){
        if(string(e.status)=="superseded")continue;
        const bool ext=bool(helper)&&!(e.flags&ParameterInfo::kCanAutomate);
        if(ext)helper->beginEditFromHost(e.id);
        e.controllerResult=ctl->setParamNormalized(e.id,e.target.n);
        e.set=true;
        if(ext)helper->endEditFromHost(e.id);
        if(e.controllerResult!=kResultOk) {
            e.status="controller_rejected";
            return error(93,"controller rejected target",e.line);
        }
        int32 i=0;
        auto* q=changes.addParameterData(e.id,i);
        if(!q||q->addPoint(0,e.target.n,i)!=kResultOk){
            e.status="queue_rejected";return error(93,"queue rejected target",e.line);
        }
    }
    return flush(comp,&changes);
}
inline int apply(IComponent* comp,IEditController* ctl,const fs::path& dir,bool write){
    std::vector<Edit> edits;
    int rc=plan(ctl,dir/(write?"panel.tsv":"panel_query.tsv"),edits,write);
    if(!rc && write)rc=submit(comp,ctl,edits);
    if(edits.empty())return rc;
    const int saved=publish(dir,"panel_edits.jsonl",[&](std::ostream& o){
        for(auto& e:edits){
            if(string(e.status)=="pending")e.status=!rc?"submitted":(e.set?"not_saved":"not_submitted");
            if(string(e.status)!="unknown_id")e.after.read(ctl,e.id);
            e.report(o);
        }
        return 0;
    });
    return saved?saved:rc;
}
} // namespace synth_panel127

inline int panel127(Steinberg::Vst::IComponent* comp,Steinberg::Vst::IEditController* ctl,
                    const std::filesystem::path& working,bool write) {
    using namespace synth_panel127;
    try {
        if(!comp||!ctl)return error(90,"missing component or controller");
        int rc=0;
        if(write||fs::exists(working/"panel_query.tsv"))rc=synth_panel127::apply(comp,ctl,working,write);
        const auto reported=inspect(ctl,working);
        return reported?reported:rc;
    }
    catch(...){return error(96,"controller exception");}
}
