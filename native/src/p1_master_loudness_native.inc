#pragma once
#include "p1_meter_scope.hpp"
#include "p1_master_loudness_core.hpp"
#include "p1_master_loudness_bindings.hpp"
#include "p1_master_loudness_owner.hpp"
#include "p1_master_loudness_projection.hpp"

namespace p1_master_loudness {
using namespace p1_master_loudness_core;
namespace owner = p1_master_loudness_owner;
namespace binds = p1_master_loudness_bindings;
namespace projection = p1_master_loudness_projection;
using p1_meter_scope::tf;

struct Snapshot {
    Frame frame;
    binds::KeyMap bound;
    projection::Diagnostics diagnostics;
    owner::Diagnostics ownerDiagnostics;
};
static Witness& witness(){static Witness cached;return cached;}
// Eleventh round: per-phase wall time of the last run (microseconds), to locate the
// 340-390 ms read cost measured live on b1103d99 without changing what is read.
struct Timing { long long scopeUs=-1, firstUs=-1, secondUs=-1, confirmUs=-1; };
static Timing& timing(){static Timing t;return t;}
static long long elapsedUs(const LARGE_INTEGER& a,const LARGE_INTEGER& b) {
    LARGE_INTEGER freq{};
    if(!QueryPerformanceFrequency(&freq) || freq.QuadPart<=0)return -1;
    return (b.QuadPart-a.QuadPart)*1000000LL/freq.QuadPart;
}

static bool readMemory(uintptr_t at,void* p,size_t n){return nativeWindowContextRead(at,p,n);}

static Snapshot captureMaster(const p1_meter_scope::Request& req,const p1_meter_scope::Context& ctx) {
    Snapshot s;
    auto& f=s.frame;
    owner::Owner captured;
    if(!owner::read(readMemory,ctx.image,req.root,captured,s.ownerDiagnostics))
        return s;
    f.output=captured.output;
    f.meterOwner=captured.meterOwner;
    f.bigMeter=captured.bigMeter;
    if(!f.bigMeter) {
        f.state=Observation::Empty;
        f.enabledKnown=true;
        f.reason="main_big_meter_not_initialized";
        return s;
    }
    f.reason="existing_big_meter_binding_unavailable";
    if(!binds::observe(readMemory,ctx.image,f.bigMeter,s.bound))return s;
    f.effect=s.bound.effect;
    if(!f.effect) {
        f.reason="main_big_meter_without_existing_measurement_delegate";
        return s;
    }
    f.reason="existing_loudness_delegate_not_qualified";
    const bool projected=projection::read(readMemory,ctx.image,s.bound,f,s.diagnostics);
    owner::Owner confirm;
    owner::Diagnostics confirmation;
    if(!owner::read(readMemory,ctx.image,req.root,confirm,confirmation) ||
       confirm.output!=f.output || confirm.meterOwner!=f.meterOwner || confirm.bigMeter!=f.bigMeter ||
       !binds::pointer(readMemory,f.bigMeter,0x48,f.effect)) {
        Snapshot drift;
        drift.ownerDiagnostics=confirmation;
        if(!drift.ownerDiagnostics.failedCheck)
            drift.ownerDiagnostics.failedCheck="native_main_owner_changed_during_projection";
        drift.frame.reason="main_big_meter_owner_changed_during_observation";
        return drift;
    }
    if(!projected)return s;
    f.state=Observation::Ready;
    f.reason=nullptr;
    f.when=GetTickCount64();
    return s;
}
static void emit(FILE* f,bool ok,const Snapshot& s,const Status& status,const p1_meter_scope::Context& ctx) {
    constexpr const char* metricNames[]={"momentary_lufs","short_term_lufs","integrated_lufs","momentary_max_lufs",
        "short_term_max_lufs","loudness_range_lu","true_peak_dbtp"};
    fprintf(f,"\"ok\":%s,\"read_only\":true,\"availability\":",tf(ok));
    jsonString(f,status.availability);
    fputs(",\"availability_reason\":",f);jsonString(f,status.reason);
    for(size_t i=0;i<meterCount;++i) {
        fprintf(f,",\"%s\":",metricNames[i]);
        if(status.live&&s.frame.metrics[i].known&&s.frame.metrics[i].finiteSignal)
            fprintf(f,"%.12g",s.frame.metrics[i].plain);
        else fputs("null",f);
    }
    fputs(",\"gate_state\":",f);
    if(s.frame.state==Observation::Ready && s.frame.gateKnown && s.frame.enabledKnown && s.frame.enabled)
        fprintf(f,"%.12g",s.frame.gate);
    else fputs("null",f);
    fputs(",\"measurement_enabled\":",f);
    if(s.frame.state==Observation::Empty || (s.frame.effect&&s.frame.enabledKnown) || (s.frame.state==Observation::Ready&&s.frame.enabledKnown))
        fputs(tf(s.frame.enabled),f);
    else fputs("null",f);
    fputs(",\"sample_timestamp_ms\":",f);
    if(status.live)fprintf(f,"%llu",s.frame.when);else fputs("null",f);
    fputs(",\"transport_playing\":",f);if(ctx.transportKnown)fputs(tf(ctx.playing),f);else fputs("null",f);
    fputs(",\"timestamp_basis\":\"monotonic_observation_not_audio_thread\",\"native_diagnostics\":{",f);
    fprintf(f,"\"main_output_qualified\":%s,\"existing_big_meter\":%s,\"existing_effect\":%s,"
              "\"called_provider\":false,\"created_meter\":false,\"reset_called\":false,\"host_setting_written\":false",
            tf(bool(s.frame.output&&s.frame.meterOwner)),tf(bool(s.frame.bigMeter)),tf(bool(s.frame.effect)));
    fputs(",\"owner_failed_check\":",f);
    if(s.ownerDiagnostics.failedCheck)jsonString(f,s.ownerDiagnostics.failedCheck);else fputs("null",f);
    fputs(",\"mix_source_count\":",f);
    if(s.ownerDiagnostics.mixSourceCount>=0)fprintf(f,"%d",s.ownerDiagnostics.mixSourceCount);
    else fputs("null",f);
    fputs(",\"hold_on_stop\":",f);if(s.frame.holdKnown)fputs(tf(s.frame.hold),f);else fputs("null",f);
    // Fifth round: exact binding-walk diagnostics (step + raw value), emitted on success and failure.
    {
        const auto& d=s.bound.diag;
        fprintf(f,",\"big_meter_slot_offset\":\"0x%llx\",\"binding\":{\"failed_step\":",
                (unsigned long long)owner::bigMeterSlotFromPrimary);
        if(d.failedStep)jsonString(f,d.failedStep);else fputs("null",f);
        fprintf(f,",\"observed_raw\":\"0x%llx\",\"expected_rva\":\"0x%llx\",\"failed_node\":%d,"
                  "\"list_count\":%d,\"walked_nodes\":%d,\"skipped_labels\":%d,\"unmatched_labels\":%d,"
                  "\"matched_roles\":%d,\"effect_pointer_present\":%s,\"effect_vtable_qualified\":%s,"
                  "\"key_match_basis\":\"stock_registry_key_ascii_and_fixed_param_id_not_localized_display_name\"}",
                (unsigned long long)d.observedRaw,(unsigned long long)d.expectedRaw,d.failedNode,
                d.listCount,d.walkedNodes,d.skippedLabels,d.unmatchedLabels,d.matchedRoles,
                tf(d.effectPresent),tf(d.effectVtableQualified));
        fputs(",\"projection_failed_step\":",f);
        if(s.diagnostics.failedStep)jsonString(f,s.diagnostics.failedStep);else fputs("null",f);
    }
    fputs(",\"parameters\":",f);projection::emit(f,s.diagnostics);
    const auto& t=timing();
    fprintf(f,",\"timing_us\":{\"scope\":%lld,\"first_capture\":%lld,\"second_capture\":%lld,\"scope_confirm\":%lld}",
            t.scopeUs,t.firstUs,t.secondUs,t.confirmUs);
    fputs("}}",f);
}
static void run(FILE* f,void* channels,unsigned long long id,const char* body) {
    p1_meter_scope::Request req{};
    p1_meter_scope::Context ctx{};
    timing()={};
    LARGE_INTEGER q0{},q1{},q2{},q3{},q4{};
    QueryPerformanceCounter(&q0);
    if(!id || !channels || !p1_meter_scope::parseMaster(body,req) ||
       !p1_meter_scope::capture(req,ctx) || !binds::binary(readMemory,ctx.image)) {
        witness().reset();
        emit(f,false,Snapshot{}, {"unavailable","master_loudness_exact_scope_and_stock_profile_required"},ctx);
        return;
    }
    QueryPerformanceCounter(&q1);
    const bool known=ctx.transportKnown,playing=ctx.playing,recording=ctx.recording;
    const auto epoch=controlEpoch;
    const auto first=captureMaster(req,ctx);
    QueryPerformanceCounter(&q2);
    const auto second=captureMaster(req,ctx);
    QueryPerformanceCounter(&q3);
    p1_meter_scope::refreshTransport(ctx);
    const bool stillCurrent=p1_meter_scope::current(req,ctx);
    QueryPerformanceCounter(&q4);
    timing()={elapsedUs(q0,q1),elapsedUs(q1,q2),elapsedUs(q2,q3),elapsedUs(q3,q4)};
    if(!stillCurrent || controlEpoch!=epoch || known!=ctx.transportKnown ||
       playing!=ctx.playing || recording!=ctx.recording) {
        witness().reset();
        emit(f,false,Snapshot{},{"unavailable","master_loudness_scope_or_transport_changed_during_observation"},ctx);
        return;
    }
    const Status status=observe(witness(),{req.root,epoch},first.frame,second.frame,known,playing||recording);
    auto result=second;
    if(first.frame.state==Observation::Empty && second.frame.state!=Observation::Empty) {
        result={};
    } else if(!sameOwner(first.frame,second.frame)){
        result={};
    }
    if(!result.frame.output && !result.ownerDiagnostics.failedCheck) {
        result.ownerDiagnostics=second.ownerDiagnostics.failedCheck ? second.ownerDiagnostics : first.ownerDiagnostics;
        if(!result.ownerDiagnostics.failedCheck && (first.frame.output||second.frame.output))
            result.ownerDiagnostics.failedCheck="native_main_owner_changed_between_samples";
    }
    emit(f,true,result,status,ctx);
}
} // namespace p1_master_loudness
