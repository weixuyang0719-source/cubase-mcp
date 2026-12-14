#include "bridge-edit-ambient.hpp"
// Original synchronous Project/Remove Selected Tracks, never queued WM_COMMAND.
#include "track-remove-core.hpp"
#include "track-remove-content-scope.hpp"
#include "track-remove-confirmation.inc"
#include "track-remove-action-tag-native.hpp"
#include "p0_native_pin_verify.hpp"
namespace track_remove {
using Snapshot=track_folder::Snapshot;
struct Request:track_folder::Request{bool includeContents=false,includeFolders=false;};
struct Context:track_folder::Context{bool includeContents=false,includeFolders=false;Expressions expressions;
 bool preflight(bool folderScope=true){if(!track_folder::Context::preflight(folderScope))return false;if(!includeContents)return true;Expressions now;return captureExpressions(project,b,before,now)&&expressionSame(expressions,now);}
};
struct PreviewWitness{uint64_t token=0;uintptr_t root=0;bool includeContents=false,includeFolders=false;Expressions expressions;};static PreviewWitness previewWitness;
// The original stock Interpret may publish history before the complete project view settles.
struct DeferredRemoval {
 uintptr_t target=0,beforeCursor=0,afterCursor=0;
 DWORD thread=0;
 bool available=false;
};
struct Receipt {
 bool attempted=false,owned=false,verified=false,undoAttempted=false;uint64_t serial=0;uintptr_t root=0;
 BridgeUnknown*project=nullptr,*historyRef=nullptr,*entryRef=nullptr,*previousRef=nullptr;
 void*history=nullptr,*entry=nullptr,*previous=nullptr;std::vector<uintptr_t>targets;
 bool includeContents=false,includeFolders=false;Expressions beforeExpressions,afterExpressions;std::vector<uintptr_t>removedParts;
 std::vector<BridgeUnknown*>targetPins;std::unique_ptr<Snapshot>before,after;
 DeferredRemoval deferred;
 const char*afterCaptureError=nullptr;
 ~Receipt(){clear();}
 void clear(){deferred={};afterCaptureError=nullptr;includeContents=includeFolders=false;beforeExpressions.clear();afterExpressions.clear();removedParts.clear();for(auto*p:targetPins)if(p)p->release();targetPins.clear();if(project)project->release();if(historyRef)historyRef->release();if(entryRef)entryRef->release();if(previousRef)previousRef->release();project=historyRef=entryRef=previousRef=nullptr;attempted=owned=verified=undoAttempted=false;root=serial=0;history=entry=previous=nullptr;targets.clear();before.reset();after.reset();}
};
static Receipt receipt;
static std::vector<track_remove_core::Node> nodes(const project_track_tree::Frame&f){std::vector<track_remove_core::Node>v;for(auto&n:f.nodes)v.push_back({n.id,n.parent,n.track,n.type.verified&&!strcmp(n.type.type->kind,"native_midi_track_event"),n.selection.known&&n.selection.selected,n.type.verified&&!n.track&&!strcmp(n.type.type->kind,"midi_part"),n.type.verified&&n.track&&!strcmp(n.type.type->kind,"native_folder_track")});return v;}
static bool scope(const Snapshot&s,const std::vector<uintptr_t>&ids,bool include=false,bool folders=false){if(!folders)for(auto&n:s.tree.nodes)if(has(ids,n.id)&&n.type.verified&&!strcmp(n.type.type->kind,"native_folder_track"))return false;if(!include)return s.complete&&track_remove_core::selectedEmptyMidi(nodes(s.tree),ids);std::vector<uintptr_t>removed;return s.complete&&removalSet(s,ids,true,removed)&&knownRemovedContent(s,partsRemoved(s,ids));}
// Relative order and every surviving parent/identity/property are protected.
// Native selection following and shifted path ordinals are separate from content.
static bool effectEmpty(const Snapshot&before,const Snapshot&after,const std::vector<uintptr_t>&ids){
 if(!track_remove_core::removedOnly(nodes(before.tree),nodes(after.tree),ids)||!track_folder::musicSame(before,after)||!track_folder_associated::same(before.associated,after.associated,false))return false;
 auto x=before.tree,y=after.tree;x.nodes.erase(std::remove_if(x.nodes.begin(),x.nodes.end(),[&](const project_track_tree::Node&n){return std::find(ids.begin(),ids.end(),n.id)!=ids.end();}),x.nodes.end());
 if(x.nodes.size()!=y.nodes.size())return false;
 x.visited=y.visited;
 for(size_t i=0;i<x.nodes.size();++i){x.nodes[i].path=y.nodes[i].path;x.nodes[i].selection.selected=y.nodes[i].selection.selected=false;}
 return project_track_tree::same(x,y);
}
static bool effect(const Snapshot&before,const Snapshot&after,const std::vector<uintptr_t>&ids){
 auto parts=partsRemoved(before,ids);bool folder=false;for(auto&n:before.tree.nodes)if(has(ids,n.id)&&n.type.verified&&!strcmp(n.type.type->kind,"native_folder_track"))folder=true;if(parts.empty()&&!folder)return effectEmpty(before,after,ids);std::vector<uintptr_t>removed;
 if(!removalSet(before,ids,true,removed)||!track_remove_core::removedNodes(nodes(before.tree),nodes(after.tree),removed)||!musicSurvivors(before,after,parts)||!associatedSurvivors(before,after,removed))return false;
 if(before.tree.visited<removed.size()||after.tree.visited!=before.tree.visited-removed.size())return false;
 auto x=before.tree,y=after.tree;x.nodes.erase(std::remove_if(x.nodes.begin(),x.nodes.end(),[&](const project_track_tree::Node&n){return has(removed,n.id);}),x.nodes.end());if(x.nodes.size()!=y.nodes.size())return false;x.visited=y.visited;for(size_t i=0;i<x.nodes.size();++i){x.nodes[i].path=y.nodes[i].path;x.nodes[i].selection.selected=y.nodes[i].selection.selected=false;}return project_track_tree::same(x,y);
}
static bool sameApplied(const Snapshot&before,const Snapshot&now){return track_folder::restoredKnown(before,now)&&track_folder_associated::same(before.associated,now.associated,false)&&track_folder_associated::sidecarFlagsSame(before.associated,now.associated);}
static bool restoredAfterOwnedUndo(const Snapshot&before,const Snapshot&now){return track_folder::restoredKnown(before,now)&&track_folder_associated::sameAfterOwnedUndo(before.associated,now.associated);}
static bool parse(const char*arg,Request&r,bool apply){if(!arg)return false;std::string s=arg;std::string empty=":content_policy=refuse_contents",include=":content_policy=include_contents",folders=":content_policy=include_folder_contents";const std::string*tail=nullptr;if(s.size()>folders.size()&&s.compare(s.size()-folders.size(),folders.size(),folders)==0){r.includeContents=r.includeFolders=true;tail=&folders;}else if(s.size()>include.size()&&s.compare(s.size()-include.size(),include.size(),include)==0){r.includeContents=true;tail=&include;}else if(s.size()>empty.size()&&s.compare(s.size()-empty.size(),empty.size(),empty)==0)tail=&empty;else return false;s.resize(s.size()-tail->size());return track_folder::parse(s.c_str(),r,apply);}

static bool ownPending(){auto p=collectNativeActivationPending();return !p.overflow&&p.count==1&&!strcmp(p.names[0],"track_remove_owned_or_unknown")&&p.receiptIds[0]==receipt.serial;}
static bool deferredBinary(uintptr_t base){
 // History cursor/backlink and Undo/Redo node links, then exact target-bearing stock command factories.
 static constexpr p0_native_pin_verify::Pin pins[]={
  {0x4a77a50,::compat_pins::tokens.k1775},
  {0x4a77852,::compat_pins::tokens.k1776},
  {0x4a778a9,::compat_pins::tokens.k1777},
  {0x4a77a70,::compat_pins::tokens.k1778},
  {0x31e8f42,::compat_pins::tokens.k1779},
  {0x31e8fd6,::compat_pins::tokens.k1780},
  {0x31e9031,::compat_pins::tokens.k1781},
  {0x31fc7d0,::compat_pins::tokens.k1782},
  {0x31e97d4,::compat_pins::tokens.k1783},
  {0x3184998,::compat_pins::tokens.k1784},
 };
 static constexpr p0_native_pin_verify::SlotPin slots[]={
  {0x6649e50,0x28,0x4a77820},{0x6649e50,0x38,0x4a77a50},{0x6649e50,0x40,0x4a77a70},
  {0x61dddb8,0xc8,0x31e97a0},{0x61dddb8,0xd0,0x31e9830},
  {0x61ddf20,0x20,0x31e99b0},{0x61ddf20,0x28,0x31e9a30},
  {0x61d3e68,0xc8,0x3185590},{0x61d3e68,0xd0,0x31855c0},
 };
 auto read=nativeWindowContextRead;
 return p0_native_pin_verify::verifyTables(base,read,pins,slots,nullptr)&&historyCommandTreeBinary((const unsigned char*)base);
}
static bool readCursor(void*history,void*entry,uintptr_t&cursor){
 if(!history_command_tree::ptr((uintptr_t)history+0x88,cursor))return false;
 if(!entry)return true; // A history with no undo top may use an empty sentinel.
 uintptr_t backLink=0;
 return cursor&&supportedHistoryEntry(entry)&&history_command_tree::ptr((uintptr_t)entry+0xb8,backLink)&&backLink==cursor;
}
static bool directSuccessor(uintptr_t before,uintptr_t after){
 uintptr_t predecessor=0,next=0;
 return after&&after!=before&&history_command_tree::ptr(after+0x10,predecessor)&&predecessor==before&&
        (!before||(history_command_tree::ptr(before+0x18,next)&&next==after));
}
static void captureDeferredStart(Receipt&r,uintptr_t base){
 if(r.includeContents||r.includeFolders||r.targets.size()!=1||r.before->redo||
    !r.before->complete||!deferredBinary(base))return;
 using Entry=void*(*)(void*);
 if(bridge_edit::top<Entry>(r.history)!=r.previous||bridge_edit::redo<Entry>(r.history)||
    !readCursor(r.history,r.previous,r.deferred.beforeCursor))return;
 for(const auto&node:r.before->tree.nodes)if(node.id==r.targets.front()&&node.type.verified){
  r.deferred.target=node.type.primary;
  r.deferred.thread=GetCurrentThreadId();
  return;
 }
}
static void bindImmediateDeferredEntry(Receipt&r){
 if(!r.deferred.target)return;
 using Entry=void*(*)(void*);
 const char*why=nullptr;
 if(checkedProjectHistory(r.project,&why)!=r.history||!partLengthHistoryTransitionBinary(r.history))return;
 void*top=bridge_edit::top<Entry>(r.history);
 uintptr_t cursor=0;
 // Read even if the native action's broader frame is unsettled. No changed top can be
 // substituted later, including a new command against the same retained track.
 if(!top||top==r.previous||!partLengthHistoryEntryState(top,1)||bridge_edit::redo<Entry>(r.history)||
    !readCursor(r.history,top,cursor)||!directSuccessor(r.deferred.beforeCursor,cursor))return;
 auto pin=partLengthRetainHistoryEntry(top);
 if(!pin)return;
 r.entry=top;r.entryRef=pin;
 r.deferred.afterCursor=cursor;
}
static bool deferredHistory(BridgeUnknown*p,const Receipt&r){
 if(!p||p!=r.project||r.deferred.thread!=GetCurrentThreadId()||!r.entryRef||
    !r.deferred.afterCursor||!r.historyRef||(r.previous&&!r.previousRef))return false;
 const char*why=nullptr;
 auto h=checkedProjectHistory(p,&why);
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 if(h!=r.history||!partLengthHistoryTransitionBinary(h)||bridge_edit::historyBusy(slot<Flag>(h,14)(h))||
    bridge_edit::top<Entry>(h)!=r.entry||bridge_edit::redo<Entry>(h)||!partLengthHistoryEntryState(r.entry,1))return false;
 uintptr_t current=0;
 return readCursor(h,r.entry,current)&&current==r.deferred.afterCursor&&
        directSuccessor(r.deferred.beforeCursor,current);
}
static bool deferredCommands(const history_command_tree::Frame&f,const Receipt&r,uintptr_t base){
 if(!f.complete||f.root!=r.root||f.history!=(uintptr_t)r.history||f.top!=(uintptr_t)r.entry||f.redo||f.state!=1)return false;
 // Stock removal emits one removal aggregate, optionally followed by two auto-track hide leaves.
 // Exact recorded parent indices and roles disallow any extra command in the Undo entry.
 auto&n=f.nodes;
 if(n.size()!=4&&n.size()!=8)return false;
 auto at=[&](size_t i,int parent,int role,uintptr_t type){
  return n[i].parent==parent&&n[i].role==role&&n[i].vt==base+type;
 };
 if(!at(0,-1,1,0x5ee1568)||!at(1,0,2,0x5ee1460)||!at(2,1,2,0x61ddf20)||!at(3,1,2,0x61dddb8))return false;
 if(n.size()==8&&(!at(4,-1,1,0x5ee1568)||!at(5,4,2,0x5ee1460)||!at(6,5,2,0x61d3e68)||!at(7,5,2,0x61d3e68)))return false;
 uintptr_t removeTarget=0,updatedTarget=0,update[3]{};
 using history_command_tree::ptr;
 return ptr(n[3].object+0x28,removeTarget)&&removeTarget==r.deferred.target&&
        history_command_tree::read(n[2].object+0x28,update,sizeof(update))&&
        update[0]&&update[0]<=UINTPTR_MAX-sizeof(uintptr_t)&&
        update[1]==update[0]+sizeof(uintptr_t)&&update[1]<=update[2]&&
        ptr(update[0],updatedTarget)&&updatedTarget==r.deferred.target;
}
static bool historyOwned(BridgeUnknown*p,void*h){using E=void*(*)(void*);using F=bool(*)(void*);auto&r=receipt;return p&&p==r.project&&(uintptr_t)p==r.root&&h&&h==r.history&&r.entryRef&&partLengthHistoryTransitionBinary(h)&&!slot<F>(h,14)(h)&&bridge_edit::top<E>(h)==r.entry&&partLengthHistoryEntryState(r.entry,1);}
static bool observeOwned(BridgeUnknown*p,Snapshot&a,Snapshot&z){const char*why=nullptr;void*h=p?checkedProjectHistory(p,&why):nullptr;auto&r=receipt;Expressions currentExpressions,secondExpressions;bool okay=r.owned&&!r.undoAttempted&&ownPending()&&historyOwned(p,h)&&r.after&&track_folder::capture(p,(uintptr_t)GetModuleHandleW(nullptr),a)&&track_folder::capture(p,(uintptr_t)GetModuleHandleW(nullptr),z)&&track_folder::same(a,z)&&sameApplied(*r.after,a);if(okay&&r.includeContents)okay=captureExpressions(p,(uintptr_t)GetModuleHandleW(nullptr),a,currentExpressions)&&captureExpressions(p,(uintptr_t)GetModuleHandleW(nullptr),z,secondExpressions)&&expressionSame(currentExpressions,secondExpressions)&&expressionSame(r.afterExpressions,currentExpressions);auto end=currentProjectOwned();okay=okay&&end==p&&historyOwned(p,p?checkedProjectHistory(p,&why):nullptr);if(end)end->release();return okay;}
}
static bool trackRemovePending(){return track_remove::receipt.attempted;}
static uint64_t trackRemoveSerial(){return track_remove::receipt.serial;}
static BridgeUnknown*trackRemoveOwnerRoot(){return track_remove::receipt.project;}
static uint64_t trackRemoveRevision(){auto&r=track_remove::receipt;return uint64_t(r.attempted)|(uint64_t(r.owned)<<1)|(uint64_t(r.verified)<<2)|(uint64_t(r.undoAttempted)<<3);}
static void trackRemoveCleanup(const char*reason){if(reason&&!strcmp(reason,"bridge_stop"))track_remove::receipt.clear();}
static void trackRemoveProjectChanged(uintptr_t){/* Pending inventory blocks activation; never discard unknown. */}
static void previewOrRemoveTracks(FILE*f,unsigned long long requestId,const char*arg,bool apply){
 using namespace track_remove;Request req;
 if(!track_remove::parse(arg,req,apply)||req.pid!=GetCurrentProcessId()){controlError(f,"explicit_PID_root_Project_HWND_selected_set_plan_and_content_policy_required");return;}
 if(collectNativeActivationPending().any()){controlError(f,"pending_receipt_requires_explicit_resolution");return;}
 Context c;c.req=req;c.includeContents=req.includeContents;c.includeFolders=req.includeFolders;c.b=(uintptr_t)GetModuleHandleW(nullptr);c.project=currentProjectOwned();
 auto fail=[&](const char*why){fputs("\"ok\":false,\"Interpret_called\":false,\"automatic_retry\":false,\"error\":",f);jsonString(f,why);fputc('}',f);};
 if(!c.project||(uintptr_t)c.project!=req.root){fail("expected_active_project_root_mismatch");return;}
 repeat_action_native::State native{c.b};
 if(!repeat_action_native::profile(&native)||!repeat_receiver::profile(c.b,nativeWindowContextRead)||!repeat_recipient::profile(c.b,nativeWindowContextRead)){fail("registered_action_receiver_profile_required");return;}
 using L=Result(*)(void*,const unsigned char*,void**);using E=void*(*)(void*);using F=bool(*)(void*);
 if(!liveBroker||slot<L>(liveBroker,3)(liveBroker,commandServiceID,(void**)&c.service)!=OK||!c.service){fail("formal_command_service_required");return;}
 c.receiver=repeat_receiver::inspect(c.b,(uintptr_t)c.service,nativeWindowContextRead);
 if(!c.receiver.ok||!track_folder::capture(c.project,c.b,c.before)||!scope(c.before,req.selected,req.includeContents,req.includeFolders)||(req.includeContents&&(!captureExpressions(c.project,c.b,c.before,c.expressions)||!removedExpressionSupported(c.expressions,partsRemoved(c.before,req.selected))))||!c.bind()){fail("complete_selected_root_MIDI_or_Folder_MIDI_subtree_and_supported_Part_content_required");return;}
 NativeTransportState transport;const char*why=nullptr;
 if(!readNativeTransport(transport,&why)||!c.preflight(false)){fail("fresh_complete_context_and_readable_transport_required");return;}
 uint64_t token=track_folder::fingerprint(c)^0x545241434b524d56ULL^(req.includeContents?0x4d49444950415254ULL:0)^(req.includeFolders?0x464f4c4445524d49ULL:0);if(!token)token=1;
 if(apply&&(req.token!=token||(req.includeContents&&(previewWitness.token!=token||previewWitness.root!=req.root||!previewWitness.includeContents||previewWitness.includeFolders!=req.includeFolders||!expressionSame(previewWitness.expressions,c.expressions))))){fail("removal_preview_conflict_repreview_required");return;}
 BridgeUnknown*historyPin=nullptr,*previousPin=nullptr;
 struct Ops {
  BridgeUnknown*&historyPin;BridgeUnknown*&previousPin;Context&c;repeat_action_native::State&native;NativeTransportState expected;uint64_t id;track_remove_action_tag_native::State tagState{c.b};track_remove_action_tag::Lease tag;
  bool preflight(){NativeTransportState t;const char*why=nullptr;return c.preflight(false)&&scope(c.before,c.req.selected,c.includeContents,c.includeFolders)&&readNativeTransport(t,&why)&&transportHeld(t,expected);}
  void*allocate(){return repeat_action_native::allocate(&native,0xc0);}
  void*construct(void*p){void*q=repeat_action_native::construct(&native,p,"Project","Remove Selected Tracks");if(q!=p||!repeat_action_native::role(&native,q))return q;tag.api=track_remove_action_tag_native::api(tagState);if(!tag.attach(q,c.includeContents)){tag.close();return nullptr;}return q;}
  bool role(void*p){return repeat_action_native::role(&native,p);}
  uint32_t release(void*p){(void)p;return tag.close();}
  int send(void*p,bool interpret){if(interpret){auto&r=receipt;r.attempted=true;r.serial=id;r.root=c.req.root;r.project=c.project;c.project->addRef();r.targets=c.req.selected;r.includeContents=c.includeContents;r.includeFolders=c.includeFolders;r.beforeExpressions=c.expressions;r.removedParts=partsRemoved(c.before,c.req.selected);r.history=c.before.history;r.previous=c.before.undo;r.historyRef=historyPin;historyPin=nullptr;r.previousRef=previousPin;previousPin=nullptr;r.before=std::make_unique<Snapshot>(std::move(c.before));captureDeferredStart(r,c.b);}
   // Private source-qualified No Dialog tag is attached to this exact action.
   using Send=int(*)(void*,bool);
   int result=((Send)(c.b+0x46ab460))(p,interpret);
   if(interpret&&result>0)bindImmediateDeferredEntry(receipt);
   return result;
  }
 }ops{historyPin,previousPin,c,native,transport,requestId};
 if(!apply){void*storage=ops.allocate();if(!storage){fail("registered_action_allocation_failed");return;}void*action=ops.construct(storage);if(action!=storage||!ops.role(action)){fail("registered_action_role_mismatch_no_unknown_release");return;}int can=ops.send(action,false);ops.release(action);if(c.includeContents&&!ops.tag.success()){fail("authorized_action_local_NoDialog_query_cleanup_failed_no_Interpret");return;}if(!ops.preflight()){fail("query_changed_context_no_Interpret");return;}previewWitness={token,req.root,req.includeContents,req.includeFolders,c.expressions};fprintf(f,"\"ok\":true,\"read_only\":true,\"CanInterpret_called\":true,\"CanInterpret_raw\":%d,\"can_remove\":%s,\"Interpret_called\":false,\"plan_token\":\"%016llx\",\"target_count\":%zu,\"content_policy\":\"%s\",\"track_selection_setter_called\":false,\"target_Part_scope\":",can,can>0?"true":"false",(unsigned long long)token,req.selected.size(),req.includeFolders?"include_folder_contents":req.includeContents?"include_contents":"refuse_contents");emitPartScope(f,c.before,req.selected);fputs(",\"target_removal_scope\":",f);emitRemovalScope(f,c.before,req.selected);fputs(",\"target_owned_sidecar_scope\":",f);emitSidecarScope(f,c.before,req.selected);fputs(",\"native_content_confirmation_policy\":",f);jsonString(f,req.includeContents?"source_pinned_action_local_No_Dialog_integer1_no_global_preference_or_modal_click":"not_armed_for_refuse_contents");fputc('}',f);return;}

 // History and target lifetime pins must succeed BEFORE any Interpret.
 auto&r=receipt;r.clear();
 historyPin=nlPinHistory(c.before.history,(const unsigned char*)c.b);previousPin=c.before.undo?partLengthRetainHistoryEntry(c.before.undo):nullptr;
 if(!historyPin||(c.before.undo&&!previousPin)){if(historyPin)historyPin->release();if(previousPin)previousPin->release();fail("retained_history_boundary_required_before_Interpret");return;}
 std::vector<uintptr_t>pinIds=req.selected;if(req.includeContents&&!removalSet(c.before,req.selected,true,pinIds)){if(historyPin)historyPin->release();if(previousPin)previousPin->release();fail("complete_removal_lifetime_closure_required");return;}
 for(auto id:pinIds){auto*p=(BridgeUnknown*)id;p->addRef();r.targetPins.push_back(p);}
 auto sent=track_folder_core::run(ops);
 // Ops has its own pre-Interpret boundary; release these preflight pins only afterwards.
 if(historyPin)historyPin->release();if(previousPin)previousPin->release();
 if(!sent.interpretCalled){r.clear();fprintf(f,"\"ok\":false,\"CanInterpret_called\":%s,\"CanInterpret_raw\":%d,\"Interpret_called\":false,\"automatic_retry\":false,\"error\":",sent.queryCalled?"true":"false",sent.can);jsonString(f,ops.tag.result.error?ops.tag.result.error:sent.error);fputc('}',f);return;}
 auto after=std::make_unique<Snapshot>();Expressions afterExpressions;bool captured=track_folder::capture(c.project,c.b,*after)&&(!r.includeContents||captureExpressions(c.project,c.b,*after,afterExpressions));void*top=captured?after->undo:nullptr;
 bool owned=captured&&after->history==r.history&&top&&top!=r.previous&&supportedHistoryEntry(top)&&partLengthHistoryEntryState(top,1)&&c.active();
 bool verifiedEffect=owned&&sent.result>0&&effect(*r.before,*after,r.targets)&&
     (!r.includeContents||expressionSurvivors(r.beforeExpressions,afterExpressions,r.removedParts));
 if(!r.deferred.target||(!r.entryRef&&verifiedEffect)){
  r.entry=top;r.entryRef=owned?partLengthRetainHistoryEntry(top):nullptr;
  r.owned=owned&&r.entryRef&&r.historyRef&&(!r.previous||r.previousRef)&&checkedProjectHistory(c.project,&why)==r.history&&bridge_edit::top<E>(r.history)==top;
 }else if(verifiedEffect&&top==r.entry){
  r.owned=deferredHistory(c.project,r);
 }
 r.afterCaptureError=captured?nullptr:(after->error?after->error:"complete_expression_frame_unavailable");
 r.verified=r.owned&&verifiedEffect;
 if(captured){r.after=std::move(after);r.afterExpressions=std::move(afterExpressions);}
 r.deferred.available=!r.verified&&r.entryRef&&r.deferred.afterCursor&&sent.result>0&&ops.tag.success();
 fprintf(f,"\"ok\":%s,\"Interpret_called\":true,\"Interpret_raw\":%d,\"single_native_action\":true,\"effect_verified\":%s,\"native_history_owned\":%s,\"receipt_id\":\"%llx\",\"receipt_preserved\":true,\"undo_available\":%s,\"automatic_retry\":false,\"track_selection_setter_called\":false,\"requested_target_count\":%zu,\"content_policy\":\"%s\",\"selection_follows_native_behavior\":true,\"routing_graph_and_Mixer_controls_verified\":false,\"saved\":false,\"target_Part_scope\":",(r.verified&&ops.tag.success())?"true":"false",sent.result,r.verified?"true":"false",r.owned?"true":"false",(unsigned long long)r.serial,r.owned&&r.after?"true":"false",r.targets.size(),r.includeFolders?"include_folder_contents":r.includeContents?"include_contents":"refuse_contents");emitPartScope(f,*r.before,r.targets);fputs(",\"target_removal_scope\":",f);emitRemovalScope(f,*r.before,r.targets);fputs(",\"target_owned_sidecar_scope\":",f);emitSidecarScope(f,*r.before,r.targets);fputs(",\"native_content_confirmation\":",f);track_remove_action_tag_native::emit(f,ops.tag.result);fprintf(f,",\"complete_source_and_NE_survivor_guard\":%s,\"reconcile_available\":%s,\"immediate_history_entry_bound\":%s,\"after_frame_capture_error\":",r.includeContents&&r.verified?"true":"false",r.deferred.available?"true":"false",r.deferred.afterCursor?"true":"false");jsonString(f,r.afterCaptureError);fputs(",\"error\":",f);jsonString(f,!ops.tag.success()?"action_local_NoDialog_cleanup_unverified_owned_receipt_preserved_no_retry":r.verified?nullptr:"removal_result_requires_receipt_and_full_current_frame_no_replay");fputc('}',f);

}
static void inspectTrackRemovalReceipt(FILE*f){using namespace track_remove;auto&r=receipt;auto p=currentProjectOwned();auto a=std::make_unique<Snapshot>(),z=std::make_unique<Snapshot>();bool available=observeOwned(p,*a,*z);bool retainable=r.attempted&&r.owned&&r.verified&&!r.undoAttempted&&p&&p==r.project;bool reconcilable=r.deferred.available&&p&&p==r.project;if(p)p->release();fprintf(f,"\"ok\":true,\"read_only\":true,\"receipt_id\":\"%llx\",\"attempted\":%s,\"owned\":%s,\"verified\":%s,\"undo_attempted\":%s,\"two_complete_current_frames_and_history_exact\":%s,\"undo_available\":%s,\"retain_available\":%s,\"reconcile_available\":%s,\"retain_requires_current_frame_match\":false,\"automatic_retry\":false}",(unsigned long long)r.serial,r.attempted?"true":"false",r.owned?"true":"false",r.verified?"true":"false",r.undoAttempted?"true":"false",available?"true":"false",available?"true":"false",retainable?"true":"false",reconcilable?"true":"false");}
static void reconcileTrackRemoval(FILE*f,const char*arg){
 using namespace track_remove;
 unsigned pid=0;unsigned long long root=0,serial=0;int used=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:receipt_id=%llx%n",&pid,&root,&serial,&used)!=3||
    arg[used]||pid!=GetCurrentProcessId()||!root||!serial){controlError(f,"explicit_PID_root_receipt_required");return;}
 char canonical[96];
 snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:receipt_id=%llx",pid,root,serial);
 auto&r=receipt;
 if(strcmp(canonical,arg)||root!=r.root||serial!=r.serial){controlError(f,"removal_receipt_identity_mismatch");return;}
 if(!r.attempted||r.verified||r.undoAttempted||!r.deferred.available||!ownPending()){
  controlError(f,"exact_original_deferred_removal_receipt_required");return;
 }
 auto p=currentProjectOwned();
 auto base=(uintptr_t)GetModuleHandleW(nullptr);
 auto image=(const unsigned char*)base;
 auto first=std::make_unique<Snapshot>(),second=std::make_unique<Snapshot>();
 NativeTransportState transport;
 const char*why=nullptr;
 const char*failure="deferred_removal_original_history_boundary_unavailable";
 bool okay=deferredBinary(base)&&deferredHistory(p,r)&&readNativeTransport(transport,&why);
 if(okay){
  auto before=history_command_tree::capture(p,r.history,image);
  failure="deferred_removal_original_command_graph_unproven";
  okay=deferredCommands(before,r,base);
  if(okay){
   failure="deferred_removal_complete_stable_effect_unproven";
   okay=track_folder::capture(p,base,*first)&&track_folder::capture(p,base,*second)&&
        first->history==r.history&&first->undo==r.entry&&!first->redo&&track_folder::same(*first,*second)&&
        effectEmpty(*r.before,*first,r.targets)&&track_folder_associated::sidecarFlagsSame(r.before->associated,first->associated);
  }
  if(okay){
   auto after=history_command_tree::capture(p,r.history,image);
   auto fresh=currentProjectOwned();
   failure="deferred_removal_original_history_or_command_graph_changed";
   okay=fresh==p&&deferredHistory(fresh,r)&&deferredCommands(after,r,base)&&history_command_tree::same(before,after)&&
        readNativeTransport(transport,&why)&&ownPending();
   if(fresh)fresh->release();
  }
 }
 if(p)p->release();
 if(okay){
  r.after=std::move(first);r.owned=true;r.verified=true;r.deferred.available=false;
 }
 fprintf(f,"\"ok\":%s,\"receipt_id\":\"%llx\",\"receipt_preserved\":true,\"effect_verified\":%s,\"native_history_owned\":%s,\"undo_available\":%s,\"Interpret_called\":false,\"history_command_called\":false,\"project_mutated\":false,\"automatic_retry\":false,\"error\":",
         okay?"true":"false",serial,okay?"true":"false",okay?"true":"false",okay?"true":"false");
 jsonString(f,okay?nullptr:failure);fputc('}',f);
}
static void controlTrackRemoval(FILE*f,const char*arg,bool undo){
 using namespace track_remove;unsigned pid=0;unsigned long long root=0,serial=0;int used=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:receipt_id=%llx%n",&pid,&root,&serial,&used)!=3||arg[used]||pid!=GetCurrentProcessId()||!root||!serial){controlError(f,"explicit_PID_root_receipt_required");return;}
 auto&r=receipt;if(root!=r.root||serial!=r.serial){controlError(f,"removal_receipt_identity_mismatch");return;}
 auto p=currentProjectOwned();auto done=[&](){if(p)p->release();};auto a=std::make_unique<Snapshot>(),z=std::make_unique<Snapshot>();
 // Retain RELEASES the claim: it issues no history command and asserts nothing about the current
 // Project frame. So it must not be gated on observeOwned(), which additionally demands that the
 // live frame still equal the recorded after-frame AND that this receipt's history entry still be
 // the current undo top. ANY later write destroys both, so a fully owned and fully verified receipt
 // became permanently unsettleable and line 58 then refused every track removal in the process
 // until a host restart. Measured live: receipt 18e1786c4f0ad81c inspected as owned=true,
 // verified=true, undo_attempted=false, yet undo_available=false AND retain_available=false.
 // See _dsh/codex-analysis/DEFECT-retain-gate.md.
 if(!undo){
  if(r.attempted&&!r.verified&&!r.undoAttempted&&p&&p==r.project&&r.before&&!r.targets.empty()){
   // Stage E deploy-7: a removal whose stock Interpret ran but whose effect could not be proven (the
   // post-frame capture was refused, then later writes moved the history top so reconcile can never
   // succeed) used to pin this receipt until a host restart and refuse every later removal. Release it
   // only on independent, selection-free evidence: a complete fresh track tree in which every requested
   // target is absent and every other track of the before-frame survives. Ownership and Undo are NOT
   // claimed, and the reply says so.
   auto now=project_track_tree::captureTracksIteratively(p,false);
   bool absent=now.complete,survive=now.complete;
   auto present=[&](uintptr_t id){for(auto&n:now.nodes)if(n.id==id)return true;return false;};
   if(now.complete){for(auto id:r.targets)if(present(id))absent=false;
    for(auto&n:r.before->tree.nodes)if(n.track&&!has(r.targets,n.id)&&!has(r.removedParts,n.id)&&!present(n.id))survive=false;}
   if(!absent||!survive){done();controlError(f,now.complete?"unverified_removal_targets_present_or_survivor_missing_not_releasable":"unverified_removal_complete_track_tree_unavailable");return;}
   const auto targets=r.targets.size();r.clear();done();
   fprintf(f,"\"ok\":true,\"receipt_released\":true,\"released_unverified_effect\":true,\"targets_absent_verified\":true,\"survivor_tracks_verified\":true,\"target_count\":%zu,\"native_history_owned\":false,\"undo_available\":false,\"history_command_called\":false,\"saved\":false}",targets);return;}
  if(!(r.attempted&&r.owned&&r.verified)){done();controlError(f,"partial_removal_not_retainable");return;}
  if(r.undoAttempted||!p||p!=r.project){done();controlError(f,"owned_after_frame_or_history_changed_no_control_or_retry");return;}
  r.clear();done();fputs("\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"saved\":false}",f);return;}
 if(!observeOwned(p,*a,*z)){done();controlError(f,"owned_after_frame_or_history_changed_no_control_or_retry");return;}
 using F=bool(*)(void*);using E=void*(*)(void*);r.undoAttempted=true;bool invoked=bridge_edit::step<F>(r.history,5);
 auto after=std::make_unique<Snapshot>();const char*why=nullptr;bool captured=track_folder::capture(p,(uintptr_t)GetModuleHandleW(nullptr),*after);
 Expressions restoredExpressions;bool expressionRestored=!r.includeContents||(captured&&captureExpressions(p,(uintptr_t)GetModuleHandleW(nullptr),*after,restoredExpressions)&&expressionSame(r.beforeExpressions,restoredExpressions));
 bool okay=invoked&&captured&&expressionRestored&&restoredAfterOwnedUndo(*r.before,*after)&&after->history==r.history&&after->undo==r.previous&&after->redo==r.entry&&checkedProjectHistory(p,&why)==r.history&&partLengthHistoryEntryState(r.entry,2);auto end=currentProjectOwned();okay=okay&&end==p;if(end)end->release();
 fprintf(f,"\"ok\":%s,\"Undo_called\":true,\"native_Undo_return\":%s,\"original_tree_known_music_and_history_restored\":%s,\"receipt_preserved\":%s,\"selection_restoration_promised\":false,\"automatic_retry_or_Redo\":false}",okay?"true":"false",invoked?"true":"false",okay?"true":"false",okay?"false":"true");done();if(okay)r.clear();
}
