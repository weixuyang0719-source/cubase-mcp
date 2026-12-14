// Family diagnostics use the existing concrete Part resolver and event-time reader.
#include "midi_family_read.inc"
static MidiNoteRead midiFamilyReadSnapshot;
static void inspectMidiEventFamilies(FILE*f,const char*argument){
    MidiNoteReadArgument options;
    if(!argument||strstr(argument,"%00")||!midiNoteReadArgument(argument,&options)||
       !(options.hasPart||options.hasPartId||options.hasPartPath)){
        controlError(f,"explicit_valid_part_selector_required");return;
    }
    auto project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    MidiCensusFind find;
    auto cleanup=[&](){releaseMidiCensusFind(find);project->release();};
    if(!midiNoteTimeResolve(project,options,find)){
        controlError(f,find.targetError?find.targetError:"part_resolution_failed");cleanup();return;
    }
    // build 54: the cached read window (Part read + family classification) runs under SEH; rows are collected first and
    // emitted after it, so a fault answers a clean refusal instead of a half-written reply or a crash.
    int emitted=0,nonfamily=0,failed=0;struct Hit{MidiFamilyReadFields fields;bool timeRead;double start;};std::vector<Hit>hits;
    auto host=(const unsigned char*)GetModuleHandleW(nullptr);
    auto body=[&]{
        NativeRegionCacheScope regions;   // build 48: one read stretch for the Part read and the family classification
        midiNoteReadReset(midiFamilyReadSnapshot);
        auto image=midiCensusImage();
        midiNoteReadChildren(find.partContext,find.event,image,const_cast<unsigned char*>(host)+0x5f3bcc8,
                             const_cast<unsigned char*>(host)+0x5f3bdd0,&midiFamilyReadSnapshot);
        for(int i=0;i<midiFamilyReadSnapshot.count;++i){
            const auto& row=midiFamilyReadSnapshot.rows[i];
            MidiFamilyReadFields fields;
            if(midiFamilyReadCandidate((void*)row.eventId,host,fields,true)){hits.push_back({fields,row.timeRead,row.start});++emitted;}
            else if(fields.error&&!strcmp(fields.error,"unsupported_concrete_family_vtable_triple"))++nonfamily;
            else{if(row.vtableMatchesNoteClass||row.isController)++nonfamily;else ++failed;}
        }
    };
    bool guarded=false;try{guarded=nativeGuardedWindow(body,"inspect_midi_event_families");}catch(...){controlError(f,"family_read_allocation_failed");cleanup();return;}
    if(!guarded){controlError(f,"host_fault_during_cached_read_window_nothing_submitted");cleanup();return;}
    fputs("\"ok\":true,\"read_only\":true,\"semantic_status\":\"SEMANTIC_CALIBRATION_PENDING\",\"family_rows\":[",f);
    for(size_t i=0;i<hits.size();++i){if(i)fputc(',',f);emitMidiFamilyReadCandidate(f,hits[i].fields,hits[i].timeRead,hits[i].start);}
    fprintf(f,"],\"family_count\":%d,\"non_family_count\":%d,\"unreadable_count\":%d,\"truncated\":%s,\"time_unreadable\":%s",
            emitted,nonfamily,failed,midiFamilyReadSnapshot.truncated?"true":"false",midiFamilyReadSnapshot.timeUnreadable?"true":"false");
    emitMidiPartResolution(f,find);fputs(",\"project_touched\":false}",f);cleanup();
}
