// Depends on clip_factory_probe.inc constants and ClipProbeRef.
// Use only with our freshly-created MIDI track, before its first insertion.
static const UID midiProbeNoteID={0xb8,0xf1,0x8c,0x83,0x00,0x18,0x43,0x44,0x8c,0xa7,0x96,0xb5,0x3b,0x9e,0x12,0x38};
static const char* checkDetachedMidiContent(BridgeUnknown* track,BridgeUnknown* rootContext){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Init=Result(*)(void*,const wchar_t*,void*);
    using Context=BridgeUnknown*(*)(void*,void*);
    using Set=Result(*)(void*,void*,int32_t,void*);using Get=int32_t(*)(void*,void*);
    ClipProbeRef part,init,generic,trackContext,partContext,note;
    trackContext.p=slot<Context>(rootContext,3)(rootContext,track);
    if(!trackContext.p)return "detached_MIDI_track_context_unavailable";
    if(slot<Lookup>(liveBroker,3)(liveBroker,detachedPartFactoryID,part.out())!=OK||!part.p)return "detached_MIDI_part_factory_unavailable";
    if(part.p->query(detachedPartInitID,init.out())!=OK||!init.p)return "detached_MIDI_part_initializer_unavailable";
    if(slot<Init>(init.p,7)(init.p,L"CODEX_DETACHED_MIDI_PART",track)!=OK)return "detached_MIDI_part_init_failed";
    if(part.p->query(genericEventID,generic.out())!=OK||!generic.p)return "detached_MIDI_part_event_unavailable";
    if(!clipProbeNameEquals(generic.p,L"CODEX_DETACHED_MIDI_PART"))return "detached_MIDI_part_name_mismatch";
    partContext.p=slot<Context>(trackContext.p,3)(trackContext.p,part.p);
    if(!partContext.p)return "detached_MIDI_part_context_unavailable";
    if(slot<Lookup>(liveBroker,3)(liveBroker,midiProbeNoteID,note.out())!=OK||!note.p)return "detached_MIDI_note_factory_unavailable";
    // Proven local fields only; no timeline setter and no insertion to the part.
    if(slot<Set>(note.p,7)(note.p,nullptr,60,nullptr)!=OK||slot<Set>(note.p,9)(note.p,nullptr,100,nullptr)!=OK)return "detached_MIDI_note_values_rejected";
    if(slot<Get>(note.p,6)(note.p,nullptr)!=60||slot<Get>(note.p,8)(note.p,nullptr)!=100)return "detached_MIDI_note_values_mismatch";
    return nullptr;
}
