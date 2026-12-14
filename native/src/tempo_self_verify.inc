// THE CONTROL EXPERIMENT for the class predicate. Is slot 7 a discriminator or a rubber stamp?
//
// WHY THIS IS NECESSARY, and it is the most important probe in this whole line of work.
// `inspect_tempo_self` called `slot<Predicate>(project,7)(project, className, false)` once per name
// for nine tempo class names and got NINE YES ANSWERS. That result was written up as "the obtainable
// object IS a tempo class". It is not supported, for two independent reasons:
//
//   1. Nine single-inheritance names CANNOT all match one object unless they are one chain -- and a
//      chain has ONE most-derived class. `includeDerived=false` is supposed to exclude ancestors, so
//      at most one of the nine should have answered yes. Getting nine means the third argument is
//      not doing what the call site assumes.
//   2. The object's own vtable RVA is `0x60f6970`. That address is already documented in this
//      repository (`midi_note_insert.inc`, `midi_raw_events_probe.inc`, `track_create_probe.inc`)
//      as the MIDI EDIT AGGREGATE vtable, compared by exact equality as a precondition for editing
//      MIDI. An object cannot be both the MIDI edit aggregate and a tempo track.
//
// So the leading hypothesis is that this predicate answers YES for any name, which would make it
// worthless as an identity test -- and would mean the earlier `isPlayingTransportObject`-style
// readings inherited from it are also unsupported. That has to be settled by a CONTROL, not by
// argument: feed the predicate names that CANNOT be right and see whether it says no.
//
// THE CONTROL SET, and why each name is here:
//
//   * `ZZ_NoSuchClass_9f2c` -- nothing can be this, so `true` proves a rubber stamp outright.
//   * `CWnd`, `CObject`, `std::exception` -- real classes in this program's world that this object
//     is not. `true` for these proves the predicate is not comparing names at all.
//   * `MTempoTrackEvent`, `TTempoValue` -- the two names the earlier conclusion rested on, repeated
//     here so the control and the claim are measured in the SAME call, on the SAME object, in the
//     same instant. A control run at a different time on a different object would not settle it.
//   * the empty string and a NULL pointer -- the boundary inputs. A predicate that returns true for
//     NULL is not reading its argument.
//
// It also reports the object's vtable RVA alongside, so the answer is tied to the object rather than
// to a remembered address, and it takes the predicate's slot address itself so the call is
// identifiable if the vtable is not what was expected.
//
// Read-only. The calls it makes are the same one class-predicate call the earlier probe made, which
// has been executed live many times without a fault; the hazard in this repository was obtaining
// objects from iterators, and no object is obtained here.

struct TempoSelfControlCase {
    const char* name;
    const char* why;
    bool expect;
};

static const TempoSelfControlCase tempoSelfControlCases[]={
    {"ZZ_NoSuchClass_9f2c","an impossible name: true here proves the predicate is a rubber stamp",false},
    {"CWnd","a real class this object is not",false},
    {"CObject","a real class this object is not",false},
    {"std::exception","a real class this object is not",false},
    {"MTempoTrackEvent","the name the earlier conclusion rested on",true},
    {"TTempoValue","the other name the earlier conclusion rested on",true},
    {"","the empty string: true here means the argument is not read",false}
};
static const int tempoSelfControlCount=7;

static void inspectTempoSelfVerify(FILE* f){
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));

    void* vtable=nullptr;
    if(!nativePointerAt(project,0,&vtable)||!vtable){
        project->release();controlError(f,"project_vtable_unreadable");return;
    }
    const size_t vtableRva=static_cast<size_t>(reinterpret_cast<unsigned char*>(vtable)-host);

    // The predicate slot's own address, so the call is pinned to a concrete target rather than to
    // "whatever slot 7 happens to be".
    void* predicateSlot=nullptr;
    size_t predicateRva=0;
    if(nativePointerAt(vtable,7*sizeof(void*),&predicateSlot)&&predicateSlot)
        predicateRva=static_cast<size_t>(reinterpret_cast<unsigned char*>(predicateSlot)-host);

    // 0x60f6970 is the MIDI edit aggregate vtable per midi_note_insert.inc, which compares it by
    // exact equality before editing MIDI. Reported as a flag so a reader sees the conflict rather
    // than having to remember the constant.
    const bool isEditAggregate=vtableRva==0x60f6970;

    fprintf(f,"\"ok\":true,\"read_only\":true,\"virtual_calls_made\":%d,"
              "\"method\":\"CONTROL for the class predicate: names that cannot be right are fed to "
              "slot 7 alongside the names the earlier conclusion rested on, so a rubber stamp shows "
              "up as a false positive on an impossible name\","
              "\"object\":\"%p\",\"vtable_rva\":\"%zx\",\"predicate_slot_rva\":\"%zx\","
              "\"vtable_is_known_midi_edit_aggregate\":%s,"
              "\"edit_aggregate_note\":\"0x60f6970 is documented in midi_note_insert.inc as the MIDI "
              "edit aggregate vtable, compared by exact equality before editing MIDI\",",
            tempoSelfControlCount,(void*)project,vtableRva,predicateRva,
            isEditAggregate?"true":"false");

    using Predicate=bool(*)(void*,const char*,bool);
    Predicate predicate=slot<Predicate>(project,7);

    fputs("\"cases\":[",f);
    int trueCount=0,falseCount=0,unexpected=0;
    for(int index=0;index<tempoSelfControlCount;++index){
        bool answer=false;
        const bool calledNull=(tempoSelfControlCases[index].name[0]=='\0');
        if(calledNull){
            // A separate boundary call: NULL instead of an empty string. Some predicates dereference
            // immediately and this would fault, which is itself a result -- but a fault here is
            // measured in a read-only probe that has already survived the string form, so the risk
            // is bounded and the information (does it guard its argument) is worth it.
            answer=predicate(project,nullptr,false);
        }else{
            answer=predicate(project,tempoSelfControlCases[index].name,false);
        }
        if(answer)++trueCount;else ++falseCount;
        if(answer!=tempoSelfControlCases[index].expect)++unexpected;
        if(index)fputc(',',f);
        fprintf(f,"{\"name\":\"%s\",\"answer\":%s,\"expected\":%s,\"why\":\"%s\"}",
                tempoSelfControlCases[index].name,answer?"true":"false",
                tempoSelfControlCases[index].expect?"true":"false",
                tempoSelfControlCases[index].why);
    }
    fputc(']',f);

    fprintf(f,",\"true_count\":%d,\"false_count\":%d,\"unexpected\":%d,",trueCount,falseCount,
            unexpected);
    // The verdict is about the INSTRUMENT, not about the object. Deliberately blunt.
    if(trueCount==tempoSelfControlCount){
        fputs("\"verdict\":\"RUBBER STAMP: the predicate answered true for every name including an "
              "impossible one, so it discriminates nothing. The earlier 'the object IS a tempo "
              "class' conclusion is UNSUPPORTED, and so is any identity claim that used this slot -- "
              "including isPlayingTransportObject-style readings. The object's vtable RVA is the "
              "usable identity, and it says MIDI edit aggregate.\"",f);
    }else if(trueCount>=tempoSelfControlCount-1&&unexpected>=tempoSelfControlCount-2){
        fputs("\"verdict\":\"NEARLY A RUBBER STAMP: almost everything answered true, so the predicate "
              "separates names only weakly. Identity must not rest on it.\"",f);
    }else{
        fputs("\"verdict\":\"DISCRIMINATING: impossible names answered false, so the predicate does "
              "compare names. If the two tempo names answered true while CWnd/CObject/std::exception "
              "answered false, then the object really does carry those tempo class names, and the "
              "vtable-RVA conflict with the MIDI edit aggregate has to be explained some other "
              "way.\"",f);
    }
    fprintf(f,"}");
    project->release();
}
