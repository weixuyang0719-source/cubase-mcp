#include "bridge-edit-ambient.hpp"
#include "cc_curve_command_stage.inc"
#include "cc_envelope_snapshot.inc"
#include "cc_envelope_commit.hpp"
#pragma once
// Include after stage, request, value receipt helpers and midi_unified_snapshot.inc.
// Request-local interfaces only; receipt contains identity tokens and value copies.
static MidiEventValueReceiptTokens ccEnvelopeReceipt;
static CcEnvelopeSnapshot ccEnvelopeBefore,ccEnvelopeQueued,ccEnvelopeAfter,ccEnvelopeExpected,ccEnvelopeObserved,ccEnvelopeReceiptBefore,ccEnvelopeReceiptAfter;
static unsigned long long ccEnvelopeSerial=0;
static int ccEnvelopeRowIndex(const MidiNoteRead&r,uintptr_t id){for(int i=0;i<r.count;++i)if(r.rows[i].eventId==id)return i;return -1;}
static void clearCcEnvelopeReceipt(){clearMidiEventReceipt(ccEnvelopeReceipt);ccEnvelopeReceiptBefore.complete=ccEnvelopeReceiptAfter.complete=false;}
static bool ccEnvelopeEffect(const CcEnvelopeSnapshot&before,const CcEnvelopeSnapshot&after,const CcEnvelopeRequest&r){
 if(!ccEnvelopeNativeEqual(before,after)||!midiUnifiedEqual(before,after)||before.curveCount!=after.curveCount)return false;
 for(int i=0;i<before.curveCount;++i){auto expected=before.curves[i];if(expected.eventId==r.items[0].eventId){expected.kind=r.kind;memcpy(expected.xyw,r.xyw,sizeof(expected.xyw));}auto observed=ccEnvelopeFind(after,expected.eventId);if(!observed||!ccEnvelopeContentEqual(expected,*observed))return false;}return true;
}
static void ccEmitRows(FILE*f,const CcEnvelopeSnapshot&s,const CcEnvelopeItem*items,int count){
 (void)count;auto c=ccEnvelopeFind(s,items[0].eventId);if(!c){fputs("null",f);return;}fprintf(f,"{\"event_id\":\"%llx\",\"curve\":\"%s\",\"xyw\":",(unsigned long long)c->eventId,c->kind==0?"linear":c->kind==2?"hold":"bezier");if(c->kind==1)fprintf(f,"[%.9g,%.9g,%.9g]",c->xyw[0],c->xyw[1],c->xyw[2]);else fputs("null",f);fputc('}',f);
}
static void runCcEnvelopeTransaction(FILE*f,unsigned long long id,const CcEnvelopeRequest&request){
 using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);auto project=currentProjectOwned();BridgeUnknown*edit=nullptr,*prior=nullptr;BridgeUnknown*events[1]={};MidiCensusFind find;bool submitted=false,precommit=false;
 auto cleanup=[&](){for(int i=0;i<request.count&&i<1;++i)if(events[i])events[i]->release();if(edit)edit->release();if(prior)prior->release();releaseMidiCensusFind(find);if(project)project->release();};
 auto fail=[&](const char*why){if(!submitted)clearCcEnvelopeReceipt();fputs("\"ok\":false,\"error\":",f);jsonString(f,why?why:"batch_failed");fprintf(f,",\"submitted\":%s,\"precommit_unchanged\":%s,\"effect_verified\":false}",submitted?"true":"false",precommit?"true":"false");cleanup();};
 if(!project){fail("no_current_project");return;}if(request.count<1||request.count>1){fail("invalid_batch_count");return;}
 if(!midiNoteTimeBinary(host)||!midiEventValueBinary(host)){fail("unsupported_batch_binary");return;}
 const char*error=nullptr;void*history=checkedProjectHistory(project,&error);if(!history){fail(error);return;}if(bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail("history_inhibited_or_grouped");return;}const bool takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 void*previous=bridge_edit::top<Entry>(history);if(previous){if(!supportedHistoryEntry(previous)){fail("unsupported_previous_history_entry");return;}prior=(BridgeUnknown*)previous;prior->addRef();}
 auto same=[&](){auto p=currentProjectOwned();const char*e=nullptr;bool ok=p&&p==project&&checkedProjectHistory(p,&e)==history;if(p)p->release();return ok;};
 if(!midiNoteTimeResolve(project,request.part,find)){fail(find.targetError?find.targetError:"part_resolution_failed");return;}uintptr_t partId=(uintptr_t)find.event;
 if(!ccEnvelopePartSnapshot(project,partId,host,ccEnvelopeBefore,&error)){fail(error?error:"before_snapshot_incomplete");return;}
 for(int i=0;i<request.count;++i){int at=ccEnvelopeRowIndex(ccEnvelopeBefore.read,request.items[i].eventId);auto*x=midiUnifiedExtra(ccEnvelopeBefore,request.items[i].eventId);
  if(at<0||!x){fail("batch_target_not_in_fresh_part");return;}if(x->kind!=request.family){fail("curve_target_family_changed");return;}if(x->kind!=MidiUnifiedCC&&x->kind!=MidiUnifiedPressure&&x->kind!=MidiUnifiedPitchBend&&x->kind!=MidiUnifiedPolyPressure){fail("curve_target_requires_CC_pitch_bend_or_pressure");return;}}
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);auto it=slot<Iterator>(find.event,28)(find.event);int walked=0;
 if(it){while(walked++<midiNoteReadCap&&!slot<End>(it,4)(it)){auto child=slot<Next>(it,3)(it);for(int i=0;i<request.count;++i)if((uintptr_t)child==request.items[i].eventId&&!events[i]){if(child)child->query(genericEventID,(void**)&events[i]);}}it->release();}   // one item (CcEnvelopeRequest::items[1])
 for(int i=0;i<request.count;++i)if(!events[i]||(uintptr_t)events[i]!=request.items[i].eventId){fail("batch_existing_event_identity_changed");return;}
 if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit){fail("edit_aggregate_unavailable");return;}void*vt=nullptr;
 if(!nativePointerAt(edit,0,&vt)||vt!=host+0x61d3c30){fail("unsupported_edit_aggregate");return;}if(slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,host)){fail("edit_mode_zero_rejected");return;}
 const char*stageError=nullptr;bool staged=stageCcNativeCurve(events[0],find.partContext,edit,host,request.kind,request.xyw,&stageError);
 precommit=ccEnvelopePartSnapshot(project,partId,host,ccEnvelopeQueued,&error)&&ccEnvelopeStrictEqual(ccEnvelopeBefore,ccEnvelopeQueued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==previous;
 if(!staged||!precommit){fail(stageError?stageError:"batch_precommit_fields_or_history_changed");return;}
 wchar_t label[256]={};swprintf_s(label,256,L"Codex CC curve %lu %llu %llu",GetCurrentProcessId(),id,++ccEnvelopeSerial);bridge_edit::submit(edit,project,label);submitted=true;
 void*top=bridge_edit::top<Entry>(history);bool ownership=same()&&top&&top!=previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 bool read=ccEnvelopePartSnapshot(project,partId,host,ccEnvelopeAfter,&error);bool effect=read&&ccEnvelopeEffect(ccEnvelopeBefore,ccEnvelopeAfter,request);const bool takeOk=takeRec&&!ownership&&effect,takeNone=takeRec&&!ownership&&!effect&&read&&ccEnvelopeStrictEqual(ccEnvelopeBefore,ccEnvelopeAfter);
 if(ownership){storeMidiEventValueReceipt(ccEnvelopeReceipt,project,history,top,previous,partId,0,label,ccEnvelopeBefore.read,ccEnvelopeAfter.read);ccEnvelopeReceiptBefore=ccEnvelopeBefore;ccEnvelopeReceiptAfter=ccEnvelopeAfter;}
 fprintf(f,"\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"targets\":%d,\"queued_commands\":%d,\"precommit_unchanged\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"undo_available\":%s,\"before\":",(ownership||takeOk)&&effect?"true":"false",request.count,staged?1:0,ownership?"true":"false",effect?"true":"false",read?"true":"false",ownership?"true":"false");ccEmitRows(f,ccEnvelopeBefore,request.items,request.count);fputs(",\"after\":",f);if(read)ccEmitRows(f,ccEnvelopeAfter,request.items,request.count);else fputs("null",f);fprintf(f,",\"recovery_only_receipt\":%s",ownership&&!effect?"true":"false");emitMidiPartResolution(f,find);if(takeRec&&!ownership)bridge_edit::takeReplyFields(f,takeOk,takeNone,true,false);   /*R24: this family keeps no unknown receipt*/fputs(",\"units\":\"canonical_seconds\",\"scope\":\"existing_family_curve; full_mixed_scalar_and_all_family_shape_snapshot\"}",f);cleanup();
}
static void editCcEnvelope(FILE*f,unsigned long long id,const char*argument){if(ccEnvelopeReceipt.valid){controlError(f,"pending_cc_curve_requires_owned_undo");return;}clearCcEnvelopeReceipt();CcEnvelopeRequest request;if(!parseCcEnvelopeRequest(argument,request)){controlError(f,request.error);return;}runCcEnvelopeTransaction(f,id,request);}
static void undoCcEnvelope(FILE*f){
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto&r=ccEnvelopeReceipt;if(!r.valid){controlError(f,"no_owned_batch_receipt");return;}auto project=currentProjectOwned();auto host=(const unsigned char*)GetModuleHandleW(nullptr);const char*error=nullptr;void*history=project?checkedProjectHistory(project,&error):nullptr;void*top=history?bridge_edit::top<Entry>(history):nullptr;
 if(!midiEventValueReceiptMatchesCurrent(r,project,history,top,history?bridge_edit::historyBusy(slot<Flag>(history,14)(history)):true,midiValueCurrentHistoryLabel)){clearCcEnvelopeReceipt();if(project)project->release();controlError(f,"owned_batch_history_is_not_current_top");return;}
 if(!ccEnvelopePartSnapshot(project,r.partId,host,ccEnvelopeQueued,&error)){project->release();controlError(f,"owned_curve_undo_readback_temporarily_unavailable");return;}if(ccEnvelopeReceiptAfter.complete&&!ccEnvelopeStrictEqual(ccEnvelopeReceiptAfter,ccEnvelopeQueued)){clearCcEnvelopeReceipt();project->release();controlError(f,"part_changed_since_owned_curve_receipt");return;}
 bool invoked=bridge_edit::step<Flag>(history,5);bool read=ccEnvelopePartSnapshot(project,r.partId,host,ccEnvelopeQueued,&error);auto freshProject=currentProjectOwned();const char*freshError=nullptr;bool current=freshProject&&freshProject==project&&checkedProjectHistory(freshProject,&freshError)==history;if(freshProject)freshProject->release();bool restored=invoked&&current&&read&&ccEnvelopeStrictEqual(ccEnvelopeReceiptBefore,ccEnvelopeQueued)&&(uintptr_t)bridge_edit::top<Entry>(history)==r.previousToken;
 fprintf(f,"\"ok\":%s,\"undo_called\":true,\"undo_result\":%s,\"native_undo_verified\":%s,\"restored_before_snapshot\":%s}",restored?"true":"false",invoked?"true":"false",restored?"true":"false",restored?"true":"false");project->release();if(restored)clearCcEnvelopeReceipt();
}


