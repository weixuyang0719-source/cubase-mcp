// Candidate core. Include after MIDI context probe and mixed reader helpers.
#include "midi_note_time_binary.inc"
struct MidiNoteTimeStageResult {bool ready=false,start_queued=false,duration_queued=false;Result start_result=0,duration_result=0;const char* error="not_staged";};
static bool midiNoteTimeEditModeZero(BridgeUnknown* edit,const unsigned char* host){
    void* vt=nullptr;if(!edit||!nativePointerAt(edit,0,&vt)||vt!=host+0x61d3c30)return false;
    unsigned char iid[16]={};if(!readableNative(host+0x7794438,16))return false;memcpy(iid,host+0x7794438,16);bool nonzero=false;for(unsigned char b:iid)nonzero|=b!=0;if(!nonzero)return false;
    BridgeUnknown* primary=nullptr;Result qr=edit->query(iid,reinterpret_cast<void**>(&primary));
    if(qr!=OK||!primary){if(primary)primary->release();return false;}
    int mode=-1;bool valid=(uintptr_t)primary+0x10==(uintptr_t)edit&&readableNative((char*)primary+0x20,4);
    if(valid)memcpy(&mode,(char*)primary+0x20,4);primary->release();return valid&&mode==0;
}
static MidiNoteTimeStageResult stageMidiExistingNoteTime(BridgeUnknown* note,BridgeUnknown* context,BridgeUnknown* edit,const unsigned char* host,bool setStart,double start,bool setDuration,double duration){
    MidiNoteTimeStageResult r;
    if(!note||!context||!edit){r.error="non_null_note_context_edit_required";return r;}
    if(!midiNoteTimeBinary(host)){r.error="unsupported_note_time_binary";return r;}
    void* vt=nullptr;void* startFn=nullptr;void* durationFn=nullptr;
    if(!nativePointerAt(note,0,&vt)||vt!=host+0x5f3bcc8||!nativePointerAt(vt,21*8,&startFn)||startFn!=host+0x31a8e30||!nativePointerAt(vt,23*8,&durationFn)||durationFn!=host+0x31a90d0){r.error="submitted_note_time_identity_mismatch";return r;}
    auto cp=probeMidiTimeContext(context,host);if(cp.error){r.error=cp.error;return r;}
    if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_aggregate_not_mode_zero";return r;}
    r.ready=true;using Setter=Result(*)(void*,void*,double,void*);
    if(setStart){r.start_result=((Setter)startFn)(note,context,start,edit);r.start_queued=r.start_result==OK;if(!r.start_queued){r.error="start_stage_rejected";return r;}}
    if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_mode_changed_after_start";return r;}
    if(setDuration){r.duration_result=((Setter)durationFn)(note,context,duration,edit);r.duration_queued=r.duration_result==OK;if(!r.duration_queued){r.error="duration_stage_rejected";return r;}}
    r.error=nullptr;return r;
}
