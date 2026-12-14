#pragma once
#include "bridge-edit-ambient.hpp"
#include "midi-processing-dynamic-core.hpp"
// Processing-only dynamic target. Existing peer geometry and original planned
// receipt/control names remain shared; no new command queue or recovery family.
namespace midi_processing_dynamic {
struct Frame:DynamicNormalLeftFrame {uintptr_t container=0;std::vector<part_geometry::Peer>peers;midi_note_mute::States mutes;note_expression_census::NestedFrame nested;};
// D82. Exactly one synchronous observation. No edit, staging, history
// step, user interaction or submission in this window. Each new boundary
// still traverses and reads every original field. An outer suspension wins.
static bool FrameReadOnly(BridgeUnknown*p,uintptr_t id,const unsigned char*h,bool protectNested,Frame&out)try{
 out={};if(!captureNormalLeftFrame(p,id,h,out)||!part_geometry::containerOf(id,out.container)||!midi_note_mute::append(out.part.all,h,out.mutes))return false;
 std::vector<MidiPartTargetCandidate> observedParts;
 MidiNoteReadArgument scoped;scoped.hasPartId=true;scoped.partId=id;MidiCensusFind find;
 if(!midiNoteTimeResolve(p,scoped,find,&observedParts)){releaseMidiCensusFind(find);return false;}
 auto parent=probeMidiTimeContext(find.parentContext,h);bool domain=!parent.error&&parent.time_snapshot.origin.observed&&parent.time_snapshot.origin.coordinate==0&&normalLeftDescriptorEqual(parent.time_snapshot.legacy.descriptor58,out.childDescriptor)&&out.childOrigin==out.part.nativeStart-out.offset;
 if(protectNested){if(!noteExpressionCensusBinary(h)||!noteExpressionAdditionalStorageBinary(h)||!noteExpressionAttributesBinary(h))domain=false;else out.nested=note_expression_census::captureNestedForRows(find,h,out.part.all.read);domain=domain&&out.nested.complete;}
 releaseMidiCensusFind(find);if(!domain)return false;
 return captureConcreteMidiPartPeers(p,h,id,observedParts,[&](BridgeUnknown*event,BridgeUnknown*parent,BridgeUnknown*own,const std::vector<unsigned>&){
  out.peers.emplace_back();auto&r=out.peers.back();r.id=(uintptr_t)event;
  return part_geometry::containerOf(r.id,r.container)&&captureNormalLeftFrameResolved(event,parent,own,h,r.frame)&&midi_note_mute::append(r.frame.part.all,h,out.mutes);
 });
}catch(const std::bad_alloc&){return false;}catch(const std::length_error&){return false;}
static bool capture(BridgeUnknown*p,uintptr_t id,const unsigned char*h,bool protectNested,Frame&out){
 bool complete=false;
 auto observe=[&]{
  NativeRegionCacheScope regions;
  complete=FrameReadOnly(p,id,h,protectNested,out);
 };
 return nativeGuardedWindow(observe,"midi_processing_protection_frame")&&complete;
}
static bool sameGeometry(const DynamicNormalLeftFrame&a,const DynamicNormalLeftFrame&b){
 const auto&x=a.part.all;const auto&y=b.part.all;
 return normalLeftFramesEqual(a,b)&&x.nativeStarts==y.nativeStarts&&x.nativeNoteLengths==y.nativeNoteLengths&&x.nativePart[0]==y.nativePart[0]&&x.nativePart[1]==y.nativePart[1];
}
static bool same(const Frame&a,const Frame&b,bool nested){
 if(a.container!=b.container||a.peers.size()!=b.peers.size()||!sameGeometry(a,b)||!midi_note_mute::same(a.mutes,b.mutes)||(nested&&!note_expression_census::sameNested(a.nested,b.nested)))return false;
 for(auto&x:a.peers){auto y=std::find_if(b.peers.begin(),b.peers.end(),[&](const part_geometry::Peer&r){return r.id==x.id;});if(y==b.peers.end()||x.container!=y->container||!sameGeometry(x.frame,y->frame))return false;}return true;
}
struct Protection {
 unsigned pid=0;uintptr_t root=0;Request request;Plan planned;Frame before,expected,after;bool afterCaptured=false;
 bool nested()const{return request.action!=MidiContentAction::ProcessCCValues;}
 const char*prepare(BridgeUnknown*p)try{
  auto h=(const unsigned char*)GetModuleHandleW(nullptr);
  if(!capture(p,request.part.partId,h,nested(),before))return "complete_dynamic_Part_geometry_mute_NE_source_required";
  for(auto&peer:before.peers)if(peer.container==before.container)return "shared_contents_refused_before_dynamic_processing";
  if(request.filtered){
   auto census=project_part_repeat::census(p,h);
   if(!census.complete||project_repeat_frame::fingerprint(census)!=request.fingerprint)return "native_processing_frame_fingerprint_changed_no_submission";
   auto target=project_part_repeat::find(census,request.part.partId);
   if(!target||target->depth!=request.part.partPathLength||!std::equal(target->path,target->path+target->depth,request.part.partPath)||!midiUnifiedEqual(before.part.all,target->snapshot)||census.parts.size()!=before.peers.size()+1)return "dynamic_processing_census_geometry_changed_no_submission";
   for(auto&peer:before.peers){auto observed=project_part_repeat::find(census,peer.id);if(!observed||!midiUnifiedEqual(peer.frame.part.all,observed->snapshot))return "dynamic_processing_peer_census_changed_no_submission";}
  }
  if(auto error=plan(before.part.all,before.part.childNativeStart,request,planned))return error;
  expected=before;if(!project(expected.part.all,request,planned))return "dynamic_processing_expected_frame_failed";return nullptr;
 }catch(const std::bad_alloc&){return "dynamic_processing_allocation_failed_no_submission";}catch(const std::length_error&){return "dynamic_processing_size_unrepresentable_no_submission";}
 bool boundary(int phase){
  if(pid!=GetCurrentProcessId())return false;auto p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();return false;}
  Frame current;bool known=capture(p,request.part.partId,(const unsigned char*)GetModuleHandleW(nullptr),nested(),current);p->release();if(!known)return false;
  if(phase==0||phase==3)return same(before,current,nested());
  if(phase==1){after=std::move(current);afterCaptured=true;return same(expected,after,nested());}
  // An incomplete after capture does not invent a release/Undo qualification.
  return afterCaptured&&same(after,current,nested());
 }
 void emitRows(FILE*f,const Frame&frame){fputc('[',f);bool comma=false;for(auto&t:planned.items){if(comma)fputc(',',f);comma=true;int at=midiDynamicIndex(frame.part.all.read,t.eventId);if(at<0){fputs("null",f);continue;}auto&r=frame.part.all.read.rows[at];auto&x=frame.part.all.extra[at];fprintf(f,"{\"event_id\":\"%llx\",\"start\":%.17g,\"duration\":%.17g,\"ordinary_midi1_channel\":%d",(unsigned long long)t.eventId,r.start,r.duration,x.channel);if(x.kind==MidiUnifiedCC)fprintf(f,",\"kind\":\"controller\",\"controller\":%d,\"value\":%d,\"value_normalized\":%.17g}",r.controller,r.controllerValue,r.controllerNormalized);else fprintf(f,",\"pitch\":%d,\"velocity\":%d,\"velocity_normalized\":%.17g,\"release_velocity\":%d,\"release_normalized\":%.17g,\"release_byte\":%d}",r.pitch,r.velocity,r.velocityNormalized,x.releaseVelocity,x.releaseNorm,x.releaseByte);}fputc(']',f);}
 void emitPlan(FILE*f){
  fprintf(f,"\"dynamic_processing\":true,\"requested_target_count\":%zu,\"changed_target_count\":%zu,\"whole_matched_set\":true,\"global_plan_computed_before_staging\":true,\"all_known_Note_mute_states_guarded\":true,\"nested_NoteExpression_boundary_guard_qualified\":%s,\"native_selector_frame_binding_verified\":%s,",planned.requested.size(),planned.items.size(),nested()?"true":"false",request.filtered?"true":"false");
  if(request.action==MidiContentAction::ProcessRelease){fprintf(f,"\"release_velocity\":%d,",request.release.value);return;}
  bool cc=request.action==MidiContentAction::ProcessCCValues;
  fputs(cc?"\"CC_processing_mode\":" : "\"velocity_processing_mode\":",f);jsonString(f,cc?request.cc.mode.c_str():request.velocity.mode.c_str());
  if(cc)fputs(",\"resolution\":\"raw_7bit_events\",\"fourteen_bit_pairing_or_NRPN\":false,\"timestamps_order_and_shapes_preserved_by_guard\":true,\"CC_value_plan\":[",f);
  else fputs(",\"modifier_preview_or_Freeze\":false,\"InsertVelocity_default_consumed\":false,\"nested_NoteExpression_guard_scope\":\"all_complete_Note_owned_attributes_streams_points_curves_in_target_Part_original_receipt_boundaries\",\"velocity_processing_plan\":[",f);
  bool comma=false;for(auto id:planned.requested){if(comma)fputc(',',f);comma=true;int at=midiDynamicIndex(before.part.all.read,id);auto&b=before.part.all.read.rows[at];auto&a=expected.part.all.read.rows[at];auto&x=before.part.all.extra[at];
   if(cc)fprintf(f,"{\"event_id\":\"%llx\",\"controller\":%d,\"ordinary_midi1_channel\":%d,\"before_value\":%d,\"desired_value\":%d,\"changed\":%s}",(unsigned long long)id,b.controller,x.channel,b.controllerValue,a.controllerValue,b.controllerValue!=a.controllerValue?"true":"false");
   else fprintf(f,"{\"event_id\":\"%llx\",\"before_velocity\":%d,\"desired_velocity\":%d,\"changed\":%s}",(unsigned long long)id,b.velocity,a.velocity,b.velocity!=a.velocity?"true":"false");
  }fputs("],\"nested_NoteExpression_preservation_verified\":false,",f);
  if(cc){fputs("\"audible_playback_verified\":false,",f);return;}
  fputs("\"velocity_unit\":\"stored_MIDI1_note_on_integer_1_to127\",\"scale_rounding\":",f);jsonString(f,request.velocity.rounding.c_str());fputs(",\"scale_range_policy\":",f);jsonString(f,request.velocity.policy.c_str());
  if(request.velocity.mode=="ramp_by_native_onset"){fputs(",\"ramp_time_basis\":\"same_Part_stored_native_Note_onset_fraction_no_seconds_or_PPQ_conversion\",\"ramp_native_onsets\":[",f);comma=false;for(auto id:planned.requested){if(comma)fputc(',',f);comma=true;int at=midiDynamicIndex(before.part.all.read,id);fprintf(f,"{\"event_id\":\"%llx\",\"native_onset\":%.17g}",(unsigned long long)id,before.part.childNativeStart[at]);}fputc(']',f);}fputc(',',f);
 }
};
static void run(FILE*f,unsigned long long id,const std::shared_ptr<Protection>&protection){
 auto&q=*protection;q.emitPlan(f);
 if(q.planned.items.empty()){if(!q.boundary(0)){fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"dynamic_processing_noop_source_changed\"}",f);return;}fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true}",f);return;}
 using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);auto p=currentProjectOwned();BridgeUnknown*edit=nullptr,*prior=nullptr;MidiCensusFind find;std::vector<BridgeUnknown*>events;bool submitted=false;int commands=0;
 auto cleanup=[&](){for(auto e:events)if(e)e->release();if(edit)edit->release();if(prior)prior->release();releaseMidiCensusFind(find);if(p)p->release();};
 auto fail=[&](const char*error){fprintf(f,"\"ok\":false,\"submitted\":%s,\"submit_count\":%d,\"effect_verified\":false,\"result_unknown\":%s,\"history_ownership\":%s,\"undo_available\":%s,\"recovery_only_receipt\":%s,\"error\":",submitted?"true":"false",submitted?1:0,submitted?"true":"false",submitted&&nativePlannedNoteBatchReceipt.valid?"true":"false",submitted&&nativePlannedNoteBatchReceipt.valid?"true":"false",submitted&&nativePlannedNoteBatchReceipt.valid?"true":"false");jsonString(f,error);fputc('}',f);cleanup();};
 try {
  if(!p||(uintptr_t)p!=q.root||!midiNoteTimeBinary(h)||!midiEventValueBinary(h)){fail("dynamic_processing_project_or_binary_changed");return;}
  const char*error=nullptr;void*history=checkedProjectHistory(p,&error);if(!history||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){fail(error?error:"history_inhibited_or_grouped");return;}
  void*previous=bridge_edit::top<Entry>(history);if(previous){if(!supportedHistoryEntry(previous)){fail("unsupported_previous_history_entry");return;}prior=(BridgeUnknown*)previous;prior->addRef();}
  auto identitySame=[&](){auto fresh=currentProjectOwned();const char*e=nullptr;bool same=fresh&&fresh==p&&checkedProjectHistory(fresh,&e)==history;if(fresh)fresh->release();return same;};
  if(!midiNoteTimeResolve(p,q.request.part,find)||(uintptr_t)find.event!=q.request.part.partId){fail("dynamic_processing_target_identity_changed");return;}
  events.resize(q.planned.items.size(),nullptr);std::unordered_map<uintptr_t,size_t>indices;for(size_t i=0;i<events.size();++i)indices.emplace(q.planned.items[i].eventId,i);
  using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);auto it=slot<Iterator>(find.event,28)(find.event);bool complete=false;int walked=0;
  if(it){while(!slot<End>(it,4)(it)&&walked<INT_MAX){auto child=slot<Next>(it,3)(it);if(!child)break;++walked;auto target=indices.find((uintptr_t)child);if(target!=indices.end()){auto&event=events[target->second];if(event)break;child->query(genericEventID,(void**)&event);}}complete=slot<End>(it,4)(it);it->release();}
  if(!complete||walked!=q.before.part.all.read.count){fail("complete_dynamic_processing_iterator_changed");return;}
  for(size_t i=0;i<events.size();++i)if(!events[i]||(uintptr_t)events[i]!=q.planned.items[i].eventId){fail("dynamic_processing_event_identity_changed");return;}
  if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit){fail("edit_aggregate_unavailable");return;}void*vt=nullptr;
  if(!nativePointerAt(edit,0,&vt)||vt!=h+0x61d3c30||slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,h)){fail("unsupported_edit_aggregate_or_mode");return;}
  if(q.request.action==MidiContentAction::ProcessRelease){for(auto event:events){if(!stageMidiNoteReleaseNormalized(event,find.partContext,edit,h,midiExpectedEncodedValue(q.request.release.value),&error)){fail(error?error:"release_stage_refused");return;}++commands;}}
  else for(size_t at=0;at<events.size();at+=midiNoteBatchCap){int count=(int)(std::min)(size_t(midiNoteBatchCap),events.size()-at);auto staged=stageMidiNoteBatch(q.planned.items.data()+at,events.data()+at,count,find.partContext,edit,h);if(staged.error||staged.targets!=count){fail(staged.error?staged.error:"dynamic_processing_stage_incomplete");return;}commands+=staged.commands;}
  // All commands are in ONE original aggregate. No stage slice submits, retains,
  // recomputes a ramp or creates a partial completed prefix.
  if(!q.boundary(0)||!identitySame()||bridge_edit::historyBusy(slot<Flag>(history,14)(history))||bridge_edit::top<Entry>(history)!=previous){fail("dynamic_processing_precommit_frame_or_history_changed");return;}
  std::function<bool(int)>dynamicCheck=[protection](int phase){return protection->boundary(phase);};
  wchar_t label[256]{};swprintf_s(label,256,L"Codex native-planned Note batch %lu %llu %llu",GetCurrentProcessId(),id,++nativePlannedBatchSerial);
  bridge_edit::submit(edit,p,label);submitted=true;void*top=bridge_edit::top<Entry>(history);bool owned=identitySame()&&top&&top!=previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
  // Store the actual original aggregate identity immediately if owned. Dynamic
  // snapshots live in its callback; bounded receipt rows are never fabricated.
  if(owned){clearNativePlannedNoteBatchReceipt();auto&r=nativePlannedNoteBatchReceipt;r.projectToken=(uintptr_t)p;r.historyToken=(uintptr_t)history;r.topToken=(uintptr_t)top;r.previousToken=(uintptr_t)previous;r.partId=q.request.part.partId;wcscpy_s(r.label,label);r.valid=true;nativePlannedDynamicFrameCheck=std::move(dynamicCheck);}
  bool effect=q.boundary(1);if(owned)nativePlannedBatchAfterComplete=q.afterCaptured;
  fprintf(f,"\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"native_submit_count\":1,\"targets\":%zu,\"queued_commands\":%d,\"precommit_unchanged\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"undo_available\":%s,\"recovery_only_receipt\":%s,\"scope_boundary_guard_present\":true,\"scope_boundary_after_verified\":%s,\"before\":",owned&&effect?"true":"false",events.size(),commands,owned?"true":"false",effect?"true":"false",q.afterCaptured?"true":"false",owned?"true":"false",owned&&!effect?"true":"false",effect?"true":"false");q.emitRows(f,q.before);fputs(",\"after\":",f);if(q.afterCaptured)q.emitRows(f,q.after);else fputs("null",f);fputs(",\"scope\":\"same_Part_complete_dynamic_value_processing_one_aggregate_original_owned_Undo\"}",f);cleanup();
 }catch(const std::bad_alloc&){fail(submitted?"dynamic_processing_after_submit_allocation_failed":"dynamic_processing_allocation_failed_no_submission");}catch(const std::length_error&){fail(submitted?"dynamic_processing_after_submit_size_unrepresentable":"dynamic_processing_size_unrepresentable_no_submission");}
}
}
