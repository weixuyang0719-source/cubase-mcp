// Read the vtable of [project+0x388] and compare it with the statically known PTempoTrackImage table.
// Reads only, no call of any kind, so there is nothing to block on -- the corrective for v1, which
// froze the host by CALLING the locking lookup at 0x315d4e0. Include after project_history.inc
// (currentProjectOwned, nativePointerAt, readableNative). Host UI thread; the project reference is
// OWNED and released exactly once. ABI and the evidence per constant: tempo-solved.md.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_tempo_image                READ ONLY  no payload
//
// The prediction is concrete and falsifiable, and the reply states it rather than leaving it to the
// reader: `[[project+0x388]]` must be the table at 0x6200518 -- whose slot 0x6200600 is the only
// absolute pointer to 0x382d480, the host's own tempo routine -- and the string immediately before
// that table is `PTempoTrackImage` (RVA 0x6200388), the exact name the host passes to the class
// predicate at 0x382d515. A MISMATCH means the object obtainable from currentProjectOwned() is NOT the
// object the host's tempo routine is a method of, and every conclusion drawn by calling into that
// routine's address space from this object is unsound -- including the call that hung the host.

static const unsigned long long tempoImageVtablePrimary=0x6200518;
static const unsigned long long tempoImageVtableSecondary=0x6200600;
static const size_t tempoImageAccessorOffset=0x388;
static_assert(tempoImageVtablePrimary==0x6200518,"PTempoTrackImage primary vtable");
static_assert(tempoImageVtableSecondary==0x6200600,"PTempoTrackImage secondary slot");
static_assert(tempoImageAccessorOffset==0x388,"project field the host reads as the tempo image");

static void inspectTempoImage(FILE* f){
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));

    void* projectVtable=nullptr;
    if(!nativePointerAt(project,0,&projectVtable)||!projectVtable){
        project->release();controlError(f,"project_vtable_unreadable");return;
    }
    fprintf(f,"\"ok\":true,\"read_only\":true,\"virtual_calls_made\":0,"
              "\"method\":\"read the vtable of [project+0x388] and compare it with the "
              "PTempoTrackImage table that the host's own tempo routine 0x382d480 belongs to. No "
              "call is made anywhere in this operation.\","
              "\"project\":\"%p\",\"project_vtable_rva\":\"%zx\",",
            (void*)project,
            static_cast<size_t>(reinterpret_cast<unsigned char*>(projectVtable)-host));

    // A small table of the candidate offsets, so ONE deployment answers several questions instead of
    // one. Each is a bounded read; a null or unreadable field is reported, not dereferenced.
    const size_t offsets[]={0x0,0x1c8,tempoImageAccessorOffset,0x3a0,0x390,0x398,0x80,0x90};
    const char* names[]={"vtable","depth_0x1c8","depth_0x388","depth_0x3a0","depth_0x390",
                         "depth_0x398","depth_0x80","depth_0x90"};
    fputs("\"fields\":{",f);
    for(size_t index=0;index<sizeof(offsets)/sizeof(offsets[0]);++index){
        if(index)fputc(',',f);
        void* value=nullptr;
        const bool readable=nativePointerAt(project,offsets[index],&value)&&value;
        fprintf(f,"\"%s\":",names[index]);
        if(!readable){fputs("null",f);continue;}
        void* valueVtable=nullptr;
        const bool vtableReadable=nativePointerAt(value,0,&valueVtable)&&valueVtable;
        const size_t valueVtableRva=vtableReadable
            ?static_cast<size_t>(reinterpret_cast<unsigned char*>(valueVtable)-host):0;
        fprintf(f,"{\"pointer\":\"%p\",\"vtable_rva\":",value);
        if(vtableReadable)fprintf(f,"\"%zx\"",valueVtableRva);else fputs("null",f);
        fprintf(f,",\"is_ptempotrackimage_primary\":%s,\"is_ptempotrackimage_secondary\":%s}",
                (vtableReadable&&valueVtableRva==tempoImageVtablePrimary)?"true":"false",
                (vtableReadable&&valueVtableRva==tempoImageVtableSecondary)?"true":"false");
    }
    fputc('}',f);

    // The headline answer, stated rather than left to the reader.
    void* wrapped=nullptr;
    void* wrappedVtable=nullptr;
    size_t wrappedVtableRva=0;
    bool wrappedOk=false;
    if(nativePointerAt(project,tempoImageAccessorOffset,&wrapped)&&wrapped&&
       nativePointerAt(wrapped,0,&wrappedVtable)&&wrappedVtable){
        wrappedVtableRva=static_cast<size_t>(reinterpret_cast<unsigned char*>(wrappedVtable)-host);
        wrappedOk=true;
    }
    fprintf(f,",\"project_0x388_vtable_rva\":");
    if(wrappedOk)fprintf(f,"\"%zx\"",wrappedVtableRva);else fputs("null",f);
    fprintf(f,",\"expected_ptempotrackimage_vtable\":\"%llx\","
              "\"is_the_tempo_track_image\":%s,",
            tempoImageVtablePrimary,
            (wrappedOk&&wrappedVtableRva==tempoImageVtablePrimary)?"true":"false");
    if(!wrappedOk){
        fputs("\"verdict\":\"[project+0x388] is null or has no readable vtable, so the host's own "
              "tempo routine is a method of an object this bridge cannot reach from the project "
              "pointer. No call into that routine is sound.\"",f);
    }else if(wrappedVtableRva==tempoImageVtablePrimary){
        fputs("\"verdict\":\"MATCH: [project+0x388] IS the PTempoTrackImage. The host's own tempo "
              "routine family 0x382d0xx/0x382d4xx is callable from it, and the next step is to read "
              "the tempo value through fields rather than by calling the locking lookup.\"",f);
    }else{
        fprintf(f,"\"verdict\":\"MISMATCH: [project+0x388] has vtable RVA %#zx, not %#llx. Static "
              "prediction WRONG; report this value before doing anything else with it.\"",
              wrappedVtableRva,tempoImageVtablePrimary);
    }
    fprintf(f,"}");
    project->release();
}
