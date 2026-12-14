#pragma once
#include "p0_insert_move_wire.hpp"

namespace p1_meter_scope {
using p0_insert_move_wire::field;
using p0_insert_move_wire::number;
struct Request { unsigned pid=0; uintptr_t root=0; };
struct ChannelRequest {
    Request scope;
    uintptr_t epoch=0;
    unsigned serial=0,offset=0,limit=0;
    bool single=false;
};

inline bool scopePrefix(std::string_view& rest, Request& req, bool last) {
    std::string_view token;
    return field(rest,"expected_pid=",token) && number(token,req.pid,10) && req.pid &&
           field(rest,"expected_root=",token,last) && number(token,req.root,16) && req.root;
}
inline bool parseMaster(const char* body, Request& req) {
    if(!body || std::strlen(body)>80)return false;
    std::string_view rest(body);
    return scopePrefix(rest,req,true);
}
inline bool parseChannel(const char* body, ChannelRequest& req) {
    if(!body || std::strlen(body)>135)return false;
    std::string_view rest(body),token;
    if(!scopePrefix(rest,req.scope,false))return false;
    if(rest.substr(0,9)=="track_id=") {
        if(!field(rest,"track_id=",token,true))return false;
        const auto dash=token.find('-');
        if(dash==token.npos || !number(token.substr(0,dash),req.epoch,16) || !req.epoch ||
           !number(token.substr(dash+1),req.serial,10) || !req.serial || req.serial>INT32_MAX)return false;
        req.single=true;return true;
    }
    return field(rest,"offset=",token) && number(token,req.offset,10) && req.offset<=65535 &&
           field(rest,"limit=",token,true) && number(token,req.limit,10) && req.limit>=1 && req.limit<=64;
}

#ifdef CODEX_BRIDGE_WHOLE
struct Context {
    uintptr_t image=0;
    p0_insert_slots::Ref project;
    bool transportKnown=false,playing=false,recording=false;
    unsigned long long observedMs=0;
};
inline const char* tf(bool b) {return b?"true":"false";}
inline bool rootOwned(const Request& req) {
    if(req.pid!=GetCurrentProcessId() || bridgeThread!=GetCurrentThreadId() || !req.root)return false;
    p0_insert_slots::Ref active(currentProjectOwned());
    if(!active || uintptr_t(active.get())!=req.root)return false;
    NativeProjectActivationRuntime runtime;
    if(!runtime.profile())return false;
    const auto reg=runtime.snapshot();
    return reg.available && !reg.busy && !reg.blocked && reg.activeRoot==req.root &&
           runtime.brokerRoot()==req.root && runtime.brokerAvailable();
}
inline bool binary(uintptr_t image) {
    return image && audioSourceFileBinary(image);
}
inline bool current(const Request& req,const Context& ctx) {
    return ctx.project && ctx.image==uintptr_t(GetModuleHandleW(nullptr)) && rootOwned(req) &&
           pluginSameProject(ctx.project.get());
}
inline void refreshTransport(Context& ctx) {
    NativeTransportState s;
    const char* err=nullptr;
    ctx.transportKnown=readNativeTransport(s,&err);
    ctx.playing=ctx.transportKnown&&s.playing;
    ctx.recording=ctx.transportKnown&&s.recording;
    ctx.observedMs=GetTickCount64();
}
inline bool capture(const Request& req,Context& ctx) {
    ctx.image=uintptr_t(GetModuleHandleW(nullptr));
    if(!binary(ctx.image) || !rootOwned(req))return false;
    ctx.project.reset(pluginCurrentProjectIdentity());
    if(!ctx.project)return false;
    refreshTransport(ctx);
    return current(req,ctx);
}
inline void emitTransport(FILE* f,const Context& ctx) {
    fprintf(f,"\"sample_timestamp_ms\":%llu,\"transport_playing\":",ctx.observedMs);
    if(ctx.transportKnown)fputs(tf(ctx.playing),f);else fputs("null",f);
}
#endif
} // namespace p1_meter_scope
