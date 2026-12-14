// Identify the tempo object this bridge can obtain, by its full vtable layout -- no calls.
//
// WHAT IS ALREADY KNOWN, from the two probes that ran before this one:
//
//   * `inspect_tempo_self` called ONE class predicate on the object `currentProjectOwned()` returns
//     and ALL NINE tempo class names answered yes (`MTempoTrackEvent`, `MTempoEvent`, `TTempoValue`,
//     `MTempoTrackAccessor`, `TTempoTrack`, `TLocalTempoTrack`, `TSingleTempoTrack`,
//     `MTempoTrackController`, `MTempoTrackNode`). Passing includeDerived=false did NOT narrow the
//     answer, so those nine names are one inheritance CHAIN, and the object sits at its root. The
//     earlier conclusion that the obtainable object was a mere project view is refuted.
//   * The secondary vtables of the tempo-controller layout are `+0x10 = 0x61ffd80` and
//     `+0x18 = 0x61ffdd8`, and its primary vtable is `0x61ffc50` (recorded in `tempo_native.inc`,
//     where the same object type was searched for by a full address-space sweep).
//
// So `[object+0x10]` being a POINTER is expected and is NOT evidence about how a tempo value is
// stored -- it is a base-class subobject vtable. This probe therefore stops guessing from one field
// and identifies the object the way `emitTempoCandidate` does: require the primary vtable AND both
// secondary vtables to match, which turns a coincidental pointer into an identification.
//
// WHAT IT ADDS. The object's own vtable, slot by slot, with the first bytes of the code at each
// slot. That is what makes the next step a DECISION instead of a live experiment: the write entry
// point can be picked off-line from the disassembly, and only the chosen slot is ever called. Two
// earlier probes crashed this host by obtaining objects from iterators; this one takes the object it
// was handed, reads memory, and calls nothing.
//
// The `+0x88`/`+0x90` style fields are NOT probed: their offsets are not known for this class, and a
// guessed offset that happens to land on a valid-looking pointer is worse than no measurement,
// because it reads as confirmation.

static const int tempoSelfSlotCount=48;   // 43 documented for TTempoValue; read past it on purpose
static const int tempoSelfCodeBytes=24;

// A pointer this small cannot be an address in the host image, so it is not a vtable.
static const unsigned long long tempoSelfMinImagePointer=0x10000;

static bool tempoSelfBytesAt(void* address,void* out,size_t count){
    if(!address)return false;
    if(!readableNative(address,count))return false;
    memcpy(out,address,count);
    return true;
}

static void inspectTempoSelfSlots(FILE* f){
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));

    void* vtable=nullptr;
    if(!nativePointerAt(project,0,&vtable)||!vtable){
        project->release();controlError(f,"project_vtable_unreadable");return;
    }
    const size_t vtableRva=static_cast<size_t>(reinterpret_cast<unsigned char*>(vtable)-host);

    void* base1=nullptr;void* base2=nullptr;
    const bool hasBase1=nativePointerAt(project,0x10,&base1)&&base1;
    const bool hasBase2=nativePointerAt(project,0x18,&base2)&&base2;
    const size_t base1Rva=hasBase1
        ?static_cast<size_t>(reinterpret_cast<unsigned char*>(base1)-host):0;
    const size_t base2Rva=hasBase2
        ?static_cast<size_t>(reinterpret_cast<unsigned char*>(base2)-host):0;

    // The three documented vtable addresses for the tempo controller layout.
    const size_t knownPrimary=0x61ffc50,knownBase1=0x61ffd80,knownBase2=0x61ffdd8;
    const bool isKnownControllerLayout=
        vtableRva==knownPrimary&&hasBase1&&base1Rva==knownBase1&&hasBase2&&base2Rva==knownBase2;

    fprintf(f,"\"ok\":true,\"read_only\":true,\"virtual_calls_made\":0,"
              "\"method\":\"vtable layout identification of the object currentProjectOwned returns; "
              "no slot is called\","
              "\"object\":\"%p\",\"vtable_rva\":\"%zx\",\"base1_rva\":",
            (void*)project,vtableRva);
    if(hasBase1)fprintf(f,"\"%zx\"",base1Rva);else fputs("null",f);
    fputs(",\"base2_rva\":",f);
    if(hasBase2)fprintf(f,"\"%zx\"",base2Rva);else fputs("null",f);
    fprintf(f,",\"is_known_tempo_controller_layout\":%s,"
              "\"known_layout\":\"primary 0x61ffc50, base1 0x61ffd80, base2 0x61ffdd8 -- recorded in "
              "tempo_native.inc from an earlier address-space sweep of the same class\","
              "\"matches\":[{\"class\":\"MTempoTrackEvent\"},{\"class\":\"MTempoEvent\"},"
              "{\"class\":\"TTempoValue\"},{\"class\":\"MTempoTrackAccessor\"},{\"class\":\"TTempoTrack\"},"
              "{\"class\":\"TLocalTempoTrack\"},{\"class\":\"TSingleTempoTrack\"},"
              "{\"class\":\"MTempoTrackController\"},{\"class\":\"MTempoTrackNode\"}],"
              "\"matches_found\":9,\"predicate_calls_in_this_probe\":0,"
              "\"note_on_nine_of_nine\":\"all nine matched with includeDerived=false, so these names "
              "are one inheritance chain and NOT nine independent identities\",",
            isKnownControllerLayout?"true":"false");

    // --- the vtable, slot by slot ---------------------------------------------------------------
    fprintf(f,"\"vtable_slots\":[");
    int read=0,nonNull=0;
    for(int index=0;index<tempoSelfSlotCount;++index){
        void* slot=nullptr;
        if(!nativePointerAt(vtable,static_cast<size_t>(index)*sizeof(void*),&slot))break;
        ++read;
        if(!slot)continue;
        ++nonNull;
        if(nonNull>1)fputc(',',f);
        const size_t rva=static_cast<size_t>(reinterpret_cast<unsigned char*>(slot)-host);
        fprintf(f,"{\"slot\":%d,\"rva\":\"%zx\"",index,rva);
        unsigned char code[tempoSelfCodeBytes]={0};
        if(tempoSelfBytesAt(slot,code,sizeof(code))){
            fputs(",\"code\":\"",f);
            for(size_t byte=0;byte<sizeof(code);++byte)fprintf(f,"%02x",code[byte]);
            fputc('"',f);
        }
        // A slot whose target lies OUTSIDE the host image is not necessarily wrong (a forwarder to
        // another module would be), but it is worth flagging, because the two identity checks in
        // this repository that compared an absolute address against `host+<rva>` could never have
        // matched one.
        fprintf(f,",\"inside_image\":%s}",rva<0x8000000?"true":"false");
    }
    fprintf(f,"],\"slots_read\":%d,\"slots_non_null\":%d",read,nonNull);

    void* field388=nullptr;
    fprintf(f,",\"field_0x388\":\"%s\"",
            (nativePointerAt(project,0x388,&field388)&&field388)?"readable":"unreadable_or_null");

    // --- what the trailing fields look like, WITHOUT dereferencing them -------------------------
    // Reported as raw words so a plausible-vtable test can be applied on the Python side; nothing
    // here is dereferenced, because a wrong offset dereferenced is how a read-only probe becomes a
    // crash.
    fputs(",\"raw_words\":{",f);
    const size_t offsets[]={0x0,0x8,0x10,0x18,0x20,0x28};
    bool firstWord=true;
    for(size_t index=0;index<sizeof(offsets)/sizeof(offsets[0]);++index){
        unsigned long long word=0;
        if(!tempoSelfBytesAt(reinterpret_cast<unsigned char*>(project)+offsets[index],&word,
                             sizeof(word)))
            continue;
        if(!firstWord)fputc(',',f);
        firstWord=false;
        fprintf(f,"\"0x%zx\":%llu",offsets[index],word);
    }
    fputc('}',f);

    fprintf(f,"}");
    project->release();
}
