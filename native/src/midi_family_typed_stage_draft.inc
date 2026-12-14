// Draft physical typed-field staging only. No public semantic writer until
// Program/Pressure/PB imports calibrate the payload roles. Existing host helpers
// and midi_family_read_candidate.inc must be included before this file.
struct MidiFamilyPhysicalChange{bool word=false,value7=false;int wordValue=0,value7Value=0;};
struct MidiFamilyPhysicalStage{bool typed_qi=false,context_mcontext=false,word_accepted=false,value7_accepted=false;const char*error="not_staged";};
static MidiFamilyPhysicalStage stageMidiFamilyPhysicalFields(BridgeUnknown*event,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*host,const MidiFamilyPhysicalChange&change){
 MidiFamilyPhysicalStage r;auto fail=[&](const char*e){r.error=e;return r;};
 if(!event||!context||!edit)return fail("non_null_stored_family_context_edit_required");
 if((!change.word&&!change.value7)||(change.word&&(change.wordValue<0||change.wordValue>65535))||(change.value7&&(change.value7Value<0||change.value7Value>127)))return fail("physical_family_fields_out_of_range");
 if(!midiEventValueBinary(host)||!midiNoteTimeBinary(host))return fail("unsupported_typed_family_setter_binary");
 MidiFamilyReadFields before;if(!midiFamilyReadCandidate(event,host,before))return fail(before.error);
 if(before.statusBase==0xa0&&change.word&&change.wordValue>127)return fail("poly_key0_to127_required");
 if(!midiNoteTimeEditModeZero(edit,host))return fail("family_requires_mode_zero_aggregate");
 r.context_mcontext=midiEventValueContext(context,host);if(!r.context_mcontext)return fail("family_requires_verified_mcontext");
 unsigned char iid[16];memcpy(iid,host+0x75f8ba0,16);BridgeUnknown*typed=nullptr;Result qr=event->query(iid,(void**)&typed);
 if(qr!=OK||!typed){if(typed)typed->release();return fail("stored_family_typed_qi_unconfirmed");}
 void*vt=nullptr,*wordFn=nullptr,*valueFn=nullptr;
 size_t expected=before.statusBase==0xa0?0x5f3c410:before.statusBase==0xc0?0x5f3cf90:before.statusBase==0xd0?0x5f3c9d0:0x5f3db10;
 bool identity=(uintptr_t)typed==(uintptr_t)event+0x20&&nativePointerAt(typed,0,&vt)&&vt==host+expected&&nativePointerAt(vt,7*8,&wordFn)&&wordFn==host+0x1bb1b80&&nativePointerAt(vt,9*8,&valueFn)&&valueFn==host+0x1bb1d10;
 if(!identity){typed->release();return fail("typed_family_setter_identity_mismatch");}r.typed_qi=true;
 using Set=Result(*)(void*,void*,int32_t,void*);
 if(change.word){r.word_accepted=((Set)wordFn)(typed,context,change.wordValue,edit)==OK;if(!r.word_accepted){typed->release();return fail("family_word_stage_rejected");}}
 if(!midiNoteTimeEditModeZero(edit,host)){typed->release();return fail("family_edit_mode_changed");}
 if(change.value7){r.value7_accepted=((Set)valueFn)(typed,context,change.value7Value,edit)==OK;if(!r.value7_accepted){typed->release();return fail("family_value7_stage_rejected");}}
 typed->release();r.error=nullptr;return r;
}
