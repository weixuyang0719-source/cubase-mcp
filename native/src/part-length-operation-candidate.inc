#include "bridge-edit-ambient.hpp"
#ifndef PART_LENGTH_PLAN
#define PART_LENGTH_PLAN planExistingMidiPartLength
#endif
#pragma once
#ifndef PART_LENGTH_READBACK
#define PART_LENGTH_READBACK verifyExistingMidiPartLengthReadback
#endif
// Include after existing PartStartFrame/capturePartStartFrame and part-length planner.
static PartStartFrame partLengthBefore,partLengthQueued,partLengthAfter;
struct PartLengthReceipt{uintptr_t project=0,history=0,entry=0,previous=0,part=0;wchar_t label[256]={};PartStartFrame before,after;bool valid=false,afterComplete=false,redoValid=false,redoEligible=false;BridgeUnknown*entryReference=nullptr,*previousReference=nullptr;};
static PartLengthReceipt partLengthReceipt;static unsigned long long partLengthSerial=0;
#include "part-length-history-transition.inc"
static void clearPartLengthReceipt(){auto&r=partLengthReceipt;r.valid=false;r.redoValid=false;r.redoEligible=false;r.afterComplete=false;
 auto entry=r.entryReference,previous=r.previousReference;r.entryReference=r.previousReference=nullptr;
 if(entry)PART_LENGTH_RELEASE_HISTORY(entry);if(previous)PART_LENGTH_RELEASE_HISTORY(previous);}

static bool parseMidiPartLengthRequest(const char*argument,MidiNoteTimeRequest&req,bool&protect){protect=false;char body[4096]={};size_t used=0;bool seen=false;if(!argument||!*argument||strlen(argument)>=4000)return false;for(const char*c=argument;*c;){const char*end=strchr(c,':');size_t n=end?(size_t)(end-c):strlen(c);if(!n)return false;if(n>=16&&!strncmp(c,"boundary_policy=",16)){if(seen)return false;seen=true;if(n==32&&! compat_pins::compare(c+16,"protect_contents",16))protect=true;else if(n!=29|| compat_pins::compare(c+16,"allow_outside",13))return false;}else{if(used+n+10>=sizeof(body))return false;if(used)body[used++]=':';memcpy(body+used,c,n);used+=n;body[used]=0;}if(!end)break;c=end+1;if(!*c)return false;}strcat_s(body,":index=0");return parseMidiNoteTimeRequest(body,req)&&!req.hasStart&&req.hasDuration&&!req.hasEvent;}
static void editMidiPartLength(FILE*f,unsigned long long requestId,const char*argument){
 // Reuse strict selector/time parser, adding a synthetic index solely for syntax; no child is edited.
 MidiNoteTimeRequest req;bool protect=false;if(!parseMidiPartLengthRequest(argument,req,protect)){controlError(f,"part_length_only_explicit_selector_required");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);BridgeUnknown*project=currentProjectOwned(),*edit=nullptr,*previousReference=nullptr;MidiCensusFind find;void*history=nullptr,*previous=nullptr;bool submitted=false,precommit=false;const char*error=nullptr;
 auto cleanup=[&]{if(previousReference)PART_LENGTH_RELEASE_HISTORY(previousReference);if(edit)edit->release();releaseMidiCensusFind(find);if(project)project->release();};auto fail=[&](const char*e){fprintf(f,"\"ok\":false,\"error\":");jsonString(f,e);fprintf(f,",\"submitted\":%s,\"undo_available\":%s}",submitted?"true":"false",partLengthReceipt.valid?"true":"false");cleanup();};
 if(partLengthReceipt.valid){fail("previous_part_length_receipt_requires_undo_or_explicit_reconcile");return;}if(!project){fail("no_current_project");return;}history=checkedProjectHistory(project,&error);if(!history||bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail(error?error:"history_inhibited_or_grouped");return;}const bool takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));/*build 45*/if(!PART_LENGTH_HISTORY_BINARY(history)){fail("unsupported_project_history_transition_profile");return;}previous=bridge_edit::top<Entry>(history);if(previous&&!supportedHistoryEntry(previous)){fail("unsupported_previous_history");return;}if(previous){previousReference=PART_LENGTH_RETAIN_HISTORY(previous);if(!previousReference){fail("previous_history_entry_retain_unavailable");return;}}
 auto same=[&]{auto p=currentProjectOwned();const char*e=nullptr;bool ok=p&&p==project&&checkedProjectHistory(p,&e)==history;if(p)p->release();return ok;};
 if(!midiNoteTimeResolve(project,req.part,find)){fail("fresh_concrete_part_resolution_failed");return;}uintptr_t part=(uintptr_t)find.event;
 if(!capturePartStartFrame(project,part,host,partLengthBefore)){fail("whole_part_native_payload_before_incomplete");return;}if(req.duration==partLengthBefore.all.partDuration){fail("no_change_requested");return;}
 auto plan=PART_LENGTH_PLAN(find,partLengthBefore,host,req.duration);if(!plan.available){fputs("\"part_length_plan\":",f);emitMidiPartLengthPlanDiagnostic(f,plan);fputc(',',f);fail(plan.error);return;}if(plan.nativeLength==partLengthBefore.nativeLength){fail("no_native_length_change_requested");return;}if(protect&&!partLengthContainsNativeContent(partLengthBefore,plan)){fail("requested_part_length_excludes_stored_content");return;}
 if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,reinterpret_cast<void**>(&edit))!=OK||!edit){fail("aggregate_unavailable");return;}if(slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,host)){fail("aggregate_mode_zero_required");return;}
 auto stage=stageExistingConcreteMidiPartTime(find.event,find.parentContext,edit,host,false,0,true,plan.stagingLength);
 precommit=capturePartStartFrame(project,part,host,partLengthQueued)&&partLengthFramesEqual(partLengthBefore,partLengthQueued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==previous;if(stage.error||!precommit){fail(stage.error?stage.error:"part_stage_changed_before_submit");return;}
 if(partLengthSerial==~0ULL){fail("label_serial_exhausted");return;}wchar_t label[256]={};swprintf_s(label,L"Codex existing Part length %lu %llu %llu",GetCurrentProcessId(),requestId,++partLengthSerial);bridge_edit::submit(edit,project,label);submitted=true;
 void*top=bridge_edit::top<Entry>(history);bool owned=same()&&top&&top!=previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));bool read=capturePartStartFrame(project,part,host,partLengthAfter);bool effect=read&&partLengthAfter.nativeLength==plan.nativeLength&&partLengthAfter.all.partDuration==plan.canonicalLength&&PART_LENGTH_READBACK(project,part,host,partLengthAfter,plan)&&partLengthFramesEqual(partLengthBefore,partLengthAfter,true)&&(!protect||partLengthContainsNativeContent(partLengthAfter,plan));
 if(owned){clearPartLengthReceipt();auto&r=partLengthReceipt;r.entryReference=PART_LENGTH_RETAIN_HISTORY(top);r.previousReference=previousReference;previousReference=nullptr;r.redoEligible=effect&&r.entryReference&&(!previous||r.previousReference);r.project=(uintptr_t)project;r.history=(uintptr_t)history;r.entry=(uintptr_t)top;r.previous=(uintptr_t)previous;r.part=part;wcscpy_s(r.label,label);r.before=partLengthBefore;r.afterComplete=read;if(read)r.after=partLengthAfter;r.valid=true;}
 fputs("\"part_length_plan\":",f);emitMidiPartLengthPlanDiagnostic(f,plan);fputc(',',f); fprintf(f,"\"boundary_policy\":");jsonString(f,protect?"protect_contents":"allow_outside");fputc(',',f);fprintf(f,"\"planned_native_length\":%.17g,\"planned_canonical_length_seconds\":%.17g,\"planned_project_end_seconds\":%.17g,",plan.nativeLength,plan.canonicalLength,plan.canonicalEnd);fprintf(f,"\"ok\":%s,\"submitted\":true,\"precommit_unchanged\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"undo_available\":%s,\"requested_length_seconds\":%.17g,\"before_length_seconds\":%.17g,\"after_length_seconds\":",(owned||takeRec)&&effect?"true":"false",owned?"true":"false",effect?"true":"false",read?"true":"false",owned?"true":"false",req.duration,partLengthBefore.all.partDuration);if(read)fprintf(f,"%.17g",partLengthAfter.all.partDuration);else fputs("null",f);emitMidiPartResolution(f,find);if(takeRec&&!owned)bridge_edit::takeReplyFields(f,effect,read&&!effect&&partLengthFramesEqual(partLengthBefore,partLengthAfter),true,false);fputs(",\"policy\":\"normal_sizing_right_boundary; outside_payload_preserved_by_default; native_planned_part_length; fixed_part_origin; unchanged_known_mixed_scalar_and_native_payload; exact_native_length; exact_stored_and_canonical_endpoints; recover_owned_effect_failure\",\"persistence\":\"unassessed\"}",f);cleanup();}
static void undoMidiPartLength(FILE*f){
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto&r=partLengthReceipt;
 if(!r.valid){controlError(f,"no_owned_part_length_receipt");return;}
 auto project=currentProjectOwned();const char*error=nullptr;void*h=project?checkedProjectHistory(project,&error):nullptr;
 void*top=h?bridge_edit::top<Entry>(h):nullptr;
 bool owned=project&&(uintptr_t)project==r.project&&(uintptr_t)h==r.history&&top&&(uintptr_t)top==r.entry&&
  supportedHistoryEntry(top)&&ownedHistoryLabel(top,r.label)&&PART_LENGTH_HISTORY_BINARY(h)&&
  PART_LENGTH_ENTRY_STATE(top,1)&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h));
 if(!owned){if(project)project->release();controlError(f,"owned_part_length_not_current_top");return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);
 bool current=capturePartStartFrame(project,r.part,host,partLengthQueued);
 if(!current||(r.afterComplete&&!partLengthFramesEqual(r.after,partLengthQueued))){
  project->release();controlError(f,"part_changed_since_receipt_or_read_incomplete");return;}
 bool invoked=bridge_edit::step<Flag>(h,5);
 bool read=capturePartStartFrame(project,r.part,host,partLengthQueued);
 auto fresh=currentProjectOwned();const char*freshError=nullptr;
 bool same=fresh&&fresh==project&&checkedProjectHistory(fresh,&freshError)==h;if(fresh)fresh->release();
 uintptr_t remaining=(uintptr_t)bridge_edit::top<Entry>(h);
 bool restored=invoked&&same&&read&&partLengthFramesEqual(r.before,partLengthQueued)&&
  !bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(uintptr_t)bridge_edit::redo<Entry>(h)==r.entry&&PART_LENGTH_ENTRY_STATE((void*)r.entry,2);
 // Native Undo may legitimately leave no previous entry after history-limit pruning.
 // Observe the actual formal top, pin it, then recheck the boundary; do not infer node layout.
 BridgeUnknown*remainingReference=nullptr;
 if(restored&&r.redoEligible&&r.afterComplete&&remaining)remainingReference=PART_LENGTH_RETAIN_HISTORY((void*)remaining);
 bool stable=restored&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(uintptr_t)bridge_edit::top<Entry>(h)==remaining&&
  (uintptr_t)bridge_edit::redo<Entry>(h)==r.entry&&PART_LENGTH_ENTRY_STATE((void*)r.entry,2);
 bool redoAvailable=stable&&r.redoEligible&&r.afterComplete&&(!remaining||remainingReference);
 bool boundaryChanged=stable&&remaining!=r.previous;
 if(stable){
  auto old=r.previousReference;r.previousReference=remainingReference;remainingReference=nullptr;
  r.previous=remaining;r.valid=false;r.redoValid=redoAvailable;
  if(old)PART_LENGTH_RELEASE_HISTORY(old);
 }
 if(remainingReference)PART_LENGTH_RELEASE_HISTORY(remainingReference);
 fprintf(f,"\"ok\":%s,\"undo_called\":%s,\"restored_before_snapshot\":%s,\"native_undo_verified\":%s,\"redo_available\":%s,\"observed_previous_boundary_changed\":%s}",
  stable?"true":"false",invoked?"true":"false",stable?"true":"false",stable?"true":"false",
  redoAvailable?"true":"false",boundaryChanged?"true":"false");
 project->release();
 if(stable&&!redoAvailable)clearPartLengthReceipt();
}

// Lifecycle clears snapshots and releases retained history references on the serialized host thread.
static void partLengthReceiptOnProjectIdentityChanged(uintptr_t freshProjectToken){if((partLengthReceipt.valid||partLengthReceipt.redoValid)&&partLengthReceipt.project!=freshProjectToken)clearPartLengthReceipt();}
static void partLengthReceiptOnBridgeShutdown(){clearPartLengthReceipt();}

// Redo and finalization use the same retained entry and complete snapshots as the original edit.
static void redoMidiPartLength(FILE*f){
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto&r=partLengthReceipt;
 if(!r.redoValid||r.valid||!r.redoEligible||!r.afterComplete){controlError(f,"no_owned_part_length_redo_receipt");return;}
 auto project=currentProjectOwned();const char*error=nullptr;void*h=project?checkedProjectHistory(project,&error):nullptr;
 bool owned=project&&(uintptr_t)project==r.project&&(uintptr_t)h==r.history&&PART_LENGTH_HISTORY_BINARY(h)&&
  !bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(uintptr_t)bridge_edit::top<Entry>(h)==r.previous&&(uintptr_t)bridge_edit::redo<Entry>(h)==r.entry&&
  PART_LENGTH_ENTRY_STATE((void*)r.entry,2)&&ownedHistoryLabel((void*)r.entry,r.label,2);
 if(!owned){if(project)project->release();controlError(f,"owned_part_length_not_current_redo_top");return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);
 if(!capturePartStartFrame(project,r.part,host,partLengthQueued)||!partLengthFramesEqual(r.before,partLengthQueued)){
  project->release();controlError(f,"part_changed_since_owned_undo");return;}
 bool invoked=bridge_edit::step<Flag>(h,6);
 auto fresh=currentProjectOwned();const char*freshError=nullptr;bool same=fresh&&fresh==project&&checkedProjectHistory(fresh,&freshError)==h;
 if(fresh)fresh->release();
 bool nowOwned=same&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(uintptr_t)bridge_edit::top<Entry>(h)==r.entry&&
  PART_LENGTH_ENTRY_STATE((void*)r.entry,1)&&ownedHistoryLabel((void*)r.entry,r.label);
 bool read=capturePartStartFrame(project,r.part,host,partLengthQueued);
 bool effect=nowOwned&&read&&partLengthFramesEqual(r.after,partLengthQueued);
 if(nowOwned){r.valid=true;r.redoValid=false;r.redoEligible=invoked&&effect;r.afterComplete=read;if(read)r.after=partLengthQueued;}
 fprintf(f,"\"ok\":%s,\"redo_called\":true,\"redo_result\":%s,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"native_redo_verified\":%s,\"undo_available\":%s,\"redo_available\":%s,\"recovery_only_receipt\":%s}",
  invoked&&effect?"true":"false",invoked?"true":"false",nowOwned?"true":"false",effect?"true":"false",read?"true":"false",
  invoked&&effect?"true":"false",r.valid?"true":"false",r.redoValid?"true":"false",nowOwned&&(!invoked||!effect)?"true":"false");
 project->release();
}
static void retainMidiPartLength(FILE*f){
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto&r=partLengthReceipt;
 if((!r.valid&&!r.redoValid)||!r.redoEligible||!r.afterComplete){controlError(f,"no_verified_part_length_state_to_retain");return;}
 auto project=currentProjectOwned();const char*error=nullptr;void*h=project?checkedProjectHistory(project,&error):nullptr;
 bool applied=r.valid;bool owned=project&&(uintptr_t)project==r.project&&(uintptr_t)h==r.history&&PART_LENGTH_HISTORY_BINARY(h)&&
  !bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&ownedHistoryLabel((void*)r.entry,r.label,applied?1:2)&&
  (applied?((uintptr_t)bridge_edit::top<Entry>(h)==r.entry&&PART_LENGTH_ENTRY_STATE((void*)r.entry,1)):
           ((uintptr_t)bridge_edit::top<Entry>(h)==r.previous&&(uintptr_t)bridge_edit::redo<Entry>(h)==r.entry&&PART_LENGTH_ENTRY_STATE((void*)r.entry,2)));
 bool read=owned&&capturePartStartFrame(project,r.part,(const unsigned char*)GetModuleHandleW(nullptr),partLengthQueued);
 bool exact=read&&partLengthFramesEqual(applied?r.after:r.before,partLengthQueued);
 if(project)project->release();
 if(!exact){controlError(f,"owned_part_length_state_changed_before_retain");return;}
 clearPartLengthReceipt();
 fprintf(f,"\"ok\":true,\"retained_state\":\"%s\",\"receipt_released\":true,\"project_content_changed\":false,\"history_command_called\":false,\"saved\":false,\"owned_undo_available\":false,\"owned_redo_available\":false}",applied?"applied":"undone");
}
