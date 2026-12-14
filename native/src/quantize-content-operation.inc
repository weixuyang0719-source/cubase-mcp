#include "bridge-edit-ambient.hpp"
// After piano-tool-direct-operation.inc, quantize-settings-operation.inc and Part geometry core.
// Same registered GAction/Message API; actual MTime PRIMARY Message receiver,
// proven CanInterpret-positive for both native commands by the 30a read-only probe.
#include <functional>
#include <type_traits>
namespace quantize_content {
static void noSubmission(FILE*f,const char*error){fputs("\"submitted\":false,\"mutation_submitted\":false,\"native_submit_count\":0,\"Interpret_called\":false,",f);controlError(f,error);}
using Entry=void*(*)(void*);using Flag=bool(*)(void*);
struct Native:direct_piano_action::Native {
 std::function<bool()>guard;
 explicit Native(piano_tool_native::Capture&c):direct_piano_action::Native(c){}
 void*construct(void*p,const char*command){repeat_action_native::State s{image};return repeat_action_native::construct(&s,p,"Quantize Category",command);}
 bool messageRole(){
  static constexpr const auto& expected = ::compat_pins::tokens.k967;unsigned char bytes[16]{};uintptr_t vt=0,fn=0;
  return ownerPin&&nativeWindowContextRead((uintptr_t)ownerPin,&vt,8)&&vt==image+0x62c53c8&&nativeWindowContextRead(vt+0xb0,&fn,8)&&fn==image+0x3783890&&nativeWindowContextRead(fn,bytes,16)&&! compat_pins::compare(bytes,expected,16);
 }
 bool acquire(){if(!direct_piano_action::Native::acquire())return false;if(!fresh()){error="retained_MTime_primary_Quantize_Message_profile_or_context_failed";clear();return false;}return true;}
 bool fresh(){return direct_piano_action::Native::fresh()&&messageRole()&&(!guard||guard());}
 int send(void*action,bool interpret){
  // Base acquisition retains MTime and reuses established current context checks.
  // Its embedded Tool recipient is NEVER called for Quantize. Actual target is
  // the retained MTime primary Message slot+b0, matching native owner forwarding.
  alignas(16)unsigned char message[0x40]{};
  using Ctor=void*(*)(void*,const char*);using Put=bool(*)(void*,const char*,void*,bool);using Dtor=void(*)(void*);using Handler=int(*)(void*,void*);
  void*p=((Ctor)(image+0x4555d10))(message,interpret?"Interpret":"CanInterpret");if(p!=message){error="Message_constructor_return_mismatch";return -1;}
  struct Envelope{uintptr_t image;void*p;~Envelope(){((Dtor)(image+0x4555db0))(p);}}envelope{image,p};
  if(!((Put)(image+0x4555e70))(message+0x18,"Action",action,false)){error="Message_borrowed_Action_attachment_failed";return -1;}
  if(!fresh()){error="exact_MTime_primary_Message_role_or_context_changed_no_call";return -1;}
  uintptr_t fn=0;if(!nativeWindowContextRead(image+0x62c53c8+0xb0,&fn,8)||fn!=image+0x3783890){error="MTime_primary_Message_method_changed_no_call";return -1;}
  int result=((Handler)fn)((void*)ownerPin,message);
  if(interpret){
   // Original synchronous post-Interpret observer broadcast; this does not choose
   // the execution receiver. Preserve it even if the native result is nonpositive.
   using Get=void*(*)(void*);using Service=void*(*)();using Notify=void(*)(void*,void*,void*);
   uintptr_t nameVT=0,categoryVT=0,textFn=0;
   if(!nativeWindowContextRead((uintptr_t)action+0x60,&nameVT,8)||!nativeWindowContextRead((uintptr_t)action+0x48,&categoryVT,8)||nameVT!=image+0x5ec8c78||categoryVT!=nameVT||!nativeWindowContextRead(nameVT+0x10,&textFn,8)||textFn!=image+direct_piano_action::actionTextGetter){error="post_Interpret_Action_text_role_changed_effect_requires_inspection";return -1;}
   void*service=((Service)(image+0x49323b0))();uintptr_t serviceVT=0,notifyFn=0;
   if((uintptr_t)service!=image+0x77c67d8||!nativeWindowContextRead((uintptr_t)service,&serviceVT,8)||serviceVT!=image+0x6610738||!nativeWindowContextRead(serviceVT+0x10,&notifyFn,8)||notifyFn!=image+0x49325a0){error="post_Interpret_observer_service_role_changed_effect_requires_inspection";return -1;}
   void*name=((Get)textFn)((unsigned char*)action+0x60);void*category=((Get)textFn)((unsigned char*)action+0x48);
   ((Notify)notifyFn)(service,category,name);originalPostNotifyCalled=true;
  }
  return result;
 }
};
template<class Ops>direct_owner_action::Result runQuantizeAction(Ops&ops,const char*command){
 direct_owner_action::Result r;if(!ops.acquire()){r.error="exact_retained_owner_context_acquisition_failed";return r;}r.acquired=true;
 auto done=[&]{ops.clear();return r;};
 void*storage=ops.allocate();if(!storage){r.error="GAction_allocation_failed";return done();}
 void*action=ops.construct(storage,command);if(action!=storage){r.error="GAction_constructor_return_mismatch_no_unknown_release";return done();}r.constructed=true;
 if(!ops.role(action)){r.error="GAction_role_mismatch_no_unknown_release";return done();}r.typed=true;
 auto release=[&]{r.released=true;r.releaseRaw=ops.release(action);/* Remaining native references are recorded, not evidence of asynchronous execution. */return done();};
 if(!ops.fresh()){r.error="exact_owner_context_changed_before_CanInterpret";return release();}
 r.canCalled=true;r.canRaw=ops.send(action,false);if(r.canRaw<=0){r.error="exact_owner_CanInterpret_not_positive";return release();}
 if(!ops.fresh()){r.error="exact_owner_context_changed_after_CanInterpret";return release();}
 r.interpretCalled=true;r.interpretRaw=ops.send(action,true);if(r.interpretRaw<=0)r.error="exact_owner_Interpret_not_positive_inspect_effect_no_retry";
 return release();
}
struct Request{piano_tool_native::Request context;uintptr_t part=0;bool reset=false,controllers=false;std::string executor;};
static bool parse(const char*s,Request&r){
 unsigned long long root=0,hwnd=0,part=0;char action[8]{},cc[24]{},tool[16]{},selection[3000]{};int n=0;
 if(!s||strlen(s)>=3900||sscanf(s,"expected_pid=%u:expected_root=%llx:hwnd=%llx:part_id=%llx:action=%7[a-z]:controllers=%23[a-z_]:expected_tool=%15[a-z]:%n",&r.context.pid,&root,&hwnd,&part,action,cc,tool,&n)!=7||!n||!root||!hwnd||!part||!r.context.pid||(!strcmp(action,"apply")?false:strcmp(action,"reset"))||(!strcmp(cc,"preserve")?false:strcmp(cc,"native_linked"))||piano_tool::stateIndex(tool)<0)return false;
 r.context.root=root;r.context.hwnd=hwnd;r.part=part;r.reset=!strcmp(action,"reset");r.controllers=!strcmp(cc,"native_linked");strcpy_s(r.context.expected,tool);
 // Selection IDs are explicit authorization. Caller establishes selection separately; no implicit Select All.
 const char*selectionInput=s+n;if(!strncmp(selectionInput,"executor_state=",15)){char tok[65]{};int used=0;if(sscanf(selectionInput,"executor_state=%64[0-9a-f]:%n",tok,&used)!=1||strlen(tok)!=64||used!=80)return false;r.executor=tok;selectionInput+=used;}
 if(!parseFormalEditorSelectionRequest(selectionInput,true,r.context.selection)||r.context.selection.scope!=FormalSelectionScope::AllEditorMemberParts||r.context.selection.mode!=FormalSelectionMode::Replace||r.context.selection.domain!=FormalSelectionDomain::Notes||!r.context.selection.count)return false;
 return true;
}
struct Receipt {
 BridgeUnknown*project=nullptr,*history=nullptr,*entry=nullptr,*previous=nullptr,*partPin=nullptr;
 uintptr_t part=0;bool pending=false,owned=false,applied=false,redo=false,afterKnown=false,verified=false;
 part_geometry::Frame before,after;
 ~Receipt(){clear();}void clear(){auto p=project,h=history,e=entry,b=previous,t=partPin;project=history=entry=previous=partPin=nullptr;pending=owned=applied=redo=afterKnown=verified=false;if(e)e->release();if(b)b->release();if(t)t->release();if(h)h->release();if(p)p->release();}
};
static Receipt receipt;static part_geometry::Frame before,scratch,after;
static bool active(BridgeUnknown*p,void*h){auto now=currentProjectOwned();const char*e=nullptr;bool yes=now&&now==p&&checkedProjectHistory(now,&e)==h&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h));if(now)now->release();return yes;}
static bool selected(const Request&r,uintptr_t id){for(unsigned i=0;i<r.context.selection.count;++i)if(r.context.selection.ids[i]==id)return true;return false;}
static bool effect(const part_geometry::Frame&a,const part_geometry::Frame&b,const Request&r){
 if(!part_geometry::peersSame(a,b)||a.part.all.read.count!=b.part.all.read.count||a.part.all.read.count>512)return false;
 // Native timelines may be re-sorted after quantize. Match identities, never iterator indexes.
 auto normalized=std::make_unique<part_geometry::Frame>(a);auto observed=std::make_unique<part_geometry::Frame>(b);
 auto&n=*normalized;auto&o=*observed;
 for(int i=0;i<a.part.all.read.count;++i){auto id=a.part.all.read.rows[i].eventId;int j=-1,k=-1;for(int z=0;z<b.part.all.read.count;++z)if(b.part.all.read.rows[z].eventId==id)j=z;for(int z=0;z<b.curves.read.count;++z)if(b.curves.read.rows[z].eventId==id)k=z;if(j<0||k<0)return false;
  o.part.all.read.rows[i]=b.part.all.read.rows[j];o.part.childNativeStart[i]=b.part.childNativeStart[j];o.part.childNativeLength[i]=b.part.childNativeLength[j];o.part.childNativeLength[i]=b.part.childNativeLength[j];o.curves.read.rows[i]=b.curves.read.rows[k];
  const auto*extra=midiUnifiedExtra(a.part.all,id);if(!extra)return false;bool note=extra->kind==MidiUnifiedNote&&selected(r,id);bool cc=r.controllers&&(extra->kind==MidiUnifiedCC||extra->kind==MidiUnifiedPitchBend);
  if(note||cc){n.part.childNativeStart[i]=o.part.childNativeStart[i];n.part.all.read.rows[i].start=o.part.all.read.rows[i].start;n.curves.read.rows[i].start=o.curves.read.rows[i].start;
   // CC/PitchBend are points: derived generic duration is not a musical length.
   // Keep childNativeLength and every typed payload bit under the original comparison.
   if(cc){n.part.all.read.rows[i].duration=o.part.all.read.rows[i].duration;n.curves.read.rows[i].duration=o.curves.read.rows[i].duration;}
   // Apply preserves stored musical Note length; canonical seconds can change across tempo.
   if(note){n.part.all.read.rows[i].duration=o.part.all.read.rows[i].duration;n.curves.read.rows[i].duration=o.curves.read.rows[i].duration;if(r.reset)n.part.childNativeLength[i]=o.part.childNativeLength[i];}
  }
 }
 return part_geometry::same(n,o);
}
static bool top(bool applied){auto&r=receipt;if(!r.pending||!r.owned||!r.entry||!r.project||!r.history||!active(r.project,r.history)||!partLengthHistoryTransitionBinary(r.history))return false;
 return applied?bridge_edit::top<Entry>(r.history)==r.entry&&partLengthHistoryEntryState(r.entry,1):bridge_edit::top<Entry>(r.history)==r.previous&&bridge_edit::redo<Entry>(r.history)==r.entry&&partLengthHistoryEntryState(r.entry,2);
}
static void emitRows(FILE*f,const part_geometry::Frame&a,const part_geometry::Frame&b,bool known){
 fputc('[',f);for(int i=0;i<a.part.all.read.count;++i){if(i)fputc(',',f);auto&x=a.part.all.read.rows[i];auto*y=(const std::remove_reference_t<decltype(a.part.all.read.rows[0])>*)nullptr;
  for(int j=0;known&&j<b.part.all.read.count;++j)if(b.part.all.read.rows[j].eventId==x.eventId)y=&b.part.all.read.rows[j];
  const auto*extra=midiUnifiedExtra(a.part.all,x.eventId);bool note=extra&&extra->kind==MidiUnifiedNote;
  fprintf(f,"{\"event_id\":\"%llx\",\"before_start_seconds\":%.17g,\"before_duration_seconds\":",(unsigned long long)x.eventId,x.start);
  if(note)fprintf(f,"%.17g",x.duration);else fputs("null",f);
  fputs(",\"after_start_seconds\":",f);if(y)fprintf(f,"%.17g",y->start);else fputs("null",f);
  fputs(",\"after_duration_seconds\":",f);if(y&&note)fprintf(f,"%.17g",y->duration);else fputs("null",f);
  fputs(",\"start_delta_seconds\":",f);if(y)fprintf(f,"%.17g",y->start-x.start);else fputs("null",f);
  fprintf(f,",\"duration_semantics\":\"%s\"}",note?"Note_canonical_seconds":"point_event_has_no_duration");
 }fputc(']',f);
}
}
static bool quantizeContentPending(){return quantize_content::receipt.pending;}
static void quantizeContentCleanup(const char*reason){auto&r=quantize_content::receipt;if((reason&&!strcmp(reason,"bridge_stop"))||!r.pending||r.owned)r.clear();}
static void quantizeContentProjectChanged(uintptr_t id){auto&r=quantize_content::receipt;if(r.project&&(uintptr_t)r.project!=id&&r.owned)r.clear();}
static void editQuantizeContent(FILE*f,unsigned long long,const char*arg){using namespace quantize_content;Request req;if(!parse(arg,req)){noSubmission(f,"explicit_quantize_context_selection_and_controller_policy_required");return;}
 // Bind current native inputs here: preserve still requires actual linked CC off.
 // An explicit caller token additionally requires that exact prior configuration.
 const bool bindExecutor=!req.controllers||!req.executor.empty();
 uintptr_t executionImage=(uintptr_t)GetModuleHandleW(nullptr);quantize_executor_snapshot::State executionState;quantize_executor_snapshot::Pin executionPin;
 if(bindExecutor){if(!quantizeExecutionModelBinary(executionImage)||!quantizeExecutorWriteBinary(executionImage)){noSubmission(f,"exact_executor_binary_profile_required_no_submission");return;}executionState=quantize_executor_snapshot::capture(executionImage,nativeWindowContextRead);auto check=quantize_executor_snapshot::capture(executionImage,nativeWindowContextRead);if(!quantize_executor_snapshot::same(executionState,check)){noSubmission(f,"quantize_current_executor_configuration_unavailable_or_changed_no_submission");return;}if(!req.executor.empty()&&quantize_executor_snapshot::token(executionState,req.context.pid,req.context.root)!=req.executor){noSubmission(f,"expected_executor_snapshot_mismatch_no_submission");return;}if(!req.controllers&&executionState.cc()!=0){noSubmission(f,"controller_preserve_requires_Move_MIDI_Controllers_off_no_submission");return;}if(!executionPin.acquire(executionImage,executionState)){noSubmission(f,"quantize_current_executor_model_retention_failed_no_submission");return;}}
 auto executorFresh=[&](){return !bindExecutor||quantize_executor_snapshot::same(executionState,quantize_executor_snapshot::capture(executionImage,nativeWindowContextRead));};
 auto pending=collectNativeOrdinaryEditPending();if(pending.any()){noSubmission(f,"finish_pending_receipts_before_quantize_selection_can_be_retained_separately");return;}
 piano_tool_native::Capture context(req.context);piano_tool::State tool;if(!context.get(tool)||tool.graph[5]!=req.part){noSubmission(f,context.error?context.error:"fresh_expected_Part_identity_mismatch");return;}
 auto selection=std::make_unique<FormalEditorSelectionSession>();if(!selection->initialize(req.context.selection,true)||!selection->allKnown||!selection->fullPayload||!selection->captureAfter()){noSubmission(f,selection->error?selection->error:"complete_known_editor_selection_required");return;}
 unsigned matches=0;for(unsigned i=0;i<selection->rowCount;++i){auto&x=selection->afterAll[i];bool wanted=x.partId==req.part&&selected(req,x.eventId);if(x.selected!=wanted){noSubmission(f,"exact_explicit_selected_Notes_required_no_selected_other_events_or_Parts");return;}if(wanted){if(x.family!=2){noSubmission(f,"explicit_target_is_not_Note");return;}++matches;}}if(matches!=req.context.selection.count){noSubmission(f,"explicit_selected_Note_identity_membership_mismatch");return;}
 auto project=context.projectPin;const char*error=nullptr;void*history=checkedProjectHistory(project,&error);auto h=(const unsigned char*)GetModuleHandleW(nullptr);if(!history||!partLengthHistoryTransitionBinary(history)||!active(project,history)||!part_geometry::capture(project,req.part,h,before)){noSubmission(f,error?error:"complete_known_project_MIDI_Part_frames_required");return;}
 for(auto&peer:before.peers)if(peer.container==before.container){noSubmission(f,"shared_content_aliases_not_yet_authorized_quantize_refused");return;}
 auto&r=receipt;r.clear();r.project=nlPinProject(project);r.history=nlPinHistory(history,h);r.part=req.part;r.partPin=nlPinPart((void*)req.part,h);auto previous=bridge_edit::top<Entry>(history);r.previous=previous?partLengthRetainHistoryEntry(previous):nullptr;
 if(!r.project||!r.history||!r.partPin||(previous&&!r.previous)){r.clear();noSubmission(f,"quantize_identity_history_pins_failed_before_Interpret");return;}
 if(!part_geometry::capture(project,req.part,h,scratch)||!part_geometry::same(before,scratch)||!selection->captureAfter()||!formalKnownSelectionEqual(selection->all,selection->afterAll,selection->rowCount)||!active(project,history)||bridge_edit::top<Entry>(history)!=previous){r.clear();noSubmission(f,"quantize_preflight_changed_before_Interpret");return;}
 Native native(context);native.guard=[&]{return executorFresh()&&active(project,history)&&bridge_edit::top<Entry>(history)==previous&&part_geometry::capture(project,req.part,h,scratch)&&part_geometry::same(before,scratch)&&selection->captureAfter()&&formalKnownSelectionEqual(selection->all,selection->afterAll,selection->rowCount);};auto action=runQuantizeAction(native,req.reset?"Undo Quantize":"Quantize");bool attempted=action.interpretCalled;
 bool read=part_geometry::capture(project,req.part,h,after);bool same=active(project,history);void*entry=same?bridge_edit::top<Entry>(history):nullptr;selection->identityGuardOnly=true;bool selectionSame=selection->captureAfter()&&formalKnownSelectionEqual(selection->all,selection->afterAll,selection->rowCount);bool executionAfter=executorFresh();bool okay=read&&effect(before,after,req)&&selectionSame&&executionAfter;bool changed=read&&!part_geometry::same(before,after);
 bool owned=attempted&&same&&entry&&entry!=previous&&partLengthHistoryEntryState(entry,1);r.entry=owned?partLengthRetainHistoryEntry(entry):nullptr;owned=owned&&r.entry&&active(project,history)&&bridge_edit::top<Entry>(history)==entry;
 r.pending=attempted&&(changed||!read||entry!=previous||!same||!selectionSame||!executionAfter||action.error);r.owned=owned;r.applied=owned;r.afterKnown=read;r.verified=okay&&attempted;r.before=before;if(read)r.after=after;
 if(bindExecutor){fputs("\"bound_execution_snapshot\":",f);quantize_executor_snapshot::emit(f,executionState,req.context.pid,req.context.root);fprintf(f,",\"executor_snapshot_guarded_before_Can_and_Interpret\":true,\"executor_model_retained_during_action\":true,\"executor_snapshot_unchanged_after_action\":%s,",executionAfter?"true":"false");}
 fprintf(f,"\"action_release_called\":%s,\"action_release_raw\":%u,\"native_action_remaining_references\":%u,\"remaining_references_are_async_proof\":false,\"controller_policy_is_execution_configuration\":false,",action.released?"true":"false",action.releaseRaw,action.releaseRaw);
 fprintf(f,"\"ok\":%s,\"submitted\":%s,\"Interpret_called\":%s,\"CanInterpret_raw\":%d,\"Interpret_raw\":%d,\"changed\":%s,\"effect_verified\":%s,\"selection_preserved\":%s,\"independent_known_MIDI_project_frames_complete\":%s,\"undo_available\":%s,\"receipt_preserved\":%s,\"unowned_result\":%s,\"time_basis\":\"project_canonical_seconds\",\"length_invariant\":\"Apply_preserves_stored_native_musical_length_not_seconds_across_tempo\",\"settings_policy\":\"%s\",\"configuration_source\":\"native_execution_recipient_current_state\",\"panel_configuration_binding_verified\":false,\"configuration_lifetime_verified\":%s,\"Message_recipient_role\":\"retained_MTime_primary\",\"Message_method_rva\":\"3732ef0\",\"native_registered_command\":\"%s\",\"controller_policy\":\"%s\",\"history_receipt_kind\":\"observed_synchronous_action_entry_not_tool_authored_label\",\"reset_is_history_Undo\":false,\"automatic_retry\":false,\"save_called\":false,\"all_downstream_callbacks_target_fixed_verified\":false,\"nested_NoteExpression_or_non_MIDI_domains_verified\":false,\"event_effects\":",!action.error&&native.originalPostNotifyCalled&&okay?"true":"false",attempted?"true":"false",attempted?"true":"false",action.canRaw,action.interpretRaw,changed?"true":"false",okay&&attempted?"true":"false",selectionSame?"true":"false",read?"true":"false",owned?"true":"false",r.pending?"true":"false",r.pending&&!owned?"true":"false",req.executor.empty()?"current_host_quantize_configuration_not_modified":"explicit_executor_snapshot",bindExecutor?"true":"false",req.reset?"Undo Quantize":"Quantize",req.controllers?"native_linked_CC_and_PitchBend_in_explicit_Part":"preserve_all_controller_positions");emitRows(f,before,after,read);fputs(",\"error\":",f);jsonString(f,action.error?action.error:native.error?native.error:!okay?"quantize_effect_or_selection_preservation_failed":nullptr);fputc('}',f);if(!r.pending)r.clear();
}
static void controlQuantizeContent(FILE*f,const char*mode){using namespace quantize_content;auto&r=receipt;if(!strcmp(mode,"inspect")){fprintf(f,"\"ok\":true,\"receipt_preserved\":%s,\"unowned_result\":%s,\"applied\":%s,\"redo\":%s,\"undo_available\":%s,\"automatic_retry\":false}",r.pending?"true":"false",r.pending&&!r.owned?"true":"false",r.applied?"true":"false",r.redo?"true":"false",r.applied&&top(true)?"true":"false");return;}
 bool undo=!strcmp(mode,"undo"),redo=!strcmp(mode,"redo"),retain=!strcmp(mode,"retain");if(!r.pending||!r.owned||!r.afterKnown||!top(r.applied)||(undo&&!r.applied)||(redo&&!r.redo)){controlError(f,"quantize_exact_observed_entry_and_known_frame_required_no_blind_history");return;}
 auto image=(const unsigned char*)GetModuleHandleW(nullptr);if(!part_geometry::capture(r.project,r.part,image,scratch)||!part_geometry::same(r.applied?r.after:r.before,scratch)){controlError(f,"quantize_complete_known_frame_changed_since_action");return;}
 if(retain){if(!r.verified){controlError(f,"unverified_quantize_effect_cannot_be_retained");return;}r.clear();fputs("\"ok\":true,\"receipt_released\":true,\"saved\":false,\"history_command_called\":false}",f);return;}
 if(!undo&&!redo){controlError(f,"invalid_quantize_control");return;}bool invoked=slot<Flag>(r.history,undo?5:6)(r.history);bool read=part_geometry::capture(r.project,r.part,image,scratch);bool restored=invoked&&active(r.project,r.history)&&read&&part_geometry::same(undo?r.before:r.after,scratch)&&slot<Entry>(r.history,undo?8:7)(r.history)==r.entry&&partLengthHistoryEntryState(r.entry,undo?2:1);if(restored&&undo){auto boundary=bridge_edit::top<Entry>(r.history);auto pin=boundary?partLengthRetainHistoryEntry(boundary):nullptr;if(boundary&&!pin)restored=false;else{if(r.previous)r.previous->release();r.previous=pin;}}if(restored){bool wasVerified=r.verified;r.applied=!undo;r.redo=undo&&wasVerified;if(undo)r.verified=true;}
 fprintf(f,"\"ok\":%s,\"history_command_called\":true,\"full_known_MIDI_frame_restored\":%s,\"receipt_preserved\":true,\"undo_available\":%s,\"redo_available\":%s,\"automatic_retry\":false}",restored?"true":"false",restored?"true":"false",r.applied&&top(true)?"true":"false",r.redo&&top(false)?"true":"false");
}
