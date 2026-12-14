#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>

namespace p1_master_loudness_core {
constexpr size_t meterCount=7;
enum Meter : size_t { momentary, shortTerm, integrated, momentaryMax, shortTermMax, range, truePeak };
// Eleventh round: one inspect_master_loudness round trip measured 340-390 ms live on
// b1103d99 (status ~58 ms), so a 500 ms window left no room for a second read. 1500 ms
// still requires the M/S/I/TP values to move between two reads a fraction of a second apart.
constexpr unsigned long long maxWitnessIntervalMs=1500;
enum class Observation { Unavailable, Empty, Ready };
struct Reading {
    double plain=0;
    double normalized=0;
    bool known=false;
    bool finiteSignal=false;
};
struct Frame {
    uintptr_t output=0,meterOwner=0,bigMeter=0,effect=0;
    Observation state=Observation::Unavailable;
    std::array<Reading,meterCount> metrics{};
    bool enabledKnown=false,enabled=false,gateKnown=false,holdKnown=false,hold=false;
    double gate=0;
    unsigned long long when=0;
    const char* reason="main_meter_owner_unavailable";
};
struct Scope {
    uintptr_t project=0,epoch=0;
};
struct Witness {
    Scope scope{};
    Frame prior{};
    bool valid=false;
    void reset(){*this={};}
};
struct Status {const char* availability;const char* reason;bool live=false;};
inline bool sameOwner(const Frame& a,const Frame& b) {
    return a.output==b.output && a.meterOwner==b.meterOwner && a.bigMeter==b.bigMeter && a.effect==b.effect;
}
inline bool sameScope(const Scope& a,const Scope& b) {return a.project==b.project&&a.epoch==b.epoch;}
inline bool qualified(const Frame& f) {
    return f.state==Observation::Ready&&f.output&&f.meterOwner&&f.bigMeter&&f.effect&&
           f.enabledKnown&&f.enabled&&f.gateKnown;
}
inline bool complete(const Frame& f) {
    if(!qualified(f))return false;
    for(auto r:f.metrics)
        if(!r.known || !std::isfinite(r.normalized) || (r.finiteSignal && !std::isfinite(r.plain)))return false;
    return true;
}
inline bool active(const Frame& observed,const Frame& prior) {
    for(auto i:std::array<size_t,4>{{momentary,shortTerm,integrated,truePeak}})
        if(observed.metrics[i].normalized!=prior.metrics[i].normalized &&
           observed.metrics[i].finiteSignal)return true;
    return false;
}
inline Status observe(Witness& cached,const Scope& scope,const Frame& a,const Frame& b,
                      bool transportKnown,bool transportActive) {
    auto refuse=[&](const char* why){cached.reset(); return Status{"unavailable",why};};
    if(a.state==Observation::Empty && b.state==Observation::Empty && sameOwner(a,b))
        return refuse("main_big_meter_not_initialized");
    if(a.state!=Observation::Ready || b.state!=Observation::Ready)
        return refuse(b.reason ? b.reason : "main_meter_measurement_snapshot_unavailable");
    if(!sameOwner(a,b))return refuse("main_meter_owned_snapshot_changed");
    if(!a.enabledKnown || !b.enabledKnown || a.enabled!=b.enabled)
        return refuse("loudness_measurement_enable_unverified_or_changed");
    if(!b.enabled)return refuse("loudness_measurement_disabled");
    if(!transportKnown)return refuse("transport_state_unavailable");
    if(!transportActive) {
        cached.reset();return {"stale",b.holdKnown&&b.hold?"transport_stopped_with_native_hold":"transport_stopped"};
    }
    if(!complete(a)||!complete(b))return refuse("qualified_master_loudness_values_unavailable");
    const bool recent=cached.valid && sameScope(cached.scope,scope) && sameOwner(cached.prior,a) &&
        a.when>=cached.prior.when && a.when-cached.prior.when<=maxWitnessIntervalMs &&
        b.when>=a.when && b.when-cached.prior.when<=maxWitnessIntervalMs;
    const bool hit=recent&&active(a,cached.prior)&&active(b,cached.prior);
    cached={scope,b,true};
    return hit ? Status{"live",nullptr,true} : Status{"stale","recent_native_loudness_change_unverified"};
}
} // namespace p1_master_loudness_core
