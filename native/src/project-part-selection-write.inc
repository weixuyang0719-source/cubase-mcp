#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
#include <string>
#include "bridge-edit-ambient.hpp"
// Selection-only original Project store methods. No EditAggregate/Submit or Undo.
#pragma once
#include "project-part-selection-execute.hpp"
#include "track-folder-binder-pins.hpp"
#include "project-selection-owner.hpp"
namespace project_part_selection_write {
struct Context:project_part_repeat::Context {
 explicit_selection_owner::IDs ownerPartIds,ownerProof;
 bool bindWindow(){native_window_context::Result windows;if(!native_window_context::acquire(b,nativeWindowContextRead,windows)){error="fresh_native_window_tree_failed";return false;}recipients=repeat_recipient::inspect(b,nativeWindowContextRead,windows.rows,windows.count);unsigned hits=0,trackCandidates=0;BridgeUnknown*held=nullptr;uintptr_t foundWindow=0,foundCurrent=0,foundView=0,foundStore=0;
 for(unsigned wi=0;wi<windows.count;++wi){const auto&w=windows.rows[wi];if(w.ownerVt!=b+0x62c5650&&w.ownerVt!=b+0x60f6150)continue;NativePlatformDescriptor d;if(!w.platform||!readNativePlatformDescriptor(b,w.platform,nativeWindowContextRead,d))continue;auto valid=[](uintptr_t h,uint32_t&pid,uint32_t&tid){DWORD p=0;if(!IsWindow((HWND)h))return false;tid=GetWindowThreadProcessId((HWND)h,&p);pid=p;return tid&&IsWindow((HWND)h);};if(!validateNativePlatformHwnd(d,GetCurrentProcessId(),valid)||d.hwnd!=hwnd)continue;uintptr_t qi=0;if(!nativeWindowContextRead(w.ownerVt,&qi,8)||qi!=b+(w.ownerVt==b+0x60f6150?0x290a4b4:0x3790bf8))continue;unsigned char iid[16];memcpy(iid,(void*)(b+0x7794438),16);BridgeUnknown*r=nullptr;if(((BridgeUnknown*)w.owner)->query(iid,(void**)&r)!=OK||!r){if(r)r->release();continue;}EditorOwnedViews units;if(w.ownerVt==b+0x60f6150){auto own=project_part_selection::readFocusOwnedUnits(b,(uintptr_t)r,nativeWindowContextRead);if(!own.complete){r->release();continue;}units.primary=(uintptr_t)r;units.current=own.current;units.count=own.units.count;units.complete=true;for(int j=0;j<units.count;++j){units.rows[j].object=own.units.rows[j].object;units.rows[j].vtable=own.units.rows[j].vtable;}}else if(!readEditorOwnedViews(b,(uintptr_t)r,nativeWindowContextRead,units)){r->release();continue;}for(int ui=0;ui<units.count;++ui){auto&u=units.rows[ui];if(u.object!=units.current)continue;UnitOwnedList v;const char*viewError=nullptr;if(!readProjectRoutingUnitViews(b,u.object,(uintptr_t)r,nativeWindowContextRead,v,viewError))continue;for(int vi=0;vi<v.count;++vi){auto&a=v.rows[vi];if(a.vtable!=b+0x62e7038)continue;++trackCandidates;auto m=project_part_selection::trackMetadata(b,a.object,nativeWindowContextRead);if(!m.ownerBinding)continue;++hits;if(hits==1){r->addRef();held=r;foundWindow=w.window;foundCurrent=units.current;foundView=a.object;foundStore=m.store;}}}r->release();}
 auto effectivePriority=explicit_project_route::match(recipients.ok,recipients.duplicate,recipients.windows[0],recipients.windows[1],foundWindow);explicit_selection_owner::IDs proof;const char*ownerReason=nullptr;if(hits!=1||trackCandidates!=1||!explicit_selection_owner::bind(b,project,(uintptr_t)held,foundCurrent,foundView,foundStore,{},ownerPartIds,effectivePriority,proof,&ownerReason)){if(held)held->release();error=hits!=1?"explicit_Project_HWND_track_store_owner_not_unique":trackCandidates!=1?"explicit_Project_HWND_current_trackview_not_unique":ownerReason?ownerReason:"explicit_Project_HWND_current_unique_trackview_or_effective_priority_mismatch";return false;}if(windowRoot&&(held!=windowRoot||window!=foundWindow||current!=foundCurrent||view!=foundView||store!=foundStore||proof!=ownerProof)){held->release();error="fresh_Project_window_unit_store_binding_changed";return false;}if(!windowRoot){windowRoot=held;ownerProof=std::move(proof);window=foundWindow;current=foundCurrent;view=foundView;store=foundStore;}else held->release();return true;}
};
struct Spec {uintptr_t id=0;std::string path;};
static bool idList(const char*s,std::vector<uintptr_t>&out){out.clear();if(!strcmp(s,"none"))return true;std::unordered_set<uintptr_t>seen;std::string value=s;size_t pos=0;while(pos<value.size()){auto end=value.find(',',pos);auto word=value.substr(pos,end==std::string::npos?end:end-pos);unsigned long long id=0;int n=0;if(word.empty()||sscanf(word.c_str(),"%llx%n",&id,&n)!=1||n!=(int)word.size()||!id||out.size()>=size_t(bridge_ceiling::kRequestItems)||!seen.insert((uintptr_t)id).second)return false;out.push_back((uintptr_t)id);if(end==std::string::npos)break;pos=end+1;if(pos==value.size())return false;}return !out.empty();}
static bool specs(const char*s,std::vector<Spec>&out){
 out.clear();if(!strcmp(s,"none"))return true;
 std::unordered_set<uintptr_t>seenIds;std::unordered_set<std::string>seenPaths;
 std::string value=s;size_t pos=0;
 while(pos<value.size()){
  auto end=value.find(';',pos);auto word=value.substr(pos,end==std::string::npos?end:end-pos);
  const auto sep=word.find(',');
  if(sep==std::string::npos||sep==0||sep+1==word.size()||word.size()-sep-1>16)return false;
  auto path=word.substr(0,sep),token=word.substr(sep+1);
  unsigned long long id=0;
  if(token.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos||
     sscanf(token.c_str(),"%llx",&id)!=1||!id||
     !pssExplicitPath(("part_path="+path).c_str())||out.size()>=size_t(bridge_ceiling::kRequestItems))return false;
  if(!seenIds.insert((uintptr_t)id).second||!seenPaths.insert(path).second)return false;
  out.push_back({(uintptr_t)id,std::move(path)});if(end==std::string::npos)break;
  pos=end+1;if(pos==value.size())return false;
 }
 return !out.empty();
}
static bool sameSet(std::vector<uintptr_t>a,std::vector<uintptr_t>b){std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());return a==b;}
static bool captureSet(Context&c,std::vector<uintptr_t>&ids,const char*&error){
 // E0/F0 clear the derived pointer array while maintaining their cached count.
 // Source-native3864c50 is the cache builder called by formal C8/138. Invoke
 // it only for that count/array mismatch, never write selection/cache flags.
 uintptr_t fn=0;if(!nativeWindowContextRead(c.b+0x62e7ab8+0xc8,&fn,8)||fn!=c.b+0x38b64d0){error="formal_count_role_changed";return false;}int count=((int(*)(void*))fn)((void*)c.store),used=-1;if(count<0||count>bridge_ceiling::kRequestItems||!nativeWindowContextRead(c.store+0x44,&used,4)){error="bounded_native_selection_count_unavailable";return false;}if(count!=used)((void(*)(void*))(c.b+0x38b6e90))((void*)c.store);
 auto set=project_selection_set::capture(c.b,c.store,c.view+0x68,nativeWindowContextRead,[](uintptr_t p,uintptr_t f,int&v){v=((int(*)(void*))f)((void*)p);return true;});ids.clear();if(!set.complete){error=set.error;return false;}for(int i=0;i<set.count;++i){auto&r=set.rows[i];if(r.vtable!=c.b+0x5f3f960){error="current_selected_non_MIDI_object_restore_scope_unsupported";return false;}ids.push_back(r.primary+0x20);}return true;}
static bool profile(uintptr_t b){unsigned char bytes[32]{};
 const uintptr_t vt=0x62e7ab8;const uintptr_t offsets[]={8,0x10,0xe0,0xf0,0xc8,0x150};const uintptr_t methods[]={0x39c19a0,0x39c19c0,0x38b6550,0x38b6760,0x38b64d0,0x38be730};for(unsigned i=0;i<6;++i){uintptr_t fn=0;if(!nativeWindowContextRead(b+vt+offsets[i],&fn,8)||fn!=b+methods[i])return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1086;if(!nativeWindowContextRead(b+0x38b6550,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1087;if(!nativeWindowContextRead(b+0x38b6760,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1088;if(!nativeWindowContextRead(b+0x478d8b0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1089;if(!nativeWindowContextRead(b+0x478d8d0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1090;if(!nativeWindowContextRead(b+0x478d6d0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1091;if(!nativeWindowContextRead(b+0x478d6f0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1092;if(!nativeWindowContextRead(b+0x388e360,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1093;if(!nativeWindowContextRead(b+0x388e4b0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1094;if(!nativeWindowContextRead(b+0x38be730,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1095;if(!nativeWindowContextRead(b+0x31ba9d0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k205;if(!nativeWindowContextRead(b+0x31a5b90,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k204;if(!nativeWindowContextRead(b+0x31a5bb0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1096;if(!nativeWindowContextRead(b+0x38b64d0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1097;if(!nativeWindowContextRead(b+0x38b6e90,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1098;if(!nativeWindowContextRead(b+0x38b6c30,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 return true;}
// Selection-only boundary: typed hierarchy/track flags and the complete Project
// object selected set. Musical payload and Piano child selection are not read.
static std::string path(const project_track_tree::Node&p){std::string s;for(auto n:p.path){if(!s.empty())s+='.';s+=std::to_string(n);}return s;}
static const project_track_tree::Node* part(const project_track_tree::Frame&tree,uintptr_t id){
 if(!tree.complete||id<0x20)return nullptr;
 auto found=std::find_if(tree.nodes.begin(),tree.nodes.end(),[&](const auto&n){return n.id==id;});
 if(found==tree.nodes.end()||found->track||!found->parent||!found->type.verified||!found->type.type||strcmp(found->type.type->kind,"midi_part")||found->type.primary!=id-0x20)return nullptr;
 return &*found;
}
// Admit only the exact planned one-object delta. Never adopt an observer's or
// user's different complete set as the expected set for subsequent setters.
template<class Capture,class Change>static bool changeExact(std::vector<uintptr_t>&expected,uintptr_t id,bool value,Capture capture,Change change){
 std::vector<uintptr_t>observed;if(!capture(observed)||!sameSet(observed,expected))return false;
 auto next=expected;auto found=std::find(next.begin(),next.end(),id);
 if(value&&found==next.end())next.push_back(id);else if(!value&&found!=next.end())next.erase(found);
 if(!change(id,value)||!capture(observed)||!sameSet(observed,next))return false;
 expected.swap(next);return true;
}
static void emitIDs(FILE*f,const std::vector<uintptr_t>&ids){fputc('[',f);for(size_t i=0;i<ids.size();++i)fprintf(f,"%s\"%llx\"",i?",":"",(unsigned long long)ids[i]);fputc(']',f);}
static void operation(FILE*f,const char*arg){unsigned pid=0;unsigned long long root=0,hwnd=0;int n=0;
 if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes||sscanf(arg,"expected_pid=%u:expected_root=%llx:hwnd=%llx:expected_selected=%n",&pid,&root,&hwnd,&n)!=3||!n||!pid||!root||!hwnd||pid!=GetCurrentProcessId()){controlError(f,"explicit_PID_root_ProjectHWND_expected_set_and_target_set_required");return;}
 const char*split=strchr(arg+n,':');
 if(!split||strncmp(split,":parts=",7)||strchr(split+7,':')){controlError(f,"explicit_PID_root_ProjectHWND_expected_set_and_target_set_required");return;}
 std::string old(arg+n,split);
 std::vector<uintptr_t>expected,desired;std::vector<Spec>requested;if(!idList(old.c_str(),expected)||!specs(split+7,requested)){controlError(f,"invalid_explicit_Project_MIDI_selection_sets");return;}for(auto&s:requested)desired.push_back(s.id);
 Context c;c.ownerPartIds=expected;c.ownerPartIds.insert(c.ownerPartIds.end(),desired.begin(),desired.end());c.b=(uintptr_t)GetModuleHandleW(nullptr);c.hwnd=(uintptr_t)hwnd;auto done=[&]{c.clear();};if(!profile(c.b)||!nativeWindowContextBinary(c.b)||!project_part_selection::profile(c.b,nativeWindowContextRead)||!repeat_recipient::profile(c.b,nativeWindowContextRead)){controlError(f,"unsupported_Project_selection_writer_binary");return;}
 c.project=currentProjectOwned();if(!c.project||(uintptr_t)c.project!=(uintptr_t)root){done();controlError(f,"expected_active_root_mismatch");return;}if(collectNativeOrdinaryEditPending().any()){done();controlError(f,"pending_receipts_require_resolution_before_selection_change");return;}
 const char*error=nullptr;void*history=checkedProjectHistory(c.project,&error);using Entry=void*(*)(void*);using Flag=bool(*)(void*);if(!history||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){done();controlError(f,error?error:"history_inhibited_or_group_active");return;}auto undo=bridge_edit::top<Entry>(history),redo=bridge_edit::redo<Entry>(history);
 if(!c.bindWindow()){auto e=c.error;done();controlError(f,e);return;}
 auto tree=project_track_tree::capture(c.project,true);if(!tree.complete){done();controlError(f,"complete_formal_tree_required");return;}
 for(auto&s:requested){auto p=part(tree,s.id);if(!p||path(*p)!=s.path){done();controlError(f,"fresh_explicit_Part_ID_path_join_failed");return;}}
 std::vector<uintptr_t>before,after;if(!captureSet(c,before,error)||!sameSet(before,expected)){done();controlError(f,error?error:"expected_current_Project_selected_set_changed");return;}for(auto id:before)if(!part(tree,id)){done();controlError(f,"selected_Part_not_in_complete_formal_tree");return;}
 auto rolling=before;
 auto stable=[&](){const char*e=nullptr;if(!c.active()||checkedProjectHistory(c.project,&e)!=history||bridge_edit::top<Entry>(history)!=undo||bridge_edit::redo<Entry>(history)!=redo||bridge_edit::historyBusy(slot<Flag>(history,14)(history))||!c.bindWindow())return false;return project_track_tree::same(tree,project_track_tree::capture(c.project,true));};
 auto capture=[&](std::vector<uintptr_t>&ids){return captureSet(c,ids,error);};
 auto validate=[&](){std::vector<uintptr_t>current;return stable()&&capture(current)&&sameSet(current,rolling);};
 // Retain native store lifetime exactly as existing formalEditorSelection does.
 auto store=c.store;((unsigned(*)(void*))(c.b+0x39c19a0))((void*)store);unsigned calls=0;bool began=false,ended=false,transport=true;
 auto change=[&](uintptr_t id,bool value){
  // run() just validated ownership/history/tree; no yield or notification lies
  // between that boundary and this guarded original store call.
  return changeExact(rolling,id,value,capture,[&](uintptr_t object,bool selected){
   uintptr_t vt=0,get=0,set=0;if(!nativeWindowContextRead(object-0x20,&vt,8)||vt!=c.b+0x5f3f960||!nativeWindowContextRead(vt+0x140,&get,8)||get!=c.b+0x31a5bb0||!nativeWindowContextRead(vt+0x138,&set,8)||set!=c.b+0x31ba9d0)return false;
   bool current=((bool(*)(void*))get)((void*)(object-0x20));if(current!=(std::find(rolling.begin(),rolling.end(),object)!=rolling.end()))return false;
   if(current==selected)return true;
   ((bool(*)(void*,void*))(c.b+(selected?0x38b6550:0x38b6760)))((void*)store,(void*)(object-0x20));++calls;return true;
  });
 };
 struct Ops {decltype(validate)&validateFn;decltype(change)&changeFn;Context&c;uintptr_t store;bool validate(){return validateFn();}bool begin(){if(!c.bindWindow()||c.store!=store)return false;((void(*)(void*))(c.b+0x478d8b0))((void*)store);return true;}bool end(){if(!c.bindWindow()||c.store!=store)return false;((void(*)(void*))(c.b+0x478d8d0))((void*)store);return true;}bool change(uintptr_t id,bool v){return changeFn(id,v);}}ops{validate,change,c,store};
 auto outcome=project_part_selection_edit::run(before,desired,ops);began=outcome.began;ended=outcome.ended;transport=outcome.transport;

 bool boundary=stable(),known=captureSet(c,after,error),effect=transport&&boundary&&known&&sameSet(after,desired)&&(!began||ended);((unsigned(*)(void*))(c.b+0x39c19c0))((void*)store);
 fprintf(f,"\"ok\":%s,\"read_only\":false,\"selection_mutation_calls\":%u,\"before_notified\":%s,\"after_notified\":%s,\"effect_verified\":%s,\"current_selected_set_complete\":%s,\"selection_proof_scope\":\"Project_object_set_typed_tree_track_selection_and_history\",\"selection_tree_and_history_preserved\":%s,\"full_music_payload_compared\":false,\"child_event_selection_compared\":false,\"whole_known_MIDI_graph_and_track_selection_unchanged\":false,\"history_unchanged\":%s,\"native_Submit_called\":false,\"native_Undo_called\":false,\"automatic_retry\":false,\"before_selected_part_ids\":",effect?"true":"false",calls,began?"true":"false",ended?"true":"false",effect?"true":"false",known?"true":"false",boundary?"true":"false",boundary?"true":"false");emitIDs(f,before);explicit_selection_owner::emit(f,c.ownerProof);fputs(",\"requested_selected_part_ids\":",f);emitIDs(f,desired);fputs(",\"current_selected_part_ids\":",f);emitIDs(f,after);fputs(",\"error\":",f);jsonString(f,effect?nullptr:!boundary?"context_history_tree_or_track_selection_changed":!known?error:"native_group_or_observer_selection_differs_explicit_target_inspect_no_retry");fputs(",\"restoration\":\"fresh_same_operation_with_expected_current_set_and_original_ID_path_set_not_history_Undo\",\"unassessed\":\"MIDI_and_Audio_payload_Piano_child_selection_scroll_current_primary_focus_and_linkedMixer\"}",f);done();
}
}
