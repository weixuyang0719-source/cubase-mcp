#include "bridge-edit-ambient.hpp"
#include "midi-content-core.hpp"
#include "midi-note-transform-core.hpp"
#include "midi-note-mute-operation.inc"
#include "midi-note-velocity-core.hpp"
#include "midi-cc-values-core.hpp"
#include "midi-note-release-batch-core.hpp"
#include "midi-processing-dynamic-operation.inc"
// Include after NativeActivationRuntime + all existing Part/event transaction components.
// No new native ABI. Owns only request-local references; underlying receipts remain authoritative.
// Exact-ID Erase accepts only the already source-qualified complete known-family frame.
// This does not change Trim, Note/CC writers, shared acknowledgement or delete transaction.
static bool midiContentLegacyEraseTargetsKnown(const MidiNoteRead&read,const ExistingDeleteRequest&r){for(int i=0;i<r.count;++i){auto row=midiNoteTimeRow(read,r.ids[i]);if(!row||(!row->vtableMatchesNoteClass&&!row->isController))return false;}return true;}
static const char*midiContentKnownEraseTargets(const MidiUnifiedSnapshot&s,const ExistingDeleteRequest&r,uintptr_t part){
 if(!s.complete||s.partId!=part||s.extraCount!=s.read.count)return "complete_known_mixed_family_Part_frame_required_for_erase";
 for(int i=0;i<s.read.count;++i){auto*x=midiUnifiedExtra(s,s.read.rows[i].eventId);if(!x||x->kind<MidiUnifiedNote||x->kind>MidiUnifiedSysex)return "unsupported_event_family_in_complete_erase_frame";}
 if(r.count<1||r.count>bridge_ceiling::kRequestItems)return "explicit_erase_ID_count_required";
 std::unordered_set<uintptr_t> seen;
 for(int i=0;i<r.count;++i){if(!r.ids[i])return "nonzero_explicit_erase_ID_required";if(!seen.insert(r.ids[i]).second)return "duplicate_erase_ID";auto*row=midiNoteTimeRow(s.read,r.ids[i]);auto*x=midiUnifiedExtra(s,r.ids[i]);if(!row||!x)return "erase_target_not_in_fresh_qualified_Part";}
 return nullptr;
}
struct MidiContentBackend{
 midi_processing_dynamic::Request dynamicRequest;std::shared_ptr<midi_processing_dynamic::Protection> dynamicProtection;
 FILE*f=nullptr;BridgeUnknown*project=nullptr;MidiCensusFind find;MidiNoteReadArgument selector;
 ExistingPartInsertRequest insert;ExistingDeleteRequest erase;MidiNoteBatchRequest notes;MidiNoteTimeRequest boundary;bool protect=false; midi_note_transform::Request transform;std::shared_ptr<midi_note_transform::Protection> protection;std::unique_ptr<MidiUnifiedSnapshot> transformBefore; midi_note_mute::Request mute;std::shared_ptr<midi_note_mute::Protection> muteProtection; midi_note_velocity::Request velocityRequest;std::shared_ptr<midi_note_velocity::Protection> velocityProtection; midi_release_batch::Request releaseRequest;std::shared_ptr<midi_release_batch::Protection> releaseProtection; midi_cc_values::Request ccRequest;std::shared_ptr<midi_cc_values::Protection> ccProtection;
 ~MidiContentBackend(){releaseMidiCensusFind(find);if(project)project->release();}
 uint32_t pid(){return GetCurrentProcessId();}
 const char*parsePayload(const MidiContentRequest&r){
  if(r.action==MidiContentAction::Draw){auto e=parseExistingPartInsertWire(r.body.c_str(),insert);if(e)return e;selector.hasPartPath=true;selector.partPathLength=insert.pathCount;for(int i=0;i<insert.pathCount;++i)selector.partPath[i]=insert.path[i];selector.hasPartId=insert.partId!=0;selector.partId=insert.partId;}
  else if(r.action==MidiContentAction::Erase){if(!parseExistingDeleteRequest(r.body.c_str(),erase))return "explicit_erase_part_and_event_ids_required";selector=erase.part;}
  else if(r.action==MidiContentAction::TrimNotes){if(!parseMidiNoteBatchRequest(r.body.c_str(),notes))return notes.error;selector=notes.part;for(int i=0;i<notes.count;++i)if(!notes.items[i].length||notes.items[i].move||notes.items[i].pitch||notes.items[i].velocity)return "note_tail_trim_requires_duration_only_no_move_pitch_velocity";}
  else if(r.action==MidiContentAction::TransformNotes){if(!midi_note_transform::parse(r.body,transform))return "explicit_transform_ids_semitones_and_velocity_delta_required";selector=transform.scope.part;}
  else if(midi_processing_dynamic::supported(r.action)){if(!midi_processing_dynamic::parse(r,dynamicRequest))return "explicit_dynamic_processing_scope_required";selector=dynamicRequest.part;}
  else if(r.action==MidiContentAction::MuteNotes||r.action==MidiContentAction::InspectMute){if(!midi_note_mute::parse(r.body,mute,r.action==MidiContentAction::InspectMute))return "explicit_mute_scope_mode_and_Note_IDs_required";selector=mute.scope.part;}
  else if(r.action==MidiContentAction::ResizeLeft){if(!parseNormalLeftRequest(r.body.c_str(),boundary))return "normal_left_start_only_required";selector=boundary.part;}
  else{if(!parseMidiPartLengthRequest(r.body.c_str(),boundary,protect))return "normal_right_length_and_boundary_policy_required";selector=boundary.part;}
  return selector.hasPartPath&&selector.hasPartId&&!selector.hasPart?nullptr:"fresh_PartPath_and_PartID_both_required_no_name_selection";
 }
 const char*active(const MidiContentRequest&r){NATIVE_ACTIVATION_RUNTIME runtime;auto a=runtime.snapshot();auto broker=runtime.brokerRoot();auto z=runtime.snapshot();if(!nativeActivationSameRegistry(a,z)||!runtime.brokerAvailable()||broker!=a.activeRoot||broker!=r.root)return "stable_broker_engine_active_project_match_required";auto pending=collectNativeOrdinaryEditPending();return r.action!=MidiContentAction::InspectMute&&pending.any()?"pending_tool_transactions_finish_before_content_edit":nullptr;}
 const char*open(const MidiContentRequest&r){if(auto e=active(r))return e;project=currentProjectOwned();if(!project||(uintptr_t)project!=r.root)return "current_project_root_identity_mismatch";if(!midiNoteTimeResolve(project,selector,find)||(uintptr_t)find.event!=selector.partId)return "fresh_part_path_identity_membership_mismatch";return nullptr;}
 const char*validateTargets(const MidiContentRequest&r){
  if(r.action==MidiContentAction::TransformNotes){transformBefore=std::make_unique<MidiUnifiedSnapshot>();const char*error=nullptr;if(!midiUnifiedPartSnapshot(project,selector.partId,(const unsigned char*)GetModuleHandleW(nullptr),*transformBefore,&error))return error?error:"complete_known_transform_source_required";if(auto e=midi_note_transform::plan(*transformBefore,transform,notes))return e;protection=std::make_shared<midi_note_transform::Protection>();protection->pid=r.pid;protection->root=r.root;protection->part=selector.partId;protection->count=notes.count;for(int i=0;i<notes.count;++i)protection->items[i]=notes.items[i];if(!part_geometry::capture(project,selector.partId,(const unsigned char*)GetModuleHandleW(nullptr),protection->before)||!midiUnifiedEqual(*transformBefore,protection->before.part.all))return "all_known_MIDI_Parts_CCshape_and_transform_source_frame_required";for(auto&p:protection->before.peers)if(p.container==protection->before.container)return "shared_contents_refused_before_relative_transform";return nullptr;}
  if(r.action==MidiContentAction::MuteNotes||r.action==MidiContentAction::InspectMute){muteProtection=std::make_shared<midi_note_mute::Protection>();auto&p=*muteProtection;p.pid=r.pid;p.root=r.root;p.part=selector.partId;if(!p.captureBefore(project))return "complete_known_Part_CCshape_and_formal_Note_mute_frame_required";if(r.action==MidiContentAction::MuteNotes)for(auto&peer:p.before.peers)if(peer.container==p.before.container)return "shared_contents_refused_before_Note_mute";return p.plan(mute,notes);}
  if(midi_processing_dynamic::supported(r.action)){dynamicProtection=std::make_shared<midi_processing_dynamic::Protection>();auto&p=*dynamicProtection;p.pid=r.pid;p.root=r.root;p.request=dynamicRequest;return p.prepare(project);}
  if(r.action!=MidiContentAction::Erase&&r.action!=MidiContentAction::TrimNotes)return nullptr;
  MidiNoteRead read;if(!midiNoteTimeSnapshot(project,selector.partId,read))return "complete_known_midi_part_snapshot_required";
  if(r.action==MidiContentAction::Erase){if(midiContentLegacyEraseTargetsKnown(read,erase))return nullptr;auto frame=std::make_unique<MidiUnifiedSnapshot>();const char*error=nullptr;if(!midiUnifiedPartSnapshot(project,selector.partId,(const unsigned char*)GetModuleHandleW(nullptr),*frame,&error))return error?error:"complete_known_mixed_family_Part_frame_required_for_erase";return midiContentKnownEraseTargets(*frame,erase,selector.partId);}
  else{for(int i=0;i<notes.count;++i){auto row=midiNoteTimeRow(read,notes.items[i].eventId);if(!row||!row->vtableMatchesNoteClass||!row->valuesRead||!row->timeRead)return "tail_trim_target_must_be_explicit_readable_Note";if(notes.items[i].duration>row->duration)return "tail_trim_cannot_extend_note_use_explicit_note_editor";}}
  return nullptr;
 }
 const char*precommit(const MidiContentRequest&r){if(auto e=active(r))return e;auto p=currentProjectOwned();bool same=p&&p==project;if(p)p->release();return same?nullptr:"project_changed_before_content_delegate";}
 void dispatch(unsigned long long id,const MidiContentRequest&r){
  fprintf(f,"\"semantic_action\":\"%s\",\"scope_guard_verified\":true,\"scope_project_root\":\"%llx\",\"scope_part_id\":\"%llx\",\"ui_selection_used\":false,\"time_basis\":\"project_canonical_seconds\",",r.actionName.c_str(),(unsigned long long)r.root,(unsigned long long)selector.partId);
  if(midi_processing_dynamic::supported(r.action)){midi_processing_dynamic::run(f,id,dynamicProtection);}else if(r.action==MidiContentAction::MuteNotes||r.action==MidiContentAction::InspectMute){auto p=muteProtection;p->emit(f,mute);if(r.action==MidiContentAction::InspectMute||!notes.count){fprintf(f,"\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":%s}",r.action==MidiContentAction::MuteNotes?"true":"false");}else runNativePlannedNotesBatchTransaction(f,id,notes,false,&p->before.part.all,[p](int phase){return p->boundary(phase);});}else if(r.action==MidiContentAction::Draw)insertIntoExistingMidiPart(f,id,r.body.c_str());else if(r.action==MidiContentAction::Erase)deleteExistingPartEvents(f,id,r.body.c_str());else if(r.action==MidiContentAction::TrimNotes)runNativePlannedNotesBatchTransaction(f,id,notes,true);else if(r.action==MidiContentAction::TransformNotes){fprintf(f,"\"transpose_semitones\":%d,\"velocity_delta\":%d,\"pitch_unit\":\"stored_MIDI_semitones\",\"velocity_unit\":\"ordinary_MIDI1_integer\",\"time_transform_requested\":false,\"implicit_selection_used\":false,\"nested_NoteExpression_preservation_verified\":false,",transform.semitones,transform.velocity);auto p=protection;runNativePlannedNotesBatchTransaction(f,id,notes,false,transformBefore.get(),[p](int phase){return p->boundary(phase);});}else if(r.action==MidiContentAction::ResizeLeft)editMidiPartNormalLeft(f,id,r.body.c_str());else editMidiPartLength(f,id,r.body.c_str());
 }
};
static void editMidiPartContent(FILE*f,unsigned long long id,const char*arg){
 MidiContentBackend backend;backend.f=f;
 // runMidiContentRequest returns errors only before dispatch; a delegate owns its reply.
 if(auto error=runMidiContentRequest(id,arg,backend)){
  fputs("\"ok\":false,\"submitted\":false,\"mutation_submitted\":false,\"submit_count\":0,\"native_submit_count\":0,\"semantic_preflight_refused\":true,\"error\":",f);
  jsonString(f,error);fputc('}',f);
 }
}
static void retainNativePlannedNotesBatch(FILE*f){
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto&r=nativePlannedNoteBatchReceipt;if(!r.valid||!nativePlannedBatchAfterComplete){controlError(f,"verified_complete_nativeplanned_batch_receipt_required");return;}
 auto p=currentProjectOwned();const char*error=nullptr;auto history=p?checkedProjectHistory(p,&error):nullptr;void*top=history?bridge_edit::top<Entry>(history):nullptr;
 bool owned=midiEventValueReceiptMatchesCurrent(r,p,history,top,history?bridge_edit::historyBusy(slot<Flag>(history,14)(history)):true,midiValueCurrentHistoryLabel);
 bool unchanged=owned&&(nativePlannedDynamicFrameCheck?nativePlannedDynamicFrameCheck(2):(midiUnifiedPartSnapshot(p,r.partId,(const unsigned char*)GetModuleHandleW(nullptr),nativePlannedBatchQueued,&error)&&midiUnifiedEqual(nativePlannedBatchReceiptAfter,nativePlannedBatchQueued)));
 auto fresh=currentProjectOwned();const char*why=nullptr;bool same=fresh&&fresh==p&&checkedProjectHistory(fresh,&why)==history;if(fresh)fresh->release();bool stillOwned=same&&midiEventValueReceiptMatchesCurrent(r,p,history,history?bridge_edit::top<Entry>(history):nullptr,history?bridge_edit::historyBusy(slot<Flag>(history,14)(history)):true,midiValueCurrentHistoryLabel);if(p)p->release();
 if(!unchanged||!stillOwned||(nativePlannedBoundaryGuard&&!nativePlannedBoundaryGuard(2))){controlError(f,"nativeplanned_after_frame_or_owned_history_changed_no_retain");return;}fputs("\"ok\":true,\"receipt_released\":true,\"project_content_changed\":false,\"history_command_called\":false,\"saved\":false",f);
 fprintf(f,",\"undo_owner\":{\"project_root\":\"%llx\",\"history\":\"%llx\",\"entry\":\"%llx\",\"label\":",
  (unsigned long long)r.projectToken,(unsigned long long)r.historyToken,(unsigned long long)r.topToken);
 emitRenameWideJson(f,r.label);fputs("}}",f);clearNativePlannedNoteBatchReceipt();
}
