// Existing-object typed field staging, not broker-created detached objects.
// Dependencies: frozen midi_note_time_edit.inc/shared resolver/snapshot/mode0 and raw readers.
#include "midi_event_value_binary.inc"
struct MidiEventValueChange {bool pitch=false,velocity=false,ccValue=false;int pitchValue=0,velocityValue=0,ccValueValue=0;};
struct MidiEventValueStage {bool typed_qi=false,context_mcontext=false,pitch_accepted=false,velocity_accepted=false,cc_value_accepted=false;const char* error="not_staged";};
static bool midiEventValueContext(BridgeUnknown* context,const unsigned char* host){
    auto probe=probeMidiTimeContext(context,host);if(probe.error)return false;unsigned char iid[16];memcpy(iid,host+0x7794438,16);BridgeUnknown* primary=nullptr;
    Result qr=context->query(iid,reinterpret_cast<void**>(&primary));if(qr!=OK||!primary){if(primary)primary->release();return false;}
    void* vt=nullptr;void* pred=nullptr;bool ok=nativePointerAt(primary,0,&vt)&&vt==host+0x61d4d78&&nativePointerAt(vt,7*8,&pred)&&pred==host+0x3196000;
    if(ok){using Pred=bool(*)(void*,const char*,bool);ok=((Pred)pred)(primary,"MContext",true);}primary->release();return ok;
}
static MidiEventValueStage stageMidiExistingEventValue(BridgeUnknown* event,BridgeUnknown* context,BridgeUnknown* edit,const unsigned char* host,const MidiEventValueChange& change){
    MidiEventValueStage r;if(!event||!context||!edit){r.error="non_null_existing_event_context_edit_required";return r;}
    if(!midiEventValueBinary(host)||!midiNoteTimeBinary(host)){r.error="unsupported_typed_value_binary";return r;}
    void* storedVt=nullptr;if(!nativePointerAt(event,0,&storedVt)){r.error="unreadable_stored_event";return r;}
    bool note=storedVt==host+0x5f3bcc8,cc=storedVt==host+0x5f3d448;
    if((note&&(!change.pitch&&!change.velocity||change.ccValue))||(cc&&(!change.ccValue||change.pitch||change.velocity))||(!note&&!cc)){r.error="typed_value_change_role_mismatch";return r;}
    if((change.pitch&&(change.pitchValue<0||change.pitchValue>127))||(change.velocity&&(change.velocityValue<0||change.velocityValue>127))||(change.ccValue&&(change.ccValueValue<0||change.ccValueValue>127))){r.error="typed_value_out_of_range";return r;}
    int first=0,second=0;double normalized=0;const char* rawError=nullptr;
    bool payload=note?midiNoteRawFields(event,host,midiNoteRawLayout(host),&first,&second,&normalized,&rawError):midiControllerRawFields(event,host,midiControllerRawLayout(host),&first,&second,&normalized,&rawError);
    if(!payload){r.error=rawError?rawError:"stored_payload_identity_failed";return r;}
    if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_aggregate_not_mode_zero";return r;}
    r.context_mcontext=midiEventValueContext(context,host);if(!r.context_mcontext){r.error="typed_setter_requires_mcontext";return r;}
    unsigned char typedIid[16];memcpy(typedIid,host+0x75f8ba0,16);BridgeUnknown* typed=nullptr;
    Result qr=event->query(typedIid,reinterpret_cast<void**>(&typed));if(qr!=OK||!typed){if(typed)typed->release();r.error="stored_event_typed_qi_failed";return r;}
    void* typedVt=nullptr;void* pitchFn=nullptr;void* valueFn=nullptr;
    bool identity=(uintptr_t)typed==(uintptr_t)event+0x20&&nativePointerAt(typed,0,&typedVt)&&typedVt==host+(note?0x5f3bdd0:0x5f3d550)&&nativePointerAt(typedVt,7*8,&pitchFn)&&pitchFn==host+0x1bb1b80&&nativePointerAt(typedVt,9*8,&valueFn)&&valueFn==host+0x1bb1d10;
    if(!identity){typed->release();r.error="existing_typed_view_identity_mismatch";return r;}r.typed_qi=true;
    using Set=Result(*)(void*,void*,int32_t,void*);
    if(change.pitch){r.pitch_accepted=((Set)pitchFn)(typed,context,change.pitchValue,edit)==OK;if(!r.pitch_accepted){typed->release();r.error="pitch_stage_rejected";return r;}}
    if(!midiNoteTimeEditModeZero(edit,host)){typed->release();r.error="edit_mode_changed_during_value_stage";return r;}
    if(change.velocity){r.velocity_accepted=((Set)valueFn)(typed,context,change.velocityValue,edit)==OK;if(!r.velocity_accepted){typed->release();r.error="velocity_stage_rejected";return r;}}
    if(change.ccValue){r.cc_value_accepted=((Set)valueFn)(typed,context,change.ccValueValue,edit)==OK;if(!r.cc_value_accepted){typed->release();r.error="cc_value_stage_rejected";return r;}}
    typed->release();r.error=nullptr;return r;
}
