// Include after existing midi_note_time_transaction.inc / fresh Part resolver.
// Parent context controls Part itself; caller retains find/project and owns mode0 aggregate/history transaction.
static MidiNoteTimeStageResult stageExistingConcreteMidiPartTime(BridgeUnknown*part,BridgeUnknown*parentContext,BridgeUnknown*edit,const unsigned char*host,bool hasStart,double start,bool hasLength,double length){
 MidiNoteTimeStageResult r;if(!part||!parentContext||!edit){r.error="fresh_part_parent_context_edit_required";return r;}if((hasStart&&(!std::isfinite(start)||start<0))||(hasLength&&(!std::isfinite(length)||length<=0))){r.error="invalid_part_time";return r;}
 if(!midiNoteTimeBinary(host)||!midiPartConcreteLayout(host)||!midiPartConcreteRole(part,host)){r.error="concrete_part_binary_role_mismatch";return r;}
 void*vt=nullptr,*sf=nullptr,*lf=nullptr;if(!nativePointerAt(part,0,&vt)||vt!=host+0x5f3fd10||!nativePointerAt(vt,21*8,&sf)||sf!=host+0x31a8e30||!nativePointerAt(vt,23*8,&lf)||lf!=host+0x31a90d0){r.error="part_time_setter_profile_mismatch";return r;}
 auto cp=probeMidiTimeContext(parentContext,host);if(cp.error){r.error=cp.error;return r;}if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_aggregate_not_mode_zero";return r;}
 r.ready=true;using Setter=Result(*)(void*,void*,double,void*);if(hasStart){r.start_result=((Setter)sf)(part,parentContext,start,edit);r.start_queued=r.start_result==OK;if(!r.start_queued){r.error="part_start_stage_rejected";return r;}}
 if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_mode_changed_after_part_start";return r;}if(hasLength){r.duration_result=((Setter)lf)(part,parentContext,length,edit);r.duration_queued=r.duration_result==OK;if(!r.duration_queued){r.error="part_length_stage_rejected";return r;}}r.error=nullptr;return r;
}