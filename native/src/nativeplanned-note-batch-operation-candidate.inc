#include "bridge-edit-ambient.hpp"
#include <functional>
#include "nativeplanned-note-batch-staging-candidate.inc"
#pragma once
// Include after stage, request, value receipt helpers and midi_unified_snapshot.inc.
// Request-local interfaces only; receipt contains identity tokens and value copies.
static MidiEventValueReceiptTokens nativePlannedNoteBatchReceipt;
static std::function<bool(int)> nativePlannedBoundaryGuard;
// Optional typed receipt proof; every original Undo entry point uses this same evidence.
static std::function<bool()> nativePlannedUndoSnapshotExact;
static std::function<void(FILE*,bool)> nativePlannedUndoRestoration;
// Only dynamic value-processing receipts use this full-frame callback.
static std::function<bool(int)> nativePlannedDynamicFrameCheck;
static MidiUnifiedSnapshot nativePlannedBatchBefore,nativePlannedBatchQueued,nativePlannedBatchAfter,nativePlannedBatchExpected,nativePlannedBatchObserved,nativePlannedBatchReceiptBefore,nativePlannedBatchReceiptAfter;
static unsigned long long nativePlannedBatchSerial=0;
static bool nativePlannedBatchAfterComplete=false;
static GrowVec<NativeDurationPlan> nativePlannedBatchPlans;   // build 45: was [64]
static int nativePlannedBatchRowIndex(const MidiNoteRead&r,uintptr_t id){for(int i=0;i<r.count;++i)if(r.rows[i].eventId==id)return i;return -1;}
static void clearNativePlannedNoteBatchReceipt(){nativePlannedUndoSnapshotExact={};nativePlannedUndoRestoration={};nativePlannedDynamicFrameCheck={};nativePlannedBoundaryGuard={};clearMidiEventReceipt(nativePlannedNoteBatchReceipt);nativePlannedBatchAfterComplete=false;nativePlannedBatchReceiptBefore.complete=nativePlannedBatchReceiptAfter.complete=false;}
// New head-trim opt-in only; legacy callers retain exact ordinal equality.
static bool nativePlannedAlignMovedNotes(const MidiUnifiedSnapshot&before,MidiUnifiedSnapshot&after,const MidiNoteBatchItem*items,int count){
 if(before.read.count!=after.read.count)return false;auto moved=[&](uintptr_t id){for(int i=0;i<count;++i)if(items[i].eventId==id)return items[i].move;return false;};std::vector<uintptr_t>a,b;
 for(int i=0;i<before.read.count;++i)if(!moved(before.read.rows[i].eventId))a.push_back(before.read.rows[i].eventId);
 for(int i=0;i<after.read.count;++i)if(!moved(after.read.rows[i].eventId))b.push_back(after.read.rows[i].eventId);if(a!=b)return false;
 for(int i=0;i<before.read.count;++i){int at=nativePlannedBatchRowIndex(after.read,before.read.rows[i].eventId);if(at<0)return false;std::swap(after.read.rows[i],after.read.rows[at]);}return true;
}
static bool verifyNativePlannedBatchEffect(const MidiUnifiedSnapshot&before,const MidiUnifiedSnapshot&after,const MidiNoteBatchItem*items,int count,bool allowMovedOrder=false){
 if(!before.complete||!after.complete||!items||count<1||count>midiNoteBatchCap)return false;
 nativePlannedBatchExpected=before;nativePlannedBatchObserved=after;
 if(allowMovedOrder&&!nativePlannedAlignMovedNotes(before,nativePlannedBatchObserved,items,count))return false;
 for(int i=0;i<count;++i){const auto&t=items[i];for(int j=0;j<i;++j)if(t.eventId==items[j].eventId)return false;
  int bi=nativePlannedBatchRowIndex(nativePlannedBatchExpected.read,t.eventId),ai=nativePlannedBatchRowIndex(nativePlannedBatchObserved.read,t.eventId);
  auto*x=midiUnifiedExtra(nativePlannedBatchExpected,t.eventId);auto*y=midiUnifiedExtra(nativePlannedBatchObserved,t.eventId);
  if(bi<0||ai<0||!x||!y||x->kind!=(t.ccValue?MidiUnifiedCC:MidiUnifiedNote)||y->kind!=x->kind)return false;
  auto&b=nativePlannedBatchExpected.read.rows[bi];auto&a=nativePlannedBatchObserved.read.rows[ai];
  if(t.ccValue){if(t.move||t.length||t.pitch||t.velocity||t.mute||t.ccValueValue<0||t.ccValueValue>127)return false;b.controllerValue=t.ccValueValue;b.controllerNormalized=midiExpectedEncodedValue(t.ccValueValue);x->typedNorm=b.controllerNormalized;continue;}
  if(t.move){if(!std::isfinite(a.start)||fabs(a.start-t.start)>1e-9)return false;b.start=t.start;a.start=t.start;}
  if(t.length){if(!std::isfinite(a.duration)||fabs(a.duration-t.duration)>1e-9)return false;b.duration=t.duration;a.duration=t.duration;}
  if(t.pitch){b.pitch=t.pitchValue;x->typedWord=(unsigned short)t.pitchValue;}
  if(t.velocity){b.velocity=t.velocityValue;b.velocityNormalized=midiExpectedEncodedValue(t.velocityValue);x->typedNorm=b.velocityNormalized;}
 }
 return midiUnifiedEqual(nativePlannedBatchExpected,nativePlannedBatchObserved);
}
static void emitNativePlannedBatchRows(FILE*f,const MidiUnifiedSnapshot&s,const MidiNoteBatchItem*items,int count){
 fputc('[',f);for(int i=0;i<count;++i){if(i)fputc(',',f);int at=nativePlannedBatchRowIndex(s.read,items[i].eventId);if(at<0){fputs("null",f);continue;}const auto&r=s.read.rows[at];const auto*x=midiUnifiedExtra(s,r.eventId);
 if(x&&x->kind==MidiUnifiedCC){fprintf(f,"{\"event_id\":\"%llx\",\"kind\":\"controller\",\"controller\":%d,\"value\":%d,\"value_normalized\":%.17g,\"start\":%.17g,\"duration\":%.17g,\"ordinary_midi1_channel\":%d}",(unsigned long long)r.eventId,r.controller,r.controllerValue,r.controllerNormalized,r.start,r.duration,x->channel);continue;}
 fprintf(f,"{\"event_id\":\"%llx\",\"pitch\":%d,\"velocity\":%d,\"velocity_normalized\":%.17g,\"start\":%.17g,\"duration\":%.17g,\"ordinary_midi1_channel\":%d,\"release_velocity\":%d,\"release_normalized\":%.17g}",(unsigned long long)r.eventId,r.pitch,r.velocity,r.velocityNormalized,r.start,r.duration,x?x->channel:-1,x?x->releaseVelocity:-1,x?x->releaseNorm:0);}
 fputc(']',f);
}
// Explicit typed-field opt-in: no time/order flags; full source and boundary required.
struct NativePlannedTypedFieldAdapter{
 std::function<bool()>undoSnapshotExact;
 std::function<void(FILE*,bool)>emitUndoRestoration;
 std::function<bool(const MidiUnifiedSnapshot&,const MidiNoteBatchItem*,int)>qualify;
 std::function<MidiNoteBatchStage(BridgeUnknown*const*,BridgeUnknown*,BridgeUnknown*,const unsigned char*)>stage;
 std::function<bool(const MidiUnifiedSnapshot&,const MidiUnifiedSnapshot&)>effect;
 std::function<void(FILE*,const MidiUnifiedSnapshot&)>emit;
 const char*units=nullptr;const char*scope=nullptr;
};
static void runNativePlannedNotesBatchTransaction(FILE*f,unsigned long long id,const MidiNoteBatchRequest&sourceRequest,bool canonicalizeFixedAnchor=false,const MidiUnifiedSnapshot*expectedBefore=nullptr,std::function<bool(int)> boundaryGuard={},bool allowMovedOrder=false,bool allowZeroVelocity=false,const NativePlannedTypedFieldAdapter*typedFields=nullptr){
 MidiNoteBatchRequest request=sourceRequest;nativePlannedBatchPlans.clear();nativePlannedCanonicalMetadata.clear();nativePlannedBatchPlans.resize(size_t(request.count>0?request.count:0));nativePlannedCanonicalMetadata.resize(size_t(request.count>0?request.count:0));
 using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);auto project=currentProjectOwned();BridgeUnknown*edit=nullptr,*prior=nullptr;GrowVec<BridgeUnknown*> events;events.resize(size_t(request.count>0?request.count:0));MidiCensusFind find;bool submitted=false,precommit=false;
 auto cleanup=[&](){for(int i=0;i<request.count&&i<midiNoteBatchCap;++i)if(events[i])events[i]->release();if(edit)edit->release();if(prior)prior->release();releaseMidiCensusFind(find);if(project)project->release();};
 auto fail=[&](const char*why){clearNativePlannedNoteBatchReceipt();fputs("\"ok\":false,\"error\":",f);jsonString(f,why?why:"batch_failed");fprintf(f,",\"submitted\":%s,\"precommit_unchanged\":%s,\"effect_verified\":false",submitted?"true":"false",precommit?"true":"false");emitNativePlannedStagingSummary(f,request.items,nativePlannedBatchPlans,request.count);fputc('}',f);cleanup();};
 if(typedFields&&(!boundaryGuard||!expectedBefore||canonicalizeFixedAnchor||allowMovedOrder||!typedFields->qualify||!typedFields->stage||!typedFields->effect||!typedFields->emit)){fail("closed_typed_fields_full_source_and_boundary_required");return;}
 if(!project){fail("no_current_project");return;}if(request.count<1||request.count>midiNoteBatchCap){fail("invalid_batch_count");return;}
 if(!midiNoteTimeBinary(host)||!midiEventValueBinary(host)){fail("unsupported_batch_binary");return;}
 const char*error=nullptr;void*history=checkedProjectHistory(project,&error);if(!history){fail(error);return;}if(bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail("history_inhibited_or_grouped");return;}
 // build 46a (live d44 item 3: the product path refused during a take): written during a take like every converted
 // family -- no History bracket of its own, settled by the content read-back (takeReplyFields), no receipt.
 const bool takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 void*previous=bridge_edit::top<Entry>(history);if(previous){if(!supportedHistoryEntry(previous)){fail("unsupported_previous_history_entry");return;}prior=(BridgeUnknown*)previous;prior->addRef();}
 auto same=[&](){auto p=currentProjectOwned();const char*e=nullptr;bool ok=p&&p==project&&checkedProjectHistory(p,&e)==history;if(p)p->release();return ok;};
 if(!midiNoteTimeResolve(project,request.part,find)){fail(find.targetError?find.targetError:"part_resolution_failed");return;}uintptr_t partId=(uintptr_t)find.event;
 if(!midiUnifiedPartSnapshot(project,partId,host,nativePlannedBatchBefore,&error)){fail(error?error:"before_snapshot_incomplete");return;}
 if(expectedBefore&&!midiUnifiedEqual(*expectedBefore,nativePlannedBatchBefore)){fail("semantic_relative_transform_source_changed_before_staging");return;}
 if(typedFields)for(int i=0;i<request.count;++i){auto&t=request.items[i];if(t.move||t.length||t.pitch||t.velocity||t.mute||t.ccValue){fail("typed_fields_cannot_mix_legacy_or_time_flags");return;}}
 if(typedFields&&!typedFields->qualify(nativePlannedBatchBefore,request.items,request.count)){fail("typed_fields_source_qualification_failed");return;}
 for(int i=0;i<request.count;++i){int at=nativePlannedBatchRowIndex(nativePlannedBatchBefore.read,request.items[i].eventId);auto*x=midiUnifiedExtra(nativePlannedBatchBefore,request.items[i].eventId);
  if(at<0||!x){fail("batch_target_not_in_fresh_part");return;}if(!typedFields&&(request.items[i].ccValue?(x->kind!=MidiUnifiedCC||!nativePlannedBatchBefore.read.rows[at].isController||!nativePlannedBatchBefore.read.rows[at].controllerValuesRead):(x->kind!=MidiUnifiedNote||!nativePlannedBatchBefore.read.rows[at].vtableMatchesNoteClass||!nativePlannedBatchBefore.read.rows[at].valuesRead))){fail("batch_target_not_a_stored_note");return;}}
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);auto it=slot<Iterator>(find.event,28)(find.event);int walked=0;
 std::unordered_map<uintptr_t,int> wanted;wanted.reserve(size_t(request.count));for(int i=0;i<request.count;++i)wanted.emplace(request.items[i].eventId,i);   // build 45: one hashed walk
 if(it){while(walked++<midiNoteReadCap&&!slot<End>(it,4)(it)){auto child=slot<Next>(it,3)(it);auto hit=wanted.find((uintptr_t)child);if(hit!=wanted.end()&&!events[hit->second]){if(child)child->query(genericEventID,(void**)&events[hit->second]);}}it->release();}
 for(int i=0;i<request.count;++i)if(!events[i]||(uintptr_t)events[i]!=request.items[i].eventId){fail("batch_existing_event_identity_changed");return;}
 GrowVec<MidiNoteBatchItem> stagedItems;stagedItems.resize(size_t(request.count));if(!prepareNativePlannedBatchStaging(request.items,events,request.count,find.partContext,host,nativePlannedBatchBefore,stagedItems,nativePlannedBatchPlans,&error,canonicalizeFixedAnchor,request.items)){fail(error);return;}
 if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit){fail("edit_aggregate_unavailable");return;}void*vt=nullptr;
 if(!nativePointerAt(edit,0,&vt)||vt!=host+0x61d3c30){fail("unsupported_edit_aggregate");return;}if(slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,host)){fail("edit_mode_zero_rejected");return;}
 auto staged=typedFields?typedFields->stage(events,find.partContext,edit,host):stageMidiNoteBatch(stagedItems,events,request.count,find.partContext,edit,host,allowZeroVelocity);
 precommit=midiUnifiedPartSnapshot(project,partId,host,nativePlannedBatchQueued,&error)&&midiUnifiedEqual(nativePlannedBatchBefore,nativePlannedBatchQueued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==previous&&(!boundaryGuard||boundaryGuard(0));
 if(staged.error||staged.targets!=request.count||!precommit){fail(staged.error?staged.error:"batch_precommit_fields_or_history_changed");return;}
 wchar_t label[256]={};swprintf_s(label,256,L"Codex native-planned Note batch %lu %llu %llu",GetCurrentProcessId(),id,++nativePlannedBatchSerial);bridge_edit::submit(edit,project,label);submitted=true;
 void*top=bridge_edit::top<Entry>(history);bool ownership=same()&&top&&top!=previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 bool read=midiUnifiedPartSnapshot(project,partId,host,nativePlannedBatchAfter,&error);bool storedEndpoints=read&&verifyNativePlannedStoredEndpoints(project,partId,host,nativePlannedBatchAfter,request.items,nativePlannedBatchPlans,request.count);bool scopeEffect=!boundaryGuard||boundaryGuard(1);bool effect=read&&storedEndpoints&&scopeEffect&&(typedFields?typedFields->effect(nativePlannedBatchBefore,nativePlannedBatchAfter):verifyNativePlannedBatchEffect(nativePlannedBatchBefore,nativePlannedBatchAfter,request.items,request.count,allowMovedOrder));
 const bool takeOk=takeRec&&!ownership&&effect,takeNone=takeRec&&!ownership&&!effect&&read&&midiUnifiedEqual(nativePlannedBatchBefore,nativePlannedBatchAfter);
 if(ownership){nativePlannedUndoSnapshotExact=typedFields?typedFields->undoSnapshotExact:std::function<bool()>{};nativePlannedUndoRestoration=typedFields?typedFields->emitUndoRestoration:std::function<void(FILE*,bool)>{};nativePlannedBoundaryGuard=boundaryGuard;nativePlannedBatchAfterComplete=read;storeMidiEventValueReceipt(nativePlannedNoteBatchReceipt,project,history,top,previous,partId,0,label,nativePlannedBatchBefore.read,nativePlannedBatchAfter.read);nativePlannedBatchReceiptBefore=nativePlannedBatchBefore;nativePlannedBatchReceiptAfter=nativePlannedBatchAfter;}
 fprintf(f,"\"scope_boundary_guard_present\":%s,\"scope_boundary_after_verified\":%s,",boundaryGuard?"true":"false",boundaryGuard?(scopeEffect?"true":"false"):"null");
 fprintf(f,"\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"targets\":%d,\"queued_commands\":%d,\"precommit_unchanged\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"undo_available\":%s,\"before\":",(ownership||takeOk)&&effect?"true":"false",request.count,staged.commands,ownership?"true":"false",effect?"true":"false",read?"true":"false",ownership?"true":"false");if(typedFields)typedFields->emit(f,nativePlannedBatchBefore);else emitNativePlannedBatchRows(f,nativePlannedBatchBefore,request.items,request.count);fputs(",\"after\":",f);if(read){if(typedFields)typedFields->emit(f,nativePlannedBatchAfter);else emitNativePlannedBatchRows(f,nativePlannedBatchAfter,request.items,request.count);}else fputs("null",f);fprintf(f,",\"recovery_only_receipt\":%s",ownership&&!effect?"true":"false");if(takeRec&&!ownership)bridge_edit::takeReplyFields(f,takeOk,takeNone,true,false);emitMidiPartResolution(f,find);emitNativePlannedStagingSummary(f,request.items,nativePlannedBatchPlans,request.count);emitNativePlannedStoredEndpoints(f,request.items,nativePlannedBatchPlans,request.count);if(typedFields&&typedFields->units&&typedFields->scope){fputs(",\"units\":",f);jsonString(f,typedFields->units);fputs(",\"scope\":",f);jsonString(f,typedFields->scope);fputc('}',f);}else if(request.items[0].ccValue)fputs(",\"units\":\"raw_MIDI1_7bit_CC_values_0_to127; times_unchanged\",\"scope\":\"explicit_existing_CC_value_only\"}",f);else fputs(",\"units\":\"desired_canonical_seconds; internal_before_anchor_staging_seconds_are_separate\",\"scope\":\"existing_notes_only; full_part_payload_time_channel_release_snapshot\"}",f);cleanup();
}
static void editNativePlannedNotesBatch(FILE*f,unsigned long long id,const char*argument){if(nativePlannedNoteBatchReceipt.valid){controlError(f,"pending_nativeplanned_batch_receipt_requires_recovery");return;}MidiNoteBatchRequest request;if(!parseMidiNoteBatchRequest(argument,request)){controlError(f,request.error);return;}runNativePlannedNotesBatchTransaction(f,id,request);}
static void undoNativePlannedNotesBatchEdit(FILE*f){
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto&r=nativePlannedNoteBatchReceipt;if(!r.valid){controlError(f,"no_owned_batch_receipt");return;}auto project=currentProjectOwned();auto host=(const unsigned char*)GetModuleHandleW(nullptr);const char*error=nullptr;void*history=project?checkedProjectHistory(project,&error):nullptr;void*top=history?bridge_edit::top<Entry>(history):nullptr;
 if(!midiEventValueReceiptMatchesCurrent(r,project,history,top,history?bridge_edit::historyBusy(slot<Flag>(history,14)(history)):true,midiValueCurrentHistoryLabel)){if(project)project->release();controlError(f,"owned_batch_history_is_not_current_top");return;}
 if(nativePlannedDynamicFrameCheck?!nativePlannedDynamicFrameCheck(2):(!midiUnifiedPartSnapshot(project,r.partId,host,nativePlannedBatchQueued,&error)||(nativePlannedBatchAfterComplete&&!midiUnifiedEqual(nativePlannedBatchReceiptAfter,nativePlannedBatchQueued)))){project->release();controlError(f,"part_changed_since_owned_batch_receipt");return;}
 if(nativePlannedBoundaryGuard&&!nativePlannedBoundaryGuard(2)){project->release();controlError(f,"semantic_transform_protected_frame_changed_no_Undo");return;}
 bool invoked=bridge_edit::step<Flag>(history,5);bool read=nativePlannedDynamicFrameCheck?nativePlannedDynamicFrameCheck(3):midiUnifiedPartSnapshot(project,r.partId,host,nativePlannedBatchQueued,&error);auto freshProject=currentProjectOwned();const char*freshError=nullptr;bool current=freshProject&&freshProject==project&&checkedProjectHistory(freshProject,&freshError)==history;if(freshProject)freshProject->release();bool restored=invoked&&current&&read&&(nativePlannedDynamicFrameCheck||midiUnifiedEqual(nativePlannedBatchReceiptBefore,nativePlannedBatchQueued))&&(uintptr_t)bridge_edit::top<Entry>(history)==r.previousToken&&(!nativePlannedBoundaryGuard||nativePlannedBoundaryGuard(3));
 bool exact=restored&&(!nativePlannedUndoSnapshotExact||nativePlannedUndoSnapshotExact());fprintf(f,"\"ok\":%s,\"undo_called\":true,\"undo_result\":%s,\"native_undo_verified\":%s,\"restored_before_snapshot\":%s",restored?"true":"false",invoked?"true":"false",restored?"true":"false",exact?"true":"false");if(nativePlannedUndoRestoration)nativePlannedUndoRestoration(f,restored);fputc('}',f);project->release();if(restored)clearNativePlannedNoteBatchReceipt();
}


