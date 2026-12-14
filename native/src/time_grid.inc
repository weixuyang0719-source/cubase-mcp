#include <climits>
#include <vector>
#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
// `inspect_time_grid` -- THE MUSICAL GRID, read-only, tempo-independent (P3-a).
//
// WHY THIS FILE EXISTS, in the caller's own framing. A MIDI part is a UNIFORM MUSICAL GRID whose
// position does not change when the tempo changes; the tempo map is an OUTER control that matters
// only when a musical position is converted to wall-clock seconds. Every MIDI write tool in this
// bridge currently takes SECONDS (`insert_midi_notes`, `midi_note_time_transaction.inc`,
// `part-time-formal-stage-candidate.inc`), which is the wrong basis: on a tempo RAMP the same
// "seconds" value denotes a different musical position at every point of the ramp, so a write
// expressed in seconds drifts by construction. This operation is the first step of replacing that
// basis -- it reports the grid itself, so a writer can later say "on the 1/16 grid, at 2.5 quarters"
// instead of "at 1.25 seconds".
//
// WHAT IT RETURNS, and what each part is allowed to claim:
//
//   ppq             integer. Bare reads use the byte-pinned native signature mapper's scale.
//                   The optional mapping diagnostic derives it from the tempo cache.
//   ppq_source      the current evidence for the scale and the limits of that evidence.
//   ppq_crosscheck  ppq * quarters_of_the_segment == the ramping segment's end coordinate. A mismatch
//                   REFUSES (`ppq_crosscheck_failed`); a value is never picked to make it close.
//   grid_units      the candidate grid sizes in quarters with their native tick size, so a writer can
//                   require "on this grid" instead of rounding in seconds.
//   time_signature  READ NATIVELY (P4). The owner is the project class's own member at class+0x100 --
//                   the sibling of the tempo owner at class+0xf8 -- and the events it owns carry
//                   `uint16 numerator @ +0x50` and `uint16 denominator @ +0x52`. The value is
//                   `unassessed` WITH A NAMED ERROR if any of the six owner words or any event's three
//                   interface words fail to verify; 4/4 is NEVER emitted as a fallback, because 1920
//                   ticks is one bar of 4/4 AND two bars of 2/4 and a guess would be invisible.
//   bar_span        derived from time_signature: `established` (one meter) or `established_per_segment`
//                   (the project changes meter, so a bar span holds only inside a segment).
//   bar_beat_of     for a caller-supplied `quarters`: {bar, beat, tick} from the signature just read,
//                   plus the worked arithmetic (in 4/4 native 1920 is the start of bar 2).
//   mapping         for a caller-supplied `quarters`: {quarters, native, seconds}. `seconds` is
//                   DERIVED here by integrating 60/BPM over the tempo map -- constant segments
//                   analytically, BPM-linear ramps analytically -- and is labelled derived. It is NOT
//                   the host's scalar mapper; that is a separate, opt-in cross-check (`host_mapper=1`)
//                   because `fromScalar`/`toScalar` are per-context calls and mixing them into the
//                   default path would put a virtual call into an operation whose whole value is that
//                   it reads numbers and nothing else.
//
// ── HOW THE OPTIONAL MAPPING DIAGNOSTIC DERIVES PPQ ───────────────────────────────────────────────
//
// The tempo map's nodes carry, at `node+0x50`, a double the host itself caches: the ELAPSED SECONDS
// from the map's first node to that node (`tempo-node-snapshot-v2-core.inc:5`,
// `TempoNativeNode::cacheSecondsRaw`). On the live project (P1-owner.md §3.3) node 1 caches
// `2.7725887222397816` and sits at native coordinate `1920`, between 120 BPM and 60 BPM.
//
// One ramp segment is ONE scalar measurement and ONE unknown (the number of quarters it spans), so
// this is an equation, not a choice. Under the model the measured number SELECTS -- BPM linear in the
// position coordinate -- the elapsed time over `Q` quarters with BPM moving from bpm0 to bpm1 is
//
//     t = 60 * Q / (bpm1 - bpm0) * ln(bpm1 / bpm0)          (integral of 60/bpm over the segment)
//
// so
//
//     Q = t * (bpm1 - bpm0) / (60 * ln(bpm1 / bpm0))
//
// and then ppq = deltaNative / Q. The derivation is DISCRIMINATING, which is the property that makes
// it evidence rather than arithmetic: the competing model -- SPB linear in the position coordinate --
// gives `Q = 2t/(spb0+spb1)`, which on the same live numbers is 3.6967850 quarters, i.e. NOT an
// integer, and would put ppq at 519.37, which is not a PPQ any host uses. Both models are emitted
// (`ppq_source.model_bpm_linear`, `ppq_source.model_spb_linear`) so the selection is visible in the
// reply instead of being asserted in this comment.
//
// THE REFUSALS THIS BUYS, and each is reachable:
//   ppq_unestablished   no ramp/constant segment carries a usable elapsed-seconds pair, OR the
//                       quarters are not a whole number, OR the resulting ppq is not a standard
//                       resolution. Nothing is emitted as a grid.
//   ppq_crosscheck_failed  ppq was derived but `ppq * quarters != end coordinate`, or two usable
//                       segments disagree. The two numbers are named; no value is chosen.
//   tempo_map_unavailable  the profile gate, the owner path or the node frame did not verify. The
//                       owning `inspect_tempo_map` hop that failed is named in
//                       `underlying_owner_error` and the whole path is emitted.
//
// ── WHAT IS NOT CLAIMED ────────────────────────────────────────────────────────────────────────────
//
// * One ramp segment cannot be independently confirmed FROM THE TEMPO MAP ALONE: it is one equation
//   in one unknown. What the reply does instead is state that (`ppq_source.independent_confirmation`)
//   and offer the two ways to get a second source: a second usable segment (auto-detected and
//   required to AGREE), and `host_mapper=1`, which asks the host's own map interface
//   (`fromScalar`/`toScalar`, slots 5/6 of vtable 0x61dd1d0 = RVAs 0x31dc430 / 0x31dc850) to convert
//   the derived seconds to a native coordinate and compares it with `quarters*ppq`.
// * `curve_enum_semantics` stays `unassessed`: the model is selected by the MEASUREMENT above, not by
//   a mapping of the int32 at `node+0x60`.
// * No playhead move, no write, no history command, no selector, no Part. The only calls are the ones
//   `inspect_tempo_map` already makes: the two inside `currentProjectOwned()` and the iterators inside
//   `captureTempoNativeFrame`. `host_mapper=1` adds two conversion calls on the map interface, which
//   `queryVerifiedNativeTimeRoundtrip` already makes live on exactly this interface.
//
// Wire format (no spaces; the mailbox reads ONE whitespace-delimited token):
//
//   inspect_time_grid                              READ ONLY  ppq, grid_units, signature/bar, no mapping
//   inspect_time_grid:quarters=<q>                 READ ONLY  ... plus mapping {quarters, native, seconds}
//   inspect_time_grid:quarters=<q>,host_mapper=1   READ ONLY  ... plus the host-mapper cross-check

#ifndef CODEX_BRIDGE_WHOLE
#include "tempo_map.inc"
#endif

// ── THE RESOLUTIONS THIS OP WILL NAME. A resolution outside this set is not reported: an integer that
// no host uses is a number this lane would have invented, and the refusal already exists to say so.
static const int timeGridStandardPpq[]={24,48,96,120,192,240,384,480,768,960,1536,1920,3840};
static const int timeGridStandardPpqCount=(int)(sizeof(timeGridStandardPpq)/sizeof(timeGridStandardPpq[0]));
// The integrality tolerance. The host's own cached double differs from an exact 4*ln2 by ~1 ULP
// (measured: 2.7725887222397816 against 2.7725887222397812), so exact equality is the wrong test and
// an absolute epsilon is the wrong shape -- this is RELATIVE and it is emitted in the reply.
static const double timeGridRelativeTolerance=1e-9;
// A segment is a RAMP only when the two endpoints differ by more than this fraction; otherwise the
// constant-segment formula is the correct one and dividing by ln(bpm1/bpm0) would divide by zero.
static const double timeGridRampFraction=1e-6;

static bool timeGridPpqIsStandard(int ppq){
    for(int index=0;index<timeGridStandardPpqCount;++index)
        if(timeGridStandardPpq[index]==ppq)return true;
    return false;
}
static void timeGridEmitDouble(FILE* f,double value){
    if(std::isfinite(value))fprintf(f,"%.17g",value);else fputs("null",f);
}
// ∫ 60/bpm over `deltaQuarters` quarters, inside a segment that spans `spanQuarters` quarters and
// moves BPM LINEARLY (in the position coordinate) from bpm0 to bpm1. Analytic, not sampled:
// substituting s -> the position inside the segment, bpm(s) = bpm0 + k*s with k = (bpm1-bpm0)/span,
// gives (60/k)*ln(1 + k*delta/bpm0), which is evaluated with log1p so a gentle ramp does not lose its
// low bits to cancellation.
static double timeGridSegmentSeconds(double deltaQuarters,double spanQuarters,double bpm0,double bpm1){
    if(!(deltaQuarters>0.0)||!(spanQuarters>0.0))return 0.0;
    if(!(bpm0>0.0)||!std::isfinite(bpm0)||!std::isfinite(bpm1)||!(bpm1>0.0))return NAN;
    const double slope=(bpm1-bpm0)/spanQuarters;
    if(!(std::fabs(slope)*spanQuarters>timeGridRampFraction*bpm0))return 60.0*deltaQuarters/bpm0;
    return (60.0/slope)*std::log1p(slope*deltaQuarters/bpm0);
}
// Seconds from the map's ORIGIN (its first node) to `native`. Walked segment by segment so a constant
// segment and a ramp segment are integrated by their own formula, and the tail after the last node is
// integrated at the last node's constant BPM -- which is what the host renders when it runs past the
// last node.
static double timeGridMapSecondsAt(const TempoNativeFrame& frame,double ppq,double native){
    if(!(ppq>0.0)||!std::isfinite(ppq)||!std::isfinite(native))return NAN;
    if(frame.count<=0||!frame.nodes[0].validPayload)return NAN;
    const double origin=frame.nodes[0].positionNative;
    if(native<=origin)return 0.0;
    double seconds=0.0;
    int index=0;
    for(;index+1<frame.count&&index+1<TEMPO_MAP_NODE_CAP;++index){
        const TempoNativeNode& a=frame.nodes[index];
        const TempoNativeNode& b=frame.nodes[index+1];
        if(!a.validPayload||!b.validPayload)return NAN;
        if(!(b.positionNative>a.positionNative))continue;
        const double spanQuarters=(b.positionNative-a.positionNative)/ppq;
        const double bpmA=60.0/(double)a.spbRaw;
        const double bpmB=60.0/(double)b.spbRaw;
        if(native<=b.positionNative){
            seconds+=timeGridSegmentSeconds((native-a.positionNative)/ppq,spanQuarters,bpmA,bpmB);
            return seconds;
        }
        seconds+=timeGridSegmentSeconds(spanQuarters,spanQuarters,bpmA,bpmB);
    }
    // The tail: constant at the last valid node's BPM.
    const TempoNativeNode& last=frame.nodes[frame.count-1];
    if(!last.validPayload||!(last.spbRaw>0.0f))return NAN;
    if(native>last.positionNative)seconds+=(double)last.spbRaw*(native-last.positionNative)/ppq;
    return seconds;
}

// ── THE PPQ, DERIVED AND CROSS-CHECKED. ───────────────────────────────────────────────────────────
struct TimeGridPpq{
    bool ok;const char* error;             // nullptr | the three named refusals
    const char* kind;                      // which relation produced the number
    double ppqExact;int ppq;bool ppqStandard;
    double quartersDerived,quartersResidual;long long quartersInteger;bool quartersIntegral;
    int segmentIndex;                      // the node index the ramping segment ENDS at
    double segmentNativeFrom,segmentNativeTo,segmentSecondsFrom,segmentSecondsTo;
    double segmentBpmFrom,segmentBpmTo;
    double model2Quarters,model2PpqExact;bool model2QuartersIntegral;double model2Residual;
    int rampSegmentsUsable,constantSegmentsUsable;bool segmentsAgree;double ppqSpread;
    long long expectedEndCoordinate;bool crosscheckMatches;
    double tolerance;
};
// One equation, one unknown: the quarters the segment spans, from the host's cached elapsed seconds.
static bool timeGridQuartersFromRamp(double deltaSeconds,double bpm0,double bpm1,double* quarters){
    if(!(deltaSeconds>0.0)||!(bpm0>0.0)||!(bpm1>0.0)||!std::isfinite(bpm0)||!std::isfinite(bpm1))return false;
    if(std::fabs(bpm1-bpm0)<=timeGridRampFraction*bpm0)return false;
    const double ratio=bpm1/bpm0;
    if(!(ratio>0.0)||ratio==1.0)return false;
    *quarters=deltaSeconds*(bpm1-bpm0)/(60.0*std::log(ratio));
    return std::isfinite(*quarters)&&*quarters>0.0;
}
// The signature mapper qualifies the grid separately from the tempo curve.
static bool timeGridBareTempoFrame(const TempoNativeFrame& frame){
    if(!frame.complete||frame.count<1||frame.count>TEMPO_MAP_NODE_CAP)return false;
    for(int i=0;i<frame.count;++i){
        if(!frame.nodes[i].validPayload)return false;
        if(i>0&&!(frame.nodes[i].positionNative>frame.nodes[i-1].positionNative))return false;
    }
    return true;
}

static void timeGridDerivePpq(const TempoNativeFrame& frame,TimeGridPpq& r){
    r.ok=false;r.error="ppq_unestablished";r.kind="unestablished";r.ppq=0;r.ppqExact=NAN;
    r.ppqStandard=false;r.tolerance=timeGridRelativeTolerance;
    if(!frame.complete||frame.count<2||frame.count>1024){
        r.kind="tempo_map_has_no_usable_pair";return;
    }
    // Pass 1: every usable RAMP segment is a measurement of the same unknown, so they are all collected
    // and required to AGREE. One segment is one measurement; two that disagree are a contradiction, not
    // a value to average.
    int best=-1;bool bestIsRamp=false;double bestQuarters=0,bestPpq=0;
    r.rampSegmentsUsable=0;r.constantSegmentsUsable=0;r.segmentsAgree=true;r.ppqSpread=0.0;
    double minPpq=0,maxPpq=0;
    for(int index=0;index+1<frame.count&&index+1<TEMPO_MAP_NODE_CAP;++index){
        const TempoNativeNode& a=frame.nodes[index];
        const TempoNativeNode& b=frame.nodes[index+1];
        if(!a.validPayload||!b.validPayload)continue;
        if(!(b.positionNative>a.positionNative))continue;
        if(!std::isfinite(a.cacheSecondsRaw)||!std::isfinite(b.cacheSecondsRaw))continue;
        const double deltaSeconds=b.cacheSecondsRaw-a.cacheSecondsRaw;
        if(!(deltaSeconds>0.0))continue;
        const double deltaNative=b.positionNative-a.positionNative;
        const double bpmA=60.0/(double)a.spbRaw;
        const double bpmB=60.0/(double)b.spbRaw;
        double quarters=0;
        bool isRamp=false;
        double ppqHere=0;
        if(timeGridQuartersFromRamp(deltaSeconds,bpmA,bpmB,&quarters)){
            ppqHere=deltaNative/quarters;isRamp=true;
        }else if(std::fabs(bpmB-bpmA)<=timeGridRampFraction*bpmA){
            // A CONSTANT segment is a second, independent relation: t = spb * quarters, so
            // ppq = spb * deltaNative / deltaSeconds. It needs no ramp at all.
            quarters=deltaSeconds/(double)a.spbRaw;
            ppqHere=(double)a.spbRaw*deltaNative/deltaSeconds;isRamp=false;
        }else{
            continue;
        }
        if(!std::isfinite(ppqHere)||ppqHere<=0.0||!std::isfinite(quarters)||quarters<=0.0)continue;
        if(best<0){best=index;bestIsRamp=isRamp;bestQuarters=quarters;bestPpq=ppqHere;
                   minPpq=maxPpq=ppqHere;}
        else{
            if(ppqHere<minPpq)minPpq=ppqHere;
            if(ppqHere>maxPpq)maxPpq=ppqHere;
            if(std::fabs(ppqHere-bestPpq)>timeGridRelativeTolerance*(std::fabs(ppqHere)+std::fabs(bestPpq)))
                r.segmentsAgree=false;
        }
        if(isRamp)++r.rampSegmentsUsable;else ++r.constantSegmentsUsable;
    }
    r.ppqSpread=(minPpq>0.0)?(maxPpq-minPpq):0.0;
    if(best<0){
        r.kind=(r.rampSegmentsUsable==0&&r.constantSegmentsUsable==0)
                   ?"no_segment_carries_a_usable_elapsed_seconds_pair"
                   :"derivation_produced_no_finite_number";
        return;
    }
    // The KIND names the relation that actually produced the chosen number, not the family that happens
    // to exist elsewhere in the map. The two families are counted separately and emitted, so a reader
    // can see whether a second relation was available to agree with the first.
    if(bestIsRamp)r.kind="derived_from_a_bpm_linear_ramp_and_the_host_cached_elapsed_seconds";
    else r.kind="derived_from_a_constant_segment_and_the_host_cached_elapsed_seconds";
    const TempoNativeNode& a=frame.nodes[best];
    const TempoNativeNode& b=frame.nodes[best+1];
    r.segmentIndex=best+1;
    r.segmentNativeFrom=a.positionNative;r.segmentNativeTo=b.positionNative;
    r.segmentSecondsFrom=a.cacheSecondsRaw;r.segmentSecondsTo=b.cacheSecondsRaw;
    r.segmentBpmFrom=60.0/(double)a.spbRaw;r.segmentBpmTo=60.0/(double)b.spbRaw;
    r.quartersDerived=bestQuarters;
    r.ppqExact=bestPpq;
    // Model 2, the competing relation, is evaluated on the SAME segment so the selection is visible.
    const double deltaSeconds=b.cacheSecondsRaw-a.cacheSecondsRaw;
    r.model2Quarters=2.0*deltaSeconds/((double)a.spbRaw+(double)b.spbRaw);
    r.model2PpqExact=(r.model2Quarters>0.0)?(r.segmentNativeTo-r.segmentNativeFrom)/r.model2Quarters:NAN;
    r.model2QuartersIntegral=std::isfinite(r.model2Quarters)&&
        std::fabs(r.model2Quarters-std::nearbyint(r.model2Quarters))<=
            timeGridRelativeTolerance*std::fmax(1.0,std::fabs(r.model2Quarters));
    r.model2Residual=std::isfinite(r.model2Quarters)?
        r.model2Quarters-std::nearbyint(r.model2Quarters):NAN;
    r.quartersInteger=(long long)std::llround(bestQuarters);
    r.quartersResidual=bestQuarters-(double)r.quartersInteger;
    r.quartersIntegral=std::fabs(r.quartersResidual)<=
        timeGridRelativeTolerance*std::fmax(1.0,std::fabs(bestQuarters));
    if(!r.quartersIntegral){
        // NOT an integer number of quarters: no integer PPQ follows and none is invented.
        r.kind="quarters_are_not_a_whole_number_under_the_bpm_linear_model";
        return;
    }
    if(!r.segmentsAgree){
        r.error="ppq_crosscheck_failed";
        r.kind="two_usable_segments_disagree_on_ppq";
        return;
    }
    if(r.quartersInteger<1){
        r.error="ppq_crosscheck_failed";
        r.kind="derived_a_non_positive_quarter_count";
        return;
    }
    const double ppqExact=(r.segmentNativeTo-r.segmentNativeFrom)/(double)r.quartersInteger;
    r.ppqExact=ppqExact;
    if(!std::isfinite(ppqExact)||ppqExact<=0.0){
        r.error="ppq_crosscheck_failed";
        r.kind="native_span_div_quarters_is_not_a_positive_finite_number";
        return;
    }
    const long long ppqRounded=std::llround(ppqExact);
    if(std::fabs(ppqExact-(double)ppqRounded)>
       timeGridRelativeTolerance*std::fmax(1.0,std::fabs(ppqExact))){
        r.error="ppq_crosscheck_failed";
        r.kind="native_span_div_quarters_is_not_an_integer";
        return;
    }
    if(ppqRounded<1||ppqRounded>100000){
        r.error="ppq_unestablished";
        r.kind="derived_ppq_outside_any_addressable_range";
        return;
    }
    r.ppq=(int)ppqRounded;
    r.ppqStandard=timeGridPpqIsStandard(r.ppq);
    if(!r.ppqStandard){
        r.error="ppq_unestablished";
        r.kind="derived_ppq_is_an_integer_but_not_a_standard_resolution";
        return;
    }
    // THE CROSS-CHECK THE CALLER ASKED FOR, as an exact integer identity rather than a tolerance.
    r.expectedEndCoordinate=(long long)r.ppq*r.quartersInteger;
    r.crosscheckMatches=r.expectedEndCoordinate==(long long)std::llround(r.segmentNativeTo);
    if(!r.crosscheckMatches){
        r.error="ppq_crosscheck_failed";
        r.kind="ppq_times_quarters_is_not_the_segment_end_coordinate";
        return;
    }
    r.ok=true;r.error=nullptr;
}

// ── THE GRID UNITS. A writer needs "on this grid" as a number, not as a name, and the number must be
// an EXACT tick count or the write lands between ticks. Triplet units are included because the 1/8T and
// 1/16T grids are quarter/3 and quarter/6 -- three in the time of two -- and they are only whole ticks
// on a resolution divisible by 3, which every standard PPQ is and which is CHECKED rather than assumed.
struct TimeGridUnit{const char* name;double quarters;bool triplet;};
static const TimeGridUnit timeGridUnits[]={
    {"1/4",   1.0,        false},
    {"1/8",   0.5,        false},
    {"1/16",  0.25,       false},
    {"1/32",  0.125,      false},
    {"1/8T",  1.0/3.0,    true },
    {"1/16T", 1.0/6.0,    true },
};
static const int timeGridUnitCount=(int)(sizeof(timeGridUnits)/sizeof(timeGridUnits[0]));
static void emitTimeGridUnits(FILE* f,int ppq){
    int integral=0;
    fputs("{\"method\":\"each unit is quarters * ppq; a unit whose tick count is not a whole number is "
          "reported null rather than rounded, because rounding it is exactly the drift this operation "
          "exists to expose\",\"units\":{",f);
    for(int index=0;index<timeGridUnitCount;++index){
        const double ticks=timeGridUnits[index].quarters*(double)ppq;
        const bool whole=std::isfinite(ticks)&&std::fabs(ticks-std::nearbyint(ticks))<1e-9;
        if(whole)++integral;
        if(index)fputc(',',f);
        fprintf(f,"\"%s\":{\"quarters\":",timeGridUnits[index].name);
        timeGridEmitDouble(f,timeGridUnits[index].quarters);
        fputs(",\"native\":",f);
        if(whole)fprintf(f,"%lld",(long long)std::llround(ticks));else fputs("null",f);
        fprintf(f,",\"triplet\":%s}",timeGridUnits[index].triplet?"true":"false");
    }
    fprintf(f,"},\"all_units_integral\":%s,\"integral_units\":%d,\"unit_count\":%d,"
              "\"native_unit\":\"ticks (PPQ); the same unit the tempo nodes' position coordinate uses\","
              "\"how_to_use_it\":\"a writer should require a position whose tick value is an integer "
              "multiple of one of these native sizes, and must not round a musical position into whole "
              "seconds -- on a tempo ramp one second is a different number of ticks at every point\"}",
            integral==timeGridUnitCount?"true":"false",integral,timeGridUnitCount);
}

// ── THE HOST'S OWN SCALAR MAPPER, OPT-IN. `fromScalar`/`toScalar` are vtable slots 5 and 6 of the map
// interface (0x61dd1d0 -> RVAs 0x31dc430 / 0x31dc850, the two rows `identity_slots` already proves).
// They are only called when the caller asks (`host_mapper=1`) and only after both slot pointers have
// been compared with those RVAs, because the value of this op is that the DEFAULT path makes no call
// beyond the ones `inspect_tempo_map` already makes.
struct TimeGridHostMapper{bool requested;bool called;const char* error;
                          double secondsAtSegmentEnd;double nativeOfDerivedSeconds;};
static void timeGridHostMapperProbe(const unsigned char* h,uintptr_t map,double derivedSeconds,
                                    double requestedNative,TimeGridHostMapper& r){
    r.called=false;r.error=nullptr;
    void* vt=nullptr;
    if(!nativePointerAt((void*)map,0,&vt)||vt!=h+tempoOwnerMapVtableRva){
        r.error="map_interface_vtable_is_not_61dd1d0";return;
    }
    void* toScalarSlot=nullptr,*fromScalarSlot=nullptr;
    if(!nativePointerAt((void*)(h+tempoOwnerMapVtableRva),0x30,&toScalarSlot)||
       toScalarSlot!=h+0x31dc850){r.error="map_slot_0x30_is_not_31dc850";return;}
    if(!nativePointerAt((void*)(h+tempoOwnerMapVtableRva),0x28,&fromScalarSlot)||
       fromScalarSlot!=h+0x31dc430){r.error="map_slot_0x28_is_not_31dc430";return;}
    const NativeTimeCall toScalar=reinterpret_cast<NativeTimeCall>(toScalarSlot);
    const NativeTimeCall fromScalar=reinterpret_cast<NativeTimeCall>(fromScalarSlot);
    r.called=true;
    r.secondsAtSegmentEnd=toScalar((void*)map,requestedNative);
    r.nativeOfDerivedSeconds=fromScalar((void*)map,derivedSeconds);
}
static void emitTimeGridHostMapper(FILE* f,const TimeGridHostMapper& r){
    fputs("{\"requested\":true,\"called\":",f);
    fputs(r.called?"true":"false",f);
    fputs(",\"error\":",f);
    if(r.error)jsonString(f,r.error);else fputs("null",f);
    fputs(",\"seconds_at_requested_native\":",f);timeGridEmitDouble(f,r.secondsAtSegmentEnd);
    fputs(",\"native_of_derived_seconds\":",f);timeGridEmitDouble(f,r.nativeOfDerivedSeconds);
    fputs(",\"agreement\":\"compare native_of_derived_seconds with mapping.native: they are produced by "
          "two independent paths -- this bridge's integral plus the derived ppq, and the host's own "
          "seconds->native conversion -- so agreement is a JOINT confirmation of both, and disagreement "
          "means one of them is wrong and neither may be used\"}",f);
}

// ── THE TIME SIGNATURE (P4). READ NATIVELY, FROM THE PROJECT CLASS ITSELF. ────────────────────────
// WHERE IT COMES FROM, in one line: the project-class constructor 0x31bebf0 stores the tempo owner at
// class+0xf8 and, sixteen bytes later, stores at class+0x100 a 0x1b8-byte object built by ctor 0x31cf5d0
// as `(this, numerator=4, denominator=4)` -- the default signature. That object owns a list of 0x60-byte
// signature events whose `uint16 numerator` is at +0x50 and `uint16 denominator` at +0x52 (pinned in
// tempo_map.inc, with the four independent proofs listed there).
//
// WHY THE WALK BELOW IS NOT A NEW ABI. It is `captureTempoNativeFrame`'s iteration applied to a second
// owner: slot 28 of the owner's GENERIC interface is 0x31a9890 on BOTH owners -- [0x61db138+0xe0] ==
// [0x61dd068+0xe0], and slots 3 and 4 are identical too. That call is already made live by the tempo
// read, so this walk adds no call shape the host has not already been asked for.
//
// WHAT IS GATED BEFORE ANY OFFSET IS READ: the owner's five interface words and the collection's vtable
// (all inside findTimeSignatureOwner, call-free), the iterator's identity, and then PER EVENT its three
// interface words -- only after those three hold is +0x48..+0x5b read. An event whose vtables do not
// hold stops the walk with a named error rather than being decoded.
struct TimeGridSignatureEvent {
    uintptr_t primary,generic;long long position;
    int numerator,denominator,subNumerator1;
};
// Build 46: heap storage for the signature list. A write past the end grows it (the fixtures and the Snapshot
// re-anchor write rows 0..count-1 in order); a read past the end returns a zero event, never out-of-bounds memory.
struct TimeGridSignatureEvents {
    std::vector<TimeGridSignatureEvent> v;
    TimeGridSignatureEvent& operator[](size_t i){if(i>=v.size())v.resize(i+1,TimeGridSignatureEvent{});return v[i];}
    const TimeGridSignatureEvent& operator[](size_t i)const{static const TimeGridSignatureEvent none{};return i<v.size()?v[i]:none;}
    void clear(){v.clear();}
};
using TimeSigStarts=std::vector<long long>;
struct TimeGridSignature {
    bool ok;const char* error;
    TimeSignatureOwnerFind ownerFind;
    int count,distinct,selectedIndex,unsane;
    bool allAgree,truncated,additive;
    int numerator,denominator,beatsPerBar,beatUnit;
    long long selectedPosition,requestedAt;
    TimeGridSignatureEvents events;
};
// A signature is SANE when its two words are the shapes a meter can have: a positive numerator inside a
// wide bound, and a denominator that is a power of two (1,2,4,8,...). This is a SHAPE test, not a musical
// judgement -- 64/128 passes it, and the reply says so rather than pretending to judge taste.
static bool timeGridSignatureSane(int numerator,int denominator){
    if(numerator<1||numerator>64)return false;
    if(denominator<1||denominator>128)return false;
    if((denominator&(denominator-1))!=0)return false;
    return true;
}
// The host's own arithmetic, verbatim: 0x31cf795..0x31cf7c1 computes
//     units_per_bar = (int16)[event+0x50] * (0x780 / (int16)[event+0x52])
// with 0x780 = 1920 = 4*480 = 4*PPQ, and INTEGER division (idiv). Reproduced here in integers so that a
// difference between this file and the host would be a real difference and not a rounding artefact.
static long long timeGridHostUnitsPerBar(int numerator,int denominator){
    if(denominator<=0)return timeSigNativeUnitsPerFourQuarters;
    return (long long)numerator*
           (long long)(timeSigNativeUnitsPerFourQuarters/denominator);
}
static bool timeGridSignatureArithmeticPin(const unsigned char* h){
    static constexpr const auto& bytes = ::compat_pins::tokens.k1292;
    return readableNative(h+0x31cf795,sizeof(bytes))&&! compat_pins::compare(h+0x31cf795,bytes,sizeof(bytes));
}
// Event+0x48 is BAR, proved by persistence literal Bar and formal mapper slot9.
// Exact checked integer integration matches host numerator * integer(1920/den).
static bool timeGridSignatureNativeAnchors(const TimeGridSignature& s,long long* starts){
    if(!starts||s.truncated||s.unsane||s.count<=0||s.events[0].position!=0)return false;
    starts[0]=0;
    for(int i=0;i<s.count;++i){
        const auto& e=s.events[i];
        if(!timeGridSignatureSane(e.numerator,e.denominator)||timeSigNativeUnitsPerFourQuarters%e.denominator)return false;
        if(i==0)continue;
        const auto& prev=s.events[i-1];
        if(e.position<=prev.position||prev.position<0)return false;
        const long long delta=e.position-prev.position;
        const long long span=timeGridHostUnitsPerBar(prev.numerator,prev.denominator);
        if(span<=0||delta>(LLONG_MAX-starts[i-1])/span)return false;
        starts[i]=starts[i-1]+delta*span;
    }
    return true;
}
static bool timeGridSignatureNativeAnchors(const TimeGridSignature& s,TimeSigStarts& starts){
    try{starts.assign((size_t)(s.count>0?s.count:1),0);}catch(const std::bad_alloc&){starts.clear();return false;}
    return timeGridSignatureNativeAnchors(s,starts.data());
}
static void timeGridReadSignature(const unsigned char* h,uintptr_t projectClass,long long atNative,
                                  TimeGridSignature& s){
    s.ok=false;s.error=nullptr;s.count=s.distinct=s.selectedIndex=s.unsane=0;
    s.allAgree=false;s.truncated=false;s.additive=false;
    s.numerator=s.denominator=s.beatsPerBar=s.beatUnit=0;
    s.selectedPosition=0;s.requestedAt=atNative;
    s.events.clear();
    s.ownerFind=findTimeSignatureOwner(h,projectClass);
    if(!timeGridSignatureArithmeticPin(h)){s.error="signature_arithmetic_pin_mismatch";return;}
    if(!s.ownerFind.ok){s.error=s.ownerFind.error?s.ownerFind.error:"signature_owner_not_found";return;}
    // ── THE WALK. NO CALL AT ALL. The signature owner's events are a plain MListNode chain: the head is
    // `[collection+0xb0]` and the forward link is `[node+0x10]`, both of which are single instructions in
    // the host's own iterator (pinned byte for byte by findTimeSignatureOwner, and re-emitted in
    // owner_path.list_pins). The tempo owner's slot-28 child iterator is deliberately NOT used: on the
    // live host it does not hold on this class (measured 2026-10-24, signature_child_iterator_*), and a
    // list walk needs no ABI guess at all. Each node's three interface words are checked BEFORE its
    // payload is read, and a node that fails stops the walk with a named error.
    void* raw=nullptr;
    if(!nativePointerAt((void*)s.ownerFind.sigCollection,timeSigCollectionHeadOffset,&raw)||!raw){
        s.error="signature_event_list_empty";return;
    }
    uintptr_t node=(uintptr_t)raw;
    bool complete=true,capHit=false,nodeFailed=false,cycle=false;
    // R57 (build 47): the 256 cap was also the cycle guard. A visited set refuses a repeated node on the FIRST repeat
    // (signature_event_list_cyclic); the node ceiling stays only for a true (acyclic) length.
    std::unordered_set<uintptr_t> visited;
    while(node){
        if(s.count>=TIME_SIG_WALK_CEILING){complete=false;capHit=true;break;}
        bool fresh=false;
        try{fresh=visited.insert(node).second;}catch(const std::bad_alloc&){complete=false;nodeFailed=true;break;}
        if(!fresh){complete=false;cycle=true;break;}
        void* primaryVt=nullptr;void* genericVt=nullptr;void* thirdVt=nullptr;
        const bool role=
            nativePointerAt((void*)node,0,&primaryVt)&&primaryVt==h+timeSigEventPrimaryVtableRva&&
            nativePointerAt((void*)(node+0x20),0,&genericVt)&&genericVt==h+timeSigEventGenericVtableRva&&
            nativePointerAt((void*)(node+0x40),0,&thirdVt)&&thirdVt==h+timeSigEventThirdVtableRva&&
            readableNative((void*)(node+timeSigEventPositionOffset),timeSigEventPayloadBytes);
        if(!role){complete=false;nodeFailed=true;break;}
        TimeGridSignatureEvent* grown=nullptr;
        try{grown=&s.events[(size_t)s.count];}catch(const std::bad_alloc&){complete=false;nodeFailed=true;break;}
        ++s.count;TimeGridSignatureEvent& e=*grown;
        e.primary=node;e.generic=node+0x20;
        short numerator=0,denominator=0,sub1=0;
        memcpy(&e.position,(void*)(node+timeSigEventPositionOffset),8);
        memcpy(&numerator,(void*)(node+timeSigEventNumeratorOffset),2);
        memcpy(&denominator,(void*)(node+timeSigEventDenominatorOffset),2);
        memcpy(&sub1,(void*)(node+timeSigEventSubNumerator1Offset),2);
        e.numerator=(int)numerator;e.denominator=(int)denominator;e.subNumerator1=(int)sub1;
        if(!nativePointerAt((void*)node,timeSigEventForwardLinkOffset,&raw)){complete=false;nodeFailed=true;break;}
        node=(uintptr_t)raw;
    }
    s.truncated=!complete;
    if(s.count<=0){s.error=nodeFailed?"signature_event_walk_incomplete":"signature_event_list_empty";return;}
    // Two different faults, two different words: a list longer than the bound (or cyclic) is a statement
    // about the LIST; a node that failed its own three-vtable gate is a statement about the PAYLOAD.
    if(cycle){s.error="signature_event_list_cyclic";return;}
    if(capHit){s.error="signature_event_list_too_long_or_cyclic";return;}
    if(nodeFailed){s.error="signature_event_walk_incomplete";return;}
    for(int index=0;index<s.count;++index){
        if(!timeGridSignatureSane(s.events[index].numerator,s.events[index].denominator))++s.unsane;
    }
    if(s.unsane==s.count){s.error="signature_payload_unassessed";return;}
    // DISTINCT METERS. Two events with different (numerator,denominator) mean the project changes meter,
    // and then "the" beats-per-bar is only valid inside a segment. That is reported, never averaged.
    for(int index=0;index<s.count;++index){
        bool seen=false;
        for(int prior=0;prior<index;++prior)
            if(s.events[prior].numerator==s.events[index].numerator&&
               s.events[prior].denominator==s.events[index].denominator){seen=true;break;}
        if(!seen)++s.distinct;
    }
    // Select by derived native anchor, never compare raw bar index with ticks.
    TimeSigStarts nativeStarts;
    const bool nativeAnchorsQualified=timeGridSignatureNativeAnchors(s,nativeStarts);
    int chosen=0;
    if(nativeAnchorsQualified){
        for(int i=1;i<s.count;++i)if(nativeStarts[i]<=atNative)chosen=i;
    }
    if(chosen<0){s.error="signature_payload_unassessed";return;}
    s.selectedIndex=chosen;
    s.numerator=s.events[chosen].numerator;
    s.denominator=s.events[chosen].denominator;
    s.beatsPerBar=s.numerator;
    s.beatUnit=s.denominator;
    s.selectedPosition=nativeAnchorsQualified?nativeStarts[chosen]:0;
    s.allAgree=s.distinct==1;
    s.additive=false;
    for(int index=0;index<s.count;++index)if(s.events[index].subNumerator1!=0)s.additive=true;
    s.ok=true;
}
static void emitTimeGridSignature(FILE* f,const TimeGridSignature& s,int ppq,
                                  const unsigned char* h){
    fputs("{\"value\":",f);
    if(s.ok)fprintf(f,"\"%d/%d\"",s.numerator,s.denominator);else jsonString(f,"unassessed");
    fputs(",\"numerator\":",f);
    if(s.ok)fprintf(f,"%d",s.numerator);else fputs("null",f);
    fputs(",\"denominator\":",f);
    if(s.ok)fprintf(f,"%d",s.denominator);else fputs("null",f);
    fputs(",\"beats_per_bar\":",f);
    if(s.ok)fprintf(f,"%d",s.beatsPerBar);else fputs("null",f);
    fputs(",\"beat_unit\":",f);
    if(s.ok)fprintf(f,"%d",s.beatUnit);else fputs("null",f);
    fputs(",\"quarters_per_bar\":",f);
    timeGridEmitDouble(f,s.ok?((double)s.numerator*4.0/(double)s.denominator):NAN);
    fputs(",\"units_per_bar_native\":",f);
    if(s.ok)fprintf(f,"%lld",timeGridHostUnitsPerBar(s.numerator,s.denominator));else fputs("null",f);
    fputs(",\"source\":",f);
    jsonString(f,s.ok?"native_signature_event_list":"unassessed");
    fprintf(f,",\"read_from\":\"project_class+0x100 (== project+0x68), event field +0x50 numerator / +0x52 "
               "denominator\",\"event_count\":%d,\"distinct_signatures\":%d,\"all_events_agree\":%s,"
               "\"additive_components_present\":%s,\"events_truncated\":%s,\"unsane_events\":%d,"
               "\"selected_index\":%d,\"selected_position_native\":%lld,\"requested_native\":%lld,",
            s.count,s.distinct,s.allAgree?"true":"false",s.additive?"true":"false",
            s.truncated?"true":"false",s.unsane,s.ok?s.selectedIndex:-1,s.selectedPosition,s.requestedAt);
    TimeSigStarts nativeStarts;
    const bool nativeAnchorsQualified=s.ok&&timeGridSignatureNativeAnchors(s,nativeStarts);
    fputs("\"events\":[",f);
    for(int i=0;i<s.count;++i){
        if(i)fputc(',',f);
        const auto& e=s.events[i];
        fprintf(f,"{\"position_raw\":%lld,\"position_bar_index\":%lld,\"position_semantics\":\"zero_based_bar_index\","
                  "\"numerator\":%d,\"denominator\":%d,\"sub_numerator_1_raw\":%d,\"position_native\":",
                  e.position,e.position,e.numerator,e.denominator,e.subNumerator1);
        if(nativeAnchorsQualified)fprintf(f,"%lld",nativeStarts[i]);else fputs("null",f);
        fputc('}',f);
    }
    fprintf(f,"],\"events_complete\":%s,\"event_position_native_qualified\":%s,"
              "\"native_anchor_basis\":\"raw_bar0_is_native0_mathematical_bar1_not_ruler\","
              "\"additive_grouping\":\"unqualified_raw_metadata_only\",",
            s.ok&&!s.truncated&&s.unsane==0?"true":"false",nativeAnchorsQualified?"true":"false");
    // THE CROSS-CHECK THE CALLER ASKED FOR, both sides spelled out as arithmetic.
    if(s.ok){
        const long long host=timeGridHostUnitsPerBar(s.numerator,s.denominator);
        const double requested=(double)s.numerator*((double)ppq*4.0/(double)s.denominator);
        fprintf(f,"\"crosscheck\":{\"host_expression\":\"numerator * (0x780 / denominator), INTEGER "
                   "division, at 0x31cf795\",\"host_constant\":%d,\"host_units_per_bar\":%lld,"
                   "\"requested_expression\":\"numerator * (ppq * 4 / denominator)\",\"ppq\":%d,"
                   "\"requested_units_per_bar\":",
                timeSigNativeUnitsPerFourQuarters,host,ppq);
        timeGridEmitDouble(f,requested);
        fprintf(f,",\"matches\":%s,\"why\":\"0x780 is the host's own 4*PPQ constant (4*480) compiled into "
                   "its mapper, and integer division 0x780/denominator is exact for every power-of-two "
                   "denominator up to 128, so the two expressions must agree EXACTLY, not within a "
                   "tolerance. Agreement confirms both the numerator/denominator field roles and that "
                   "ppq really is 480 on this host\"}",
                (std::isfinite(requested)&&std::fabs(requested-(double)host)<1e-9)?"true":"false");
    }else{
        fputs("\"crosscheck\":{\"evaluated\":false,\"why\":\"a cross-check needs a signature; nothing was "
              "read\"}",f);
    }
    fputs(",\"error\":",f);
    if(s.error)jsonString(f,s.error);else fputs("null",f);
    fputs(",\"owner_path\":",f);
    emitTimeSignatureOwnerFind(f,s.ownerFind,h);
    if(!s.ok){
        fputs(",\"reason\":\"the signature is read ONLY from the owner at project_class+0x100 after six "
              "vtable words hold, and only from events whose three interface words hold. One of those "
              "failed, so NO value is reported. 4/4 is not emitted as a fallback: 1920 ticks is one bar "
              "of 4/4 AND two bars of 2/4, so a guess would be invisible in every number here.\","
              "\"what_would_settle_it\":\"owner_path names the hop that did not verify; run "
              "inspect_tempo_owner_walk, whose derived_signature_owner_slot probes the same slot and "
              "calls nothing, and whose census rows carry a sig_chain_complete bit per slot\"",f);
    }
    fputs("}",f);
}
static void emitTimeGridBarSpan(FILE* f,const TimeGridSignature& s,int ppq){
    if(!s.ok){
        fputs("{\"value\":\"unknown\",\"quarters_per_bar\":null,\"native_per_bar\":null,"
              "\"reason\":\"by construction from time_signature: unassessed. bars = ticks/(ppq*quarters "
              "per bar), so without the signature there is no bar span to report. This field exists "
              "(rather than being omitted) so a caller can tell 'not established' from 'not asked "
              "for'.\"}",f);
        return;
    }
    const double quartersPerBar=(double)s.numerator*4.0/(double)s.denominator;
    fputs("{\"value\":",f);
    if(s.allAgree)jsonString(f,"established");else jsonString(f,"established_per_segment");
    fputs(",\"quarters_per_bar\":",f);timeGridEmitDouble(f,quartersPerBar);
    fputs(",\"native_per_bar\":",f);
    timeGridEmitDouble(f,(double)timeGridHostUnitsPerBar(s.numerator,s.denominator));
    fprintf(f,",\"basis\":\"quarters_per_bar = numerator * 4 / denominator = %d*4/%d; native_per_bar = "
               "numerator * (4*ppq/denominator) = %d*(4*%d/%d) -- the same identity the host's own mapper "
               "evaluates at 0x31cf795\",",
            s.numerator,s.denominator,s.numerator,ppq,s.denominator);
    fprintf(f,"\"per_segment\":%s,\"note\":",s.allAgree?"false":"true");
    if(s.allAgree)
        jsonString(f,"every signature event in this project carries the same meter, so one bar span is "
                     "valid everywhere in the tempo map");
    else
        jsonString(f,"this project carries more than one meter, so a single bar span is valid only "
                     "inside the segment the selected event covers; distinct_signatures in time_signature "
                     "says how many, and bar_beat_of reports the signature it used");
    fputs("}",f);
}

// ── THE OPERATION. ────────────────────────────────────────────────────────────────────────────────
static void inspectTimeGrid(FILE* f,const char* argument){
    double wantQuarters=NAN;bool wantMapping=false,wantHostMapper=false;
    if(argument&&*argument){
        char sections[160]={0};
        if(strlen(argument)>=sizeof(sections)){controlError(f,"time_grid_argument_too_long_refused_not_truncated");return;}   // build 46: was a silent truncation to a shorter, still-parsable request
        strncpy_s(sections,sizeof(sections),argument,sizeof(sections)-1);
        char* cursor=sections;
        while(*cursor){
            char* end=cursor;while(*end&&*end!=',')++end;
            const bool last=(*end==0);*end=0;
            if(!_strnicmp(cursor,"quarters=",9)){
                char* tail=nullptr;const double value=strtod(cursor+9,&tail);
                if(tail==cursor+9||!std::isfinite(value)||value<0){
                    controlError(f,"invalid_time_grid_quarters");return;
                }
                wantQuarters=value;wantMapping=true;
            }else if(!_strnicmp(cursor,"host_mapper=",12)){
                if(!strcmp(cursor+12,"1"))wantHostMapper=true;
                else {controlError(f,"unknown_time_grid_host_mapper_value");return;}
            }else{controlError(f,"unknown_time_grid_section");return;}
            if(last)break;cursor=end+1;
        }
    }
    auto h=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    // ── THE PROFILE GATE. Nothing is decoded unless the six byte pins of the node layout hold on THIS
    // image. This is `inspect_tempo_map`'s gate, reused rather than re-invented, so a grid answer and a
    // map answer can never be produced from two different layouts.
    if(!tempoNodeSnapshotBinary(h)){
        const char* failed=tempoNodeSnapshotWhichPin(h);
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,"
              "\"history_command_submitted\":false,\"operation\":\"inspect_time_grid\","
              "\"grid_reported\":false,\"error\":\"tempo_map_unavailable\","
              "\"underlying_profile_error\":\"tempo_node_profile_unassessed\",\"failed_pin\":",f);
        if(failed)jsonString(f,failed);else fputs("null",f);
        fputs(",\"profile_gate_pins\":",f);
        emitTempoPinTable(f,h);
        fputs(",\"why\":\"at least one site in tempoNodeSnapshotBinary does not hold on THIS image, so "
              "no offset of any live object was read and NO grid value is reported. The refusal is "
              "about the site named in failed_pin and nothing wider.\","
              "\"next\":\"compare failed_pin_site.observed_hex with expected_hex in "
              "the profile_gate_pins of inspect_tempo_map, which emits the same table with the observed "
              "bytes.\"}",f);
        return;
    }
    // ── THE OWNER. Same pointer path as `inspect_tempo_map`, same refusals, same evidence object. The
    // grid is read from the SAME nodes a map answer is read from, so a caller can never have a grid
    // derived from one object graph and a tempo from another.
    TempoMapOwnerFind found=tempoMapFindOwner(h);
    if(found.error){
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,"
              "\"history_command_submitted\":false,\"operation\":\"inspect_time_grid\","
              "\"grid_reported\":false,\"error\":\"tempo_map_unavailable\","
              "\"underlying_owner_error\":",f);
        jsonString(f,found.error);
        fputs(",\"owner_path\":",f);
        emitTempoOwnerPath(f,found);
        fputs(",\"why\":\"the grid is expressed in the tempo nodes' own position coordinate, so the "
              "nodes must be reachable before any grid value can be named. owner_path.failed_step is "
              "the hop that did not verify; nothing was decoded.\","
              "\"next\":\"run inspect_tempo_owner_walk (it censuses the same slots and calls nothing), "
              "or inspect_tempo_map for the identical refusal with the identical path.\"}",f);
        releaseTempoMapOwnerFind(found);
        return;
    }
    static TempoNativeFrame frame;
    BridgeUnknown* generic=reinterpret_cast<BridgeUnknown*>(found.generic);
    const bool captured=captureTempoNativeFrame(generic,h,frame);
    const uintptr_t mapPointer=found.map;
    float fastBpm=0;unsigned char fastMode=0;bool mapReadable=false;
    if(readableNative(reinterpret_cast<void*>(mapPointer),tempoMapFastModeOffset+1)){
        memcpy(&fastBpm,reinterpret_cast<void*>(mapPointer+tempoMapFastBpmOffset),sizeof(fastBpm));
        memcpy(&fastMode,reinterpret_cast<void*>(mapPointer+tempoMapFastModeOffset),sizeof(fastMode));
        mapReadable=true;
    }
    if(!captured){
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,"
              "\"history_command_submitted\":false,\"operation\":\"inspect_time_grid\","
              "\"grid_reported\":false,\"error\":\"tempo_map_unavailable\","
              "\"underlying_owner_error\":\"tempo_node_frame_capture_failed\",\"owner_path\":",f);
        emitTempoOwnerPath(f,found);
        fputs(",\"why\":\"the owner verified but its node collection did not yield a frame in which "
              "every node's three vtables and the first-node getter held, so there is no coordinate to "
              "call a grid. This is a statement about the node frame, not about the project's tempo.\","
              "\"next\":\"run inspect_tempo_map: its node_count/complete fields come from the same call "
              "and say whether the failure is the collection or the payload.\"}",f);
        releaseTempoMapOwnerFind(found);
        return;
    }
    // Reuse the signature reader's byte-pinned host scale and current native
    // meter anchors for every bare grid. The cached seconds of a jump or ramp
    // do not determine the PPQ here.
    if(!wantMapping){
        if(!timeGridBareTempoFrame(frame)){
            fputs("\"ok\":false,\"read_only\":true,\"operation\":\"inspect_time_grid\","
                  "\"grid_reported\":false,\"error\":\"tempo_map_unavailable\","
                  "\"underlying_owner_error\":\"tempo_node_frame_incomplete_or_unordered\"}",f);
            releaseTempoMapOwnerFind(found);return;
        }
        static TimeGridSignature bareSignature;
        timeGridReadSignature(h,found.projectClass,0,bareSignature);
        TimeSigStarts nativeStarts;
        if(bareSignature.ok&&timeGridSignatureNativeAnchors(bareSignature,nativeStarts)){
            const int qualifiedPpq=timeSigNativeUnitsPerFourQuarters/4;
            fprintf(f,"\"ok\":true,\"read_only\":true,\"operation\":\"inspect_time_grid\","
                      "\"grid_reported\":true,\"ppq\":%d,\"profile_gate\":\"tempoNodeSnapshotBinary:passed\","
                      "\"ppq_source\":{\"kind\":\"pinned_native_signature_arithmetic_whole_note_divided_by_four\","
                      "\"instruction_rva\":\"31cf795\",\"whole_note_units\":%d,\"pin_verified\":true,"
                      "\"host_musical_position_acceptance\":false},\"time_signature\":",
                    qualifiedPpq,timeSigNativeUnitsPerFourQuarters);
            emitTimeGridSignature(f,bareSignature,qualifiedPpq,h);
            fputs(",\"grid_units\":",f);emitTimeGridUnits(f,qualifiedPpq);
            fputs(",\"bar_span\":",f);emitTimeGridBarSpan(f,bareSignature,qualifiedPpq);
            fputs(",\"nodes\":",f);emitTempoNativeFrame(f,frame);
            fputs(",\"fast_path_bpm\":",f);timeGridEmitDouble(f,mapReadable?fastBpm:NAN);
            fprintf(f,",\"fast_path_mode\":%s,\"mapping\":{\"requested\":false},"
                      "\"ruler_offset_qualified\":false,\"write_permission\":false}",mapReadable?(fastMode?"true":"false"):"null");
        }else{
            fputs("\"ok\":false,\"read_only\":true,\"operation\":\"inspect_time_grid\","
                  "\"grid_reported\":false,\"error\":\"time_signature_unavailable\",\"time_signature\":",f);
            emitTimeGridSignature(f,bareSignature,0,h);
            fputc('}',f);
        }
        releaseTempoMapOwnerFind(found);return;
    }
    // The optional mapping diagnostic still has to qualify the tempo integral.
    TimeGridPpq ppq{};
    timeGridDerivePpq(frame,ppq);
    if(!ppq.ok){
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,"
              "\"history_command_submitted\":false,\"operation\":\"inspect_time_grid\","
              "\"grid_reported\":false,\"error\":",f);
        jsonString(f,ppq.error?ppq.error:"ppq_unestablished");
        fputs(",\"ppq_kind\":",f);
        jsonString(f,ppq.kind?ppq.kind:"unestablished");
        fprintf(f,",\"ramp_segments_usable\":%d,\"constant_segments_usable\":%d,"
                   "\"segments_agree\":%s,\"ppq_spread\":",ppq.rampSegmentsUsable,
                ppq.constantSegmentsUsable,ppq.segmentsAgree?"true":"false");
        timeGridEmitDouble(f,ppq.ppqSpread);
        fputs(",\"quarters_derived\":",f);timeGridEmitDouble(f,ppq.quartersDerived);
        fprintf(f,",\"quarters_integer\":%lld,\"quarters_residual\":",ppq.quartersInteger);
        timeGridEmitDouble(f,ppq.quartersResidual);
        fputs(",\"ppq_exact_before_rounding\":",f);timeGridEmitDouble(f,ppq.ppqExact);
        fputs(",\"model_bpm_linear\":{\"quarters\":",f);timeGridEmitDouble(f,ppq.quartersDerived);
        fprintf(f,",\"quarters_integral\":%s}",ppq.quartersIntegral?"true":"false");
        fputs(",\"model_spb_linear\":{\"quarters\":",f);timeGridEmitDouble(f,ppq.model2Quarters);
        fprintf(f,",\"quarters_integral\":%s,\"ppq_exact\":",ppq.model2QuartersIntegral?"true":"false");
        timeGridEmitDouble(f,ppq.model2PpqExact);
        fputs("}",f);
        fputs(",\"refused_evidence\":{\"note\":\"every number above is an INPUT to the refused "
              "derivation, placed under this key so no field of this reply can be mistaken for a "
              "reported ppq or a reported grid\",\"nodes\":",f);
        emitTempoNativeFrame(f,frame);
        fputs("}",f);
        fputs(",\"owner_path\":",f);
        emitTempoOwnerPath(f,found);
        fputs(",\"why\":\"a ppq is only reported when ONE relation yields a whole number of quarters, "
              "an integer resolution, a standard resolution, and an exact coordinate identity. Any one "
              "of those failing means the tempo map's own numbers do not determine a grid, and picking "
              "the nearest value would put every later writer on a grid the host does not have.\","
              "\"next\":\"if this repeats on a project with a CONSTANT tempo, that is expected and "
              "informative: with no ramp segment there is no elapsed-seconds relation to invert, and "
              "no operation in this bridge reads a PPQ value directly. Record it; do not widen the "
              "tolerance to make it pass.\"}",f);
        releaseTempoMapOwnerFind(found);
        return;
    }
    // ── THE SUCCESS REPLY. Everything the caller needs to judge it is IN the reply: the pins, the
    // identity slots, the path, the frame, the derivation and the grid.
    fputs("\"ok\":true,\"read_only\":true,\"playhead_moved\":false,"
          "\"history_command_submitted\":false,\"operation\":\"inspect_time_grid\",\"grade\":\"P3-a\","
          "\"grid_reported\":true,\"position_basis\":\"musical_ppq\","
          "\"tempo_independence\":\"the grid below is derived from the tempo nodes' POSITION coordinate "
          "only. The tempo map is consulted for one thing only: inverting its own cached elapsed seconds "
          "so the coordinate can be expressed in quarters. Change the tempo and this grid does not "
          "change; change the PPQ and the tempo does not change. That separation is what a write tool "
          "needs and what a seconds-based argument cannot express.\",",f);
    fprintf(f,"\"ppq\":%d,\"ppq_is_integer\":true,\"ppq_standard_resolution\":%s,"
              "\"ppq_standard_set\":[",ppq.ppq,ppq.ppqStandard?"true":"false");
    for(int index=0;index<timeGridStandardPpqCount;++index){
        if(index)fputc(',',f);
        fprintf(f,"%d",timeGridStandardPpq[index]);
    }
    fputs("],",f);
    fputs("\"ppq_source\":{\"kind\":",f);
    jsonString(f,ppq.kind?ppq.kind:"unestablished");
    fprintf(f,",\"equation\":\"Q = t*(bpm1-bpm0)/(60*ln(bpm1/bpm0)); ppq = deltaNative/Q\","
               "\"model\":\"BPM linear in the position coordinate (bpm(u) = bpm0 + (bpm1-bpm0)"
               "*(u-u0)/deltaU); SPB linear in the coordinate is the competing model and is emitted "
               "alongside so the selection is visible\","
               "\"segment_ends_at_node_index\":%d,\"segment_native_from\":",ppq.segmentIndex);
    timeGridEmitDouble(f,ppq.segmentNativeFrom);
    fputs(",\"segment_native_to\":",f);timeGridEmitDouble(f,ppq.segmentNativeTo);
    fputs(",\"segment_seconds_from\":",f);timeGridEmitDouble(f,ppq.segmentSecondsFrom);
    fputs(",\"segment_seconds_to\":",f);timeGridEmitDouble(f,ppq.segmentSecondsTo);
    fputs(",\"segment_bpm_from\":",f);timeGridEmitDouble(f,ppq.segmentBpmFrom);
    fputs(",\"segment_bpm_to\":",f);timeGridEmitDouble(f,ppq.segmentBpmTo);
    fputs(",\"delta_seconds\":",f);
    timeGridEmitDouble(f,ppq.segmentSecondsTo-ppq.segmentSecondsFrom);
    fputs(",\"delta_native\":",f);
    timeGridEmitDouble(f,ppq.segmentNativeTo-ppq.segmentNativeFrom);
    fputs(",\"quarters_derived\":",f);timeGridEmitDouble(f,ppq.quartersDerived);
    fprintf(f,",\"quarters_integer\":%lld,\"quarters_residual\":",ppq.quartersInteger);
    timeGridEmitDouble(f,ppq.quartersResidual);
    fputs(",\"ppq_exact_before_rounding\":",f);timeGridEmitDouble(f,ppq.ppqExact);
    fprintf(f,",\"relative_tolerance\":%.17g,\"ramp_segments_usable\":%d,"
               "\"constant_segments_usable\":%d,\"segments_agree\":%s,"
               "\"one_equation_one_unknown\":%s,",timeGridRelativeTolerance,ppq.rampSegmentsUsable,
            ppq.constantSegmentsUsable,ppq.segmentsAgree?"true":"false",
            (ppq.rampSegmentsUsable+ppq.constantSegmentsUsable)<=1?"true":"false");
    fputs("\"independent_confirmation\":\"an ANSWER TO A DIFFERENT QUESTION than ppq: it says the "
          "measured seconds and the measured BPM pair pin ONE quarter count under ONE model. It does "
          "not independently confirm the model. Two things would and are named rather than claimed: a "
          "SECOND usable segment must agree (ramp_segments_usable + constant_segments_usable above; "
          "agreement is enforced, and disagreement refuses), and `host_mapper=1` asks the host's own "
          "seconds<->native conversion to convert the derived seconds back to a coordinate.\",",f);
    fputs("\"model_bpm_linear\":{\"quarters\":",f);timeGridEmitDouble(f,ppq.quartersDerived);
    fprintf(f,",\"quarters_integral\":%s,\"selected\":true}",ppq.quartersIntegral?"true":"false");
    fputs(",\"model_spb_linear\":{\"quarters\":",f);timeGridEmitDouble(f,ppq.model2Quarters);
    fputs(",\"quarters_residual\":",f);
    timeGridEmitDouble(f,ppq.model2Residual);
    fprintf(f,",\"quarters_integral\":%s,\"ppq_exact\":",ppq.model2QuartersIntegral?"true":"false");
    timeGridEmitDouble(f,ppq.model2PpqExact);
    fputs(",\"selected\":false,\"why_not\":\"it is the SAME ONE MEASUREMENT read through the other "
          "model; it is emitted so the selection can be checked, not to offer a choice. On the live "
          "project it yields a non-integer quarter count and a ppq no host uses, which is what makes "
          "the selection discriminating rather than arbitrary.\"}},",f);
    // THE CROSS-CHECK, in the exact shape the caller asked for.
    fprintf(f,"\"ppq_crosscheck\":{\"node1_native\":%lld,\"quarters_of_the_segment\":%lld,"
              "\"expected_4_quarters\":%lld,\"matches\":%s,"
              "\"identity\":\"ppq * quarters_of_the_segment == node1_native, compared as integers and "
              "not within a tolerance\","
              "\"field_name_note\":\"`expected_4_quarters` keeps the name the caller asked for. Its "
              "value is ppq * quarters_of_the_segment, and quarters_of_the_segment is DERIVED from the "
              "host's cached elapsed seconds -- 4 on the live project -- so a mismatch would be a real "
              "contradiction and refuses rather than being reconciled by picking a value\","
              "\"node1_native_note\":\"the END coordinate of the ramping segment the derivation used; "
              "node index 1 on the live project, position 0 -> 1920\"},",
            (long long)std::llround(ppq.segmentNativeTo),ppq.quartersInteger,ppq.expectedEndCoordinate,
            ppq.crosscheckMatches?"true":"false");
    fputs("\"grid_units\":",f);
    emitTimeGridUnits(f,ppq.ppq);
    // ── THE TIME SIGNATURE, READ NATIVELY (P4). Done here, before the reply, because `bar_span` and the
    // bar/beat mapping are derived from it and must not be emitted as two independent guesses.
    // The coordinate the signature is evaluated AT: the mapped coordinate when the caller supplied
    // `quarters=`, otherwise 0 (the signature in force at the start of the project). Reading it at 0 is
    // what makes this a property of the project rather than of the playhead -- nothing is moved.
    const long long signatureAtNative=wantMapping?(long long)std::llround(wantQuarters*(double)ppq.ppq):0;
    static TimeGridSignature signature;
    timeGridReadSignature(h,found.projectClass,signatureAtNative,signature);
    fputs(",\"time_signature\":",f);
    emitTimeGridSignature(f,signature,ppq.ppq,h);
    fputs(",\"bar_span\":",f);
    emitTimeGridBarSpan(f,signature,ppq.ppq);
    // ── BAR / BEAT OF A NATIVE COORDINATE, from the signature just read. Only when the caller named a
    // coordinate; a defaulted 0 would be a report about the playhead that nobody asked for.
    if(wantMapping){
        const double native=wantQuarters*(double)ppq.ppq;
        fputs(",\"bar_beat_of\":{\"native\":",f);
        timeGridEmitDouble(f,native);
        fputs(",\"quarters\":",f);timeGridEmitDouble(f,wantQuarters);
        // Formal slot9 integrates raw BAR deltas through previous meter.
        TimeSigStarts nativeStarts;
        const bool qualified=signature.ok&&ppq.ppq*4==timeSigNativeUnitsPerFourQuarters&&
                             timeGridSignatureNativeAnchors(signature,nativeStarts);
        int selected=0;
        if(qualified)for(int i=1;i<signature.count;++i)if(native>=(double)nativeStarts[i])selected=i;
        const double selectedBar=qualified?(double)signature.events[selected].position+1:0;
        if(qualified){
            const auto& e=signature.events[selected];
            const double beatSpan=(double)ppq.ppq*4.0/e.denominator;
            const double barSpan=e.numerator*beatSpan;
            const double bars=std::floor((native-(double)nativeStarts[selected])/barSpan);
            const double barStart=(double)nativeStarts[selected]+bars*barSpan;
            const double within=native-barStart;
            const double beats=std::floor(within/beatSpan);
            fprintf(f,",\"bar\":%.0f,\"beat\":%.0f,\"tick\":",selectedBar+bars,beats+1);
            timeGridEmitDouble(f,within-beats*beatSpan);
            fprintf(f,",\"signature\":\"%d/%d\",\"native_per_bar\":%.17g,"
                      "\"is_exactly_on_a_bar_line\":%s,\"bar_one_based\":true",
                    e.numerator,e.denominator,barSpan,within==0.0?"true":"false");
            fputs(",\"bar_start_native\":",f);timeGridEmitDouble(f,barStart);
            fputs(",\"basis\":\"signature_segment_denominator_beats_native_ticks\","
                  "\"origin_native\":0,\"origin_bar\":1,\"ruler_offset_applied\":false,"
                  "\"display_format\":false,\"pre_origin_policy\":\"extend_first_meter\"}",f);
        }else{
            fputs(",\"bar\":null,\"beat\":null,\"tick\":null,"
                  "\"error\":\"complete_signature_map_scale_origin_or_alignment_unqualified\"}",f);
        }
    }
    // ── THE MAPPING. Only when asked for, and every part of it labelled with how it was obtained.
    if(wantMapping){
        const double native=wantQuarters*(double)ppq.ppq;
        const double seconds=timeGridMapSecondsAt(frame,(double)ppq.ppq,native);
        // The integrator is CHECKED against the host's own cache at the segment end, which is the only
        // place in the frame where the host states an elapsed time itself.
        const double integralAtSegmentEnd=timeGridMapSecondsAt(frame,(double)ppq.ppq,ppq.segmentNativeTo);
        const double cacheAtSegmentEnd=ppq.segmentSecondsTo;
        const double integralDelta=(std::isfinite(integralAtSegmentEnd)&&std::isfinite(cacheAtSegmentEnd))
            ?integralAtSegmentEnd-cacheAtSegmentEnd:NAN;
        fputs(",\"mapping\":{\"requested\":true,\"quarters\":",f);
        timeGridEmitDouble(f,wantQuarters);
        fputs(",\"native\":",f);timeGridEmitDouble(f,native);
        fprintf(f,",\"native_is_exact_integer\":%s,"
                   "\"native_method\":\"quarters * ppq -- no tempo anywhere in this step\",",
                (std::isfinite(native)&&std::fabs(native-std::nearbyint(native))<1e-9)?"true":"false");
        fputs("\"seconds\":",f);timeGridEmitDouble(f,seconds);
        fputs(",\"seconds_is_derived\":true,"
              "\"seconds_method\":\"analytic integral of 60/BPM over the tempo map from its first node "
              "to `native`: a constant segment contributes spb*delta_quarters, a BPM-linear ramp "
              "segment contributes 60*delta_quarters*ln(bpm1/bpm0)/(bpm1-bpm0) evaluated as "
              "(60/slope)*log1p(slope*delta/bpm0); the tail past the last node is integrated at the "
              "last node's constant BPM. NOT the host's scalar mapper -- see host_scalar_mapper.\","
              "\"seconds_is_not_the_host_mapper\":true,",f);
        fputs("\"integration_crosscheck\":{\"to_native\":",f);
        timeGridEmitDouble(f,ppq.segmentNativeTo);
        fputs(",\"integrated_seconds\":",f);timeGridEmitDouble(f,integralAtSegmentEnd);
        fputs(",\"host_cached_seconds\":",f);timeGridEmitDouble(f,cacheAtSegmentEnd);
        fputs(",\"delta\":",f);timeGridEmitDouble(f,integralDelta);
        fputs(",\"relative_delta\":",f);
        timeGridEmitDouble(f,(std::isfinite(integralDelta)&&std::fabs(cacheAtSegmentEnd)>0.0)
                              ?std::fabs(integralDelta)/std::fabs(cacheAtSegmentEnd):NAN);
        fprintf(f,",\"agrees_within_tolerance\":%s,"
                   "\"why_this_matters\":\"this is the ONLY place the frame states an elapsed time "
                   "itself, so it is where this file's integrator can be checked against the host "
                   "rather than against itself. A contradiction here means a wrong integral, and then "
                   "`seconds` is not to be used.\"}",
                (std::isfinite(integralDelta)&&std::fabs(integralDelta)<=
                 1e-9*std::fmax(1.0,std::fabs(cacheAtSegmentEnd)))?"true":"false");
        fputs(",\"seconds_basis\":\"project seconds (the unit every existing MIDI write tool takes); "
              "reported so a caller can compare the two bases side by side and see why the musical one "
              "is the one to write with\"",f);
        if(wantHostMapper){
            TimeGridHostMapper mapper{};
            mapper.requested=true;
            timeGridHostMapperProbe(h,mapPointer,seconds,native,mapper);
            fputs(",\"host_scalar_mapper\":",f);
            emitTimeGridHostMapper(f,mapper);
        }else{
            fputs(",\"host_scalar_mapper\":{\"requested\":false,\"called\":false,"
                  "\"note\":\"not called on the default path on purpose: this op's default reply makes "
                  "no call beyond the ones inspect_tempo_map already makes. Add `host_mapper=1` to the "
                  "wire form for the host's own seconds->native conversion as a second source.\"}",f);
        }
        fputs("}",f);
    }else{
        fputs(",\"mapping\":{\"requested\":false,\"quarters\":null,\"native\":null,\"seconds\":null,"
              "\"note\":\"supply `quarters=<q>` in the wire form (inspect_time_grid:quarters=2.5) to "
              "get native = quarters*ppq and the derived seconds. It is NOT defaulted to 0, because a "
              "defaulted 0 would be a mapping answer nobody asked for and would look like a "
              "measurement of the playhead.\"}",f);
    }
    // ── WHAT THIS REPLY DOES NOT ESTABLISH, by name. A name is listed HERE only when the reply above
    // really carries no value for it: the signature names disappear from this list when the read
    // succeeded, so `unassessed` can never disagree with the fields it describes. The first-flag pattern
    // is used instead of baked-in commas because the conditional membership is what makes that
    // disagreement impossible, and a baked comma would produce `,,` the moment one entry was skipped.
    {
        bool first=true;
        fputs(",\"unassessed\":[",f);
        const struct {bool assessed;const char* name;} rows[]={
            {signature.ok,"time_signature"},
            {signature.ok,"time_signature_numerator"},
            {signature.ok,"time_signature_denominator"},
            {signature.ok,"bar_span_quarters"},
            {signature.ok,"bar_span_native"},
            {false,"ruler_offset_and_display_bar_number"},
            {wantMapping&&wantHostMapper,"seconds_from_the_host_scalar_mapper"},
            {false,"curve_enum_semantics"},
            {false,"tempo_track_active"},
            {false,"whether_this_project_uses_a_second_time_signature_track"},
        };
        for(const auto& row:rows){
            if(row.assessed)continue;
            if(!first)fputc(',',f);
            jsonString(f,row.name);
            first=false;
        }
        fputs("],",f);
    }
    fputs("\"unassessed_note\":\"each name above is a field this reply deliberately does NOT carry a "
          "value for. They are listed so 'absent' cannot be read as 'zero' or as 'assumed default'.\",",f);
    fprintf(f,"\"fast_path_bpm\":");
    if(mapReadable&&std::isfinite(fastBpm))fprintf(f,"%.9g",(double)fastBpm);else fputs("null",f);
    fprintf(f,",\"fast_path_mode\":%s,",mapReadable?(fastMode?"true":"false"):"null");
    fputs("\"fast_path_note\":\"map+0x10 float and map+0x14 byte. This is the scalar the host shows "
          "when it does not sample the map, NOT a tempo at a position, and it plays no part in the grid "
          "above -- it is echoed so a caller can see it beside the map it is always rendered "
          "beside.\",",f);
    fputs("\"profile_gate\":\"tempoNodeSnapshotBinary:passed\",\"profile_gate_pins\":",f);
    emitTempoPinTable(f,h);
    fputs(",\"identity_slots\":",f);
    emitTempoIdentitySlots(f,h);
    fputs(",\"owner_path\":",f);
    emitTempoOwnerPath(f,found);
    fputs(",\"value_source\":\"tempo_track_nodes\",\"nodes\":",f);
    emitTempoNativeFrame(f,frame);
    fputs(",\"why_this_is_the_right_basis\":\"a MIDI part is a uniform musical grid; its positions are "
          "tick coordinates that do not move when the tempo map changes. Every existing MIDI write in "
          "this bridge takes seconds, and a seconds argument means a different tick at every point of "
          "a ramp -- which is drift by construction, not by mistake. This operation reports the grid "
          "so the next writer can take grid units instead.\",",f);
    fputs("\"what_this_reply_proves\":\"ppq, grid_units and mapping.native come from the coordinate "
          "system alone; mapping.seconds is a DERIVED integral, checked against the host's own cached "
          "elapsed seconds at the ramping segment's end (mapping.integration_crosscheck). A wrong node "
          "graph would have refused at the profile gate or at owner_path instead of answering.\"}",f);
    releaseTempoMapOwnerFind(found);
}
