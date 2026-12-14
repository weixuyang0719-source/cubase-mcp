// Ask the LIVE project object what it is, and report the fields the tempo chain needs.
//
// WHY THIS IS SAFE WHERE TWO EARLIER PROBES WERE NOT. `inspect_tempo_objects` and
// `inspect_tempo_identity` both crashed Cubase, and the second one made no virtual call at all --
// which relocated the danger from "what you do to an object" to "how you obtain it". The objects
// they crashed on came from the ITERATOR, whose children are borrowed and may already be dead.
//
// `currentProjectOwned()` is the opposite kind of pointer, and this repository already trusts it:
// it comes from the broker's project-context service, it is addRef'd, and `isPlayingTransportObject`
// has been calling a class predicate on exactly such an object during live transport reads for the
// whole session without a fault. So ONE predicate call on THIS object is the proven-safe pattern,
// and the crash risk that killed the walks does not apply to it.
//
// WHAT IT ANSWERS. The host's own tempo read path is
//
//     0x382d560(this, seconds) :  [this+0x388] -> MTempoTrackEvent
//                                 [this+0x3a0] -> the tempo recorder
//
// and the object this bridge can obtain reports [+0x388] = 0x8, i.e. no such field -- measured
// twice, including with a tempo track present. Either the obtainable object is not the tempo data
// object, or that offset means something else on it. One predicate call decides which, and it is
// a single call rather than a walk.
//
// It also reports the same fields the chain would use, so a "yes" is immediately actionable.

struct TempoSelfPredicate {
    const char* name;
    const char* meaning;
};

static const TempoSelfPredicate tempoSelfPredicates[]={
    {"MTempoTrackEvent","the tempo DATA object the host read path dereferences"},
    {"MTempoEvent","base class of a tempo event"},
    {"TTempoValue","the wrapper that holds a tempo value"},
    {"MTempoTrackAccessor","the accessor whose attributes include tempo/LeftTime/RightTime"},
    {"TTempoTrack","a tempo track object"},
    {"TLocalTempoTrack","a local tempo track"},
    {"TSingleTempoTrack","a single tempo track"},
    {"MTempoTrackController","the transient parameter wrapper"},
    {"MTempoTrackNode","a tempo track node"}
};
static const int tempoSelfPredicateCount=9;

static void inspectTempoSelf(FILE* f){
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));

    void* vtable=nullptr;
    if(!nativePointerAt(project,0,&vtable)||!vtable){
        project->release();controlError(f,"project_vtable_unreadable");return;
    }
    fprintf(f,"\"ok\":true,\"read_only\":true,\"virtual_calls_made\":1,"
              "\"method\":\"ONE class predicate call on the addRef'd project object; no object "
              "walk, which is what crashed the two earlier probes\","
              "\"project_object\":\"%p\",\"project_vtable_rva\":\"%zx\"",
            (void*)project,(size_t)(reinterpret_cast<unsigned char*>(vtable)-host));

    // The fields the host read path uses, reported whether or not any predicate matches.
    void* field388=nullptr,*field3a0=nullptr;
    fprintf(f,",\"field_0x388\":");
    if(nativePointerAt(project,0x388,&field388)&&field388){
        void* fv=nullptr;
        fprintf(f,"\"%p\"",field388);
        if(nativePointerAt(field388,0,&fv)&&fv){
            fprintf(f,",\"field_0x388_vtable_rva\":\"%zx\"",
                    (size_t)(reinterpret_cast<unsigned char*>(fv)-host));
        }else fputs(",\"field_0x388_vtable_rva\":null",f);
    }else fputs("\"unreadable_or_null\"",f);
    fprintf(f,",\"field_0x3a0\":");
    if(nativePointerAt(project,0x3a0,&field3a0)&&field3a0){
        void* fv=nullptr;
        fprintf(f,"\"%p\"",field3a0);
        if(nativePointerAt(field3a0,0,&fv)&&fv){
            fprintf(f,",\"field_0x3a0_vtable_rva\":\"%zx\"",
                    (size_t)(reinterpret_cast<unsigned char*>(fv)-host));
        }else fputs(",\"field_0x3a0_vtable_rva\":null",f);
    }else fputs("\"unreadable_or_null\"",f);

    // The predicate calls. includeDerived=false: a base-class answer would otherwise make every
    // tempo event report as several classes at once and identify nothing.
    using Predicate=bool(*)(void*,const char*,bool);
    fputs(",\"matches\":[",f);
    bool first=true;
    int matched=0;
    for(int index=0;index<tempoSelfPredicateCount;++index){
        bool answer=false;
        answer=slot<Predicate>(project,7)(project,tempoSelfPredicates[index].name,false);
        if(!answer)continue;
        ++matched;
        if(!first)fputc(',',f);
        first=false;
        fprintf(f,"{\"class\":\"%s\",\"meaning\":\"%s\"}",tempoSelfPredicates[index].name,
                tempoSelfPredicates[index].meaning);
    }
    fputs("],",f);
    fprintf(f,"\"matches_found\":%d",matched);
    if(matched==0){
        fputs(",\"conclusion\":\"the object this bridge can obtain is NOT any tempo class; the "
              "host read path's `this` is a different object, which is consistent with the view "
              "class (PTempoTrackImage) holding those fields\",",f);
    }else{
        fputs(",\"conclusion\":\"MATCH: the obtainable object IS a tempo class, so the read path "
              "can be followed from here without any object walk\",",f);
    }
    fprintf(f,"\"predicates_tested\":%d}",tempoSelfPredicateCount);
    project->release();
}
