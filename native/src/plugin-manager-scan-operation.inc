#pragma once
#include "plugin-manager-scan-action.hpp"
namespace plugin_manager_scan_native {
static uint64_t generation=0;
struct Held {
 semantic_binding_native::Owner target;std::vector<uintptr_t> managerWindows;unsigned managers=0;bool allIdle=true,privateActive=false,privateBlocked=false;plugin_manager_scan::View view;semantic_binding::Descriptor trigger;const char*error=nullptr;
 ~Held(){semantic_binding_native::clear(target);}
};
static bool project(uint32_t pid,uintptr_t root){
 if(pid!=GetCurrentProcessId()||!root)return false;NativeProjectActivationRuntime rt;if(!rt.profile())return false;auto a=rt.snapshot();auto broker=rt.brokerRoot();auto z=rt.snapshot();return a.available&&nativeActivationSameRegistry(a,z)&&rt.brokerAvailable()&&a.activeRoot==root&&broker==root&&!a.busy&&!a.blocked;
}
static bool capture(uintptr_t b,uintptr_t hwnd,uintptr_t primary,Held&s){
 s.privateActive=plugin_manager_scan::gate.active;s.privateBlocked=plugin_manager_scan::gate.blocked;native_window_context::Result windows;if(!native_window_context::acquire(b,nativeWindowContextRead,windows)){s.error=windows.error;return false;}
 const semantic_binding::Role*role=nullptr;for(const auto&r:semantic_binding::roles)if(!strcmp(r.family,"plugin_manager"))role=&r;if(!role){s.error="plugin_manager_role_not_registered";return false;}
 unsigned hits=0;
 for(unsigned i=0;i<windows.count;++i){auto&w=windows.rows[i];semantic_owner_discovery::decode(b,w,nativeWindowContextRead);if(w.ownerVt!=b+role->ownerVT)continue;
  semantic_binding_native::Owner o;const char*error=nullptr;if(!semantic_binding_native::bind(b,w,*role,o,&error)){s.error=error?error:"manager_formal_QI_failed";return false;}
  plugin_manager_scan::View v;bool good=plugin_manager_scan::view(b,(uintptr_t)o.primary,nativeWindowContextRead,v);if(!good){semantic_binding_native::clear(o);s.error="manager_signal_role_or_vector_unverified";return false;}
  ++s.managers;s.managerWindows.push_back(o.window);s.managerWindows.push_back((uintptr_t)o.primary);s.managerWindows.push_back(o.hwnd);s.allIdle=s.allIdle&&!v.dispatchDepth&&!v.progress;
  if(o.hwnd==hwnd&&(uintptr_t)o.primary==primary){++hits;if(hits==1){s.target=o;o={};s.view=v;}}
  semantic_binding_native::clear(o);
 }
 if(hits!=1){s.error="fresh_explicit_plugin_manager_owner_HWND_not_unique";return false;}
 DWORD ownerPid=0;auto thread=GetWindowThreadProcessId((HWND)hwnd,&ownerPid);if(!IsWindow((HWND)hwnd)||ownerPid!=GetCurrentProcessId()||thread!=GetCurrentThreadId()){s.error="manager_HWND_not_current_host_UI_thread";return false;}
 const char*e=nullptr;auto controller=s.target.controller;
 if(!semantic_binding::resolve("pluginRescan",[&](unsigned off,unsigned lim){return semantic_binding::inspect(b,controller,off,lim,nativeWindowContextRead,semantic_binding_native::integer);},s.trigger,e)||s.trigger.id!=101||s.trigger.vtable!=b+0x6596630||s.trigger.type!=semantic_binding::Type::Bool||!s.trigger.valueKnown||s.trigger.error){s.error=e?e:"pluginRescan101_formal_bool_unverified";return false;}
 return true;
}
static std::string token(uint32_t pid,uintptr_t root,const Held&s){char x[256]{};sprintf_s(x,"%u-%llx-%llx-%llx-%llx-%llx-%d-%llu",pid,(unsigned long long)root,(unsigned long long)s.target.window,(unsigned long long)s.target.hwnd,(unsigned long long)s.target.primary,(unsigned long long)s.trigger.binding,s.trigger.integer,(unsigned long long)generation);std::string out=x;for(auto a:s.managerWindows){char t[24]{};sprintf_s(t,"-%llx",(unsigned long long)a);out+=t;}return out;}
static void emit(FILE*f,const Held&s){fprintf(f,"{\"formal_manager_window_count\":%u,\"all_manager_progress_and_dispatch_idle\":%s,\"manager_token\":\"%llx\",\"parameter_controller_token\":\"%llx\",\"native_trigger_value\":%d,\"signal_dispatch_depth\":%u,\"owner_progress_token\":\"%llx\",\"scan_registry_initialized\":",s.managers,s.allIdle?"true":"false",(unsigned long long)s.view.manager,(unsigned long long)s.target.controller,s.trigger.integer,s.view.dispatchDepth,(unsigned long long)s.view.progress);uintptr_t registry=0;bool initialized=nativeWindowContextRead((uintptr_t)GetModuleHandleW(nullptr)+0x76f5140,&registry,8)&&registry;fputs(initialized?"true":"false",f);fprintf(f,",\"private_scan_in_flight\":%s,\"prior_scan_outcome_unknown_no_replay\":%s",s.privateActive?"true":"false",s.privateBlocked?"true":"false");fputs(",\"global_busy_claim\":\"complete_formal_manager_window_census_plus_private_inflight_gate\",\"busy_observation_is_not_scan_completion\":true}",f);}
}
static void pluginManagerScanOperation(FILE*f,const char*arg,bool write){
 using namespace plugin_manager_scan_native;unsigned pid=0;unsigned long long root=0,hwnd=0,primary=0;char expected[3072]{};int end=0;
 int n=arg?sscanf(arg,"expected_pid=%u:expected_active_root=%llx:hwnd=%llx:owner=%llx%n",&pid,&root,&hwnd,&primary,&end):0;
 if(n!=4||!pid||!root||!hwnd||!primary||(!write&&arg[end])){controlError(f,"expected_fresh_pid_root_manager_hwnd_owner_required");return;}
 if(write){int used=0;if(sscanf(arg+end,":expected_state=%3071[0-9a-f-]:policy=formal_rescan_global_cache_leave_trigger_idle%n",expected,&used)!=1||!used||arg[end+used]){controlError(f,"expected_state_and_explicit_global_cache_scan_policy_required");return;}}
 uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr);if(!nativeWindowContextBinary(b)||!semantic_binding::profile(b,nativeWindowContextRead)||!plugin_manager_scan::actionProfile(b,nativeWindowContextRead)){controlError(f,"unsupported_formal_plugin_manager_scan_binary");return;}
 if(!project(pid,root)){controlError(f,"expected_PID_active_project_root_unverified_no_scan");return;}
 Held before;if(!capture(b,hwnd,primary,before)){controlError(f,before.error);return;}auto state=token(pid,root,before);
 if(!write){fprintf(f,"\"ok\":true,\"read_only\":true,\"state_token\":");jsonString(f,state.c_str());fputs(",\"state\":",f);emit(f,before);fputs(",\"scan_attempted\":false,\"cache_rescan_completed\":false,\"scan_completion_inferred_from_idle\":false}",f);return;}
 if(state!=expected){controlError(f,"plugin_manager_state_token_changed_no_scan");return;}if(collectNativeActivationPending().any()){controlError(f,"finish_pending_receipts_before_global_plugin_scan");return;}
 auto resolve=[&](uintptr_t&binding,int32_t&value){if(!project(pid,root))return false;Held fresh;if(!capture(b,hwnd,primary,fresh)||fresh.target.controller!=before.target.controller||fresh.trigger.binding!=before.trigger.binding||fresh.managerWindows!=before.managerWindows||!fresh.allIdle)return false;binding=fresh.trigger.binding;value=fresh.trigger.integer;return true;};
 using Set=void(*)(void*,int32_t,int32_t);
 unsigned idleSets=0;auto set=[&](int32_t id,int32_t value){if(!project(pid,root)||collectNativeActivationPending().any())return false;if(id==101&&value==1)++generation;else if(id==101&&value==0)++idleSets;((Set)(b+0x46ce090))((void*)before.target.controller,id,value);return true;};
 auto r=plugin_manager_scan::execute(b,primary,before.target.controller,true,true,true,true,before.allIdle,nativeWindowContextRead,resolve,set);
 Held after;bool readback=capture(b,hwnd,primary,after);bool context=project(pid,root)&&!collectNativeActivationPending().any();bool ownerSame=readback&&after.target.controller==before.target.controller&&after.trigger.binding==before.trigger.binding&&after.managerWindows==before.managerWindows;bool ok=r.completion&&r.detached&&r.triggerRestored&&context&&ownerSame&&after.allIdle;
 fprintf(f,"\"ok\":%s,\"read_only\":false,\"scan_attempted\":%s,\"original_101_action_submissions\":%u,\"original_scan_call_returned\":%s,\"scan_start_notifications\":%u,\"scan_finish_notifications\":%u,\"list_change_notifications\":%u,\"cache_rescan_completed\":%s,\"observer_detached_verified\":%s,\"trigger_idle_verified\":%s,\"expected_project_and_pending0_preserved\":%s,\"same_manager_owner_binding\":%s,\"native_kind_count_deltas\":[%d,%d,%d],\"before\":",ok?"true":"false",r.submitted?"true":"false",r.submitted?1u:0u,r.returned?"true":"false",r.starts,r.finishes,r.lists,r.completion?"true":"false",r.detached?"true":"false",r.triggerRestored?"true":"false",context?"true":"false",ownerSame?"true":"false",r.deltas[0],r.deltas[1],r.deltas[2]);emit(f,before);fputs(",\"after\":",f);if(readback)emit(f,after);else fputs("null",f);fputs(",\"state_token\":",f);if(readback)jsonString(f,token(pid,root,after).c_str());else fputs("null",f);
 fprintf(f,",\"trigger_false_set_submissions\":%u,\"original_trigger_value_preserved\":%s",idleSets,readback&&after.trigger.integer==before.trigger.integer?"true":"false");fputs(",\"error\":",f);if(ok)fputs("null",f);else jsonString(f,r.error?r.error:!readback?after.error:"scan_post_context_or_owner_changed");fprintf(f,",\"no_replay\":%s,\"automatic_retry\":false,\"automatic_rollback\":false,\"project_history_submit\":false,\"plugin_load_attempted\":false,\"scan_may_change_global_plugin_registry_and_cache\":true,\"plugin_loadability_or_disk_persistence_verified\":false,\"undo_kind\":\"NA_global_plugin_discovery_no_scan_Undo\",\"trigger_false_reset_is_not_cache_Undo\":true}",r.noReplay?"true":"false");
}
