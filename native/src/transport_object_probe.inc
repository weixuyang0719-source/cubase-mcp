// Read-only structural access to a NON-CHANNEL object, by name, by pointer scan and by QI.
// Include after transport_native.inc (checkedNativeTransport), channel_parameters.inc (parameter,
// parameterKeyLooksSafe), mixer_scope_tree.inc (emitScopeName) and project_objects.inc (genericEventID).
// Host UI thread only. The transport pointer is BORROWED from the module; a project pointer from
// currentProjectOwned() is OWNED and released exactly once. Every reply is read_only:true.
// ABI and the measured route table: tempo-solved.md.
//
// Wire format (no spaces, because the mailbox reads one whitespace-delimited token). Each section is
// independently optional and may appear in any order, because the native parser reads each with
// `strstr`; `,` separates candidate names and `:` ends a section:
//
//   inspect_object_parameters                          READ ONLY  transport, walk depth 1
//   :target=project|transport                          READ ONLY  which object is the subject
//   :names=BPM,TempoSPB                                READ ONLY  ask the ROOT for these keys
//   :depth=N                                           READ ONLY  structural walk depth, 0..3
//   :probe=static                                      READ ONLY  zero virtual calls; vtable only
//   :probe=scan                                        READ ONLY  pointer scan of the object's span
//   :probe=globals                                     READ ONLY  the pinned module singletons
//   :probe=qi                                          READ ONLY  QI the project and its elements
//
// The absolute tempo WRITE is not here: it is `set_tempo` in tempo_write.inc, because a mutation in a
// file whose header says read-only makes that header false.

#ifndef CUBASE_OBJECT_PROBE_MAX_DEPTH
#define CUBASE_OBJECT_PROBE_MAX_DEPTH 3
#endif
#define OBJECT_PROBE_NAME_CAP 48
#define OBJECT_PROBE_CANDIDATE_CAP 16
#define OBJECT_PROBE_NAME_LIMIT 40
#define OBJECT_PROBE_BUDGET 3600
// probe=scan caps. The hit cap bounds the reply, not the scan's VALIDITY: the reply reports how many
// bytes were actually covered, so a run that stopped at the cap cannot be read as "nothing there".
// The first measurement of this scan hit the cap at 220 and was therefore an invalid negative --
// a full transport span yields far more live pointers than a cap chosen for reply size anticipated.
#define OBJECT_PROBE_SCAN_HIT_CAP 900
#define OBJECT_PROBE_SCAN_VTABLE_CAP 32
#define OBJECT_PROBE_SCAN_VTABLE_SLOTS 12
// How deep into a candidate vtable the containment search for the host's tempo writer/reader goes.
// It is larger than the reporting depth because the writer sits at slot 0x100 of its table
// (measured: RVA 0x60f9f40 with the reader at 0x60f9f48), which is far past the first twelve slots.
// The walk stops early at the first non-code qword, so a table shorter than this costs nothing.
#define OBJECT_PROBE_SCAN_CONTAIN_DEPTH 320
// The project object has no documented size and no `readableNative` assertion behind it, so its
// span is small and every read inside it is individually guarded. The transport's span is 0x3118
// because `checkedNativeTransport` already asserts exactly that many readable bytes.
#define OBJECT_PROBE_PROJECT_SCAN_SPAN 0x400

// REFUTED PIN, kept only so the reply can name it. `domain-designs-6.md:157-158` recorded these as
// `MTempoTrackEvent`'s primary and secondary vtable, and this file used them as its tempo identity
// test. Measured: `fastrefs rip 0x60fa3b8 0x60fa3b0` finds ZERO references in the whole image, and a
// constructor stores a vtable with `lea`, so neither can be a vtable start; they are also eight bytes
// apart, i.e. two adjacent SLOTS of one table. They sit 0x50 above the real tempo setter's own slot
// (0x60fa368), which is how the misreading arose. Still reported as `*_candidate` per the naming rule,
// but nothing decides identity by them any more.
static const size_t objectProbeTempoTrackVtableACandidate=0x60fa3b8;
static const size_t objectProbeTempoTrackVtableBCandidate=0x60fa3b0;
// The pins that ARE measured. The tempo object's vtable is the one the tempo code's own `lea` sites
// load (0x31912cb/0x319137b/0x31913d9); its slot 20 is the host's tempo writer (0x31916a0) and slot
// 21 its reader (0x3191730). QI for the IID at RVA 0x74edd68 returns `object+0x40`, whose vtable is
// 0x60fa348 and whose `+8` is the seconds-per-beat. Evidence: tempo-solved.md.
static const size_t objectProbeTempoObjectVtableRva=0x60f9ea0;
static const size_t objectProbeTempoInterfaceVtableRva=0x60fa348;
static const size_t objectProbeTempoIidRva=0x74edd68;
// Seconds-per-beat is a float at object+0x48. Three independent sites agree: the writer
// (SET_FLOAT(container,"BPM",60.0/[this+0x48])), the reader (divides 60.0 by what it reads into
// +0x48, defaulting to 0x3f000000 = 0.5f = 120 BPM), and the setter at 0x3191850
// (`movss [r15+8],60.0/bpm` while passing `lea rdx,[r15-0x40]`).
static const size_t objectProbeTempoEventSpbOffset=0x48;
static const size_t objectProbeSixtyDoubleRva=0x5e47080;
static const size_t objectProbeFlooredTempoRva=0x5dfbbb4;
static_assert(objectProbeTempoEventSpbOffset==0x48,"tempo seconds-per-beat offset");
static_assert(objectProbeTempoObjectVtableRva==0x60f9ea0,"tempo object vtable");
static_assert(objectProbeTempoInterfaceVtableRva==0x60fa348,"tempo interface vtable");
static_assert(objectProbeTempoIidRva==0x74edd68,"tempo interface IID");
static_assert(objectProbeFlooredTempoRva==0x5dfbbb4,"host's own 1.0f tempo floor");

// Resolve which target the caller asked for. Only these two: a channel is reached through
// `inspect_mixer_scopes` and `set_channel_parameter`, and an arbitrary object is not reachable
// safely at all -- that is the crash the object-graph attempts produced.
static void* objectProbeTarget(const char* op,const char** kind,const char** error){
    *kind=nullptr;*error=nullptr;
    bool wantProject=false,wantTransport=false;
    const char* marker=strstr(op,"target=");
    if(marker){
        if(!strncmp(marker+7,"project",7))wantProject=true;
        else if(!strncmp(marker+7,"transport",9))wantTransport=true;
        else{*error="unknown_object_target";return nullptr;}
    }else wantTransport=true;
    if(wantTransport){
        void* api=checkedNativeTransport(error);
        if(!api)return nullptr;
        *kind="transport";return api;
    }
    // `currentProjectOwned()` is addRef'd and released below by the caller; it comes from the
    // broker's project-context service, so it is trusted where a scanned pointer is not.
    BridgeUnknown* project=currentProjectOwned();
    if(!project){*error="no_current_project";return nullptr;}
    *kind="project";return project;
}

// Candidate names, copied and validated against the same charset a parameter KEY uses, so nothing
// reaches the host lookup that could not have been written as a key. A name containing a space is
// refused rather than truncated: the mailbox hands the bridge ONE whitespace-delimited token, so a
// space cannot survive the wire even though `parameterKeyLooksSafe` would admit it -- an earlier
// 30-name sweep silently lost candidates that way and its negative was therefore void.
static int objectProbeCandidates(const char* op,char (*names)[OBJECT_PROBE_NAME_CAP+1]){
    const char* marker=strstr(op,"names=");if(!marker)return 0;marker+=6;
    int count=0;const char* cursor=marker;
    while(*cursor&&count<OBJECT_PROBE_CANDIDATE_CAP){
        const char* end=cursor;
        while(*end&&*end!=','&&*end!=':')++end;
        size_t length=(size_t)(end-cursor);
        if(length>0&&length<=OBJECT_PROBE_NAME_LIMIT){
            memcpy(names[count],cursor,length);names[count][length]=0;
            for(size_t i=0;i<length;++i){if(names[count][i]=='_')names[count][i]=':';}
            if(parameterKeyLooksSafe(names[count]))++count;
        }
        if(*end!=',')break;
        cursor=end+1;
    }
    return count;
}

static int objectProbeDepth(const char* op){
    const char* marker=strstr(op,"depth=");if(!marker)return 1;
    int value=atoi(marker+6);
    if(value<0)value=0;
    if(value>CUBASE_OBJECT_PROBE_MAX_DEPTH)value=CUBASE_OBJECT_PROBE_MAX_DEPTH;
    return value;
}

// Ask one object for one IID and emit the outcome, NAMING the class that answered.
//
// WHY THIS IS A SHARED FUNCTION AND NOT INLINED AT EACH LEVEL. The sweep now runs at two depths --
// the project's top-level objects and their own element collections -- and the whole point of the
// sweep is to compare those levels. Two copies of this emission would drift, and a field present at
// one level and absent at the other reads as "that level did not answer" rather than as a bug.
//
// `vtable_is_tempo_object` is an EQUALITY test against 0x60f9ea0, the vtable the tempo code's own
// `lea` sites load (0x31912cb/0x319137b/0x31913d9), whose slot 20 is the host's tempo writer
// (0x31916a0) and slot 21 its reader (0x3191730). This is NOT the value the repository used to pin
// (0x60fa3b8/0x60fa3b0): `fastrefs rip` finds ZERO references to those two, and they sit eight bytes
// apart, so they are two adjacent slots of some table rather than an object's vtable. The pin was
// wrong and every verdict that rested on it is void.
//
// Both field positions are reported. When the QI matched, the returned pointer is `object+0x40`, so
// its `+8` is the object's `+0x48`; reporting only one would silently assume which convention held.
static bool objectProbeEmitQi(FILE* f,const char* key,BridgeUnknown* owner,
                              const unsigned char* iid,const unsigned char* moduleBase){
    BridgeUnknown* hit=nullptr;
    const Result r=owner->query(iid,reinterpret_cast<void**>(&hit));
    fprintf(f,",\"%s\":{\"query_result\":%d,\"resolved\":%s",key,(int)r,hit?"true":"false");
    if(!hit){fputc('}',f);return false;}
    void* vtable=nullptr;size_t vtableRva=0;
    if(nativePointerAt(hit,0,&vtable)&&vtable){
        auto tableBytes=reinterpret_cast<unsigned char*>(vtable);
        if(tableBytes>=moduleBase&&(size_t)(tableBytes-moduleBase)<0x8000000)
            vtableRva=(size_t)(tableBytes-moduleBase);
    }
    fputs(",\"resolved_vtable_rva\":",f);
    if(vtableRva)fprintf(f,"\"%zx\"",vtableRva);else fputs("null",f);
    const bool isTempo=vtableRva==objectProbeTempoObjectVtableRva;
    fprintf(f,",\"vtable_is_tempo_object\":%s",isTempo?"true":"false");
    for(int which=0;which<2;++which){
        const size_t delta=which?8:objectProbeTempoEventSpbOffset;
        float value=0;
        auto p=reinterpret_cast<unsigned char*>(hit)+delta;
        if(!readableNative(p,sizeof(value)))continue;
        memcpy(&value,p,sizeof(value));
        fprintf(f,",\"%s\":%.9g",which?"field_+8":"field_+0x48",(double)value);
        if(_finite(value)&&value>0)
            fprintf(f,",\"%s_as_bpm\":%.9g",which?"field_+8":"field_+0x48",60.0/(double)value);
    }
    int writerSlot=-1,readerSlot=-1;
    if(vtableRva){
        // `nativePointerAt` takes a non-const base; the read does not mutate, so the cast is the
        // narrowest way to satisfy it without dropping const from the shared helper's contract.
        auto tableBase=const_cast<unsigned char*>(moduleBase)+vtableRva;
        for(int slotIndex=0;slotIndex<OBJECT_PROBE_SCAN_CONTAIN_DEPTH;++slotIndex){
            void* entry=nullptr;
            if(!nativePointerAt(tableBase,(size_t)slotIndex*sizeof(void*),&entry)||!entry)
                break;
            const size_t entryRva=(size_t)(reinterpret_cast<unsigned char*>(entry)-moduleBase);
            if(entryRva==0x31916a0)writerSlot=slotIndex;
            if(entryRva==0x3191730)readerSlot=slotIndex;
        }
    }
    fprintf(f,",\"writer_slot\":%d,\"reader_slot\":%d}",writerSlot,readerSlot);
    hit->release();
    return isTempo;
}

// Find the live tempo INTERFACE and return it OWNED, or null.
//
// This walks exactly what the host walks: the project's top-level objects (level 1), then each of
// those objects' own element collection (level 2), asking every element for the tempo IID. Measured:
// before the tempo track exists, nothing answers; once `AddTrack|Tempo` has run, the tempo track's
// element answers, and the QI returns `object+0x40` with vtable 0x60fa348 whose `+8` is the
// seconds-per-beat.
//
// Only the STATIC IID is used (RVA 0x74edd68). The other candidate, 0x76860d8, holds a DIFFERENT
// GUID every session -- observed 13ea8bba..., 8b2bb829..., 14080520... across three runs -- so it
// cannot be compared against a stored value and is useless for a caller that has to ask again.
//
// `child` and `element` are BORROWED from their iterators and must NOT be released: releasing a
// borrowed pointer is how this becomes a double free. Only the QI result is owned.
// WHERE THE WALK STOPPED, reported instead of a bare zero.
//
// WHY THIS EXISTS. `tempo_target_not_unique` with `matches:0` is an AGGREGATE, and this repository's
// rule is that two different faults must not share one word. That zero has at least FOUR distinct
// causes, with four different repairs:
//
//   A. the 16-byte tempo IID is not readable at its pinned RVA  -> the build moved; no search ran
//   B. `project->query(genericEventID)` did not return OK       -> the project root is unreachable
//   C. `slot(root,28)` returned null                            -> the root's element list is gone
//   D. the walk COMPLETED and no element answered the tempo IID -> the tempo track is not there
//
// Before this struct, B and C and D were literally the same reply. `objectProbeFindTempoInterface`
// returns null in all three, and its `outMatches` is 0 in all three, so a caller could not tell "the
// project has no tempo track" from "the walk never got started" -- which is exactly the distinction
// that decides whether the repair is `AddTrack|Tempo` or a fix to the traversal.
//
// A POINTER, NOT A REQUIRED ARGUMENT. Every existing caller passes six arguments and none of them is
// touched: passing `nullptr` (the default) keeps the old behaviour byte for byte, so this cannot
// change an operation that was already measured. The stage is filled in on EVERY exit path.
// THE DEFINITION MOVED TO `tempo_walk_stage.inc`, AND IT MOVED EARLIER, NOT AWAY.
//
// It lived here, and its only reader is `tempo_native.inc` -- component 15 in the generated include
// index while this file is component 30. That reader emits the FIELDS of the stage, so it needs the type
// COMPLETE; a forward declaration cannot serve it, and the build said so four different ways in eighteen
// errors (C2065 undeclared identifier, C2660 "does not take 7 arguments" for a declaration the compiler
// had to drop, C2027 use of undefined type, C2039 not a member). The type now lives in a component that
// the index places BEFORE every user, and this file includes it so that compiling this file ALONE still
// works -- which is the same reason `domain_scan.inc` re-includes `crud_bridge.inc` under the guard.
#ifndef CODEX_BRIDGE_WHOLE
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include "tempo_walk_stage.inc"
#endif
// NO DEFAULT ARGUMENT HERE, AND THAT IS NOT A STYLE CHOICE. A default argument is ill-formed on a
// function DEFINITION when the same function is already declared in the translation unit -- which it
// is: `tempo_native.inc` (component 15) forward-declares this function and must, because this file is
// component 30. So the default lives on the DECLARATION and is omitted here.
//
// AND `TempoWalkStage* outStage` HAS NO DEFAULT ON THIS LINE EITHER, so the file compiles standalone
// only if a caller passes it. `tempo_native.inc` is the only caller that wants the stage, and it is
// also the file that carries the declaration, so nothing is lost -- while a default repeated on both
// sides would be a hard error in the whole-bridge build. `_tr_check_forward_decl.py` compares the two
// lists token by token and fails on a default that appears on both.
static BridgeUnknown* objectProbeFindTempoInterface(BridgeUnknown* project,
                                                    const unsigned char* moduleBase,
                                                    size_t* outInterfaceVtableRva,
                                                    float* outSecondsPerBeat,
                                                    size_t* outSpbOffset,
                                                    int* outMatches,
                                                    TempoWalkStage* outStage){
    using Iterator=BridgeUnknown*(*)(void*);
    using End=bool(*)(void*);
    using Next=BridgeUnknown*(*)(void*);
    *outInterfaceVtableRva=0;*outSecondsPerBeat=0;*outSpbOffset=0;*outMatches=0;
    if(outStage)memset(bridgeTrivialBytes(outStage),0,sizeof(*outStage));
    unsigned char iid[16]={0};
    if(!readableNative(moduleBase+objectProbeTempoIidRva,sizeof(iid))){
        if(outStage)outStage->stoppedAt="tempo_iid_not_readable_at_its_pinned_rva";
        return nullptr;
    }
    if(outStage)outStage->idReadable=1;
    memcpy(iid,moduleBase+objectProbeTempoIidRva,sizeof(iid));
    BridgeUnknown* root=nullptr;
    if(project->query(genericEventID,reinterpret_cast<void**>(&root))!=OK||!root){
        if(outStage)outStage->stoppedAt="project_query_for_the_generic_event_root_did_not_answer";
        return nullptr;
    }
    if(outStage)outStage->rootQueryOk=1;
    BridgeUnknown* iterator=slot<Iterator>(root,28)(root);
    if(!iterator){
        root->release();
        if(outStage)outStage->stoppedAt="the_root_returned_no_element_iterator";
        return nullptr;
    }
    if(outStage)outStage->iteratorOk=1;
    BridgeUnknown* found=nullptr;
    int visited=0;
    // The walk does NOT stop at the first match: a caller that mutates must know whether the target
    // is UNIQUE, and a search that returns on the first hit cannot tell one match from five. The
    // count is reported and the mutation refuses on anything but one.
    while(visited<128&&!slot<End>(iterator,4)(iterator)){
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
        if(!child)break;
        ++visited;
        BridgeUnknown* elementRoot=nullptr;
        if(child->query(genericEventID,reinterpret_cast<void**>(&elementRoot))==OK&&elementRoot){
            if(outStage)++outStage->rootsAnsweringEventId;
            BridgeUnknown* elementIterator=slot<Iterator>(elementRoot,28)(elementRoot);
            if(elementIterator){
                if(outStage)++outStage->elementIteratorsOk;
                int elementIndex=0;
                while(elementIndex<32&&!slot<End>(elementIterator,4)(elementIterator)){
                    BridgeUnknown* element=slot<Next>(elementIterator,3)(elementIterator);
                    if(!element)break;
                    ++elementIndex;
                    if(outStage)++outStage->elementsVisited;
                    BridgeUnknown* hit=nullptr;
                    if(element->query(iid,reinterpret_cast<void**>(&hit))!=OK||!hit)continue;
                    if(outStage)++outStage->elementsAnsweringTempoIid;
                    // IDENTITY IS THE VTABLE, NOT A PLAUSIBLE VALUE.
                    //
                    // The previous version accepted any object whose +8 looked like a seconds-per-beat
                    // in 0.001..10. That range test silently excluded tempos below 6 BPM, and the
                    // write test then reported `tempo_interface_not_found` while the project sat at
                    // 1 BPM (spb 60) -- an instrument failing in the direction that reads as a host
                    // refusal, which is the failure this repository keeps paying for. The vtable RVA
                    // decides instead:
                    //   0x60fa348  the tempo INTERFACE, whose +8 IS the seconds-per-beat
                    //   0x60f9ea0  the tempo OBJECT itself, whose +0x40 is that interface
                    // and in both cases the seconds-per-beat lives at `hit + offset + 8`.
                    size_t vtableRva=0;
                    void* vtable=nullptr;
                    if(nativePointerAt(hit,0,&vtable)&&vtable){
                        auto tableBytes=reinterpret_cast<unsigned char*>(vtable);
                        if(tableBytes>=moduleBase&&(size_t)(tableBytes-moduleBase)<0x8000000)
                            vtableRva=(size_t)(tableBytes-moduleBase);
                    }
                    size_t interfaceOffset=0,interfaceVtableRva=0;
                    bool ok=false;
                    if(vtableRva==objectProbeTempoInterfaceVtableRva){
                        interfaceOffset=0;interfaceVtableRva=vtableRva;ok=true;
                    }else if(vtableRva==objectProbeTempoObjectVtableRva){
                        interfaceOffset=0x40;
                        void* inner=nullptr;
                        if(nativePointerAt(hit,interfaceOffset,&inner)&&inner){
                            auto innerBytes=reinterpret_cast<unsigned char*>(inner);
                            if(innerBytes>=moduleBase&&(size_t)(innerBytes-moduleBase)<0x8000000){
                                interfaceVtableRva=(size_t)(innerBytes-moduleBase);
                                ok=true;
                            }
                        }
                    }
                    float spb=0;
                    if(ok){
                        auto p=reinterpret_cast<unsigned char*>(hit)+interfaceOffset+8;
                        if(!readableNative(p,sizeof(spb)))ok=false;
                        else memcpy(&spb,p,sizeof(spb));
                    }
                    if(ok){
                        ++*outMatches;
                        if(found)hit->release();
                        else{
                            *outInterfaceVtableRva=interfaceVtableRva;
                            *outSecondsPerBeat=spb;
                            *outSpbOffset=interfaceOffset+8;
                            found=hit;
                        }
                    }else{
                        if(outStage)++outStage->vtableRejected;
                        hit->release();
                    }
                }
                elementIterator->release();
            }
            elementRoot->release();
        }
    }
    iterator->release();
    root->release();
    if(outStage){
        outStage->rootEntriesVisited=visited;
        // THE NAME FOR "THE WALK RAN AND FOUND NOTHING", which is the ONLY stage among the four that
        // makes `matches:0` a statement about the PROJECT rather than about the traversal. Every
        // other `stoppedAt` above means the answer is unknown, not negative.
        if(visited>=128)outStage->stoppedAt="the_root_iterator_hit_its_128_entry_cap_not_exhausted";
        else if(!visited)outStage->stoppedAt="the_root_iterator_was_empty_on_its_first_test";
        else outStage->stoppedAt="the_walk_completed_and_no_element_answered_the_tempo_iid";
    }
    return found;
}

// One node: its name, its vtable RVA, whether that RVA is a pinned tempo-track vtable, and -- ONLY
// WHEN THE CALLER SAYS SO -- which candidate names resolve on it.
//
// WHY `askNames` EXISTS, and it is a correction paid for with a wedged host. The first version of
// this file called `parameter()` on EVERY node of the walk. On a channel that is safe: the nodes are
// scope nodes the host itself hands out as parameters. On a transport object it is not, and the
// mailbox stopped answering -- the host stayed alive and `Responding=True`, and the bridge logged
// `bridge.busy_stale_recovered`, which is this repository's own 10-second stale-busy self-heal
// firing. `parameter()` is a VIRTUAL CALL (slot 8), and the rule this repository already learned
// from two crashed tempo probes is that the hazard is the object you hand to a call, not the call.
//
// So names are asked of the ROOT only, whose identity the caller has already established:
// `checkedNativeTransport` re-derives the transport from a module-relative pointer AND compares
// three vtable RVAs against the pinned build before returning, and `currentProjectOwned` comes from
// the broker's project-context service and is addRef'd. Children are walked STRUCTURALLY -- slot 10
// child count, slot 11 child by index, slot 3 node name, plus one pointer read for the vtable --
// which is exactly the read-only set `instrument_slot_locator.inc` used without incident.
static void objectProbeNode(FILE* f,void* node,int* budget,const char (*candidates)[OBJECT_PROBE_NAME_CAP+1],
                            int candidateCount,int* tempoNodes,bool askNames){
    using Count=int32_t(*)(void*);using Name=const char*(*)(void*);using Display=bool(*)(void*,wchar_t*,int32_t*);
    using Get=float(*)(void*);
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    fprintf(f,"{\"name\":");emitScopeName(f,slot<Name>(node,3)(node));
    size_t rva=0;bool readable=false;
    void* vtable=nullptr;
    if(nativePointerAt(node,0,&vtable)&&vtable){
        rva=(size_t)(reinterpret_cast<unsigned char*>(vtable)-host);
        // `readableNative(base, bytes)` -- the vtable must be readable for its FIRST THREE words,
        // which is exactly how `inspect_tempo` validates the project vtable. `nativePointerAt` takes
        // (base, offset, out) and is a read, not a call, so this cannot fault on a wrong object.
        readable=readableNative(vtable,3*sizeof(void*));
    }
    fprintf(f,",\"vtable_rva\":");if(readable)fprintf(f,"\"%zx\"",rva);else fputs("null",f);
    bool isTempo=readable&&(rva==objectProbeTempoObjectVtableRva||
                            rva==objectProbeTempoInterfaceVtableRva);
    fprintf(f,",\"is_tempo_track_node\":%s",isTempo?"true":"false");
    if(isTempo)++*tempoNodes;
    // The seconds-per-beat float, read as a FIELD rather than through the lookup that froze the host
    // (0x315d4e0 is a locking lookup, not a getter -- inspect_tempo_value's own disabled-state note
    // records that measurement). The offset and the 60.0 conversion constant are echoed so a layout
    // change is visible as a number.
    if(isTempo&&readableNative(node,objectProbeTempoEventSpbOffset+sizeof(float))){
        unsigned int bits=0;
        memcpy(&bits,reinterpret_cast<unsigned char*>(node)+objectProbeTempoEventSpbOffset,sizeof(bits));
        float spb=0;memcpy(&spb,&bits,sizeof(spb));
        fprintf(f,",\"spb_bits\":\"%x\"",bits);
        if(_finite(spb)&&spb>0)fprintf(f,",\"beats_per_minute\":%.9g",60.0/(double)spb);
        else fputs(",\"beats_per_minute\":null",f);
    }
    fputs(",\"resolved\":[",f);
    int emitted=0;
    if(askNames){
        for(int i=0;i<candidateCount&&*budget>0;++i){
            BridgeUnknown* p=parameter(node,candidates[i]);
            if(!p)continue;
            wchar_t display[256]={};int32_t capacity=256;
            slot<Display>(p,17)(p,display,&capacity);display[255]=0;
            float raw=slot<Get>(p,28)(p);
            char utf8[1024]={};
            WideCharToMultiByte(CP_UTF8,0,display,-1,utf8,1024,nullptr,nullptr);
            p->release();
            if(emitted++)fputc(',',f);
            fputs("{\"key\":",f);emitScopeName(f,candidates[i]);
            fputs(",\"display\":",f);emitUtf8(f,utf8);
            if(_finite(raw))fprintf(f,",\"raw\":%.9g",(double)raw);
            fputc('}',f);
            *budget-=96;
        }
    }
    fputs("]}",f);
    // `names_asked` is emitted AFTER the array closes so the array itself is always a bare list and
    // the field ordering can never produce a stray bracket. The reason is stated rather than left
    // implicit: a reader who sees `"resolved":[]` on a child node must be able to tell "asked and
    // nothing resolved" from "not asked", and those are different answers about the host.
    if(!askNames)fputs(",\"names_asked\":false",f);
    else fputs(",\"names_asked\":true",f);
    *budget-=64;
}

// Walk `node` to `depth`. ONLY THE ROOT IS ASKED FOR NAMES.
//
// SLOT 11 WEDGES THE TRANSPORT OBJECT, and this is measured rather than defensive. The ladder was
// walked one call at a time, with a stage line written before each stage:
//
//     depth=0  -> slot 3 (name) and slot 10 (child count)  -> ANSWERED, name '', child_count 0
//     depth=1  -> additionally slot 11 (child by index)    -> HUNG, last stage `walk_begin`
//
// `walk_begin` is written BEFORE the walk and `walk_end` after it, so the hang is inside the walk,
// and slot 11 is the only call it adds. Those three slots are proven on MIXER CHANNEL nodes; a
// transport API object (`main + 0x270`) is not one, and this repository's rule is that the hazard is
// the object handed to a call rather than the call itself. So `mayWalk` is false for the transport
// and the depth the caller asked for cannot re-enable it -- a caller-supplied number must never be
// able to reach a call that has already been measured to hang the host.
static void objectProbeWalk(FILE* f,void* node,int depth,int* budget,
                            const char (*candidates)[OBJECT_PROBE_NAME_CAP+1],int candidateCount,
                            int* tempoNodes,bool isRoot,bool mayWalk){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);
    if(!node||depth<0||*budget<=0)return;
    objectProbeNode(f,node,budget,candidates,candidateCount,tempoNodes,isRoot);
    if(depth==0||!mayWalk)return;
    int children=slot<Count>(node,10)(node);
    if(children<0||children>512)children=0;
    fputs(",\"children\":[",f);
    int emitted=0;
    for(int i=0;i<children&&*budget>0;++i){
        void* child=slot<Child>(node,11)(node,i);if(!child)continue;
        if(emitted++)fputc(',',f);
        objectProbeWalk(f,child,depth-1,budget,candidates,candidateCount,tempoNodes,false,mayWalk);
    }
    fputc(']',f);
    fprintf(f,",\"children_capped\":%d",children-emitted);
}

static void inspectObjectParameters(FILE* f,const char* op){
    // STAGE LOGGING, and it exists because this operation wedged the mailbox twice while every
    // hypothesis about WHY was wrong. The first version called `parameter()` on every node; removing
    // that changed nothing. The second asked only the root; still nothing. Bisection then showed the
    // BARE form hangs -- no candidates, depth 0 -- so neither hypothesis was ever the cause, and two
    // deploys were spent on guesses.
    //
    // A hang cannot be debugged by reading the code that would have run. So each stage writes a line
    // to the bridge log BEFORE it does anything, and the last line in the log names the stage that
    // hung. `bridge.stage` is a new event name; nothing else consumes it.
    auto stage=[&](const char* name){
        FILE* log=nullptr;
        wchar_t path[1024];swprintf_s(path,L"%lsservice-multi-bridge.jsonl",bridgeDir);
        _wfopen_s(&log,path,L"ab");
        if(!log)return;
        fprintf(log,"{\"pid\":%lu,\"thread\":%lu,\"process\":\"Cubase15.exe\",\"event\":"
                    "\"bridge.stage\",\"result\":0,\"iid\":\"inspect_object_parameters:%s\","
                    "\"caller_host_rva\":\"0x0\"}\n",
                (unsigned long)GetCurrentProcessId(),(unsigned long)GetCurrentThreadId(),name);
        fflush(log);_commit(_fileno(log));fclose(log);
    };
    stage("enter");
    static char candidates[OBJECT_PROBE_CANDIDATE_CAP][OBJECT_PROBE_NAME_CAP+1];
    int candidateCount=objectProbeCandidates(op,candidates);
    int depth=objectProbeDepth(op);
    stage("parsed");
    // ---------------------------------------------------------------------------------------
    // PROBE=GLOBALS: read the module's own pinned singletons, making ZERO virtual calls.
    //
    // Answers BEFORE any target is resolved, because its subject is the image's data rather than a
    // project object -- so it works with no project open, and it cannot hang: every step is a pointer
    // read through `readableNative`, and no call is made at all.
    //
    // WHY THE SINGLETON IS WORTH READING. The one tempo route left open by the static work is the
    // global at RVA 0x76860c8, which the four thunks 0x3968ec0/0x3968ef0/0x3968f20/0x3968f50 load
    // before tail-jumping to slots +0x18/+0x20/+0x28/+0x30 of a RUNTIME singleton -- a route needing
    // no object-graph walk, which is what crashed the host twice. Two things were never established
    // and both are pure pointer arithmetic to establish: whether that singleton EXISTS at run time,
    // and what class it is. Its vtable slots are reported so the second question is answered OFFLINE
    // against known RVAs, without another deployment.
    //
    // `transport_singleton` is included as the control: `checkedNativeTransport` re-derives the
    // transport from exactly this global and compares three vtable RVAs before returning, so if this
    // row does not report the transport vtables, the reader is wrong rather than the host.
    if(strstr(op,"probe=globals")!=nullptr){
        auto moduleBase=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        static const size_t globalSlotOffsets[]={0x00,0x08,0x10,0x18,0x20,0x28,0x30,0x38,0x40,0x48,
                                                 0x50,0x58,0x60,0x68,0x70,0x78,0xc0,0xc8,0xd0,0xd8,
                                                 0x158,0x160,0x168,0x170};
        struct ObjectProbeGlobal{const char* name;size_t rva;const char* note;};
        static const ObjectProbeGlobal globals[]={
            {"transport_singleton",0x7660ed0,
             "the transport object; ctor 3400390 stores it and checkedNativeTransport re-derives it"},
            {"tempo_service_singleton",0x76860c8,
             "the global the four thunks 0x3968ec0/ef0/f20/f50 load before tail-jumping to +0x18/+0x20/+0x28/+0x30"},
        };
        stage("globals_begin");
        fprintf(f,"\"ok\":true,\"read_only\":true,\"probe\":\"globals\",\"virtual_calls\":0,"
                  "\"method\":\"pointer reads only\",\"globals\":[");
        for(size_t g=0;g<sizeof(globals)/sizeof(globals[0]);++g){
            if(g)fputc(',',f);
            fprintf(f,"{\"name\":\"%s\",\"global_rva\":\"%zx\",\"note\":\"%s\",",
                    globals[g].name,globals[g].rva,globals[g].note);
            void* value=nullptr;
            const bool haveValue=nativePointerAt(moduleBase+globals[g].rva,0,&value);
            fprintf(f,"\"global_readable\":%s,\"value\":",haveValue?"true":"false");
            if(!haveValue||!value){
                fputs("null}",f);
                continue;
            }
            // A GLOBAL HOLDS A HEAP POINTER, AND THE HEAP IS BELOW THE IMAGE BASE. Measured on this
            // build: the transport singleton is 0x6699c7f0 and the tempo singleton is 0x476b5d90,
            // while the module base is 0x140000000. Computing `value - moduleBase` and range-checking
            // THAT underflows to ~2^64 for both, so the first version of this probe rejected two
            // perfectly good pointers and reported `vtable_rva: null` -- i.e. "the singleton does not
            // exist", which was false. The OBJECT is therefore classified by its own value; only the
            // VTABLE has to lie inside the module, because that is where a vtable is.
            fprintf(f,"\"0x%llx\"",(unsigned long long)reinterpret_cast<uintptr_t>(value));
            auto valueBytes=reinterpret_cast<unsigned char*>(value);
            const bool valueInModule=valueBytes>=moduleBase&&(size_t)(valueBytes-moduleBase)<0x8000000;
            fprintf(f,",\"value_in_module\":%s",valueInModule?"true":"false");
            void* vtable=nullptr;
            if(!nativePointerAt(value,0,&vtable)||!vtable){
                fputs(",\"vtable_rva\":null,\"vtable_readable\":false}",f);
                continue;
            }
            auto vtableBytes=reinterpret_cast<unsigned char*>(vtable);
            if(vtableBytes<moduleBase||(size_t)(vtableBytes-moduleBase)>=0x8000000){
                fprintf(f,",\"vtable_rva\":null,\"vtable_pointer\":\"0x%llx\"}",
                        (unsigned long long)reinterpret_cast<uintptr_t>(vtable));
                continue;
            }
            const size_t vtableRva=(size_t)(vtableBytes-moduleBase);
            fprintf(f,",\"vtable_rva\":\"%zx\",\"vtable_slots\":{",vtableRva);
            int emitted=0;
            for(size_t s=0;s<sizeof(globalSlotOffsets)/sizeof(globalSlotOffsets[0]);++s){
                void* entry=nullptr;
                if(!nativePointerAt(vtable,globalSlotOffsets[s],&entry)||!entry)continue;
                const size_t entryRva=(size_t)(reinterpret_cast<unsigned char*>(entry)-moduleBase);
                if(entryRva>=0x8000000)continue;
                if(emitted++)fputc(',',f);
                fprintf(f,"\"%zx\":\"%zx\"",globalSlotOffsets[s],entryRva);
            }
            fputs("}}",f);
        }
        fprintf(f,"],\"output_budget_remaining\":%d}",OBJECT_PROBE_BUDGET);
        stage("globals_reply_written");
        stage("done");
        return;
    }
    const char* kind=nullptr;const char* error=nullptr;
    void* target=objectProbeTarget(op,&kind,&error);
    if(!target){controlError(f,error?error:"object_target_unavailable");return;}
    stage(kind&&!strcmp(kind,"transport")?"target_transport_resolved":"target_project_resolved");
    // SMOKE MODE: with `probe=static` the reply is produced from POINTER READS ONLY -- no virtual
    // call of any kind is made on the target. If this answers, the target is obtainable and the hang
    // is in a call; if it does not, the fault is in OBTAINING the object, which is the rule this
    // repository already learned from two crashed tempo probes.
    bool staticOnly=strstr(op,"probe=static")!=nullptr;
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    void* rootVtable=nullptr;size_t rootRva=0;bool rootReadable=false;
    if(nativePointerAt(target,0,&rootVtable)&&rootVtable){
        rootRva=(size_t)(reinterpret_cast<unsigned char*>(rootVtable)-host);
        rootReadable=readableNative(rootVtable,3*sizeof(void*));
    }
    stage("root_vtable_read");
    // ---------------------------------------------------------------------------------------
    // PROBE=SCAN: locate the tempo object by POINTER IDENTITY, making ZERO virtual calls.
    //
    // WHY THIS IS THE RIGHT MEASUREMENT. The absolute-tempo blocker was never "which call writes
    // tempo" -- the host answers that itself. Two neighbouring functions in the image do it:
    //
    //   0x31916a0  writer: SET_FLOAT(container,"BPM", 60.0f/this[0x48])      <- 0x1d220b0
    //   0x3191730  reader: GET_FLOAT(container,"BPM",&this[0x48]); this[0x48] = 60.0f/that
    //                      falling back to GET_FLOAT(container,"TempoSPB",&this[0x48]),
    //                      and defaulting to 0x3f000000 (0.5f) = 120 BPM
    //
    // Both read as "seconds per beat is a float at +0x48 of the object", which independently
    // confirms the pinned `objectProbeTempoEventSpbOffset=0x48`. NEITHER IS CALLED BY ANY DIRECT
    // `call rel32` in the whole image -- measured, 0 hits -- so they are VIRTUAL methods, and their
    // addresses appear as DATA at exactly two consecutive slots, RVA 0x60f9f40 and 0x60f9f48.
    //
    // That is what makes this scan possible and precise: the tempo object is identified not by a
    // hand-pinned vtable RVA (which has been wrong before) but by CONTAINMENT -- a candidate's
    // vtable contains the writer's own address. Equality against a pin is only ever as good as the
    // pin; containment is the binary's own answer.
    //
    // WHY IT IS SAFE. No call is made on any object. Every step is a guarded pointer read through
    // `readableNative`, so a wrong offset costs a skipped candidate rather than a fault; and the
    // transport span is 0x3118 bytes because `checkedNativeTransport` has ALREADY asserted
    // `readableNative(main,0x3118)` before handing the object over. This is the opposite of the two
    // object-graph walks that crashed the host, where the hazard was calling on unknown objects.
    if(strstr(op,"probe=scan")!=nullptr){
        auto moduleBase=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        // The two measured virtual methods, and the pinned tempo-track vtables kept as a secondary
        // flag so a hit that satisfies either test is visible as such.
        const size_t writerRva=0x31916a0,readerRva=0x3191730;
        const bool scanTransport=kind&&!strcmp(kind,"transport");
        unsigned char* scanBase=reinterpret_cast<unsigned char*>(target);
        size_t scanSpan=OBJECT_PROBE_PROJECT_SCAN_SPAN;
        if(scanTransport){scanBase-=0x270;scanSpan=0x3118;}
        struct ObjectProbeScanHit{size_t offset;uintptr_t target;size_t vtableRva;bool pinned;};
        static ObjectProbeScanHit scanHits[OBJECT_PROBE_SCAN_HIT_CAP];
        int scanHitCount=0;
        size_t scanCovered=0;
        for(size_t offset=0;offset+sizeof(void*)<=scanSpan&&scanHitCount<OBJECT_PROBE_SCAN_HIT_CAP;
            offset+=sizeof(void*)){
            scanCovered=offset+sizeof(void*);
            void* value=nullptr;
            if(!nativePointerAt(scanBase,offset,&value)||!value)continue;
            // THE OBJECT IS CLASSIFIED BY ITS OWN VALUE, NOT BY `value - moduleBase`. The first
            // version of this scan filtered on `value - moduleBase >= 0x8000000` and therefore threw
            // away EVERY heap object, because the heap sits below the image base -- measured on this
            // build, the transport singleton is 0x6699c7f0 against a module base of 0x140000000. The
            // tempo object is a heap object, so that filter removed precisely the set being searched
            // for, and the run still reported a confident `tempo_objects_found: 0`. Only the VTABLE
            // must be inside the module; a target whose vtable is elsewhere is kept and reported with
            // a null vtable so it is visible rather than silently dropped.
            const uintptr_t raw=reinterpret_cast<uintptr_t>(value);
            if(raw<0x10000||raw>0x7fffffffffffULL)continue;   // not a user-space pointer
            size_t vtableRva=0;
            void* vtable=nullptr;
            if(nativePointerAt(value,0,&vtable)&&vtable){
                auto tableBytes=reinterpret_cast<unsigned char*>(vtable);
                if(tableBytes>=moduleBase&&(size_t)(tableBytes-moduleBase)<0x8000000)
                    vtableRva=(size_t)(tableBytes-moduleBase);
            }
            ObjectProbeScanHit& hit=scanHits[scanHitCount++];
            hit.offset=offset;hit.target=raw;hit.vtableRva=vtableRva;
            hit.pinned=bool(vtableRva)&&(vtableRva==objectProbeTempoTrackVtableACandidate||
                                         vtableRva==objectProbeTempoTrackVtableBCandidate);
        }
        stage("scan_collected");
        // Deduplicate vtables, then ask ONCE per vtable whether it contains the writer and the
        // reader. Asking per hit would repeat the same 320-slot walk for every field of the same
        // object, which is the difference between ~10k and ~70k guarded reads.
        static size_t scanVtables[OBJECT_PROBE_SCAN_VTABLE_CAP];
        static int scanWriterSlot[OBJECT_PROBE_SCAN_VTABLE_CAP];
        static int scanReaderSlot[OBJECT_PROBE_SCAN_VTABLE_CAP];
        int scanVtableCount=0,scanTempoClassCount=0;
        for(int i=0;i<scanHitCount;++i){
            const size_t rva=scanHits[i].vtableRva;
            // A null vtable RVA means the target's vtable is not inside the module. Such a hit is
            // KEPT in `hits` but is not a class candidate, so it must not enter the dedup table --
            // otherwise the first such hit would occupy a slot and its 320-slot walk would read from
            // the module base itself, which is meaningless.
            if(!rva)continue;
            bool already=false;
            for(int s=0;s<scanVtableCount;++s)if(scanVtables[s]==rva){already=true;break;}
            if(already)continue;
            if(scanVtableCount>=OBJECT_PROBE_SCAN_VTABLE_CAP)break;
            const int index=scanVtableCount++;
            scanVtables[index]=rva;scanWriterSlot[index]=-1;scanReaderSlot[index]=-1;
            for(int slotIndex=0;slotIndex<OBJECT_PROBE_SCAN_CONTAIN_DEPTH;++slotIndex){
                void* entry=nullptr;
                if(!nativePointerAt(moduleBase+rva,(size_t)slotIndex*sizeof(void*),&entry)||!entry)
                    break;   // end of this table: the run of code pointers stopped
                const size_t entryRva=(size_t)(reinterpret_cast<unsigned char*>(entry)-moduleBase);
                if(entryRva==writerRva)scanWriterSlot[index]=slotIndex;
                if(entryRva==readerRva)scanReaderSlot[index]=slotIndex;
            }
            if(scanWriterSlot[index]>=0)++scanTempoClassCount;
        }
        stage("scan_vtables_classified");
        fprintf(f,"\"ok\":true,\"read_only\":true,\"probe\":\"scan\",\"target\":\"%s\","
                  "\"span\":%d,\"scanned_bytes\":%d,\"span_fully_covered\":%s,\"stride\":8,"
                  "\"virtual_calls\":0,"
                  "\"writer_rva\":\"%zx\",\"reader_rva\":\"%zx\",\"contain_depth\":%d,"
                  "\"method\":\"a candidate's vtable is interrogated for the host's own tempo "
                  "writer/reader addresses; the tempo object is the one whose vtable CONTAINS them, "
                  "which is the binary's answer rather than a hand-pinned constant\","
                  "\"hit_cap\":%d,\"hits\":[",
                scanTransport?"transport":"project",(int)scanSpan,(int)scanCovered,
                scanCovered>=scanSpan?"true":"false",
                writerRva,readerRva,
                OBJECT_PROBE_SCAN_CONTAIN_DEPTH,OBJECT_PROBE_SCAN_HIT_CAP);
        int tempoObjects=0;
        for(int i=0;i<scanHitCount;++i){
            const ObjectProbeScanHit& hit=scanHits[i];
            int vtableIndex=-1;
            for(int s=0;s<scanVtableCount;++s)if(scanVtables[s]==hit.vtableRva){vtableIndex=s;break;}
            const bool isTempo=vtableIndex>=0&&scanWriterSlot[vtableIndex]>=0;
            if(isTempo)++tempoObjects;
            if(i)fputc(',',f);
            fprintf(f,"{\"offset\":\"%zx\",\"target\":\"0x%llx\",\"tempo_object\":%s,"
                      "\"pinned_tempo_vtable\":%s",
                    hit.offset,(unsigned long long)hit.target,isTempo?"true":"false",
                    hit.pinned?"true":"false");
            fputs(",\"vtable_rva\":",f);
            if(hit.vtableRva)fprintf(f,"\"%zx\"",hit.vtableRva);else fputs("null",f);
            if(vtableIndex>=0){
                fprintf(f,",\"writer_slot\":%d,\"reader_slot\":%d",
                        scanWriterSlot[vtableIndex],scanReaderSlot[vtableIndex]);
            }
            if(isTempo){
                // The one field worth reading on a hit: seconds per beat at +0x48, the offset the
                // host's own reader and writer both use. Reported with its bit pattern so a wrong
                // offset is visible as a number instead of as a plausible-looking BPM.
                auto p=reinterpret_cast<unsigned char*>(hit.target)+
                       objectProbeTempoEventSpbOffset;
                if(readableNative(p,sizeof(float))){
                    float spb=0;memcpy(&spb,p,sizeof(spb));
                    fprintf(f,",\"spb\":%.9g",(double)spb);
                    if(_finite(spb)&&spb>0)fprintf(f,",\"beats_per_minute\":%.9g",60.0/(double)spb);
                    else fputs(",\"beats_per_minute\":null",f);
                }else fputs(",\"spb\":null",f);
            }
            fputc('}',f);
        }
        fputs("],\"vtables\":[",f);
        for(int i=0;i<scanVtableCount;++i){
            if(i)fputc(',',f);
            fprintf(f,"{\"rva\":\"%zx\",\"tempo_writer_slot\":%d,\"tempo_reader_slot\":%d,\"slots\":{",
                    scanVtables[i],scanWriterSlot[i],scanReaderSlot[i]);
            int emitted=0;
            for(int slotIndex=0;slotIndex<OBJECT_PROBE_SCAN_VTABLE_SLOTS;++slotIndex){
                void* entry=nullptr;
                if(!nativePointerAt(moduleBase+scanVtables[i],(size_t)slotIndex*sizeof(void*),&entry)||
                   !entry)break;
                const size_t entryRva=(size_t)(reinterpret_cast<unsigned char*>(entry)-moduleBase);
                if(entryRva>=0x8000000)break;
                if(emitted++)fputc(',',f);
                fprintf(f,"\"%x\":\"%zx\"",slotIndex*8,entryRva);
            }
            fputs("}}",f);
        }
        fprintf(f,"],\"pointer_count\":%d,\"tempo_objects_found\":%d,\"unique_vtables\":%d,"
                  "\"tempo_classes\":%d,\"output_budget_remaining\":%d}",
                scanHitCount,tempoObjects,scanVtableCount,scanTempoClassCount,OBJECT_PROBE_BUDGET);
        stage("scan_reply_written");
        // `currentProjectOwned()` hands back an owned reference; the transport is borrowed from the
        // module and must NOT be released. Releasing the wrong one is how a borrowed pointer becomes
        // a use-after-free, so the release is keyed on the target resolved above.
        if(!scanTransport)reinterpret_cast<BridgeUnknown*>(target)->release();
        stage("done");
        return;
    }
    // ---------------------------------------------------------------------------------------
    // PROBE=QI: ask the project for the interface the HOST'S OWN TEMPO CODE asks for.
    //
    // WHERE THIS COMES FROM, read out of the binary rather than guessed. The function at RVA
    // 0x3191850 -- the same region as the tempo reader/writer at 0x31916a0/0x3191730 -- does:
    //
    //     mov rax,[r9]                        ; the object's vtable
    //     lea r8,[rsp+0x78]                   ; out-parameter
    //     lea rdx,[rip+..] ; RVA=0x76860d8    ; <-- THE IID
    //     mov rcx,r9
    //     call qword ptr [rax]                ; slot 0 = QueryInterface
    //
    // So 0x76860d8 is an IID the tempo path queries for, and `query` is slot 0 of the very
    // `BridgeUnknown` shape this bridge already uses -- `struct BridgeUnknown {virtual Result
    // query(...)=0; virtual uint32_t addRef()=0; virtual uint32_t release()=0;}`. Slot 0 on the
    // PROJECT is not a new call at all: `inspect_project_objects`, `track_factory_create` and
    // `track_create_probe` all reach the project through `query` already.
    //
    // NOT OFFERED FOR THE TRANSPORT, deliberately. Slot 8 and slot 11 on the transport object are
    // measured to wedge the mailbox, so an UNMEASURED slot on the same object is not a small risk;
    // and nothing has identified slot 0 of the transport subinterface (vtable 616fb90) as
    // QueryInterface in the first place.
    //
    // A CONTROL RUNS IN THE SAME CALL. `genericEventID` is an IID proven operations already query
    // this project with, so it must resolve. If the control fails, the probe is broken and the
    // candidate result is not evidence -- the failure mode this repository keeps paying for, so it
    // is checked rather than assumed.
    if(strstr(op,"probe=qi")!=nullptr){
        auto moduleBase=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        if(kind&&!strcmp(kind,"transport")){
            fprintf(f,"\"ok\":false,\"error\":\"qi_not_offered_for_the_transport\","
                      "\"why\":\"nothing has identified slot 0 of the transport subinterface as "
                      "QueryInterface, while slots 8 and 11 of that same object are measured to "
                      "wedge the mailbox\"}");
            stage("qi_refused_transport");
            stage("done");
            return;
        }
        // TWO IIDs, and the difference between them is the whole point.
        //
        // `0x76860d8` is BSS: nothing is in the file there, the host writes it at startup, and it is
        // the IID the TEMPO REGION uses when it queries other objects (0x3191850, twice).
        //
        // `0x74edd68` is a STATIC 16-byte literal in .data, read straight out of the image as
        // `a4a14b74f481374bb0702929fb512527` = {744BA1A4-81F4-4B37-B070-2929FB512527}. It is the
        // IID that the TEMPO OBJECT ITSELF answers: slot 0 of the tempo object's vtable (0x60f9ea0,
        // function 0x319a4a0) compares its argument against exactly these two qwords and, on a match,
        // returns `this+0x40`:
        //
        //     0319a4b0: cmp r9,[0x74edd68]      ; IID qword 0
        //     0319a4c3: cmp [rdx+8],rax         ; IID qword 1, rax = [0x74edd70]
        //     0319a4d1: lea rax,[rbx+0x40]      ; on match -> this+0x40
        //
        // That offset is the corroboration that makes this more than a plausible guess: the tempo
        // SETTER at 0x3191850 writes `movss [r15+8], 60.0/bpm` while passing `lea rdx,[r15-0x40]` as
        // the object, so the interface pointer it is handed IS `object+0x40` and its `+8` is
        // `object+0x48` -- the seconds-per-beat float that the reader and writer at 0x3191730 and
        // 0x31916a0 both use. Three independent sites agree on base+0x48, and this QI is the way in.
        struct ObjectProbeIid{const char* name;size_t rva;};
        static const ObjectProbeIid iids[]={
            {"tempo_interface_static",objectProbeTempoIidRva},
            {"tempo_region_query_runtime",0x76860d8},
        };
        fprintf(f,"\"ok\":true,\"read_only\":true,\"probe\":\"qi\",\"target\":\"project\","
                  "\"tempo_object_vtable_rva\":\"%zx\",\"candidates\":[",
                (size_t)objectProbeTempoObjectVtableRva);
        for(size_t c=0;c<sizeof(iids)/sizeof(iids[0]);++c){
            if(c)fputc(',',f);
            unsigned char iid[16]={0};
            const bool iidReadable=readableNative(moduleBase+iids[c].rva,sizeof(iid));
            if(iidReadable)memcpy(iid,moduleBase+iids[c].rva,sizeof(iid));
            fprintf(f,"{\"name\":\"%s\",\"iid_rva\":\"%zx\",\"iid_readable\":%s,\"iid_hex\":\"",
                    iids[c].name,iids[c].rva,iidReadable?"true":"false");
            for(int i=0;i<16;++i)fprintf(f,"%02x",iid[i]);
            fputs("\"",f);
            if(!iidReadable){
                fputs(",\"query_result\":null,\"reason\":\"iid_unreadable\"}",f);
                continue;
            }
            BridgeUnknown* resolved=nullptr;
            const Result result=reinterpret_cast<BridgeUnknown*>(target)->query(
                iid,reinterpret_cast<void**>(&resolved));
            fprintf(f,",\"query_result\":%d,\"resolved\":%s",(int)result,resolved?"true":"false");
            if(!resolved){fputc('}',f);continue;}
            void* vtable=nullptr;size_t vtableRva=0;
            if(nativePointerAt(resolved,0,&vtable)&&vtable){
                auto tableBytes=reinterpret_cast<unsigned char*>(vtable);
                if(tableBytes>=moduleBase&&(size_t)(tableBytes-moduleBase)<0x8000000)
                    vtableRva=(size_t)(tableBytes-moduleBase);
            }
            fputs(",\"resolved_vtable_rva\":",f);
            if(vtableRva)fprintf(f,"\"%zx\"",vtableRva);else fputs("null",f);
            fprintf(f,",\"vtable_is_tempo_object\":%s",
                    vtableRva==0x60f9ea0?"true":"false");
            // Both candidate field positions are reported, so the answer says WHICH convention held
            // instead of assuming one: `resolved` is `object+0x40` when the QI above matched, so its
            // `+8` is the object's `+0x48`; if a future build returns the object itself, `+0x48` is
            // the one that carries the value. Reporting one and not the other would hide the case.
            for(int which=0;which<2;++which){
                const size_t delta=which?8:objectProbeTempoEventSpbOffset;
                float value=0;
                auto p=reinterpret_cast<unsigned char*>(resolved)+delta;
                if(!readableNative(p,sizeof(value)))continue;
                memcpy(&value,p,sizeof(value));
                fprintf(f,",\"%s\":%.9g",which?"field_+8":"field_+0x48",(double)value);
                if(_finite(value)&&value>0)
                    fprintf(f,",\"%s_as_bpm\":%.9g",which?"field_+8":"field_+0x48",
                            60.0/(double)value);
                else if(_finite(value)&&value>1.0)
                    // A value above 1 is far more plausible as a BPM than as seconds-per-beat, so it
                    // is decoded the other way round rather than reported as a nonsensical tempo.
                    fprintf(f,",\"%s_as_spb\":%.9g",which?"field_+8":"field_+0x48",
                            value>0?60.0/value:0.0);
            }
            // Does the object the QI returned sit inside a real tempo object? If the QI matched, the
            // tempo OBJECT begins 0x40 bytes earlier and carries the writer at vtable slot 20.
            int writerSlot=-1,readerSlot=-1;
            if(vtableRva){
                for(int slotIndex=0;slotIndex<OBJECT_PROBE_SCAN_CONTAIN_DEPTH;++slotIndex){
                    void* entry=nullptr;
                    if(!nativePointerAt(moduleBase+vtableRva,(size_t)slotIndex*sizeof(void*),&entry)||
                       !entry)break;
                    const size_t entryRva=(size_t)(reinterpret_cast<unsigned char*>(entry)-moduleBase);
                    if(entryRva==0x31916a0)writerSlot=slotIndex;
                    if(entryRva==0x3191730)readerSlot=slotIndex;
                }
            }
            fprintf(f,",\"writer_slot\":%d,\"reader_slot\":%d",writerSlot,readerSlot);
            resolved->release();
            fputc('}',f);
        }
        fputs("],",f);
        // -------------------------------------------------------------------------------------
        // THE SWEEP: do exactly what the HOST does to find the tempo object.
        //
        // `0x1fe4e80` walks a collection and asks EVERY element for the tempo IID:
        //
        //     01fe4e67: call [rax+0x18]      ; iterator slot 3 = next
        //     01fe4e79: mov r9,[rcx]         ; element's vtable, slot 0 = QueryInterface
        //     01fe4e80: lea rdx,[0x74edd68]  ; the tempo IID
        //     01fe4e8a: call r9              ; element->QI(tempo IID, &out)
        //     01fe4ee9: call [rax+0x20]      ; iterator slot 4 = end
        //
        // Those are slots 3 and 4 -- the SAME iterator interface `trackFactoryCensus` already drives
        // in `track_factory_create.inc`, so this reuses a walk that is proven on the live host rather
        // than inventing one. The elements are the project's top-level objects, obtained through
        // `genericEventID`, which is also already proven.
        //
        // The walk is read-only: `query` and the iterator are the only calls, and the child pointer
        // is BORROWED from the iterator, so it must not be released -- releasing it is how a borrowed
        // pointer becomes a double free. Only the objects QI returns are owned, and those are
        // released.
        fputs("\"children\":[",f);
        int childCount=0,childTempoCount=0,grandCount=0,grandTempoCount=0;
        // Bounds are reported, not just applied. A capped walk and an empty one produce the same
        // reply shape, so without these flags "the tempo object was not found" cannot be told apart
        // from "the walk stopped before reaching it" -- and a negative that is really an instrument
        // limit is the failure this repository has paid for most often.
        bool elementsCapped=false,childrenCapped=false;
        int walkFailures=0;
        struct ObjectProbeElementHit{int child;int element;size_t vtableRva;bool isTempo;
                                     bool have48,have8;float spb48,spb8;
                                     int matchedIid;size_t ifaceVtableRva;int setterSlot;
                                     int ifaceWriterSlot;int ifaceReaderSlot;
                                     bool haveLayout;float ev94,evA0;double evB0;
                                     int ev98,evA4,evA8,evD0;int evD4;};
        static ObjectProbeElementHit elementHits[192];
        int elementHitCount=0;
        // Declared at THIS level, not inside the walk below: the emission loop that needs the IID
        // names runs after the walk's block has closed, and a name scoped to the walk made the
        // report of which IID matched impossible to compile at all.
        int iidCount=0;
        {
            using Iterator=BridgeUnknown*(*)(void*);
            using End=bool(*)(void*);
            using Next=BridgeUnknown*(*)(void*);
            // Both IIDs are resolved ONCE, so a read failure cannot make one level ask a different
            // question from the other -- which would look like "that level has no tempo object".
            unsigned char iidBuf[2][16]={{0}};
            iidCount=0;
            for(size_t c=0;c<sizeof(iids)/sizeof(iids[0]);++c){
                if(!readableNative(moduleBase+iids[c].rva,sizeof(iidBuf[0])))continue;
                memcpy(iidBuf[iidCount++],moduleBase+iids[c].rva,sizeof(iidBuf[0]));
            }
            BridgeUnknown* root=nullptr;
            if(reinterpret_cast<BridgeUnknown*>(target)->query(
                   genericEventID,reinterpret_cast<void**>(&root))==OK&&root){
                BridgeUnknown* iterator=slot<Iterator>(root,28)(root);
                if(iterator){
                    while(childCount<128&&!slot<End>(iterator,4)(iterator)){
                        BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
                        if(!child){++walkFailures;break;}
                        if(childCount)fputc(',',f);
                        const int childIndex=childCount;
                        fprintf(f,"{\"index\":%d",childIndex);
                        ++childCount;
                        for(int c=0;c<iidCount;++c){
                            if(objectProbeEmitQi(f,iids[c].name,child,iidBuf[c],moduleBase))
                                ++childTempoCount;
                        }
                        // ---- LEVEL TWO: the child's OWN elements ---------------------------------
                        // This is where the tempo object lives. Creating the tempo track adds a
                        // top-level object named 閫熷害 (measured: the project went 6 -> 7 objects),
                        // and that track answers NO_INTERFACE for the tempo IID while its EVENT
                        // answers it. The host reaches events exactly this way -- 0x1fe4e80 walks a
                        // collection and QIs every element -- so this is that traversal, one level in,
                        // using the same iterator slots 3 and 4.
                        BridgeUnknown* elementRoot=nullptr;
                        if(child->query(genericEventID,reinterpret_cast<void**>(&elementRoot))==OK&&
                           elementRoot){
                            BridgeUnknown* elementIterator=slot<Iterator>(elementRoot,28)(elementRoot);
                            if(elementIterator){
                                int elementIndex=0;
                                while(elementIndex<32&&!slot<End>(elementIterator,4)(elementIterator)){
                                    BridgeUnknown* element=
                                        slot<Next>(elementIterator,3)(elementIterator);
                                    if(!element){++walkFailures;break;}
                                    ++elementIndex;++grandCount;
                                    for(int c=0;c<iidCount;++c){
                                        BridgeUnknown* hit=nullptr;
                                        if(element->query(iidBuf[c],
                                               reinterpret_cast<void**>(&hit))!=OK||!hit)continue;
                                        size_t vtableRva=0;
                                        void* vtable=nullptr;
                                        if(nativePointerAt(hit,0,&vtable)&&vtable){
                                            auto tableBytes=
                                                reinterpret_cast<unsigned char*>(vtable);
                                            if(tableBytes>=moduleBase&&
                                               (size_t)(tableBytes-moduleBase)<0x8000000)
                                                vtableRva=(size_t)(tableBytes-moduleBase);
                                        }
                                        const bool isTempo=vtableRva==objectProbeTempoObjectVtableRva;
                                        if(isTempo)++grandTempoCount;
                                        // Record the tempo-class hit in preference to any other, and
                                        // NAME the IID that produced it: without that, a hit says the
                                        // tempo object was found but not how to ask for it again, and
                                        // the write path needs exactly that.
                                        const bool alreadyTempo=
                                            elementHitCount>0&&elementHits[elementHitCount-1].isTempo;
                                        if(elementHitCount<192&&(isTempo||!alreadyTempo)){
                                            // A non-tempo hit never overwrites a tempo hit for the
                                            // same element, but a later tempo hit may replace an
                                            // earlier non-tempo one.
                                            if(alreadyTempo&&!isTempo){hit->release();continue;}
                                            ObjectProbeElementHit& row=
                                                elementHits[elementHitCount++];
                                            row.child=childIndex;row.element=elementIndex;
                                            row.vtableRva=vtableRva;row.isTempo=isTempo;
                                            row.matchedIid=c;
                                            row.have48=row.have8=false;row.spb48=0;row.spb8=0;
                                            row.ifaceVtableRva=0;
                                            row.setterSlot=row.ifaceWriterSlot=
                                                row.ifaceReaderSlot=-1;
                                            row.haveLayout=false;
                                            row.ev94=row.evA0=0;row.evB0=0;
                                            row.ev98=row.evA4=row.evA8=row.evD0=row.evD4=0;
                                            // THE OTHER TEMPO REPRESENTATION, read on THIS object.
                                            //
                                            // An independent reverse-engineering pass found a tempo
                                            // object whose float32 BPM lives at +0x94, whose attribute
                                            // key is "Tempo", and whose setter resets an event list at
                                            // +0x58 and dirty bits at +0xd0/+0xd4 -- and warns that
                                            // writing one field alone leaves that object inconsistent.
                                            //
                                            // This bridge's object uses a DIFFERENT key ("BPM"), a
                                            // different unit (seconds per beat) and a different offset
                                            // (+0x48), which says they are different classes. That is a
                                            // reading of two documents, not a measurement, so the other
                                            // layout is read HERE: if +0x94 on this object also holds the
                                            // tempo, then writing only +0x48 would leave two fields
                                            // disagreeing, and that is a correctness defect rather than
                                            // a reconciliation detail.
                                            {
                                                // The QI result is either the tempo OBJECT (vtable
                                                // 0x60f9ea0, which is its own base) or the INTERFACE
                                                // (vtable 0x60fa348, which is object+0x40). The layout
                                                // offsets below are the OBJECT's, so the base is
                                                // derived from which of the two this hit is.
                                                auto objectBase=reinterpret_cast<unsigned char*>(hit)-
                                                    (vtableRva==objectProbeTempoObjectVtableRva?0:0x40);
                                                float f32=0;int32_t i32=0;double f64=0;
                                                auto at=[&](size_t delta,void* out,size_t size){
                                                    return readableNative(objectBase+delta,size)&&
                                                           (memcpy(out,objectBase+delta,size),true);
                                                };
                                                bool ok=true;
                                                ok=ok&&at(0x94,&f32,sizeof(f32));
                                                row.ev94=f32;
                                                ok=ok&&at(0xa0,&f32,sizeof(f32));
                                                row.evA0=f32;
                                                ok=ok&&at(0x98,&i32,sizeof(i32));
                                                row.ev98=i32;
                                                ok=ok&&at(0xa4,&i32,sizeof(i32));
                                                row.evA4=i32;
                                                ok=ok&&at(0xa8,&i32,sizeof(i32));
                                                row.evA8=i32;
                                                ok=ok&&at(0xd0,&i32,sizeof(i32));
                                                row.evD0=i32;
                                                ok=ok&&at(0xb0,&f64,sizeof(f64));
                                                row.evB0=f64;
                                                unsigned char u8=0;
                                                ok=ok&&at(0xd4,&u8,sizeof(u8));
                                                row.evD4=(int)u8;
                                                row.haveLayout=ok;
                                            }
                                            float v48=0,v8=0;
                                            auto p48=reinterpret_cast<unsigned char*>(hit)+
                                                     objectProbeTempoEventSpbOffset;
                                            if(readableNative(p48,sizeof(v48))){
                                                memcpy(&v48,p48,sizeof(v48));
                                                row.have48=true;row.spb48=v48;
                                            }
                                            auto p8=reinterpret_cast<unsigned char*>(hit)+8;
                                            if(readableNative(p8,sizeof(v8))){
                                                memcpy(&v8,p8,sizeof(v8));
                                                row.have8=true;row.spb8=v8;
                                            }
                                            // The TEMPO INTERFACE lives at object+0x40 -- that is what
                                            // the QI at 0x319a4a0 returns and what the setter at
                                            // 0x3191850 is handed. Its vtable is therefore the table
                                            // that holds the setter, and finding the setter's index
                                            // here is what turns "we can read tempo" into "we can write
                                            // it", using the address the binary itself stores at
                                            // 0x60fa368 rather than a guessed slot number.
                                            void* ifaceVtable=nullptr;
                                            if(nativePointerAt(hit,(size_t)0x40,&ifaceVtable)&&
                                               ifaceVtable){
                                                auto ifaceBytes=
                                                    reinterpret_cast<unsigned char*>(ifaceVtable);
                                                if(ifaceBytes>=moduleBase&&
                                                   (size_t)(ifaceBytes-moduleBase)<0x8000000){
                                                    row.ifaceVtableRva=
                                                        (size_t)(ifaceBytes-moduleBase);
                                                    auto ifaceBase=const_cast<unsigned char*>(
                                                        moduleBase)+row.ifaceVtableRva;
                                                    for(int s=0;
                                                        s<OBJECT_PROBE_SCAN_CONTAIN_DEPTH;++s){
                                                        void* entry=nullptr;
                                                        if(!nativePointerAt(ifaceBase,
                                                               (size_t)s*sizeof(void*),&entry)||
                                                           !entry)break;
                                                        const size_t entryRva=(size_t)(
                                                            reinterpret_cast<unsigned char*>(entry)-
                                                            moduleBase);
                                                        if(entryRva==0x3191850)row.setterSlot=s;
                                                        if(entryRva==0x31916a0)
                                                            row.ifaceWriterSlot=s;
                                                        if(entryRva==0x3191730)
                                                            row.ifaceReaderSlot=s;
                                                    }
                                                }
                                            }
                                        }
                                        hit->release();
                                    }
                                }
                                // The element loop stops at 32 OR at its end; only the first is a cap.
                                if(elementIndex>=32)elementsCapped=true;
                                elementIterator->release();
                            }
                            elementRoot->release();
                        }
                        fputc('}',f);
                    }
                    if(childCount>=128)childrenCapped=true;
                    iterator->release();
                }
                root->release();
            }
        }
        fprintf(f,"],\"child_count\":%d,\"child_tempo_objects\":%d,"
                  "\"element_count\":%d,\"element_tempo_objects\":%d,"
                  "\"children_capped_at_128\":%s,\"elements_capped_at_32\":%s,"
                  "\"element_rows_truncated_at_192\":%s,\"partial_errors\":%s,\"elements\":[",
                childCount,childTempoCount,grandCount,grandTempoCount,
                childrenCapped?"true":"false",elementsCapped?"true":"false",
                elementHitCount>=192?"true":"false",walkFailures?"true":"false");
        for(int i=0;i<elementHitCount;++i){
            const ObjectProbeElementHit& row=elementHits[i];
            if(i)fputc(',',f);
            fprintf(f,"{\"child\":%d,\"element\":%d,\"vtable_rva\":",row.child,row.element);
            if(row.vtableRva)fprintf(f,"\"%zx\"",row.vtableRva);else fputs("null",f);
            fprintf(f,",\"vtable_is_tempo_object\":%s",row.isTempo?"true":"false");
            fprintf(f,",\"matched_iid\":\"%s\"",
                    row.matchedIid>=0&&row.matchedIid<iidCount?iids[row.matchedIid].name:"none");
            fputs(",\"interface_vtable_rva\":",f);
            if(row.ifaceVtableRva)fprintf(f,"\"%zx\"",row.ifaceVtableRva);else fputs("null",f);
            fprintf(f,",\"tempo_setter_slot\":%d,\"interface_writer_slot\":%d,"
                      "\"interface_reader_slot\":%d",
                    row.setterSlot,row.ifaceWriterSlot,row.ifaceReaderSlot);
            if(row.have48){
                fprintf(f,",\"field_+0x48\":%.9g",(double)row.spb48);
                if(_finite(row.spb48)&&row.spb48>0)
                    fprintf(f,",\"field_+0x48_as_bpm\":%.9g",60.0/(double)row.spb48);
            }
            if(row.have8){
                fprintf(f,",\"field_+8\":%.9g",(double)row.spb8);
                if(_finite(row.spb8)&&row.spb8>0)
                    fprintf(f,",\"field_+8_as_bpm\":%.9g",60.0/(double)row.spb8);
            }
            if(row.haveLayout){
                // The other agent's MTempoEvent layout, sampled on THIS object so the question
                // "are these the same class" is answered by a number and not by comparing documents.
                fprintf(f,",\"mtempoevent_layout\":{\"+0x94_bpm\":%.9g,\"+0x98_beats\":%d,"
                          "\"+0xa0_offsetTempo\":%.9g,\"+0xa4_sigNom\":%d,\"+0xa8_sigDenom\":%d,"
                          "\"+0xb0_sigRatio\":%.9g,\"+0xd0_dirty\":%d,\"+0xd4_refresh\":%d}",
                        (double)row.ev94,row.ev98,(double)row.evA0,row.evA4,row.evA8,row.evB0,
                        row.evD0,row.evD4);
            }
            fputc('}',f);
        }
        fputs("],",f);
        BridgeUnknown* control=nullptr;
        const Result controlResult=reinterpret_cast<BridgeUnknown*>(target)->query(
            genericEventID,reinterpret_cast<void**>(&control));
        fprintf(f,"\"control_iid\":\"genericEventID\",\"control_result\":%d,\"control_resolved\":%s",
                (int)controlResult,control?"true":"false");
        if(control)control->release();
        fprintf(f,",\"output_budget_remaining\":%d}",OBJECT_PROBE_BUDGET);
        stage("qi_reply_written");
        reinterpret_cast<BridgeUnknown*>(target)->release();
        stage("done");
        return;
    }
    // The absolute tempo write is NOT here. It lives in `tempo_write.inc` as its own operation,
    // because this file is read-only and a mutation inside it would make that header false.
    fprintf(f,"\"ok\":true,\"read_only\":true,\"probe\":\"%s\","
              "\"target\":\"%s\",\"depth\":%d,\"candidate_count\":%d,"
              "\"root_vtable_rva\":",staticOnly?"static":"full",kind,depth,candidateCount);
    if(rootReadable)fprintf(f,"\"%zx\"",rootRva);else fputs("null",f);
    fprintf(f,",\"root_vtable_readable\":%s,"
              "\"method\":\"parameter(node,candidate) -- slot 8 of the NODE's own vtable. Only the "
              "ROOT is asked; children are walked structurally, because asking names of every node "
              "of an unverified subtree is a virtual call on an object whose identity is unknown, "
              "and the hazard is the object rather than the call.\","
              "\"tempo_object_vtable_rva\":\"%zx\","
              "\"tempo_interface_vtable_rva\":\"%zx\","
              "\"tempo_iid_rva\":\"%zx\","
              "\"refuted_tempo_vtable_a_candidate\":\"%zx\","
              "\"refuted_tempo_vtable_b_candidate\":\"%zx\","
              "\"tempo_event_spb_offset\":%d,\"sixty_double_rva\":\"%zx\","
              "\"candidates\":[",
            rootReadable?"true":"false",
            objectProbeTempoObjectVtableRva,objectProbeTempoInterfaceVtableRva,
            objectProbeTempoIidRva,
            objectProbeTempoTrackVtableACandidate,objectProbeTempoTrackVtableBCandidate,
            (int)objectProbeTempoEventSpbOffset,objectProbeSixtyDoubleRva);
    for(int i=0;i<candidateCount;++i){if(i)fputc(',',f);emitScopeName(f,candidates[i]);}
    fputs("],\"tree\":",f);
    if(staticOnly){
        // No slot is called at all. Report only what a pointer read can establish, so this form
        // cannot hang: the identity of the object is the one thing needed to decide whether a call
        // is safe to make at all.
        bool isTempo=rootReadable&&(rootRva==objectProbeTempoObjectVtableRva||
                                    rootRva==objectProbeTempoInterfaceVtableRva);
        fprintf(f,"{\"name\":null,\"names_asked\":false,\"static_only\":true,"
                  "\"is_tempo_track_node\":%s",isTempo?"true":"false");
        if(isTempo&&readableNative(target,objectProbeTempoEventSpbOffset+sizeof(float))){
            unsigned int bits=0;
            memcpy(&bits,reinterpret_cast<unsigned char*>(target)+objectProbeTempoEventSpbOffset,
                   sizeof(bits));
            float spb=0;memcpy(&spb,&bits,sizeof(spb));
            fprintf(f,",\"spb_bits\":\"%x\"",bits);
            if(_finite(spb)&&spb>0)fprintf(f,",\"beats_per_minute\":%.9g",60.0/(double)spb);
        }
        fputs("},\"tempo_track_nodes_found\":",f);
        fprintf(f,"%d,\"output_budget_remaining\":%d}",isTempo?1:0,OBJECT_PROBE_BUDGET);
        stage("static_reply_written");
    }else{
        int budget=OBJECT_PROBE_BUDGET,tempoNodes=0;
        // ---------------------------------------------------------------------------------------
        // THE GUARD THAT MAKES THIS OPERATION SAFE, and it is measured rather than defensive.
        //
        // `parameter()` -- slot 8 of the object's vtable -- is proven on MIXER CHANNEL nodes, where
        // it round-trips `volume` and `panner:panX` exactly. On a PROJECT object (vtable 60f6970)
        // and on a TRANSPORT object (vtable 616fb90) the SAME SLOT wedges the mailbox: the host
        // stays alive with Responding=True and the bridge logs `bridge.busy_stale_recovered`, which
        // is this repository's own stale-busy self-heal firing.
        //
        // Evidence, from the stage log (`service-multi-bridge.jsonl`), full table in
        // by-name-route-closed.md:
        //
        //   target=project  names=volume,panner:panX  -> HUNG, last stage `walk_begin`
        //   target=transport names=<14 tempo names>   -> HUNG, last stage
        //                                                `walk_skipped_transport_unsafe`, where the
        //                                                walk was ALREADY DISABLED, so the only call
        //                                                left before `done` is parameter() itself
        //
        // So the name lookup is refused for any target that is not a channel, and the refusal is a
        // reply rather than a hang. `probe=static` is unaffected because it makes no virtual call at
        // all, which is exactly why it is the safe way to READ a non-channel object: it answered on
        // the transport with root_vtable_rva 616fb90, matching the pinned value.
        //
        // A caller-supplied argument must never be able to reach a call already measured to hang the
        // host, so this is a hard branch and not a documented warning.
        bool targetIsChannel=false;   // no channel is reachable through this operation by design
        if(candidateCount>0&&!targetIsChannel){
            stage("names_refused_non_channel_object");
            fprintf(f,"{\"name\":null,\"names_asked\":false,\"refused\":true,"
                      "\"why\":\"parameter() (slot 8) is measured to HANG on a project object "
                      "(vtable 60f6970) and on a transport object (vtable 616fb90), while it is "
                      "proven on mixer channel nodes. The by-name lookup is therefore not offered "
                      "for this target. Use probe=static to read this object safely -- it makes no "
                      "virtual call.\","
                      "\"measured\":{\"project_slot8\":\"hung\",\"transport_slot8\":\"hung\","
                      "\"transport_slot11\":\"hung\",\"channel_slot8\":\"works\"}},"
                      "\"tempo_track_nodes_found\":0,\"walked\":false,"
                      "\"output_budget_remaining\":%d}",OBJECT_PROBE_BUDGET);
            if(kind&&!strcmp(kind,"project"))
                reinterpret_cast<BridgeUnknown*>(target)->release();
            stage("done");
            return;
        }
        // The transport target must NOT be walked either: slot 11 on it hung the mailbox, measured.
        bool mayWalk=!(kind&&!strcmp(kind,"transport"));
        stage(mayWalk?"walk_begin":"walk_skipped_transport_unsafe");
        objectProbeWalk(f,target,depth,&budget,candidates,candidateCount,&tempoNodes,true,mayWalk);
        stage("walk_end");
        fprintf(f,",\"tempo_track_nodes_found\":%d,\"walked\":%s,"
                  "\"output_budget_remaining\":%d}",
                tempoNodes,mayWalk?"true":"false",budget);
    }
    // `currentProjectOwned()` hands back an owned reference; the transport pointer is borrowed from
    // the module and must NOT be released. Releasing the wrong one is how a borrowed pointer becomes
    // a use-after-free, so the release is keyed on the target we resolved.
    if(kind&&!strcmp(kind,"project"))reinterpret_cast<BridgeUnknown*>(target)->release();
    stage("done");
}
