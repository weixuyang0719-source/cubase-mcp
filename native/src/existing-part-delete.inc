#pragma once
#include "bridge-edit-ambient.hpp"
#include "delete-contract.inc"
#include "remove-binary.inc"
#include "delete-undo-order-diagnostic.hpp"
// Dedicated names permit coexistence with insert/Part-length lanes.
static bool existingDeleteHistoryBinary(void*h){auto b=(uintptr_t)GetModuleHandleW(nullptr);void*v=nullptr;if(!nativePointerAt(h,0,&v)||(uintptr_t)v!=b+0x6649e50)return false;const uintptr_t r[]={0x4a77820,0x4a77940,0x4a77a50,0x4a77a70};for(int i=0;i<4;++i){void*f=nullptr;if(!nativePointerAt(v,(i+5)*8,&f)||(uintptr_t)f!=b+r[i])return false;}return true;}
static bool existingDeleteState(void*e,int expected){int state=0;if(!supportedHistoryEntry(e)||!readableNative((char*)e+0x40,4))return false;memcpy(&state,(char*)e+0x40,4);return state==expected;}
static BridgeUnknown*existingDeletePin(void*e){auto b=(uintptr_t)GetModuleHandleW(nullptr);void*v=nullptr,*a=nullptr,*r=nullptr;if(!supportedHistoryEntry(e)||!nativePointerAt(e,0,&v)||!nativePointerAt(v,8,&a)||!nativePointerAt(v,16,&r)||(uintptr_t)a!=b+0x39c19a0||(uintptr_t)r!=b+0x39c19c0)return nullptr;auto p=(BridgeUnknown*)e;p->addRef();return p;}
#ifndef DELETE_CAPTURE
#define DELETE_CAPTURE captureExistingDeleteFrame
#define DELETE_HISTORY existingDeleteHistoryBinary
#define DELETE_STATE existingDeleteState
#define DELETE_PIN existingDeletePin
#define DELETE_DROP(p) (p)->release()
#endif
static ExistingDeleteFrame existingDeleteBefore,existingDeleteQueued,existingDeleteExpectedFrame,existingDeleteAfter;
enum class ExistingDeleteReceiptState{Applied,UndonePartial};
struct ExistingDeleteReceipt{ExistingDeleteReceiptState state=ExistingDeleteReceiptState::Applied;bool nativeUndoReturnedTrue=false;bool valid=false,afterComplete=false,effectVerified=false;uintptr_t project=0,history=0,entry=0,part=0;BridgeUnknown*entryRef=nullptr,*projectRef=nullptr,*partRef=nullptr;wchar_t label[256]={};ExistingDeleteFrame before,after;};
static ExistingDeleteReceipt existingDeleteReceipt;static unsigned long long existingDeleteSerial=0;
static void clearExistingDeleteReceipt(){auto entry=existingDeleteReceipt.entryRef,project=existingDeleteReceipt.projectRef,part=existingDeleteReceipt.partRef;existingDeleteReceipt.entryRef=existingDeleteReceipt.projectRef=existingDeleteReceipt.partRef=nullptr;existingDeleteReceipt.valid=false;existingDeleteReceipt.state=ExistingDeleteReceiptState::Applied;existingDeleteReceipt.nativeUndoReturnedTrue=false;existingDeleteReceipt.afterComplete=false;existingDeleteReceipt.effectVerified=false;existingDeleteReceipt.project=existingDeleteReceipt.history=existingDeleteReceipt.entry=existingDeleteReceipt.part=0;existingDeleteReceipt.label[0]=0;if(entry)DELETE_DROP(entry);if(part)part->release();if(project)project->release();}
static bool existingDeleteAcquireEvents(const MidiCensusFind&find,const ExistingDeleteRequest&r,BridgeUnknown**out){
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);auto it=slot<Iterator>(find.event,28)(find.event);if(!it)return false;int n=0,walked=0;bool ok=true;
 while(!slot<End>(it,4)(it)){if(++walked>midiNoteReadCap){ok=false;break;}auto child=slot<Next>(it,3)(it);if(!child){ok=false;break;}const int at=existingDeleteIndex(r,(uintptr_t)child);if(at>=0){if(out[at]||child->query(genericEventID,(void**)&out[at])!=OK||!out[at]||(uintptr_t)out[at]!=r.ids[at]){ok=false;break;}++n;}}
 it->release();return ok&&n==r.count;
}
static Result existingDeleteInvokeRemove(BridgeUnknown*edit,BridgeUnknown*context,BridgeUnknown*event){using Remove=Result(*)(void*,void*,void*);return slot<Remove>(edit,6)(edit,context,event);}
static bool stageExistingDelete(BridgeUnknown*edit,BridgeUnknown*context,BridgeUnknown*event,const unsigned char*h){void*v=nullptr,*fn=nullptr;if(!existingDeleteBinary(h)||!midiNoteTimeEditModeZero(edit,h)||!midiEventValueContext(context,h)||!nativePointerAt(edit,0,&v)||v!=h+0x61d3c30||!nativePointerAt(v,6*8,&fn)||fn!=h+0x3183bf0)return false;return existingDeleteInvokeRemove(edit,context,event)==OK;}
#ifndef DELETE_STAGE
#define DELETE_STAGE stageExistingDelete
#define DELETE_ACQUIRE existingDeleteAcquireEvents
#endif
#include "delete-order-stage.inc"
#ifndef DELETE_ORDER_WHOLE_ACQUIRE
#define DELETE_ORDER_WHOLE_ACQUIRE acquireDeleteOrderWholePart
#define DELETE_ORDER_STAGE stageDeleteOrderPreserving
#endif
static void deleteExistingPartEvents(FILE*f,unsigned long long requestId,const char*argument){
 ExistingDeleteRequest req;if(!parseExistingDeleteRequest(argument,req)){controlError(f,"explicit_fresh_part_path_and_unique_event_ids_required");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);auto project=currentProjectOwned();BridgeUnknown*edit=nullptr,*previousRef=nullptr,*events[128]={};std::vector<BridgeUnknown*> allOrderEvents;MidiCensusFind find;void*history=nullptr,*previous=nullptr;bool submitted=false;const char*error=nullptr;
 auto cleanup=[&]{for(auto e:allOrderEvents)e->release();for(auto e:events)if(e)e->release();if(previousRef)DELETE_DROP(previousRef);if(edit)edit->release();releaseMidiCensusFind(find);if(project)project->release();};
 auto fail=[&](const char*e){fputs("\"ok\":false,\"error\":",f);jsonString(f,e);fprintf(f,",\"submitted\":%s,\"undo_available\":%s}",submitted?"true":"false",existingDeleteReceipt.valid?"true":"false");cleanup();};
 if(existingDeleteReceipt.valid){fail("pending_delete_receipt_requires_owned_undo_or_retain");return;}if(!project){fail("no_current_project");return;}history=checkedProjectHistory(project,&error);if(!history||!DELETE_HISTORY(history)||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){fail("unsupported_or_inhibited_history");return;}
 previous=bridge_edit::top<Entry>(history);if(previous&&!(previousRef=DELETE_PIN(previous))){fail("previous_history_pin_unavailable");return;}
 auto same=[&]{auto p=currentProjectOwned();const char*why=nullptr;bool ok=p&&p==project&&checkedProjectHistory(p,&why)==history;if(p)p->release();return ok;};
 if(!midiNoteTimeResolve(project,req.part,find)||!find.partContext){fail("fresh_part_path_resolution_failed");return;}uintptr_t part=(uintptr_t)find.event;
 if(!DELETE_CAPTURE(project,part,host,existingDeleteBefore)||!existingDeleteExpected(existingDeleteBefore,req,existingDeleteExpectedFrame)){fail("full_native_payload_or_target_membership_incomplete");return;}
 if(!DELETE_ACQUIRE(find,req,events)){fail("fresh_target_event_references_unavailable");return;}
 if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit||slot<Mode>(edit,3)(edit,0)!=OK){fail("mode_zero_aggregate_unavailable");return;}
 if(!DELETE_ORDER_WHOLE_ACQUIRE(find,existingDeleteBefore,allOrderEvents)||!DELETE_ORDER_STAGE(edit,find.partContext,allOrderEvents,req,host)){fail("formal_bulk_remove_and_same_object_survivor_add_staging_failed");return;}
 bool pre=DELETE_CAPTURE(project,part,host,existingDeleteQueued)&&existingDeleteFrameEqual(existingDeleteBefore,existingDeleteQueued)&&same()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==previous;
 if(!pre){fail("queued_remove_changed_before_submit");return;}if(existingDeleteSerial==~0ULL){fail("label_serial_exhausted");return;}
 wchar_t label[256];swprintf_s(label,L"Codex existing Part event delete %lu %llu %llu",GetCurrentProcessId(),requestId,++existingDeleteSerial);bridge_edit::submit(edit,project,label);submitted=true;
 void*top=bridge_edit::top<Entry>(history);bool owned=same()&&top&&top!=previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label)&&DELETE_STATE(top,1)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));bool read=DELETE_CAPTURE(project,part,host,existingDeleteAfter);bool effect=read&&existingDeleteSetDifferenceEqual(existingDeleteExpectedFrame,existingDeleteAfter,host);owned=owned&&same()&&bridge_edit::top<Entry>(history)==top&&DELETE_STATE(top,1)&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 auto ownReference=owned?DELETE_PIN(top):nullptr;bool ownPinFailed=owned&&!ownReference;owned=owned&&ownReference;
 if(owned){auto&r=existingDeleteReceipt;r.state=ExistingDeleteReceiptState::Applied;r.nativeUndoReturnedTrue=false;r.entryRef=ownReference;r.projectRef=project;project->addRef();r.partRef=find.event;find.event->addRef();r.project=(uintptr_t)project;r.history=(uintptr_t)history;r.entry=(uintptr_t)top;r.part=part;wcscpy_s(r.label,label);r.before=existingDeleteBefore;r.afterComplete=read;r.effectVerified=effect;if(read)r.after=existingDeleteAfter;r.valid=true;}
 fprintf(f,"\"ok\":%s,\"submitted\":true,\"single_submit\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"undo_available\":%s,\"target_count\":%d,\"before_count\":%d,\"after_count\":",owned&&effect?"true":"false",owned?"true":"false",effect?"true":"false",owned?"true":"false",req.count,existingDeleteBefore.native.all.read.count);if(read)fprintf(f,"%d",existingDeleteAfter.native.all.read.count);else fputs("null",f);fprintf(f,",\"own_entry_pin_failed\":%s",ownPinFailed?"true":"false");fputs(",\"scope\":\"explicit_existing_part_event_ids; current_ui_selection_unused\",\"native_curve_survivors_verified\":",f);fputs(effect?"true":"false",f);fputs(",\"shared_copy_propagation\":\"native_route_allowed; relation_and_peer_readback_unassessed\",\"persistence\":\"unassessed\"}",f);cleanup();
}
#include "delete-recovery-diagnostic.inc"
static void undoExistingPartEventDelete(FILE*f){auto&r=existingDeleteReceipt;if(!r.valid){controlError(f,"no_owned_delete_receipt");return;}if(r.state==ExistingDeleteReceiptState::UndonePartial){controlError(f,"native_undo_already_transitioned_partial_recovery");return;}using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto p=currentProjectOwned();const char*error=nullptr;auto h=p?checkedProjectHistory(p,&error):nullptr;auto top=h?bridge_edit::top<Entry>(h):nullptr;
 bool own=p&&(uintptr_t)p==r.project&&(uintptr_t)h==r.history&&DELETE_HISTORY(h)&&top&&(uintptr_t)top==r.entry&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,r.label)&&DELETE_STATE(top,1)&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h));if(!own){if(p)p->release();controlError(f,"owned_delete_not_current_top");return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);bool current=DELETE_CAPTURE(p,r.part,host,existingDeleteQueued);if(!current||(r.afterComplete&&!existingDeleteFrameEqual(r.after,existingDeleteQueued))){p->release();controlError(f,"delete_payload_changed_or_unreadable");return;}
 bool called=bridge_edit::step<Flag>(h,5);bool read=DELETE_CAPTURE(p,r.part,host,existingDeleteQueued);auto fresh=currentProjectOwned();const char*why=nullptr;bool same=fresh&&fresh==p&&checkedProjectHistory(fresh,&why)==h;if(fresh)fresh->release();bool transitioned=same&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(uintptr_t)bridge_edit::redo<Entry>(h)==r.entry&&DELETE_STATE((void*)r.entry,2)&&ownedHistoryLabel((void*)r.entry,r.label,2);
 DeleteUndoOrderAssessment d;if(read)d=assessDeleteUndoOrder(r.before,existingDeleteQueued);bool restored=called&&transitioned&&read&&d.strictBeforeExact;
 if(transitioned&&!restored){r.state=ExistingDeleteReceiptState::UndonePartial;r.nativeUndoReturnedTrue=called;}
 fprintf(f,"\"ok\":%s,\"native_undo_called\":true,\"native_undo_returned_true\":%s,\"own_redo_state2_observed\":%s,\"full_before_restored\":%s,\"receipt_state\":\"%s\",\"next_native_undo_permitted\":false,",restored?"true":"false",called?"true":"false",transitioned?"true":"false",restored?"true":"false",restored?"Cleared":transitioned?"UndonePartial":"Applied");emitExistingDeleteRecoveryDiagnostic(f,r.before,read?&existingDeleteQueued:nullptr,d);fputc('}',f);p->release();if(restored)clearExistingDeleteReceipt();
}
static void retainExistingPartEventDelete(FILE*f){auto&r=existingDeleteReceipt;using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto p=currentProjectOwned();const char*e=nullptr;auto h=p?checkedProjectHistory(p,&e):nullptr;bool ok=r.valid&&r.state==ExistingDeleteReceiptState::Applied&&r.afterComplete&&r.effectVerified&&p&&(uintptr_t)p==r.project&&(uintptr_t)h==r.history&&DELETE_HISTORY(h)&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(uintptr_t)bridge_edit::top<Entry>(h)==r.entry&&DELETE_STATE((void*)r.entry,1)&&ownedHistoryLabel((void*)r.entry,r.label)&&DELETE_CAPTURE(p,r.part,(const unsigned char*)GetModuleHandleW(nullptr),existingDeleteQueued)&&existingDeleteFrameEqual(r.after,existingDeleteQueued);auto fresh=currentProjectOwned();const char*why=nullptr;ok=ok&&fresh&&fresh==p&&checkedProjectHistory(fresh,&why)==h&&(uintptr_t)bridge_edit::top<Entry>(h)==r.entry&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&DELETE_STATE((void*)r.entry,1);if(fresh)fresh->release();if(p)p->release();if(!ok){controlError(f,"delete_retain_requires_complete_owned_after");return;}clearExistingDeleteReceipt();fputs("\"ok\":true,\"result_retained\":true,\"save_called\":false,\"history_mutated\":false}",f);}
static void existingDeleteOnProjectIdentityChanged(uintptr_t id){if(existingDeleteReceipt.valid&&existingDeleteReceipt.project!=id)clearExistingDeleteReceipt();}
static void existingDeleteOnBridgeShutdown(){clearExistingDeleteReceipt();}

#include "delete-recovery-operations.inc"
