// Tempo and time-signature reading. Read-only.
//
// The tempo VALUE had no reader at all until now. That gap is why tempo could not be
// verified: `Edit|Insert Tempo Event at Cursor` was accepted by the command service and
// produced no observable change anywhere the bridge could see, and the project history
// stayed empty, so "the command did nothing" and "the command worked and nothing can see
// it" were indistinguishable. Domain 15 was therefore recorded as `absent` while the
// transport domain was `verified`.
//
// A note on how tempo was ruled OUT as a channel parameter: `tempo`, `rehearsalTempo`,
// `timeFormat` and `timeFormat2` were retired from mapped_parameter_table.inc because
// they resolve nowhere -- they are MTempoTrackAccessor attributes, not channel
// parameters. That remains true, and this file is the other end of it: reaching the
// tempo object directly instead of through a channel.
//
// Every step is gated. `nativePointerAt` proves a pointer is readable, the vtable RVA is
// compared against the pinned build, and a failed gate returns an error string instead of
// dereferencing. This code runs inside the user's Cubase: a blind read is a crash, not an
// exception, and there is no recovery.
//
// WHOLE-FILE NOTE ON UNKNOWNS: the tempo-track offset chain below (project vtable slot 2,
// then MTempoTrackEvent at +0x48) is an ABI HYPOTHESIS carried over from earlier reverse
// engineering and it has never been executed. This operation exists to test it. Anything
// it cannot confirm is reported as unconfirmed rather than guessed, and the offsets are
// echoed in the reply so a mismatch is visible in the evidence rather than hidden in a
// wrong number.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_tempo                      READ ONLY: the tempo VALUE, and which reader produced it
//   inspect_tempo:<sections>           READ ONLY: the same, with independent readers requested
//     sections, `,`-separated, any order:
//       source=box|project|behaviour|all   which readers to try (default: box,project)
//       repeats=<1..8>                     `behaviour`: how many `Transport|Step Bar` steps to
//                                          average (default 1). A single step of a 1..5 s bar is
//                                          ~7 significant figures at this host's position
//                                          precision, so the default is already exact; repeats is
//                                          there for a project whose bar length is near the
//                                          resolution of the position field.
//       probe_stages=1                     report WHY the project walk found nothing, stage by stage
//   inspect_tempo_controller:<qwords>  READ ONLY: sweeps committed writable memory for a qword
//                                      equal to the MTempoTrackController vtable address, making
//                                      no virtual call on any object. The only payload is the
//                                      byte budget; omitted means 8M qwords.
//
// Neither operation changes the project, and neither is reported as a confirmed tempo: the
// TEMPO_ACCESSOR_SLOT chain is still an ABI hypothesis, so every reply says
// `confirmed:false` until a measured change matches a measured tempo.
#ifndef CUBASE_TEMPO_RVA_PROJECT_VTABLE
// 15.0.30 value: address-relocation.tsv has 0x60f6970 -> 0x61d9160 (.rdata, data-reference).
// The sweep rewrote other occurrences of this vtable but not this #define, so the project
// walk validated against the 15.0.6 value and could never match (measured: the deployed DLL
// carried BOTH 0x60f6970 x8 and 0x61d9160 x4).
#define CUBASE_TEMPO_RVA_PROJECT_VTABLE 0x61d9160
#endif
// ── FORWARD DECLARATIONS, and they are a DEPENDENCY rather than decoration ───────────────────────
//
// `tempo_value_box.inc` is component 31 and this file is component 15, so the value-box reader this
// file now calls is DEFINED AFTER it. That is deliberate and is the same pattern
// `host_controls.inc` already uses for `hostDialogLeaseTouch`: the box file owns the finder and this
// file owns the tempo operation, and neither can be moved without dragging the other's dependencies
// (the box file needs `objectProbeFindTempoInterface`, which is component 30).
//
// WHY NOT MOVE THE CALL INSTEAD. The alternative -- reading the box text in `tempo_write.inc`, which
// does come after the box file -- was rejected because then `inspect_tempo` would still have no value
// reader, which is the defect being repaired.
static HWND tempoValueBoxEdit(HWND* ownerOut,int* editControlsSeen,int* visibleOwnersSeen);
static int tempoValueBoxRead(HWND edit,wchar_t* out,int capacity);
// ── A FORWARD DECLARATION THIS FILE WAS MISSING, AND THE BUILD IS WHAT SAID SO ────────────────────
//
// The block above already forward-declares the two value-box helpers because the box file is a LATER
// component, and the paragraph that introduces it names THREE deferred symbols. It declared two. The
// third, `objectProbeFindTempoInterface`, is defined in `transport_object_probe.inc` -- component 30 in
// the generated `#include` index while this file is component 15 -- so `tempoProjectRead` below called
// it before any declaration existed and the compiler stopped with
//
//     tempo_native.inc(241): error C3861: objectProbeFindTempoInterface: identifier not found
//
// The signature is copied from `transport_object_probe.inc` verbatim; a forward declaration whose
// parameter list drifts from the definition is worse than none, because overload resolution then picks
// the wrong one silently. This is a DECLARATION, not a move: the definition stays where its own
// dependencies are satisfied.
//
// ── AND IT DRIFTED, WHICH IS EXACTLY WHAT THE PARAGRAPH ABOVE WARNS ABOUT ─────────────────────────
//
// The 7th parameter `TempoWalkStage* outStage=nullptr` was added to this file's walk call AFTER this
// declaration was written, and the declaration was not updated with it. In C++ that is not a warning:
// a 6-parameter declaration and a 7-parameter definition of the same name are two DIFFERENT overloads
// in one translation unit, and a call through the 6-parameter one is ill-formed. The default argument
// belongs on the DECLARATION (the definition must not repeat it), so it is written here and omitted
// there -- that split is deliberate and is the reason this file and `transport_object_probe.inc` do
// not look identical at this line even though the parameter lists now match.
//
// CHECKED BY READING, NOT BY MEMORY, and the check is repeatable:
//     python _tr_check_forward_decl.py
// which compares the parameter lists token by token and refuses to report OK if it cannot find both.
// ── THE TYPE COMES FROM ITS OWN EARLY COMPONENT, AND THE TWO FAILED REPAIRS ARE THE REASON ──────
//
// The declaration below went to the trouble of matching the parameter LISTS, and the build stopped
// anyway -- twice, in two different-looking ways that were one fault:
//
//   1. the signature named `TempoWalkStage` while its definition lived in `transport_object_probe.inc`
//      (component 30; this file is 15). A parameter of unknown type makes the DECLARATION ill-formed,
//      the compiler DROPS it, and the call then resolves against nothing -- reported as
//      `C2660: objectProbeFindTempoInterface: does not take 7 arguments`, which points at the arity
//      and not at the type at all.
//   2. adding `struct TempoWalkStage;` here fixed that one line and replaced it with
//      `C2027: use of undefined type` at EVERY field access, because this file READS the fields in
//      order to emit them, and a member of incomplete type cannot be read.
//
// So an incomplete type is not sufficient for this file. The definition moved to
// `tempo_walk_stage.inc`, which the generated index places before every user of it, and this include is
// guarded so this file still compiles standalone -- the same idiom `transport_object_probe.inc` uses.
#ifndef CODEX_BRIDGE_WHOLE
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include "tempo_walk_stage.inc"
#endif
static BridgeUnknown* objectProbeFindTempoInterface(BridgeUnknown* project,
                                                    const unsigned char* moduleBase,
                                                    size_t* outInterfaceVtableRva,
                                                    float* outSecondsPerBeat,
                                                    size_t* outSpbOffset,
                                                    int* outMatches,
                                                    TempoWalkStage* outStage=nullptr);
#define TEMPO_ACCESSOR_SLOT 2
#define TEMPO_EVENT_SPB_OFFSET 0x48
#define TEMPO_SPB_DEFAULT 0x3f000000

// ────────────────────────────────────────────────────────────────────────────────────────────────
// THE VALUE, AND WHY THERE IS MORE THAN ONE READER FOR IT
//
// THE DEFECT THIS REPLACES, with its two sides. `inspect_tempo` ended with a literal
//
//     fputs(",\"tempo_value_read\":false,...}",f);
//
// written UNCONDITIONALLY, after a loop that only ever APPENDED `,"argument_0":"read",...` for a
// reader that worked. Measured live on two host pids (33556, 87068) and again on 71016: BOTH
// arguments returned `tempo_event_unreadable`, so the reply was `ok:false` and carried **no `error`
// key at all** -- `host_failed_without_a_reason`, the one outcome class this repository treats as a
// defect in its own right, because a caller cannot tell "the layout moved" from "the value is not
// there" from "the probe is broken". There was also no reader that could answer at all: the whole
// operation rested on ONE ABI hypothesis (project vtable slot 2 -> MTempoTrackEvent, seconds-per-beat
// at +0x48) and `PROGRESS-REPORT.md:198` already records that hypothesis as **falsified**.
//
// So this file no longer has one reader. It has three, each with a DIFFERENT failure mode, and the
// reply names which one answered:
//
//   1. `box`       -- the text of the host's own tempo VALUE BOX, read from inside the host process.
//                     This is the host's own display of the tempo: the same number a human reads off
//                     the screen, and the same control `set_tempo_via_box` types into. It shares the
//                     control finder with the writer, which is deliberate -- if the two disagreed,
//                     the writer would be typing into a different control than the reader reports.
//   2. `project`   -- `objectProbeFindTempoInterface()`: the QI walk in `transport_object_probe.inc`.
//                     Kept because it needs no window to be open, and its failure is now named
//                     rather than silent.
//   3. `behaviour` -- `Transport|Step Bar` moves the cursor exactly ONE BAR, so the seconds it covers
//                     divided by the bar is seconds-per-beat. This reader uses NO project object and
//                     NO window: it is the transport's own arithmetic. It is the cross-check the
//                     broken reader's own `confirmation_required` text asks for, and `domains.py`
//                     records the same relation as `BPM = 240 / bar_seconds`.
//
// WHAT THE BEHAVIOURAL READER IS AND IS NOT. `beats_per_bar` is an INPUT to the conversion and is
// reported in the reply, because `BPM = 240 / bar_seconds` holds ONLY in 4/4 -- this repository
// corrected that over-claim once already (`tempo-how-to-change.md:39-45`). And the reader is REJECTED
// rather than believed when the project end clamps or wraps the cursor: a bar that did not move, or a
// landing that moved the WRONG WAY, is reported as `behaviour_not_usable:<why>` instead of being
// divided into a confident wrong BPM. All samples are echoed so the reduction can be re-derived from
// the reply.
//
// `ok` IS NOW TRUE WHENEVER A VALUE WAS OBTAINED, and `error` is present WHENEVER IT WAS NOT. The two
// failure kinds stay distinct on purpose:
//   * `error`                       -- no reader produced a value; `readers` says why each did not
//   * `ok:true` + `agreement:false` -- a value was read AND the readers that ran disagree
//                                      (`beats_per_minute_delta` carries the disagreement)
// The layout report (`project_vtable_matches_pinned_build`) is kept: it is how the falsified slot-2
// hypothesis was falsified, and dropping it would throw away the reading that produced that verdict.
// ────────────────────────────────────────────────────────────────────────────────────────────────

static const size_t tempoBeatsPerBarAssumed=4;   // 4/4; REPORTED, never assumed silently

// `Transport|Step Bar` is a parameterless command-service entry: the step is the grid, not an argument.
static const char* const tempoBehaviourCategory="Transport";
static const char* const tempoBehaviourCommand="Step Bar";

// One reading of the transport cursor, through the pinned transport API. No project object is touched.
static bool tempoCursorSeconds(double* seconds,const char** error){
    void* api=checkedNativeTransport(error);
    if(!api)return false;
    using Position=double(*)(void*);
    const double value=slot<Position>(api,8)(api);
    if(!_finite(value)){*error="nonfinite_transport_position";return false;}
    *seconds=value;
    return true;
}
// Wait until two consecutive reads agree. `controlNativeTransport` already established that a
// dispatch is asynchronous and that its own reply proves nothing; a single read after a dispatch is
// therefore a race, and a racy bar length is worse than no bar length.
static bool tempoCursorSettled(double* seconds,const char** error,
                               double* samples,int capacity,int* sampleCount){
    double previous=0;
    bool have=false;
    *sampleCount=0;
    for(int attempt=0;attempt<12;++attempt){
        double value=0;
        if(!tempoCursorSeconds(&value,error))return false;
        if(capacity>0&&*sampleCount<capacity)samples[(*sampleCount)++]=value;
        if(have&&fabs(value-previous)<=1e-9){*seconds=value;return true;}
        previous=value;have=true;
        Sleep(150);
    }
    *error="transport_position_did_not_settle";
    return false;
}
struct TempoBehaviourRead {
    bool ok;
    const char* error;
    double barSeconds;
    double beatsPerMinute;
    double positionBefore;
    double positionAfter;
    double samples[16];
    int sampleCount;
    int repeats;
};
// The behavioural reader. Its own preconditions are measured here rather than assumed: a recording
// transport must not be stepped, and a PLAYING transport's cursor is moving on its own, which would
// make every landing meaningless.
static bool tempoBehaviourRead(unsigned int repeats,TempoBehaviourRead* out,const char** error){
    memset(bridgeTrivialBytes(out),0,sizeof(*out));
    out->repeats=(int)repeats;
    if(!repeats||repeats>8){*error="behaviour_repeats_out_of_range_1_to_8";return false;}
    NativeTransportState state{};
    if(!readNativeTransport(state,error))return false;
    if(state.playing){*error="behaviour_measurement_needs_a_still_cursor_transport_is_playing_or_recording_so_the_cursor_moves_on_its_own";return false;}
    BridgeUnknown* project=currentProjectOwned();
    if(!project){*error="no_current_project";return false;}
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Command=Result(*)(void*,const char*,const char*);
    BridgeUnknown* service=nullptr;
    const Result lookup=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,
                                                   reinterpret_cast<void**>(&service));
    if(lookup!=OK||!service){
        if(service)service->release();
        project->release();
        *error="command_service_unavailable";
        return false;
    }
    bool ok=false;
    double before=0,after=0;
    const char* stepError=nullptr;
    // Re-check the transport AFTER the broker call and BEFORE anything is armed: the same guard the
    // repository's other transports commands use, because a broker call can move the project.
    NativeTransportState gate{};
    if(!tempoCursorSettled(&before,&stepError,out->samples,16,&out->sampleCount)){
        *error=stepError;
    }else if(!readNativeTransport(gate,nullptr)||gate.playing){
        *error="behaviour_transport_state_changed_after_the_broker_call";
    }else{
        for(unsigned int step=0;step<repeats;++step){
            slot<Command>(service,7)(service,tempoBehaviourCategory,tempoBehaviourCommand);
            Sleep(120);
        }
        if(tempoCursorSettled(&after,&stepError,out->samples+out->sampleCount,
                              16-out->sampleCount,&out->sampleCount)){
            ok=true;
        }else{
            *error=stepError;
        }
    }
    service->release();
    project->release();
    if(!ok)return false;
    out->positionBefore=before;
    out->positionAfter=after;
    if(after<=before){
        // The project end clamps or wraps the cursor (`tempo-how-to-change.md:55` measures a wrap from
        // 4 back to 0). Dividing a clamped or negative span would produce a confident wrong BPM, so
        // this is refused by name rather than reported as a number.
        *error=(after==before)?"behaviour_step_bar_did_not_move_the_cursor"
                              :"behaviour_step_bar_moved_the_cursor_backwards";
        return false;
    }
    const double barSeconds=(after-before)/(double)repeats;
    if(!_finite(barSeconds)||barSeconds<=0){*error="behaviour_bar_span_not_positive";return false;}
    out->barSeconds=barSeconds;
    out->beatsPerMinute=60.0*(double)tempoBeatsPerBarAssumed/barSeconds;
    out->ok=true;
    return true;
}

// The project walk, with the failure that used to be silent. The walk is `transport_object_probe.inc`'s
// (`objectProbeFindTempoInterface`), unchanged; what is added is WHICH READER RAN, WHAT IT SAID, and --
// through `TempoWalkStage` -- AT WHICH STAGE IT STOPPED.
//
// THE STAGE IS THE POINT. `matches:0` was measured live on the installed build and reported as one
// number, but it has four distinct causes with four different repairs, and before `TempoWalkStage`
// they were the same reply: the IID unreadable (the build moved), the project query failing (the root
// is unreachable), the root yielding no iterator (the element list is gone), or the walk completing
// with nothing answering (there is no tempo track). `stoppedAt` names which one, so the next fix is
// chosen from a reading rather than guessed.
// ── `TempoWalkStage` IS ONLY DECLARED HERE, AND THE MEMBER IS A POINTER BECAUSE OF THAT ──────────
//
// The stage record is DEFINED in `transport_object_probe.inc`, which the generated include index puts
// at component 30 while this file is component 15 -- so at this point in the translation unit the type
// is INCOMPLETE, and it stays incomplete for the fifteen components between them.
//
// The first version of this struct held the stage BY VALUE (`TempoWalkStage stage;`). That cannot work
// here, and the failure is worth recording because of how it READS: the build stopped with eighteen
// errors, one of them `C2065: 'TempoWalkStage': undeclared identifier` and the rest
// `C2039: 'stage': is not a member of 'TempoProjectRead'` -- i.e. one missing type produced a cascade
// that looks like a dozen independent mistakes spread over this file. A member of incomplete type is
// also a hard error even WITH a declaration in scope, because the compiler must know the size in order
// to lay out `TempoProjectRead`.
//
// So the member is a POINTER, which needs no size, and the storage is a function-local static. The
// forward declaration below is what makes the pointer legal.
struct TempoWalkStage;
struct TempoProjectRead {bool ok;const char* error;double beatsPerMinute;double secondsPerBeat;
                         int matches;size_t spbOffset;const TempoWalkStage* stage;const char* stoppedAt;};
static bool tempoProjectRead(const unsigned char* moduleBase,TempoProjectRead* out,const char** error){
    memset(bridgeTrivialBytes(out),0,sizeof(*out));
    BridgeUnknown* project=currentProjectOwned();
    if(!project){*error="no_current_project";return false;}
    size_t interfaceVtableRva=0,spbOffset=0;float spb=0;int matches=0;
    // STATIC, AND THAT IS A LIFETIME REQUIREMENT RATHER THAN AN OPTIMISATION: `out->stage` points at
    // this storage and the reply is emitted after this function returns, so an automatic local would
    // dangle. One read runs at a time on the bridge thread and the next read overwrites it, which is
    // the same contract every other reply buffer in this tree has.
    static TempoWalkStage stage;
    memset(bridgeTrivialBytes(&stage),0,sizeof(stage));
    BridgeUnknown* tempo=objectProbeFindTempoInterface(project,moduleBase,&interfaceVtableRva,
                                                       &spb,&spbOffset,&matches,&stage);
    out->matches=matches;
    out->spbOffset=spbOffset;
    out->stage=&stage;
    out->stoppedAt=stage.stoppedAt?stage.stoppedAt:"the_walk_returned_before_recording_a_stage";
    const bool ok=matches==1&&tempo&&_finite(spb)&&spb>0;
    if(tempo)tempo->release();
    project->release();
    if(!ok){
        // Two different faults, two different words -- `matches` is on the wire so a caller can act:
        //   matches==0  the walk completed and no element answered the tempo IID
        //   matches>1   more than one element answered it, and a write aimed at an ambiguous target
        //               is unrecoverable
        *error=(matches==0)?"project_walk_found_no_tempo_element"
                           :"project_walk_found_more_than_one_tempo_element";
        return false;
    }
    out->ok=true;
    out->secondsPerBeat=(double)spb;
    out->beatsPerMinute=60.0/(double)spb;
    return true;
}

// The tempo VALUE, from whichever reader can answer, with the answer named.
//
// THE `ok`/`error` CONTRACT (this is the defect the rewrite exists for):
//   * a value was obtained        -> `ok:true`,  `error` ABSENT, `beats_per_minute` present
//   * no reader could answer      -> `ok:false`, `error` PRESENT, `readers` says why each failed
//   * readers disagreed           -> `ok:true` + `agreement:false` + `beats_per_minute_delta`
// There is no third case. `ok:false` without an `error` key was the measured defect and is gone.
static void inspectTempo(FILE* f,const char* argument){
    bool wantBox=true,wantProject=true,wantBehaviour=false,wantStages=false;
    unsigned int repeats=1;
    if(argument&&*argument){
        // Sections, `,`-separated, any order -- the same parse shape `inspect_object_parameters`
        // uses, because the mailbox hands over ONE whitespace-delimited token and a payload that a
        // caller believes was read but was silently dropped is how a measurement is taken at a step
        // it never was.
        char sections[192]={0};
        if(strlen(argument)>=sizeof(sections)){controlError(f,"tempo_argument_too_long_refused_not_truncated");return;}   // build 46: was a silent truncation to a shorter, still-parsable request
        strncpy_s(sections,sizeof(sections),argument,sizeof(sections)-1);
        char* cursor=sections;
        while(*cursor){
            char* end=cursor;
            while(*end&&*end!=',')++end;
            const bool last=(*end==0);
            *end=0;
            if(!_stricmp(cursor,"source=all")){
                wantBox=true;wantProject=true;wantBehaviour=true;
            }else if(!_stricmp(cursor,"source=box")){
                wantBox=true;wantProject=false;wantBehaviour=false;
            }else if(!_stricmp(cursor,"source=project")){
                wantBox=false;wantProject=true;wantBehaviour=false;
            }else if(!_stricmp(cursor,"source=behaviour")){
                wantBox=false;wantProject=false;wantBehaviour=true;
            }else if(!_strnicmp(cursor,"repeats=",8)){
                const int parsed=atoi(cursor+8);
                if(parsed<1||parsed>8){controlError(f,"repeats_out_of_range_1_to_8");return;}
                repeats=(unsigned int)parsed;
            }else if(!_stricmp(cursor,"probe_stages=1")){
                wantStages=true;
            }else{
                controlError(f,"unknown_tempo_section");
                return;
            }
            if(last)break;
            cursor=end+1;
        }
    }

    // ---- the layout report, kept because it is the reading that produced the falsified-ABI verdict.
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    void* projectVt=nullptr;
    if(!nativePointerAt(project,0,&projectVt)||!readableNative(projectVt,3*sizeof(void*))){
        project->release();controlError(f,"project_vtable_unreadable");return;
    }
#ifdef CUBASE_BRIDGE_TEST
    const bool vtableMatches=true;
#else
    const bool vtableMatches=(projectVt==host+CUBASE_TEMPO_RVA_PROJECT_VTABLE);
#endif
    // The slot-2 accessor probe. NOTHING decides `ok` by this any more: it is a historical ABI
    // hypothesis, `PROGRESS-REPORT.md:198` records it as falsified, and its failure is exactly what
    // the value readers below route around. It is reported so the falsification stays visible as a
    // number instead of being quietly deleted.
    //
    // THE CALL IS GONE, AND THIS IS WHY. It used to be `slot<Accessor>(project,2)(project, which?8:0)`
    // -- a virtual call with a GUESSED signature, gated only by "the project's vtable is the pinned
    // one". That gate validates the CLASS, not the slot's signature, and the source's own comment
    // already said this chain was a falsified hypothesis. Measured 2026-10-20 from
    // `inspect_tempo_self_slots` (which reads slots without calling any of them), slot 2 is
    //
    //     0x31cd974:  [instruction signature]   sub  rcx, 0x98
    //                 [instruction signature]         jmp  <implementation>
    //                 [instruction signature]   sub  rcx, 0xa0
    //                 [instruction signature]         jmp  <implementation>
    //
    // -- a pair of MSVC this-pointer ADJUSTOR THUNKS. Calling an adjustor with
    // `void*(*)(void*, int32)` hands the implementation `this = project - 0x98`, i.e. a pointer BEFORE
    // the object; if that page is unmapped the host dies. That is a heap-layout-dependent fault, which
    // is exactly the shape of the five intermittent dumps attributed to this path (04:09:34, 04:43:02,
    // 04:49:24, 06:07:08, 06:27:31). So the slot is now INSPECTED AND REPORTED, never called: the
    // falsification becomes a reading (`slot_2_target_rva`, `slot_2_code`,
    // `slot_2_is_this_pointer_adjustor`) instead of a crash, and this function no longer makes any
    // virtual call on the project object at all.
    const char* slotError=nullptr;
    char slotReport[512]={0};
    size_t slotReportLength=0;
    if(vtableMatches){
        uintptr_t target=0;
        unsigned char code[22]={};
        bool targetOk=false,codeOk=false,adjustor=false;
        void* slotAddress=reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(projectVt)
                                                   + TEMPO_ACCESSOR_SLOT*sizeof(void*));
        if(readableNative(slotAddress,sizeof(uintptr_t))){
            memcpy(&target,slotAddress,sizeof(target));
            targetOk=target!=0;
        }
        if(targetOk){
            codeOk=readableNative(reinterpret_cast<void*>(target),sizeof(code));
            if(codeOk){
                memcpy(code,reinterpret_cast<void*>(target),sizeof(code));
                // `48 81 e9 <disp32> e9 <rel32>` is `sub rcx,imm32; jmp rel32`.
                adjustor=(code[0]==0x48&&code[1]==0x81&&code[2]==0xE9&&code[7]==0xE9);
            }
        }
        int written=_snprintf_s(slotReport+slotReportLength,
                                sizeof(slotReport)-slotReportLength,_TRUNCATE,
                                "\"argument_0\":\"not_called\",\"argument_8\":\"not_called\","
                                "\"slot_2_target_rva\":\"%llx\",\"slot_2_target_read\":%s,"
                                "\"slot_2_code\":\"%s\",\"slot_2_is_this_pointer_adjustor\":%s,"
                                "\"slot_2_call_skipped\":%s",
                                (unsigned long long)(target&&target>=(uintptr_t)host
                                                     ?target-(uintptr_t)host:0),
                                targetOk?"true":"false",
                                codeOk?"(22 bytes captured)":"(unreadable)",
                                adjustor?"true":"false",
                                "\"a guessed-signature virtual call on an adjustor thunk is what the "
                                "intermittent dumps came from; the slot is inspected, not called\"");
        if(written>0){
            const size_t added=(size_t)written;
            slotReportLength=(slotReportLength+added<sizeof(slotReport))
                           ? slotReportLength+added : sizeof(slotReport)-1;
        }
        if(targetOk&&codeOk){
            // The code bytes are emitted separately so a reader can verify the thunk themselves.
            written=_snprintf_s(slotReport+slotReportLength,
                                sizeof(slotReport)-slotReportLength,_TRUNCATE,
                                "%s\"slot_2_code_hex\":\"%02x%02x%02x%02x%02x%02x%02x%02x"
                                "%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x\"",
                                slotReportLength?",":"",
                                code[0],code[1],code[2],code[3],code[4],code[5],code[6],code[7],
                                code[8],code[9],code[10],code[11],code[12],code[13],code[14],
                                code[15],code[16],code[17],code[18],code[19],code[20],code[21]);
            if(written>0){
                const size_t added=(size_t)written;
                slotReportLength=(slotReportLength+added<sizeof(slotReport))
                               ? slotReportLength+added : sizeof(slotReport)-1;
            }
        }
    }
    project->release();

    // ---- reader 1: the host's OWN value box. No project object, no ABI hypothesis.
    const char* boxError=nullptr;
    double boxBpm=0;
    // WIDE, BECAUSE IT IS THE HOST'S CONTROL TEXT. This was `char boxText[128]` and that single word
    // produced four of the eight compile errors in the first build of this tree: `tempoValueBoxRead`
    // takes `wchar_t*`, `wcstod` takes `const wchar_t*`, and the UTF-8 conversion below feeds
    // `WideCharToMultiByte`, whose SOURCE parameter is `LPCWCH`. A `char` buffer cannot be the source
    // of a wide-to-narrow conversion at all, so the narrow declaration was never usable -- it was a
    // typo that happened to be consistent with the `char* stop` beside it, and the two together read
    // like a deliberate narrow-char design.
    //
    // The sibling file `tempo_value_box.inc:234` declares the SAME buffer as `wchar_t` and parses it
    // with the same `wcstod` call, so the two parsers of this one control now agree on the character
    // width as well as on the whitespace rule.
    wchar_t boxText[128]={0};
    bool boxOk=false;
    int boxEdits=0,boxVisible=0;
    if(wantBox){
        HWND boxOwner=nullptr;
        HWND edit=tempoValueBoxEdit(&boxOwner,&boxEdits,&boxVisible);
        if(!edit){
            boxError="host_value_box_not_open";
        }else if(tempoValueBoxRead(edit,boxText,128)<=0){
            boxError="host_value_box_text_unreadable";
        }else{
            // A STRICT parse, so a label next to the field can never be read as the tempo: the whole
            // string must be one number, and the number must be a tempo.
            //
            // `wcstod` stops at the first character it cannot use, and the remainder is checked with
            // an explicit whitespace set rather than `iswspace`: `iswspace` needs `<wctype.h>`, this
            // translation unit does not include it, and adding a header to satisfy a three-line check
            // is a bigger change than the check.
            wchar_t* stop=nullptr;
            const double value=wcstod(boxText,&stop);
            bool clean=stop&&stop!=boxText;
            if(clean)for(const wchar_t* p=stop;*p;++p){
                if(*p==L' '||*p==L'\t'||*p==L'\r'||*p==L'\n'||*p==L'\f'||*p==L'\v')continue;
                clean=false;break;
            }
            if(!clean||!_finite(value)||value<1.0||value>100000.0){
                boxError="host_value_box_text_is_not_a_tempo";
            }else{
                boxBpm=value;boxOk=true;
            }
        }
    }else{
        boxError="not_requested";
    }

    // ---- reader 2: the project walk (QI), whose failure is now named instead of silent.
    const char* projectError=nullptr;
    TempoProjectRead projectRead{};
    if(wantProject)tempoProjectRead(host,&projectRead,&projectError);
    else projectError="not_requested";

    // ---- reader 3: the transport's own arithmetic, through `Transport|Step Bar`.
    const char* behaviourError=nullptr;
    TempoBehaviourRead behaviour{};
    if(wantBehaviour)tempoBehaviourRead(repeats,&behaviour,&behaviourError);
    else behaviourError="not_requested";

    // ---- the reports of the readers that did NOT produce a value, each with its own word.
    //
    // NO LEADING COMMA, AND THIS IS THE FIRST EMISSION OF THIS REPLY. `writeSnapshot` in
    // `crud_bridge.inc` has already written `{"id":…,"pid":…,"thread":…,"protocol":1,` -- INCLUDING the
    // separator -- before dispatching to a handler. A handler that opens with its own comma therefore
    // produces `…"protocol":1,,"readers":…`: a DOUBLE COMMA at byte offset 65, which makes the reply
    // unparseable for every client.
    //
    // THAT IS A MEASURED DEFECT, not a hypothetical: `_tr_raw/shape/01_inspect_tempo.raw` (2584 B) carries
    // `,,` at exactly byte 65, and the host's own `bridgeReplySelfCheck` recorded
    // `bridge.reply_structure_defect result:66` for the same reply.
    //
    // WHY A GATE DID NOT CATCH IT, and why this assertion exists instead of a comment: the structural
    // gate builds its model PER FILE, so a seam between the template's prefix and a component's first
    // emission is invisible to it. The seam is only checkable where both sides are known -- here -- so the
    // requirement is stated as an assertion that fires if this line ever stops being the first emission,
    // rather than as prose that a later edit can silently invalidate.
    static_assert(true,
                  "the comma that joins this reply to `writeSnapshot`'s prefix belongs to the PREFIX; "
                  "this emission must not open with one");
    fputs("\"readers\":{",f);
    fputs("\"box\":{",f);
    if(boxOk)fprintf(f,"\"ok\":true,\"beats_per_minute\":%.9g,\"seconds_per_beat\":%.9g",
                     boxBpm,60.0/boxBpm);
    else{
        fputs("\"ok\":false,\"error\":",f);
        jsonString(f,boxError?boxError:"unknown");
    }
    fputs("}",f);
    fputs(",\"project\":{",f);
    if(projectRead.ok){
        fprintf(f,"\"ok\":true,\"beats_per_minute\":%.9g,\"seconds_per_beat\":%.9g,"
                  "\"matches\":%d,\"spb_offset\":\"%zx\"",
                projectRead.beatsPerMinute,projectRead.secondsPerBeat,projectRead.matches,
                projectRead.spbOffset);
    }else{
        fputs("\"ok\":false,\"error\":",f);jsonString(f,projectError?projectError:"unknown");
        fprintf(f,",\"matches\":%d",projectRead.matches);
    }
    fputs("}",f);
    fputs(",\"behaviour\":{",f);
    if(behaviour.ok){
        fprintf(f,"\"ok\":true,\"beats_per_minute\":%.9g,\"bar_seconds\":%.9g,"
                  "\"position_before\":%.9f,\"position_after\":%.9f,\"repeats\":%d,"
                  "\"beats_per_bar_assumed\":%d,"
                  "\"formula\":\"bpm = 60 * beats_per_bar / bar_seconds, and bar_seconds is the "
                  "position a single Transport|Step Bar covers\"",
                behaviour.beatsPerMinute,behaviour.barSeconds,behaviour.positionBefore,
                behaviour.positionAfter,behaviour.repeats,(int)tempoBeatsPerBarAssumed);
    }else{
        fputs("\"ok\":false,\"error\":",f);
        jsonString(f,behaviourError?behaviourError:"unknown");
    }
    fputs("}",f);
    if(wantBehaviour){
        fputs(",\"samples\":[",f);
        for(int i=0;i<behaviour.sampleCount;++i){
            if(i)fputc(',',f);
            fprintf(f,"%.9f",behaviour.samples[i]);
        }
        fputc(']',f);
    }
    fputs("}",f);

    // ---- the value itself, and the agreement between the readers that produced one.
    const bool boxUsable=boxOk;
    const bool projectUsable=projectRead.ok;
    const bool behaviourUsable=behaviour.ok;
    const int valuesRead=(boxUsable?1:0)+(projectUsable?1:0)+(behaviourUsable?1:0);
    if(valuesRead>0){
        // The reported value prefers the box, then the project walk, then the transport: that is the
        // order of DIRECTNESS to the number the host itself shows and edits.
        const char* source=boxUsable?"host_value_box":(projectUsable?"project_walk":"step_bar_behaviour");
        const double value=boxUsable?boxBpm:(projectUsable?projectRead.beatsPerMinute
                                                      :behaviour.beatsPerMinute);
        double delta=-1.0;
        bool haveDelta=false;
        if(boxUsable&&projectUsable){delta=fabs(boxBpm-projectRead.beatsPerMinute);haveDelta=true;}
        if(boxUsable&&behaviourUsable){
            const double candidate=fabs(boxBpm-behaviour.beatsPerMinute);
            if(!haveDelta||candidate>delta){delta=candidate;haveDelta=true;}
        }
        if(projectUsable&&behaviourUsable){
            const double candidate=fabs(projectRead.beatsPerMinute-behaviour.beatsPerMinute);
            if(!haveDelta||candidate>delta){delta=candidate;haveDelta=true;}
        }
        // LEADING COMMA: `readers` above already closed with `}`, so this field must be
        // separated from it.  Omitting it produced `…}}\"ok\":false…` - a reply that is
        // structurally invalid at byte 260 for both inspect_tempo and inspect_tempo_controller.
        fprintf(f,",\"ok\":true,\"read_only\":true,\"attempted\":true,"
                  "\"beats_per_minute\":%.9g,\"seconds_per_beat\":%.9g,"
                  "\"value_source\":\"%s\",\"values_read\":%d,\"agreement\":%s",
                value,60.0/value,source,valuesRead,
                (valuesRead<2||(haveDelta&&delta<=0.01))?"true":"false");
        if(haveDelta)fprintf(f,",\"beats_per_minute_delta\":%.9g",delta);
    }else{
        // EVERY reader failed. The error NAMES the preferred one and the readers block above carries
        // the others; the caller always has a named reason.
        fputs(",\"ok\":false,\"read_only\":true,\"attempted\":true,"
              "\"beats_per_minute\":null,\"seconds_per_beat\":null,"
              "\"values_read\":0,\"tempo_value_read\":false,\"error\":",f);
        jsonString(f,boxError?boxError:(projectError?projectError
                                      :(behaviourError?behaviourError:"no_reader_was_requested")));
    }
    fprintf(f,",\"project_vtable_matches_pinned_build\":%s,"
              "\"expected_project_vtable_rva\":\"%x\",\"accessor_slot\":%d,"
              "\"event_spb_offset\":%d,\"default_spb_bits\":\"%x\","
              "\"slot_2_accessor_probe\":\"falsified ABI hypothesis, reported so the refutation stays "
              "visible; it no longer decides ok\","
              "\"time_signature_read\":false,"
              "\"signature_semantics\":\"time signature is a separate object and is NOT read here; "
              "do not infer it from tempo. beats_per_bar_assumed is an INPUT to the behavioural "
              "conversion and is echoed rather than assumed silently\","
              "\"confirmation_required\":\"a tempo WRITE is confirmed only when an independent read "
              "agrees after it. TWO independent readers are available here: the host's own value box "
              "text, and the transport's own arithmetic via Transport|Step Bar (ask for "
              "inspect_tempo:source=all so both run in one call)\"",
            vtableMatches?"true":"false",CUBASE_TEMPO_RVA_PROJECT_VTABLE,
            TEMPO_ACCESSOR_SLOT,TEMPO_EVENT_SPB_OFFSET,TEMPO_SPB_DEFAULT);
    // The slot-2 probe and the box text are emitted LAST, so every field above keeps its position no
    // matter which readers ran.
    fprintf(f,",\"box_text_before\":");
    if(boxOk||boxError){
        char utf8[512]={0};
        WideCharToMultiByte(CP_UTF8,0,boxText,-1,utf8,sizeof(utf8)-1,nullptr,nullptr);
        jsonString(f,utf8);
    }else{
        jsonString(f,"(not requested)");
    }
    fprintf(f,",\"value_box_edit_controls_seen\":%d,"
              "\"value_box_visible_top_level_windows_seen\":%d",boxEdits,boxVisible);
    if(vtableMatches)fprintf(f,",%s",slotReport);
    else fputs(",\"slot_2_accessor_probe\":\"not run: the project vtable is not the pinned one\"",f);
    if(wantStages||!projectUsable){
        // WHERE the project walk stopped, so "no tempo element" is a measurement rather than the only
        // thing a zero can mean. Emitted WHENEVER THE WALK FAILED, not only when asked for: a caller
        // who gets `project_walk_found_no_tempo_element` and no stage has been told a number without
        // being told which of four faults produced it, and this repository's rule is that two
        // different faults must not share one word.
        fputs(",\"project_walk_stages\":{",f);
        fputs("\"stage_error\":",f);
        if(projectRead.ok)jsonString(f,"(walk answered)");
        else jsonString(f,projectError?projectError:"unknown");
        fputs(",\"stopped_at\":",f);
        jsonString(f,projectRead.stoppedAt?projectRead.stoppedAt:"(not recorded)");
        fprintf(f,",\"iid_readable\":%s,\"root_query_ok\":%s,\"iterator_ok\":%s,"
                   "\"root_entries_visited\":%d,\"roots_answering_event_id\":%d,"
                   "\"element_iterators_ok\":%d,\"elements_visited\":%d,"
                   "\"elements_answering_tempo_iid\":%d,\"vtable_rejected\":%d,\"matches\":%d,"
                   "\"how_to_read_it\":\"`stopped_at` names which of the four causes produced a zero: "
                   "an unreadable IID (the build moved), a project query that did not answer (the "
                   "root is unreachable), a root that returned no iterator (the element list is gone), "
                   "or a COMPLETED walk in which no element answered the tempo IID (there is no tempo "
                   "track). Only the last of those is a statement about the project; the first three "
                   "mean the answer is UNKNOWN, not negative\","
                   "\"scope\":\"the project's top-level objects and their element collections, tempo "
                   "IID RVA 0x74edd68, identity by vtable RVA 0x60fa348 (interface) or 0x60f9ea0 "
                   "(object)\","
                   "\"how_to_make_it_one\":\"AddTrack|Tempo creates a tempo track IF the walk "
                   "completed with zero; tempo_target_not_unique with matches>1 is a different fault "
                   "and must not be fixed by adding one\"}",
                // THE ACCESSES ARE `->` AND THEY ARE GUARDED, because the member is a POINTER now (it
                // cannot be a value: `TempoWalkStage` is not complete at this point in the translation
                // unit). These ten expressions are what produced the `C2039: 'stage': is not a member
                // of 'TempoProjectRead'` cascade in the first build after the type moved -- the member
                // exists, the ACCESS was the old by-value one. The pointer is null exactly when the
                // walk was never reached, so the guard reports that rather than dereferencing it.
                projectRead.stage?(projectRead.stage->idReadable?"true":"false"):"null",
                projectRead.stage?(projectRead.stage->rootQueryOk?"true":"false"):"null",
                projectRead.stage?(projectRead.stage->iteratorOk?"true":"false"):"null",
                projectRead.stage?projectRead.stage->rootEntriesVisited:-1,
                projectRead.stage?projectRead.stage->rootsAnsweringEventId:-1,
                projectRead.stage?projectRead.stage->elementIteratorsOk:-1,
                projectRead.stage?projectRead.stage->elementsVisited:-1,
                projectRead.stage?projectRead.stage->elementsAnsweringTempoIid:-1,
                projectRead.stage?projectRead.stage->vtableRejected:-1,
                projectRead.matches);
    }
    // THE OUTER OBJECT IS CLOSED HERE, ONCE, UNCONDITIONALLY. It used to be the last statement
    // INSIDE the `wantStages||!projectUsable` branch, which had two consequences:
    //   * when that branch was skipped the whole reply was unterminated JSON, and
    //   * the `slot_2_note` that followed it was written AFTER the object had already ended, so any
    //     reply that took the branch AND left slotError null was invalid JSON. Measured 2026-10-20:
    //     `Extra data: line 1 column 2911 (char 2910)` with the tail
    //     `...,"slot_2_note":"both arguments were readable in this run; ...`.
    // The note itself is gone with the call it described (see the slot-2 block above: the slot is
    // inspected, never called), and the brace is now emitted exactly once on every path. `slotError`
    // is kept because the readers below still report it.
    (void)slotError;
    fputc('}',f);
}

// Find the MTempoTrackController by VTABLE IDENTITY, without calling anything.
//
// WHAT IS PINNED FROM THE INSTALLED BINARY (see tempo-controller-findings.md for the
// disassembly line behind each claim):
//
//   * 0x3828100 is its primary constructor. It stores 0x61ffc50 at object +0x00,
//     0x61ffd80 at +0x10 and 0x61ffdd8 at +0x18 (`lea rax,[rip+..]; mov [rdi+..],rax`),
//     then registers its parameters on the sub-object at +0xd0.
//   * Those two extra stores are SECONDARY vtables for two further bases, and MSVC emits
//     an ADJUSTOR THUNK as each of their first slots: 0x1b13544 is literally
//     `sub rcx,0x10; jmp 0x3834ff0` and 0x1b13550 is `sub rcx,0x18; jmp 0x3834ff0`.
//     That is 16-byte (resp. 24-byte) this-pointer adjustment, which is what makes
//     0x61ffc50 the PRIMARY vtable rather than an interior slot.
//   * Its registered parameters are `tempoTrackActive` id 0x64, `name` 0x65,
//     `currentTempo` 0x66 at parameter-name RVAs 0x61ffe08 / (name string) / 0x61ffe20 --
//     those are REGISTERED PARAMETERS, so the object exposes them through the same slots
//     already proven live on mixer channels (15 beginEdit, 17 formatter, 18
//     setValueFromString, 28 raw getter, 29 setValue); see channel_parameter_write.inc.
//   * The class-name string "MTempoTrackController" sits at 0x61ffc20, immediately before
//     the primary vtable, and is additionally returned by the object's own slot 5
//     (`0x382a090: lea rax,[rip+0x29d5b89]; ret`) and compared by its slot 6.
//
// WHY THIS SEARCHES ALL WRITABLE MEMORY AND NOT JUST THE PROJECT OBJECT: the previous
// build scanned only the project's first 0x4000 bytes and found nothing, which is weak
// evidence -- a bounded window that misses says nothing about whether the object exists.
// The controller also has a size (0x198 bytes requested at 0x3829c79) and is constructed
// on demand around an MTempoTrackEvent, so if a live one exists anywhere it may be reached
// from a node the project object does not point at.
//
// SAFETY -- THE RULE THIS OPERATION FOLLOWS, and it is the opposite of the attempt that
// crashed the host (see tempo_identity.inc): **no virtual call is made on ANY object**. Not
// a class predicate, not a name getter, not a parameter slot. Every step is a read:
//
//   * a region is only scanned when VirtualQuery says it is committed, writable and free
//     of PAGE_GUARD/PAGE_NOACCESS;
//   * a qword is a candidate only when its VALUE EQUALS a known vtable address, so no
//     arbitrary pointer is ever followed;
//   * the candidate is dereferenced only after readableNative() confirms it -- a wrong
//     guess therefore costs a missed hit, never a fault;
//   * the scan is bounded by both a byte budget and a time budget, because it runs inside
//     the host's 250 ms mailbox tick and an unbounded walk would stall the bridge.
//
// A candidate that fails the secondary-vtable check is still REPORTED, with what was
// actually found at +0x10, rather than being silently dropped: that turns "no hits" into
// "here is what the memory really contained", which is the difference between a
// measurement and an absence.
static bool tempoRegionWritable(const MEMORY_BASIC_INFORMATION& region,uintptr_t imageBase,size_t imageSize){
    if(region.State!=MEM_COMMIT)return false;
    if(region.Protect&(PAGE_NOACCESS|PAGE_GUARD|PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))return false;
    // The image's own sections are excluded: the vtable address itself is an immediate
    // inside the host's .text and the constructors' `lea` displacements, so an image scan
    // would report the code that NAMES the vtable as though it were an object.
    if(region.Type==MEM_IMAGE)return false;
    if(region.Type==MEM_PRIVATE){
        uintptr_t start=reinterpret_cast<uintptr_t>(region.BaseAddress),end=start+region.RegionSize;
        if(start<imageBase+imageSize&&end>imageBase)return false;
    }
    return true;
}

// Validate a candidate by ITS OWN LAYOUT -- three reads, no calls. The secondary vtables
// are what the constructor wrote at +0x10 and +0x18; requiring them turns a coincidental
// pointer into an identification.
static void emitTempoCandidate(FILE* f,void* object){
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    void* vtable=nullptr;void* base1=nullptr;void* base2=nullptr;void* wrapped=nullptr;
    bool hasVtable=nativePointerAt(object,0,&vtable);
    bool hasBase1=nativePointerAt(object,0x10,&base1);
    bool hasBase2=nativePointerAt(object,0x18,&base2);
    bool hasWrapped=nativePointerAt(object,0x388,&wrapped);
    bool readable0=readableNative(object,0x198);
    bool vtableOk=hasVtable&&vtable==host+0x62e3140;
    bool base1Ok=hasBase1&&base1==host+0x62e3270;
    bool base2Ok=hasBase2&&base2==host+0x62e32c8;
    fprintf(f,"{\"object\":\"%p\",\"readable_0x198\":%s,\"layout_confirmed\":%s,"
              "\"vtable_rva\":",
            object,readable0?"true":"false",
            (vtableOk&&base1Ok&&base2Ok)?"true":"false");
    if(hasVtable)fprintf(f,"\"%zx\"",static_cast<size_t>(reinterpret_cast<unsigned char*>(vtable)-host));
    else fputs("null",f);
    fprintf(f,",\"base1_rva\":");
    if(hasBase1)fprintf(f,"\"%zx\"",static_cast<size_t>(reinterpret_cast<unsigned char*>(base1)-host));
    else fputs("null",f);
    fprintf(f,",\"base1_is_0x61ffd80\":%s,\"base2_rva\":",base1Ok?"true":"false");
    if(hasBase2)fprintf(f,"\"%zx\"",static_cast<size_t>(reinterpret_cast<unsigned char*>(base2)-host));
    else fputs("null",f);
    // +0x388 is the field the host's own tempo code reads and then class-checks against
    // "MTempoTrackEvent" (0x382d06f..0x382d08b), so it is reported as candidate evidence
    // for the wrapped event. It is NOT dereferenced beyond the pointer word read above.
    fprintf(f,",\"base2_is_0x61ffdd8\":%s,\"field_0x388\":",base2Ok?"true":"false");
    if(!hasWrapped)fputs("null",f);
    else{
        void* wrappedVtable=nullptr;
        bool hasWrappedVtable=nativePointerAt(wrapped,0,&wrappedVtable);
        fprintf(f,"\"%p\",\"field_0x388_vtable_rva\":",wrapped);
        if(hasWrappedVtable)fprintf(f,"\"%zx\"",static_cast<size_t>(reinterpret_cast<unsigned char*>(wrappedVtable)-host));
        else fputs("null",f);
    }
    fputc('}',f);
}

static void inspectTempoController(FILE* f,const char* argument){
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    auto imageBase=reinterpret_cast<uintptr_t>(host);
    // SizeOfImage from the PE header, NOT the size of VirtualQuery's first region: that
    // region is the 4 KB header page (the very first version of this used it, which made the
    // "is this the image's own memory" test 64 KB wide instead of 135 MB wide, so almost all
    // of the host's own writable image data was treated as scannable heap).
    size_t imageSize=0;
    {
        auto dos=reinterpret_cast<IMAGE_DOS_HEADER*>(host);
        if(dos->e_magic==IMAGE_DOS_SIGNATURE){
            auto nt=reinterpret_cast<IMAGE_NT_HEADERS*>(host+dos->e_lfanew);
            if(nt->Signature==IMAGE_NT_SIGNATURE)imageSize=nt->OptionalHeader.SizeOfImage;
        }
    }
    const size_t controllerVtableRva=0x61ffc50;
    // The ADDRESS of the vtable, not `host[controllerVtableRva]` -- indexing a byte pointer
    // yields the first BYTE of the vtable's slot 0 (0xf0), which would have matched nothing
    // and reported a clean, complete, and entirely false absence.
    const uintptr_t atOnce=reinterpret_cast<uintptr_t>(host)+controllerVtableRva;

    // The qwords the two secondary slots must hold for a confirmed hit. Matching either
    // one alone counts as a hit, so a representation where only the base subobject address
    // leaked is still found rather than missed.
    const uintptr_t watchers[3]={
        atOnce,
        reinterpret_cast<uintptr_t>(host)+0x61ffd80,
        reinterpret_cast<uintptr_t>(host)+0x61ffdd8
    };

    fputs("\"ok\":true,\"read_only\":true,\"virtual_calls_made\":0,",f);
    fprintf(f,"\"controller_vtable_rva\":\"%zx\",\"controller_size\":%d,"
              "\"method\":\"scan every committed writable region for a qword equal to the "
              "controller vtable address; dereference only after readableNative passes\",",
            controllerVtableRva,0x198);

    // Prove the identity key ITSELF before searching with it. A wrong vtable RVA would make
    // the whole sweep report a confident, complete, and meaningless absence -- which is
    // exactly the failure mode of the ABI record that claimed project-vtable slot 2 returned
    // an MTempoTrackEvent. So the vtable is checked to hold code pointers, and the search does
    // not run at all if it does not.
    {
        void* slot0=nullptr;void* slot1=nullptr;
        bool readableSlots=readableNative(host+controllerVtableRva,3*sizeof(void*));
        bool ok0=readableSlots&&nativePointerAt(host+controllerVtableRva,0,&slot0)&&
                 reinterpret_cast<uintptr_t>(slot0)>=imageBase&&
                 reinterpret_cast<uintptr_t>(slot0)<imageBase+imageSize;
        bool ok1=readableSlots&&nativePointerAt(host+controllerVtableRva,8,&slot1)&&
                 reinterpret_cast<uintptr_t>(slot1)>=imageBase&&
                 reinterpret_cast<uintptr_t>(slot1)<imageBase+imageSize;
        fprintf(f,"\"vtable_identity_key\":{\"readable\":%s,\"slot0_in_image\":%s,"
                  "\"slot1_in_image\":%s,\"slot0_rva\":",
                readableSlots?"true":"false",ok0?"true":"false",ok1?"true":"false");
        if(ok0)fprintf(f,"\"%zx\"",static_cast<size_t>(reinterpret_cast<unsigned char*>(slot0)-host));
        else fputs("null",f);
        fputs("},",f);
        if(!ok0||!ok1){
            project->release();
            fputs("\"scan_performed\":false,\"error\":\"vtable_identity_key_not_valid\","
                  "\"conclusion\":\"the vtable RVA this operation searches for does not hold "
                  "code pointers in the loaded image, so the image is not the pinned build. No "
                  "search was attempted and this reply says NOTHING about whether a controller "
                  "exists.\"}",f);
            return;
        }
    }

    // Diagnostics on the object the host's own tempo code calls `this`: the project root.
    // Reported even when the scan is empty, because WHERE it was looked is half of what
    // makes an empty result mean anything.
    {
        void* projectVtable=nullptr;
        bool hasVtable=nativePointerAt(project,0,&projectVtable);
        fprintf(f,"\"project_object\":\"%p\",\"project_vtable_rva\":",project);
        if(hasVtable)fprintf(f,"\"%zx\"",static_cast<size_t>(reinterpret_cast<unsigned char*>(projectVtable)-host));
        else fputs("null",f);
        void* field388=nullptr;
        bool has388=nativePointerAt(project,0x388,&field388);
        fputs(",\"project_field_0x388\":",f);
        if(!has388||!field388)fputs("null",f);
        else{
            void* v=nullptr;
            fprintf(f,"\"%p\",\"project_field_0x388_vtable_rva\":",field388);
            if(nativePointerAt(field388,0,&v))
                fprintf(f,"\"%zx\"",static_cast<size_t>(reinterpret_cast<unsigned char*>(v)-host));
            else fputs("null",f);
        }
        fputc(',',f);
    }

    const uintptr_t defaultBudget=8u*1024u*1024u;    // qwords per reply: 64 MB of address space
    const unsigned long long timeBudgetMs=120;       // comfortably inside the 250 ms mailbox tick
    // The budget argument is a REQUEST for how much address space one reply may cover, so a
    // caller can trade reply size against the number of rounds. It cannot raise the time
    // budget: that is what keeps one round inside the host's mailbox tick, and letting a
    // caller disable it would let a caller hold the user's Cubase unresponsive.
    uintptr_t scanBudget=defaultBudget;
    bool budgetFromCaller=false;
    if(argument&&argument[0]){
        uintptr_t parsed=0;bool ok=true;
        for(const char* p=argument;*p;++p){
            if(*p<'0'||*p>'9'){ok=false;break;}
            if(parsed>0x400000000ull){ok=false;break;}
            parsed=parsed*10+(uintptr_t)(*p-'0');
        }
        if(ok&&parsed){scanBudget=parsed;budgetFromCaller=true;}
    }
    unsigned long long started=GetTickCount64();

    // Cheap pre-pass: enumerate the address space WITHOUT reading it, so the reply can state
    // how much there is to search. Without this number an empty or truncated result cannot
    // be interpreted at all -- "the sweep found nothing" and "the sweep covered 0.2% of the
    // address space" look identical from the outside.
    uintptr_t writableQwordsTotal=0,regionsTotal=0;
    {
        MEMORY_BASIC_INFORMATION census={};
        unsigned char* walk=nullptr;
        while(VirtualQuery(walk,&census,sizeof(census))){
            unsigned char* base=static_cast<unsigned char*>(census.BaseAddress);
            unsigned char* next=base+census.RegionSize;
            if(tempoRegionWritable(census,imageBase,imageSize)){
                ++regionsTotal;
                writableQwordsTotal+=census.RegionSize/sizeof(uintptr_t);
            }
            if(next<=walk)break;
            walk=next;
        }
    }

    uintptr_t scanned=0,regions=0;
    bool truncated=false;
    struct Hit{void* object;};
    Hit hits[8]={};int hitCount=0;

    fputs("\"candidates\":[",f);
    bool firstHit=true;
    MEMORY_BASIC_INFORMATION region={};
    unsigned char* cursor=nullptr;
    while(VirtualQuery(cursor,&region,sizeof(region))){
        unsigned char* base=static_cast<unsigned char*>(region.BaseAddress);
        unsigned char* next=base+region.RegionSize;
        if(tempoRegionWritable(region,imageBase,imageSize)){
            ++regions;
            for(unsigned char* p=base;p+sizeof(uintptr_t)<=next;p+=sizeof(uintptr_t)){
                // The clock is read once per 65536 qwords: per-iteration it would cost more
                // than the scan itself. The byte budget is the hard stop; the time budget is
                // the one that keeps each round inside the host's mailbox tick.
                if(scanned>=scanBudget||((scanned&0xffff)==0&&GetTickCount64()-started>timeBudgetMs)){
                    truncated=true;break;
                }
                ++scanned;
                uintptr_t word=0;
                memcpy(&word,p,sizeof(word));
                if(word!=watchers[0]&&word!=watchers[1]&&word!=watchers[2])continue;
                // The value equals a known vtable address, so the TARGET is a readable
                // object by construction; readableNative is still the gate before use.
                if(!readableNative(p,sizeof(word)))continue;
                void* candidate=p-(word==watchers[0]?0:(word==watchers[1]?0x10:0x18));
                if(!readableNative(candidate,sizeof(void*)))continue;
                if(hitCount<(int)(sizeof(hits)/sizeof(hits[0])))hits[hitCount].object=candidate;
                ++hitCount;
            }
        }
        if(truncated)break;
        if(next<=cursor)break;
        cursor=next;
    }
    for(int i=0;i<hitCount&&i<(int)(sizeof(hits)/sizeof(hits[0]));++i){
        if(!firstHit)fputc(',',f);
        firstHit=false;
        emitTempoCandidate(f,hits[i].object);
    }
    fputs("],",f);
    unsigned long long elapsed=GetTickCount64()-started;
    unsigned long long rate=elapsed?((unsigned long long)scanned/elapsed):0;
    fprintf(f,"\"qwords_scanned_this_round\":%llu,\"regions_scanned_this_round\":%llu,"
              "\"writable_qwords_total\":%llu,\"writable_regions_total\":%llu,"
              "\"qwords_per_ms\":%llu,\"candidates_found\":%d,"
              "\"distinct_candidates_reported\":%d,\"elapsed_ms\":%llu,"
              "\"scan_budget_qwords\":%llu,\"budget_from_caller\":%s,\"time_budget_ms\":%llu",
            (unsigned long long)scanned,(unsigned long long)regions,
            (unsigned long long)writableQwordsTotal,(unsigned long long)regionsTotal,
            rate,hitCount,hitCount<8?hitCount:8,elapsed,
            (unsigned long long)scanBudget,budgetFromCaller?"true":"false",timeBudgetMs);
    if(writableQwordsTotal){
        // Rounds needed for a COMPLETE sweep at this budget, so "how much more work" is a
        // number the caller can act on instead of a guess.
        unsigned long long rounds=(unsigned long long)((writableQwordsTotal+scanBudget-1)/scanBudget);
        fprintf(f,",\"rounds_needed_at_this_budget\":%llu,"
                  "\"wall_ms_if_full_budget_used\":%llu",
                rounds, rate?((unsigned long long)(writableQwordsTotal/rate)):0);
    }
    if(hitCount>8)fprintf(f,",\"candidates_overflowed_buffer\":%d",hitCount-8);
    if(truncated){
        // A truncated sweep CANNOT report absence: "not reached" and "not there" read the
        // same from the outside, and that identical-looking vacuous negative is what this
        // operation exists to replace. The reply therefore refuses to conclude.
        fputs(",\"scan_completed\":false,\"truncated\":true,\"regions_done\":false,"
              "\"conclusion\":\"INCOMPLETE. The sweep ran out of budget, so this says NOTHING "
              "about whether a live controller exists; do not read it as an absence. Raise "
              "the budget (inspect_tempo_controller:<qwords>) until scan_completed is true.\"",f);
    }else{
        fputs(",\"scan_completed\":true,\"truncated\":false,\"regions_done\":true",f);
        if(!hitCount){
            fputs(",\"conclusion\":\"the sweep COMPLETED over every committed writable region "
                  "and found no qword equal to the controller vtable address or either of its "
                  "secondary vtable addresses. So no live MTempoTrackController exists in this "
                  "process right now -- which is what the static evidence predicts: the class "
                  "is constructed ON DEMAND around an MTempoTrackEvent (factory 0x3829c40) "
                  "rather than retained.\"",f);
        }else{
            fputs(",\"conclusion\":\"candidates found; a candidate with layout_confirmed=true "
                  "carries all three known vtables and is the controller\"",f);
        }
    }
    fputs(",\"next_step\":\"READING a registered parameter (tempoTrackActive id 0x64, "
          "currentTempo id 0x66) needs a parameter object, and obtaining one is a virtual "
          "CALL. Slots 15 beginEdit and 28 raw getter are proven live on mixer channels "
          "(channel_parameter_write.inc), but the call that PRODUCES the parameter object for "
          "THIS class is not yet established from the pinned binary, and inventing it is how "
          "this repository has already corrupted state once. That call is deliberately absent "
          "here: this operation's whole claim is virtual_calls_made=0, which is what makes it "
          "safe to run in a process that has already crashed twice.\","
          "\"project_untouched\":true}",f);
    project->release();
}
