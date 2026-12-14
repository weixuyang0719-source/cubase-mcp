#pragma once
#include "bridge-edit-ambient.hpp"
#include <functional>
#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
// Include after note-expression-values-operation.inc and its existing transaction engine.
// All new NE field/collection callers share the ORIGINAL NE State/current/serial and controls.
namespace note_expression_edit {
using State=note_expression_values::State;
using Frame=note_expression_census::Frame;
struct Scope {unsigned pid=0;uintptr_t root=0,part=0;MidiNoteReadArgument selector;std::vector<uintptr_t>note_ids;};
struct Callbacks {
 std::function<bool(State&)>qualify;
 std::function<MidiNoteBatchStage(State&,BridgeUnknown*const*,BridgeUnknown*,BridgeUnknown*,const unsigned char*)>stage;
 std::function<bool(const State&,const Frame&)>effect;
 std::function<void(FILE*,const Frame&)>emit;
 const char*units="explicit native NE fields";
 const char*scope="explicit Note-owned NE edit; mode semantics not claimed";
};
// Notes passed to stage are retained generic interfaces, in Scope.note_ids order.
// before is complete and fresh; stage must queue ONLY mode0 commands, never Submit.
static void run(FILE*f,unsigned long long requestId,const Scope&scope,const Callbacks&callbacks){
 if(!scope.pid||scope.pid!=GetCurrentProcessId()||!scope.root||!scope.part||scope.note_ids.empty()||scope.note_ids.size()>size_t(bridge_ceiling::kRequestItems)||!callbacks.qualify||!callbacks.stage||!callbacks.effect||!callbacks.emit){controlError(f,"bounded_explicit_NE_edit_scope_and_callbacks_required");return;}
 {std::unordered_set<uintptr_t> seenOwners;for(size_t i=0;i<scope.note_ids.size();++i){if(!scope.note_ids[i]){controlError(f,"nonzero_NE_Note_owner_required");return;}if(!seenOwners.insert(scope.note_ids[i]).second){controlError(f,"distinct_NE_Note_owners_required");return;}}}   /* build 45: was 64 owners, O(n^2) */
 if(noteExpressionValuesForeignPending()){controlError(f,"pending_receipt_must_be_resolved_before_NE_edit");return;}
 auto s=std::make_shared<State>();s->request.pid=scope.pid;s->request.root=scope.root;s->request.part=scope.part;s->request.selector=scope.selector;
 if(!note_expression_values::fresh(*s,s->before)||!callbacks.qualify(*s)){controlError(f,"complete_NE_baseline_and_explicit_target_CAS_required");return;}
 auto*p=currentProjectOwned();const char*why=nullptr;auto*history=p?checkedProjectHistory(p,&why):nullptr;using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 if(!p||(uintptr_t)p!=scope.root||!history||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){if(p)p->release();controlError(f,"fresh_NE_project_history_required");return;}
 s->beforeTop=(uintptr_t)bridge_edit::top<Entry>(history);p->release();
 if(note_expression_values::serial==~0ULL){controlError(f,"NE_receipt_serial_exhausted");return;}
 s->serial=++note_expression_values::serial;note_expression_values::current=s;
 MidiNoteBatchRequest request;request.part=scope.selector;for(auto id:scope.note_ids)request.items[request.count++].eventId=id;
 auto boundary=[s,callbacks](int phase){Frame current;if(!note_expression_values::fresh(*s,current))return false;
  if(phase==0){bool ok=s->staged&&note_expression_census::same(s->before,current);if(ok)s->attempted=true;return ok;}
  if(phase==1){bool ok=callbacks.effect(*s,current);s->after=std::move(current);s->afterKnown=true;return ok;}
  if(phase==2)return s->afterKnown&&note_expression_census::same(s->after,current);
  if(phase==3){s->undoProof=note_expression_undo::assess(s->before,current);return s->undoProof.restored();}return false;
 };
 NativePlannedTypedFieldAdapter adapter;adapter.undoSnapshotExact=[s]{return s->undoProof.rawOrderRestored;};adapter.emitUndoRestoration=[s](FILE*f,bool restored){note_expression_undo::emit(f,s->undoProof,restored);};
 adapter.qualify=[s,scope](const MidiUnifiedSnapshot&before,const MidiNoteBatchItem*items,int n){
  if(n!=(int)scope.note_ids.size()||!midiUnifiedEqual(*s->before.part,before))return false;
  for(int i=0;i<n;++i){auto*x=midiUnifiedExtra(before,items[i].eventId);if(!x||x->kind!=MidiUnifiedNote||items[i].eventId!=scope.note_ids[i])return false;}return true;
 };
 adapter.stage=[s,callbacks](BridgeUnknown*const*notes,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*h){auto z=callbacks.stage(*s,notes,context,edit,h);s->staged=!z.error&&z.commands>0&&z.targets>0;return z;};
 adapter.effect=[](const MidiUnifiedSnapshot&before,const MidiUnifiedSnapshot&after){return midiUnifiedEqual(before,after);};
 adapter.emit=[s,callbacks](FILE*f,const MidiUnifiedSnapshot&){callbacks.emit(f,s->emitCalls++==0?s->before:s->after);};adapter.units=callbacks.units;adapter.scope=callbacks.scope;
 fprintf(f,"\"read_only\":false,\"project_write_requested\":true,\"note_expression_values_serial\":%llu,\"shared_NE_receipt_controls\":true,\"receipt_control_argument\":\"receipt_serial\",\"selection_or_focus_used\":false,\"raw_setter_branch_allowed\":false,",s->serial);
 runNativePlannedNotesBatchTransaction(f,requestId,request,false,s->before.part.get(),boundary,false,false,&adapter);
 auto&r=nativePlannedNoteBatchReceipt;s->owned=s->attempted&&r.valid&&r.projectToken==scope.root&&r.partId==scope.part;s->ownedTop=s->owned?r.topToken:0;s->unknown=s->attempted&&!s->owned;
 if(!s->attempted)note_expression_values::current.reset();
}
}
