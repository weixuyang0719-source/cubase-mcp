#pragma once
#include "bridge-edit-ambient.hpp"
// Include after stage, request, value receipt helpers and midi_unified_snapshot.inc.
// Request-local interfaces only; receipt contains identity tokens and value copies.
static MidiEventValueReceiptTokens midiNoteBatchReceipt;
static MidiUnifiedSnapshot midiBatchBefore,midiBatchQueued,midiBatchAfter,midiBatchExpected,midiBatchObserved,midiBatchReceiptBefore,midiBatchReceiptAfter;
static unsigned long long midiBatchSerial=0;
static int midiBatchRowIndex(const MidiNoteRead&r,uintptr_t id){return r.rowIndex.find(id,r.count,[&](int k){return r.rows[k].eventId;},r.rows.generation());}   // build 45: cached, verified
static void clearMidiNoteBatchReceipt(){clearMidiEventReceipt(midiNoteBatchReceipt);midiBatchReceiptBefore.complete=midiBatchReceiptAfter.complete=false;}
static bool verifyMidiUnifiedBatchEffect(const MidiUnifiedSnapshot&before,const MidiUnifiedSnapshot&after,const MidiNoteBatchItem*items,int count){
 if(!before.complete||!after.complete||!items||count<1||count>midiNoteBatchCap)return false;
 midiBatchExpected=before;midiBatchObserved=after;
 std::unordered_set<uintptr_t> seenIds;
 for(int i=0;i<count;++i){const auto&t=items[i];if(!seenIds.insert(t.eventId).second)return false;
  int bi=midiBatchRowIndex(midiBatchExpected.read,t.eventId),ai=midiBatchRowIndex(midiBatchObserved.read,t.eventId);
  auto*x=midiUnifiedExtra(midiBatchExpected,t.eventId);auto*y=midiUnifiedExtra(midiBatchObserved,t.eventId);
  if(bi<0||ai<0||!x||!y||x->kind!=MidiUnifiedNote||y->kind!=MidiUnifiedNote)return false;
  auto&b=midiBatchExpected.read.rows[bi];auto&a=midiBatchObserved.read.rows[ai];
  if(t.move){if(!std::isfinite(a.start)||fabs(a.start-t.start)>1e-9)return false;b.start=t.start;a.start=t.start;}
  if(t.length){if(!std::isfinite(a.duration)||fabs(a.duration-t.duration)>1e-9)return false;b.duration=t.duration;a.duration=t.duration;}
  if(t.pitch){b.pitch=t.pitchValue;x->typedWord=(unsigned short)t.pitchValue;}
  if(t.velocity){b.velocity=t.velocityValue;b.velocityNormalized=midiExpectedEncodedValue(t.velocityValue);x->typedNorm=b.velocityNormalized;}
 }
 return midiUnifiedEqual(midiBatchExpected,midiBatchObserved);
}
static void emitMidiBatchRows(FILE*f,const MidiUnifiedSnapshot&s,const MidiNoteBatchItem*items,int count){
 fputc('[',f);for(int i=0;i<count;++i){if(i)fputc(',',f);int at=midiBatchRowIndex(s.read,items[i].eventId);if(at<0){fputs("null",f);continue;}const auto&r=s.read.rows[at];const auto*x=midiUnifiedExtra(s,r.eventId);
 fprintf(f,"{\"event_id\":\"%llx\",\"pitch\":%d,\"velocity\":%d,\"velocity_normalized\":%.17g,\"start\":%.17g,\"duration\":%.17g,\"ordinary_midi1_channel\":%d,\"release_velocity\":%d,\"release_normalized\":%.17g}",(unsigned long long)r.eventId,r.pitch,r.velocity,r.velocityNormalized,r.start,r.duration,x?x->channel:-1,x?x->releaseVelocity:-1,x?x->releaseNorm:0);}
 fputc(']',f);
}
static void runMidiNotesBatchTransaction(FILE*f,unsigned long long id,const MidiNoteBatchRequest&request){
 using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);auto project=currentProjectOwned();BridgeUnknown*edit=nullptr,*prior=nullptr;GrowVec<BridgeUnknown*> events;events.resize(size_t(request.count>0?request.count:0));MidiCensusFind find;bool submitted=false,precommit=false;
 auto cleanup=[&](){for(int i=0;i<request.count&&i<midiNoteBatchCap;++i)if(events[i])events[i]->release();if(edit)edit->release();if(prior)prior->release();releaseMidiCensusFind(find);if(project)project->release();};
 auto fail=[&](const char*why){clearMidiNoteBatchReceipt();fputs("\"ok\":false,\"error\":",f);jsonString(f,why?why:"batch_failed");fprintf(f,",\"submitted\":%s,\"precommit_unchanged\":%s,\"effect_verified\":false}",submitted?"true":"false",precommit?"true":"false");cleanup();};
 if(!project){fail("no_current_project");return;}if(request.count<1||request.count>midiNoteBatchCap){fail("invalid_batch_count");return;}
 if(!midiNoteTimeBinary(host)||!midiEventValueBinary(host)){fail("unsupported_batch_binary");return;}
 const char*error=nullptr;void*history=checkedProjectHistory(project,&error);if(!history){fail(error);return;}if(bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail("history_inhibited_or_grouped");return;}const bool takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 void*previous=bridge_edit::top<Entry>(history);if(previous){if(!supportedHistoryEntry(previous)){fail("unsupported_previous_history_entry");return;}prior=(BridgeUnknown*)previous;prior->addRef();}
 auto same=[&](){auto p=currentProjectOwned();const char*e=nullptr;bool ok=p&&p==project&&checkedProjectHistory(p,&e)==history;if(p)p->release();return ok;};
 if(!midiNoteTimeResolve(project,request.part,find)){fail(find.targetError?find.targetError:"part_resolution_failed");return;}uintptr_t partId=(uintptr_t)find.event;
 if(!midiUnifiedPartSnapshot(project,partId,host,midiBatchBefore,&error)){fail(error?error:"before_snapshot_incomplete");return;}
 for(int i=0;i<request.count;++i){int at=midiBatchRowIndex(midiBatchBefore.read,request.items[i].eventId);auto*x=midiUnifiedExtra(midiBatchBefore,request.items[i].eventId);
  if(at<0||!x){fail("batch_target_not_in_fresh_part");return;}if(x->kind!=MidiUnifiedNote||!midiBatchBefore.read.rows[at].vtableMatchesNoteClass||!midiBatchBefore.read.rows[at].valuesRead){fail("batch_target_not_a_stored_note");return;}}
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);auto it=slot<Iterator>(find.event,28)(find.event);int walked=0;
 std::unordered_map<uintptr_t,int> wanted;wanted.reserve(size_t(request.count));for(int i=0;i<request.count;++i)wanted.emplace(request.items[i].eventId,i);   // build 45: one hashed walk (was children x items)
 if(it){while(walked++<midiNoteReadCap&&!slot<End>(it,4)(it)){auto child=slot<Next>(it,3)(it);auto hit=wanted.find((uintptr_t)child);if(hit!=wanted.end()&&!events[hit->second]){if(child)child->query(genericEventID,(void**)&events[hit->second]);}}it->release();}
 for(int i=0;i<request.count;++i)if(!events[i]||(uintptr_t)events[i]!=request.items[i].eventId){fail("batch_existing_event_identity_changed");return;}
 if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit){fail("edit_aggregate_unavailable");return;}void*vt=nullptr;
 if(!nativePointerAt(edit,0,&vt)||vt!=host+0x61d3c30){fail("unsupported_edit_aggregate");return;}if(slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,host)){fail("edit_mode_zero_rejected");return;}
 auto staged=stageMidiNoteBatch(request.items,events,request.count,find.partContext,edit,host);
 precommit=midiUnifiedPartSnapshot(project,partId,host,midiBatchQueued,&error)&&midiUnifiedEqual(midiBatchBefore,midiBatchQueued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==previous;
 if(staged.error||staged.targets!=request.count||!precommit){fail(staged.error?staged.error:"batch_precommit_fields_or_history_changed");return;}
 wchar_t label[256]={};swprintf_s(label,256,L"Codex note batch %lu %llu %llu",GetCurrentProcessId(),id,++midiBatchSerial);bridge_edit::submit(edit,project,label);submitted=true;
 void*top=bridge_edit::top<Entry>(history);bool ownership=same()&&top&&top!=previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 bool read=midiUnifiedPartSnapshot(project,partId,host,midiBatchAfter,&error);bool effect=read&&verifyMidiUnifiedBatchEffect(midiBatchBefore,midiBatchAfter,request.items,request.count);const bool takeOk=takeRec&&!ownership&&effect,takeNone=takeRec&&!ownership&&!effect&&read&&midiUnifiedEqual(midiBatchBefore,midiBatchAfter);
 if(ownership&&read){storeMidiEventValueReceipt(midiNoteBatchReceipt,project,history,top,previous,partId,0,label,midiBatchBefore.read,midiBatchAfter.read);midiBatchReceiptBefore=midiBatchBefore;midiBatchReceiptAfter=midiBatchAfter;}
 fprintf(f,"\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"targets\":%d,\"queued_commands\":%d,\"precommit_unchanged\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"undo_available\":%s,\"before\":",(ownership||takeOk)&&effect?"true":"false",request.count,staged.commands,ownership?"true":"false",effect?"true":"false",read?"true":"false",ownership&&read?"true":"false");emitMidiBatchRows(f,midiBatchBefore,request.items,request.count);fputs(",\"after\":",f);if(read)emitMidiBatchRows(f,midiBatchAfter,request.items,request.count);else fputs("null",f);fprintf(f,",\"recovery_only_receipt\":%s",ownership&&read&&!effect?"true":"false");emitMidiPartResolution(f,find);if(takeRec&&!ownership)bridge_edit::takeReplyFields(f,takeOk,takeNone,true,false);   /*R24: this family keeps no unknown receipt*/fputs(",\"units\":\"canonical_seconds\",\"scope\":\"existing_notes_only; full_part_payload_time_channel_release_snapshot\"}",f);cleanup();
}
static void editMidiNotesBatch(FILE*f,unsigned long long id,const char*argument){clearMidiNoteBatchReceipt();MidiNoteBatchRequest request;if(!parseMidiNoteBatchRequest(argument,request)){controlError(f,request.error);return;}runMidiNotesBatchTransaction(f,id,request);}
static void undoMidiNotesBatchEdit(FILE*f){
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto&r=midiNoteBatchReceipt;if(!r.valid){controlError(f,"no_owned_batch_receipt");return;}auto project=currentProjectOwned();auto host=(const unsigned char*)GetModuleHandleW(nullptr);const char*error=nullptr;void*history=project?checkedProjectHistory(project,&error):nullptr;void*top=history?bridge_edit::top<Entry>(history):nullptr;
 if(!midiEventValueReceiptMatchesCurrent(r,project,history,top,history?bridge_edit::historyBusy(slot<Flag>(history,14)(history)):true,midiValueCurrentHistoryLabel)){clearMidiNoteBatchReceipt();if(project)project->release();controlError(f,"owned_batch_history_is_not_current_top");return;}
 if(!midiUnifiedPartSnapshot(project,r.partId,host,midiBatchQueued,&error)||!midiUnifiedEqual(midiBatchReceiptAfter,midiBatchQueued)){clearMidiNoteBatchReceipt();project->release();controlError(f,"part_changed_since_owned_batch_receipt");return;}
 bool invoked=bridge_edit::step<Flag>(history,5);bool read=midiUnifiedPartSnapshot(project,r.partId,host,midiBatchQueued,&error);auto freshProject=currentProjectOwned();const char*freshError=nullptr;bool current=freshProject&&freshProject==project&&checkedProjectHistory(freshProject,&freshError)==history;if(freshProject)freshProject->release();bool restored=invoked&&current&&read&&midiUnifiedEqual(midiBatchReceiptBefore,midiBatchQueued)&&(uintptr_t)bridge_edit::top<Entry>(history)==r.previousToken;
 fprintf(f,"\"ok\":%s,\"undo_called\":true,\"undo_result\":%s,\"native_undo_verified\":%s,\"restored_before_snapshot\":%s}",restored?"true":"false",invoked?"true":"false",restored?"true":"false",restored?"true":"false");project->release();clearMidiNoteBatchReceipt();
}


