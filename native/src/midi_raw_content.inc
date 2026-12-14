// Diagnostic canonical coordinates ONLY: never label the numeric values beats/seconds.
#include <cmath>
struct MidiRawContent {
    BridgeUnknown *part=nullptr,*init=nullptr,*partEvent=nullptr,*trackContext=nullptr,*partContext=nullptr;
    BridgeUnknown *note=nullptr,*noteTyped=nullptr,*noteEvent=nullptr;
    void clear(){
        BridgeUnknown** refs[]={&noteEvent,&noteTyped,&note,&partContext,&partEvent,&init,&part,&trackContext};
        for(auto p:refs)if(*p){(*p)->release();*p=nullptr;}
    }
    ~MidiRawContent(){clear();}
};
static bool midiRawTimeMatches(BridgeUnknown* event,BridgeUnknown* context,double position,double duration){
    using Get=double(*)(void*,void*);
    double p=slot<Get>(event,20)(event,context),d=slot<Get>(event,22)(event,context);
    return std::isfinite(p)&&std::isfinite(d)&&d>0&&std::fabs(p-position)<1e-7&&std::fabs(d-duration)<1e-7;
}
static const char* prepareMidiRawContent(MidiRawContent& c,BridgeUnknown* track,BridgeUnknown* rootContext){
    using Lookup=Result(*)(void*,const unsigned char*,void**);using Context=BridgeUnknown*(*)(void*,void*);
    using Init=Result(*)(void*,const wchar_t*,void*);using Time=Result(*)(void*,void*,double,void*);
    using Set=Result(*)(void*,void*,int32_t,void*);using Get=int32_t(*)(void*,void*);
    c.trackContext=slot<Context>(rootContext,3)(rootContext,track);
    if(!c.trackContext)return "raw_MIDI_track_context_unavailable";
    if(slot<Lookup>(liveBroker,3)(liveBroker,detachedPartFactoryID,reinterpret_cast<void**>(&c.part))!=OK||!c.part)return "raw_MIDI_part_factory_unavailable";
    if(c.part->query(detachedPartInitID,reinterpret_cast<void**>(&c.init))!=OK||!c.init)return "raw_MIDI_part_initializer_unavailable";
    if(slot<Init>(c.init,7)(c.init,L"CODEX_RAW_UNIT_PART",track)!=OK)return "raw_MIDI_part_init_failed";
    if(c.part->query(genericEventID,reinterpret_cast<void**>(&c.partEvent))!=OK||!c.partEvent)return "raw_MIDI_part_event_unavailable";
    if(!clipProbeNameEquals(c.partEvent,L"CODEX_RAW_UNIT_PART"))return "raw_MIDI_part_name_mismatch";
    // Start is set before duration; duration conversion evaluates position-dependent maps.
    if(slot<Time>(c.partEvent,21)(c.partEvent,c.trackContext,0.0,nullptr)!=OK||slot<Time>(c.partEvent,23)(c.partEvent,c.trackContext,4.0,nullptr)!=OK)return "raw_MIDI_part_time_rejected";
    if(!midiRawTimeMatches(c.partEvent,c.trackContext,0.0,4.0))return "raw_MIDI_part_time_readback_failed";
    c.partContext=slot<Context>(c.trackContext,3)(c.trackContext,c.part);
    if(!c.partContext)return "raw_MIDI_part_context_unavailable";
    if(slot<Lookup>(liveBroker,3)(liveBroker,midiProbeNoteID,reinterpret_cast<void**>(&c.note))!=OK||!c.note)return "raw_MIDI_note_factory_unavailable";
    c.noteTyped=c.note;c.noteTyped->addRef(); // independent retained typed view after add transfers factory ref
    if(c.note->query(genericEventID,reinterpret_cast<void**>(&c.noteEvent))!=OK||!c.noteEvent)return "raw_MIDI_note_event_unavailable";
    if(slot<Set>(c.noteTyped,7)(c.noteTyped,nullptr,60,nullptr)!=OK||slot<Set>(c.noteTyped,9)(c.noteTyped,nullptr,100,nullptr)!=OK)return "raw_MIDI_note_values_rejected";
    if(slot<Get>(c.noteTyped,6)(c.noteTyped,nullptr)!=60||slot<Get>(c.noteTyped,8)(c.noteTyped,nullptr)!=100)return "raw_MIDI_note_values_mismatch";
    if(slot<Time>(c.noteEvent,21)(c.noteEvent,c.partContext,0.5,nullptr)!=OK||slot<Time>(c.noteEvent,23)(c.noteEvent,c.partContext,1.0,nullptr)!=OK)return "raw_MIDI_note_time_rejected";
    if(!midiRawTimeMatches(c.noteEvent,c.partContext,0.5,1.0))return "raw_MIDI_note_time_readback_failed";
    return nullptr;
}
static bool midiRawChildCount(BridgeUnknown* parent,BridgeUnknown* expected,int wanted){
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    BridgeUnknown* it=slot<Iterator>(parent,28)(parent);if(!it)return false;
    int count=0,matching=0;bool valid=true;
    while(count<32&&!slot<End>(it,4)(it)){
        ++count;BridgeUnknown* child=slot<Next>(it,3)(it),*event=nullptr;
        if(!child||child->query(genericEventID,reinterpret_cast<void**>(&event))!=OK||!event)valid=false;
        else if(event==expected)++matching;
        if(event)event->release();
    }
    bool ended=slot<End>(it,4)(it);it->release();return valid&&ended&&count==wanted&&matching==wanted;
}
static Result queueMidiRawContent(MidiRawContent& c,BridgeUnknown* edit){
    using Add=Result(*)(void*,void*,void*);
    Result r=slot<Add>(edit,5)(edit,c.trackContext,c.part);
    if(r!=OK)return r;c.part=nullptr; // insertion command owns initial reference
    r=slot<Add>(edit,5)(edit,c.partContext,c.note);
    if(r==OK)c.note=nullptr;
    return r;
}
static bool midiRawContentValues(MidiRawContent& c){
    using Get=int32_t(*)(void*,void*);
    return midiRawTimeMatches(c.partEvent,c.trackContext,0.0,4.0)&&midiRawTimeMatches(c.noteEvent,c.partContext,0.5,1.0)
        &&slot<Get>(c.noteTyped,6)(c.noteTyped,nullptr)==60&&slot<Get>(c.noteTyped,8)(c.noteTyped,nullptr)==100;
}
