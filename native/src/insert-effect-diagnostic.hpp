#pragma once
// Pure diagnostics of ALREADY CAPTURED frames. No host calls, memory reads,
// changes to the authoritative effect predicate, or changes to owned recovery.
struct EpiEffectDiagnostic{const char*domain="not_evaluated",*field=nullptr;int expectedIndex=-1,afterIndex=-1;};
static EpiEffectDiagnostic epiEffectDiagnostic;
static const char*epiPayloadMismatchField(const EpiExpectedEvent&e,const MidiNoteRow&r,const MidiUnifiedEventExtra&x,const CcEnvelopeContent*c,bool derivedCCDuration=false){
 const auto&a=e.row;
 if(a.vtableRaw!=r.vtableRaw)return "generic_vtable";
 if(a.start!=r.start)return "start_scalar";
 if((!derivedCCDuration||!ccSamePointRole(a,e.extra,r,x))&&a.duration!=r.duration)return "generic_duration_scalar_point_sentinel_included";
 if(a.vtableMatchesNoteClass!=r.vtableMatchesNoteClass||a.isController!=r.isController)return "event_role";
 if(a.pitch!=r.pitch)return "note_pitch";
 if(a.velocity!=r.velocity)return "note_velocity";
 if(a.velocityNormalized!=r.velocityNormalized)return "note_velocity_normalized";
 if(a.controller!=r.controller)return "CC_number";
 if(a.controllerValue!=r.controllerValue)return "CC_value_raw";
 if(a.controllerNormalized!=r.controllerNormalized)return "CC_value_normalized";
 if(e.extra.kind!=x.kind)return "extra_kind";
 if(e.extra.channel!=x.channel)return "channel";
 if(e.extra.typedWord!=x.typedWord)return "typed_word";
 if(e.extra.typedNorm!=x.typedNorm)return "typed_normalized";
 if(e.extra.releaseNorm!=x.releaseNorm)return "release_normalized";
 if(e.extra.releaseVelocity!=x.releaseVelocity)return "release_velocity";
 if(e.extra.releaseByte!=x.releaseByte)return "release_byte";
 if(e.hasCurve){if(!c)return "CC_curve_missing";if(e.curve.kind!=c->kind)return "CC_curve_kind";if(c->kind==1&& compat_pins::compare(e.curve.xyw,c->xyw,sizeof(c->xyw)))return "CC_curve_xyw_bits";}
 return nullptr;
}
template<class Frame> static EpiEffectDiagnostic epiExplainDelta(const Frame&before,const Frame&after,const EpiExpectedEvent*expected,int count,bool derivedCCDuration=false){
 EpiEffectDiagnostic d;d.domain="delta";
 auto fail=[&](const char*f,int e=-1,int a=-1){d.field=f;d.expectedIndex=e;d.afterIndex=a;return d;};
 if(!expected||!before.complete||!after.complete||count<1)return fail("snapshot_complete_or_request_count");
 if(after.read.count!=before.read.count+count||after.extraCount!=after.read.count)return fail("event_or_extra_count");
 if(before.partId!=after.partId||before.partStart!=after.partStart||before.partDuration!=after.partDuration)return fail("Part_identity_or_scalar_boundary");
 int notes=0;for(int k=0;k<count;++k)notes+=expected[k].row.vtableMatchesNoteClass;
 if(after.read.notes!=before.read.notes+notes||after.read.otherChildren!=before.read.otherChildren+count-notes)return fail("Note_vs_nonNote_count");
 int previous=-1;
 for(int i=0;i<before.read.count;++i){auto&r=before.read.rows[i];auto a=midiNoteTimeRow(after.read,r.eventId);auto x=midiUnifiedExtra(after,r.eventId);if(!a||!x)return fail("old_identity_or_extra_missing",-1,i);int at=(int)(a-&after.read.rows[0]);if(at<=previous)return fail("old_event_order",-1,at);previous=at;EpiExpectedEvent e;e.row=r;auto oldx=midiUnifiedExtra(before,r.eventId);if(!oldx)return fail("old_source_extra_missing",-1,i);e.extra=*oldx;auto oldc=ccEnvelopeFind(before,r.eventId);if(oldc){e.hasCurve=true;e.curve=*oldc;}if(auto field=epiPayloadMismatchField(e,*a,*x,ccEnvelopeFind(after,r.eventId),derivedCCDuration))return fail(field,-1,at);}
 std::vector<char>matched(size_t(count),0);int added=0,curves=0;   // build 50: no 32 cap
 for(int i=0;i<after.read.count;++i){auto&r=after.read.rows[i];if(midiNoteTimeRow(before.read,r.eventId))continue;auto x=midiUnifiedExtra(after,r.eventId);if(!x)return fail("new_extra_missing",-1,i);auto c=ccEnvelopeFind(after,r.eventId);int found=-1,nearest=-1,best=-1;
  for(int k=0;k<count;++k)if(!matched[k]){if(epiNewPayloadEqual(expected[k],r,*x,c,derivedCCDuration)){found=k;break;}auto&e=expected[k];int score=(e.row.eventId==r.eventId?100:0)+(e.row.isController==r.isController?10:0)+(e.row.vtableMatchesNoteClass==r.vtableMatchesNoteClass?10:0)+(e.row.controller==r.controller?5:0)+(e.row.pitch==r.pitch?5:0)+(e.row.start==r.start?3:0)+(e.row.controllerValue==r.controllerValue?10:0)+(e.row.controllerNormalized==r.controllerNormalized?2:0)+(e.row.velocity==r.velocity?10:0)+(e.extra.typedNorm==x->typedNorm?1:0);if(score>best){best=score;nearest=k;}}
  if(found<0)return fail(nearest>=0?epiPayloadMismatchField(expected[nearest],r,*x,c,derivedCCDuration):"unexpected_new_event",nearest,i);matched[size_t(found)]=1;++added;if(c)++curves;
 }
 if(added!=count)return fail("new_event_count");if(after.curveCount!=before.curveCount+curves)return fail("new_curve_count");return fail("delta_false_other_snapshot_invariant");
}
static void epiDiagnosticDouble(FILE*f,double value){uint64_t bits=0;memcpy(&bits,&value,8);fprintf(f,"{\"value\":%.17g,\"ieee754_hex\":\"%016llx\"}",value,(unsigned long long)bits);}
static void epiDiagnosticRow(FILE*f,const MidiNoteRow&r,const MidiUnifiedEventExtra*x,const CcEnvelopeContent*c){
 fprintf(f,"{\"generic_identity\":\"%llx\",\"generic_vtable_rva\":%llu,\"is_Note\":%s,\"is_CC\":%s,\"start_scalar\":",(unsigned long long)r.eventId,(unsigned long long)r.vtableRva,r.vtableMatchesNoteClass?"true":"false",r.isController?"true":"false");epiDiagnosticDouble(f,r.start);fputs(",\"generic_duration_scalar_not_CC_musical_length\":",f);epiDiagnosticDouble(f,r.duration);fprintf(f,",\"note_pitch\":%d,\"note_velocity\":%d,\"note_velocity_normalized\":",r.pitch,r.velocity);epiDiagnosticDouble(f,r.velocityNormalized);fprintf(f,",\"CC_number\":%d,\"CC_value_raw\":%d,\"CC_value_normalized\":",r.controller,r.controllerValue);epiDiagnosticDouble(f,r.controllerNormalized);
 fputs(",\"extra\":",f);if(x){fprintf(f,"{\"kind\":%d,\"channel\":%d,\"typed_word\":%u,\"typed_normalized\":",x->kind,x->channel,(unsigned)x->typedWord);epiDiagnosticDouble(f,x->typedNorm);fprintf(f,",\"release_velocity\":%d,\"release_byte\":%d,\"release_normalized\":",x->releaseVelocity,x->releaseByte);epiDiagnosticDouble(f,x->releaseNorm);fputc('}',f);}else fputs("null",f);
 fputs(",\"CC_curve\":",f);if(c){fprintf(f,"{\"kind\":%d,\"xyw\":[%.9g,%.9g,%.9g],\"xyw_uint32_bits\":[",c->kind,c->xyw[0],c->xyw[1],c->xyw[2]);for(int i=0;i<3;++i){uint32_t bits=0;memcpy(&bits,&c->xyw[i],4);fprintf(f,"%s%u",i?",":"",bits);}fputs("]}",f);}else fputs("null",f);fputc('}',f);
}
static void emitEpiEffectDiagnostic(FILE*f,int queued,bool readback,const MidiDynamicFrame&before,const MidiDynamicFrame&after){
 fputs(",\"insert_effect_diagnostic\":{\"source\":\"already_captured_pre_Undo_submit_frames_no_extra_host_calls\",\"effect_predicate_changed\":false,\"new_payload_matching\":\"original_multiset_not_timestamp_unique\",\"domain\":",f);jsonString(f,epiEffectDiagnostic.domain);fprintf(f,",\"CC_derived_duration_policy_applied\":%s,\"CC_duration_semantics\":\"native_successor_span_or_tail_sentinel_not_independent_length\"",epiCCDerivedDurationApplied?"true":"false");fputs(",\"first_mismatch_field\":",f);jsonString(f,epiEffectDiagnostic.field);fprintf(f,",\"nearest_expected_index\":%d,\"after_index\":%d,\"complete_submit_frame\":%s,\"expected_queued\":[",epiEffectDiagnostic.expectedIndex,epiEffectDiagnostic.afterIndex,readback?"true":"false");for(int i=0;i<queued&&i<32;++i){if(i)fputc(',',f);auto&e=epiExpected[i];epiDiagnosticRow(f,e.row,&e.extra,e.hasCurve?&e.curve:nullptr);}fputs("],\"actual_submit_new_events\":",f);
 if(!readback)fputs("null",f);else{fputc('[',f);int n=0;for(int i=0;i<after.read.count;++i){auto&r=after.read.rows[i];if(midiNoteTimeRow(before.read,r.eventId))continue;if(n++)fputc(',',f);epiDiagnosticRow(f,r,midiUnifiedExtra(after,r.eventId),ccEnvelopeFind(after,r.eventId));}fputc(']',f);}fputc('}',f);
}
