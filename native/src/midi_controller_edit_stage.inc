// New standalone stage; old time/value stage source remains frozen.
#include "midi_controller_edit_binary.inc"
struct MidiControllerChange {bool start=false,number=false,value=false;double startSeconds=0;int numberValue=0,valueValue=0;};
struct MidiControllerStage {bool start_accepted=false,number_accepted=false,value_accepted=false,typed_qi=false,typed_mcontext=false;const char* error="not_staged";};
static MidiControllerStage stageMidiControllerChanges(BridgeUnknown* controller,BridgeUnknown* context,BridgeUnknown* edit,const unsigned char* host,const MidiControllerChange& change){
    MidiControllerStage r;if(!controller||!context||!edit){r.error="non_null_controller_context_edit_required";return r;}
    if(!(change.start||change.number||change.value)||(change.start&&(!std::isfinite(change.startSeconds)||change.startSeconds<0||change.startSeconds>1000000))||(change.number&&(change.numberValue<0||change.numberValue>127))||(change.value&&(change.valueValue<0||change.valueValue>127))){r.error="invalid_controller_change";return r;}
    if(!midiControllerEditBinary(host)){r.error="unsupported_controller_edit_binary";return r;}
    void* vt=nullptr;void* startFn=nullptr;if(!nativePointerAt(controller,0,&vt)||vt!=host+0x5f3d448||!nativePointerAt(vt,21*8,&startFn)||startFn!=host+0x31a8e30){r.error="selected_event_is_not_a_stored_controller";return r;}
    int number=0,value=0;double normalized=0;const char* error=nullptr;if(!midiControllerRawFields(controller,host,midiControllerRawLayout(host),&number,&value,&normalized,&error)){r.error=error?error:"controller_payload_identity_failed";return r;}
    if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_aggregate_not_mode_zero";return r;}
    auto ctx=probeMidiTimeContext(context,host);if(ctx.error){r.error=ctx.error;return r;}
    if(change.start){using Start=Result(*)(void*,void*,double,void*);r.start_accepted=((Start)startFn)(controller,context,change.startSeconds,edit)==OK;if(!r.start_accepted){r.error="controller_position_stage_rejected";return r;}}
    if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_mode_changed_during_controller_stage";return r;}
    if(change.number||change.value){
        r.typed_mcontext=midiEventValueContext(context,host);if(!r.typed_mcontext){r.error="typed_setter_requires_mcontext";return r;}
        unsigned char iid[16];memcpy(iid,host+0x75f8ba0,16);BridgeUnknown* typed=nullptr;
        Result qr=controller->query(iid,reinterpret_cast<void**>(&typed));if(qr!=OK||!typed){if(typed)typed->release();r.error="stored_controller_typed_qi_failed";return r;}
        void* tv=nullptr;void* numberFn=nullptr;void* valueFn=nullptr;bool ok=(uintptr_t)typed==(uintptr_t)controller+0x20&&nativePointerAt(typed,0,&tv)&&tv==host+0x5f3d550&&nativePointerAt(tv,7*8,&numberFn)&&numberFn==host+0x1bb1b80&&nativePointerAt(tv,9*8,&valueFn)&&valueFn==host+0x1bb1d10;
        if(!ok){typed->release();r.error="existing_controller_typed_identity_mismatch";return r;}r.typed_qi=true;using Set=Result(*)(void*,void*,int32_t,void*);
        if(change.number){r.number_accepted=((Set)numberFn)(typed,context,change.numberValue,edit)==OK;if(!r.number_accepted){typed->release();r.error="controller_number_stage_rejected";return r;}}
        if(!midiNoteTimeEditModeZero(edit,host)){typed->release();r.error="edit_mode_changed_during_controller_stage";return r;}
        if(change.value){r.value_accepted=((Set)valueFn)(typed,context,change.valueValue,edit)==OK;if(!r.value_accepted){typed->release();r.error="controller_value_stage_rejected";return r;}}
        typed->release();
    }
    r.error=nullptr;return r;
}
