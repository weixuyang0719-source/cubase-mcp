#include "phrase_job.hpp"
// Cubase UI thread only. No retained project/service pointers across callbacks.
namespace phrase_transport {
using namespace phrase_job;
static Job job;
static p0_transport::Request project;
struct Receipt {
    bool dispatched=false, accepted=false, same=false, readable=false;
    NativeTransportState after{};
    Result result{};
};
template<class Gate>
static bool dispatch(bool play, Gate gate, Receipt& out){
    p0_transport::Scope scope;
    if(bridgeStopping || !p0_transport::profile(scope.runtime.image) || !scope.begin(project))
        return false;
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Command=Result(*)(void*,const char*,const char*);
    BridgeUnknown* service=nullptr;
    struct Release { BridgeUnknown*& ptr; ~Release(){ if(ptr)ptr->release(); } } release{service};
    if(slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,
            reinterpret_cast<void**>(&service))!=OK || !service)return false;
    NativeTransportState basic{};
    const char* error=nullptr;
    p0_transport::NativeState now{};
    if(!readNativeTransport(basic,&error)||basic.recording||basic.playing==play ||
       !scope.current() || !p0_transport::readState(scope.runtime.image,now) ||
       !scope.current() || bridgeStopping)return false;
    const auto& v=now.values;
    if(!gate(Transport{v.position,v.left,v.right,v.playing,v.recording,v.cycle}))return false;
    out.dispatched=true;
    out.result=slot<Command>(service,7)(service,"Transport",play?"Start":"Stop");
    out.accepted=out.result==OK;
    out.readable=readNativeTransport(out.after,&error);
    out.same=scope.current();
    return out.accepted && out.same && out.readable && !out.after.recording;
}
static void begin(FILE* f,uint64_t id,const char* args){
    std::string_view wire(args);
    constexpr std::string_view sep=":ticket=";
    auto at=wire.find(sep);
    p0_transport::Request req{};
    if(at==wire.npos || !p0_transport::parse(wire.substr(0,at),p0_transport::Action::Inspect,req)
        || req.pid!=GetCurrentProcessId()){controlError(f,"invalid_phrase_scope");return;}
    if(job.pending()){controlError(f,"previous_phrase_active");return;}
    if(!job.open(wire.substr(at+sep.size()),id)){controlError(f,"phrase_ticket_or_source_changed");return;}
    project=req;
    Receipt out;
    bool ok=false;
    try {
        ok=dispatch(true,[](const Transport& t){return job.startGate(t);},out);
    } catch(...){job.close(uncertain);throw;}
    if(ok)job.accepted();else job.close(out.dispatched?uncertain:rejected);
    auto yes=p0_transport::jsonBool;
    fprintf(f,"\"ok\":%s,\"accepted\":%s,\"same_project\":%s,\"submitted\":%s,"
           "\"completed\":%s,\"state_available\":%s,\"dispatch_result\":%d,\"phrase_armed\":%s",
           yes(ok),yes(out.accepted),yes(out.same),yes(out.dispatched),yes(ok&&out.after.playing),
           yes(out.readable),out.result,yes(ok));
    if(out.readable){fputc(',',f);emitNativeTransportState(f,out.after);}
    if(!ok)fputs(",\"error\":\"phrase_play_not_confirmed_no_replay\"",f);
    fputc('}',f);
}
static void tick(){
    if(!job.pending() || bridgeBusy || bridgeStopping || GetCurrentThreadId()!=bridgeThread)return;
    // The tap reader does not invoke host APIs. Reserve the UI thread only
    // around the final gated Stop. Never enter the main mailbox recursively.
    try {
        job.poll([](auto& gate,Status& refusal){
            bridgeBusy=true;bridgeBusySince=GetTickCount();bridgeBusyWarning=false;
            struct Restore { ~Restore(){bridgeBusy=false;} } done;
            Receipt out;
            if(bridge_transaction::taintRefuses("transport_stop") ||
               bridge_edit::fault().any || plugin_file_drop::disabledVisibleRoots()){
                refusal=unavailable;return false;
            }
            return dispatch(false,gate,out);
        },[](double& position,bool& playing){
            bridgeBusy=true;bridgeBusySince=GetTickCount();bridgeBusyWarning=false;
            struct Restore { ~Restore(){bridgeBusy=false;} } done;
            NativeTransportState s{};const char* error=nullptr;
            if(!readNativeTransport(s,&error)||s.recording||bridgeStopping)return false;
            position=s.position;playing=s.playing;
            return true;
        });
    } catch(...) {job.close(uncertain);}
}
}
