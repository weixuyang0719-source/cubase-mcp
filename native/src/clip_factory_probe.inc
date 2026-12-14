// NOT INTEGRATED / NOT LIVE VALIDATED. Requires project_objects.inc and host hash gate.
// Only a unique root-level LLM_TEST with a native MIDI/instrument class is eligible.
// Never insert, submit an edit aggregate, set timeline values, or save the project.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token). This file declares NO
// operation of its own, and that is a fact rather than an omission:
//
//   probe_note_factory                 READ ONLY here at most: the name is claimed by
//                                      midi_content_detached.inc in `multi_bridge.inc`, NOT by this
//                                      file. `probeDetachedClipFactory` below has no route at all,
//                                      so the mailbox cannot reach it and the compiler says so with
//                                      C4505 -- an unreferenced local function that it deletes.
//   clipProbeNameEquals                READ ONLY: the one helper this file exports to other `.inc`
//                                      files; called by part_time_probe.inc. No payload.
//   detachedPartFactoryID              READ ONLY: the UID constant the shared factory lookup uses.
//
// Every call left in this file is read-only by construction (query, slot 7 class predicate, slot 10
// name getter). It WOULD be MUTATING the moment it were routed, because the two calls at the bottom
// build a detached part through the native factory and the initializer -- which is exactly why it
// has no route and why naming one here would be inventing one.
static const UID detachedPartFactoryID={0xaf,0x06,0x78,0x12,0x6d,0x82,0x67,0x4b,0xbb,0x4e,0x6a,0x07,0x48,0xe3,0x2b,0xc3};
static const UID detachedPartInitID={0x01,0xe2,0xe8,0xd4,0xc6,0xf7,0x50,0x4c,0x97,0x9d,0x0a,0xe9,0xc4,0x92,0x6e,0xc9};
struct ClipProbeRef {
    BridgeUnknown* p=nullptr;
    ~ClipProbeRef(){if(p)p->release();}
    void** out(){return reinterpret_cast<void**>(&p);}
};
static bool clipProbeNameEquals(BridgeUnknown* event,const wchar_t* expected){
    using Name=const wchar_t*(*)(void*);
    const wchar_t* actual=slot<Name>(event,10)(event);
    if(!actual)return false;
    for(int i=0;i<64;++i){if(actual[i]!=expected[i])return false;if(!expected[i])return true;}
    return false;
}
static void probeDetachedClipFactory(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Current=BridgeUnknown*(*)(void*);using Iterator=BridgeUnknown*(*)(void*);
    using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    using IsClass=bool(*)(void*,const char*,bool);
    using Init=Result(*)(void*,const wchar_t*,void*);
    ClipProbeRef service,project,generic,iterator,target;
    if(slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,service.out())!=OK||!service.p){controlError(f,"project_context_unavailable");return;}
    project.p=slot<Current>(service.p,5)(service.p);
    if(!project.p){controlError(f,"no_current_project");return;}project.p->addRef();
    if(project.p->query(genericEventID,generic.out())!=OK||!generic.p){controlError(f,"project_event_interface_unavailable");return;}
    iterator.p=slot<Iterator>(generic.p,28)(generic.p);
    if(!iterator.p){controlError(f,"project_iterator_unavailable");return;}
    int matches=0;bool partial=false,ended=false;
    for(int i=0;i<512;++i){
        if(slot<End>(iterator.p,4)(iterator.p)){ended=true;break;}
        BridgeUnknown* child=slot<Next>(iterator.p,3)(iterator.p); // borrowed
        ClipProbeRef event;
        if(!child||child->query(genericEventID,event.out())!=OK||!event.p){partial=true;continue;}
        if(clipProbeNameEquals(event.p,L"LLM_TEST")){
            ++matches;if(!target.p){target.p=event.p;target.p->addRef();}
        }
    }
    if(!ended)ended=slot<End>(iterator.p,4)(iterator.p);
    if(!ended||partial){controlError(f,"project_enumeration_incomplete");return;}
    if(matches!=1){controlError(f,"requires_unique_root_level_llm_test");return;}
    // Generic interface is native MEvent+0x20 in this pinned host build.
    void* nativeTrack=reinterpret_cast<unsigned char*>(target.p)-0x20;
    bool midi=slot<IsClass>(nativeTrack,7)(nativeTrack,"MMidiTrack",true);
    bool instrument=slot<IsClass>(nativeTrack,7)(nativeTrack,"MInstrumentTrack",true);
    if(!midi&&!instrument){controlError(f,"llm_test_requires_midi_or_instrument_track_audio_track_refused");return;}
    ClipProbeRef part,init,event;
    Result factoryResult=slot<Lookup>(liveBroker,3)(liveBroker,detachedPartFactoryID,part.out());
    if(factoryResult!=OK||!part.p){controlError(f,"detached_part_factory_unavailable");return;}
    if(part.p->query(detachedPartInitID,init.out())!=OK||!init.p){controlError(f,"detached_part_initializer_unavailable");return;}
    Result initialized=slot<Init>(init.p,7)(init.p,L"LLM_DETACHED_PART",target.p);
    if(initialized!=OK){fprintf(f,"\"ok\":false,\"error\":\"detached_part_initialization_failed\",\"native_result\":%ld}",static_cast<long>(initialized));return;}
    if(part.p->query(genericEventID,event.out())!=OK||!event.p){controlError(f,"detached_part_generic_interface_unavailable");return;}
    bool nameMatches=clipProbeNameEquals(event.p,L"LLM_DETACHED_PART");
    fprintf(f,"\"ok\":%s,\"scope\":\"detached_native_MIDI_part\",\"project_insertion_attempted\":false,\"timeline_setters_called\":false,\"name_matches\":%s,\"display_name\":",nameMatches?"true":"false",nameMatches?"true":"false");
    emitEventName(f,event.p);fputc('}',f);
}
