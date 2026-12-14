// Include AFTER mixer_automation_binding_operation_candidate.inc and
// window_context_operation.inc. Source-only integration unit; no dispatcher installed.
#include <memory>
#include "plugin-context-menu-preview-native.hpp"
#include "semantic-window-interface.hpp"
// This function consumes the SAME fresh request resolver as the existing owner/key reader.
// It deliberately supports occupied external Inserts only; no Folder target/Strip fallback.
struct PluginMenuTraceContext{UID identity{};unsigned parameter=0;};
static void pluginMenuTraceEmit(void*p,const char*phase){auto*c=(PluginMenuTraceContext*)p;logEvent(phase,(int)c->parameter,c->identity);}
static void inspectPluginParameterContextMenu(FILE*f,void*channels,const MixerAutomationBindingRequest&r,bool guiLease){
 if(!guiLease||!r.inserts||!r.observeIdentity||r.parameterID>0x7fffffffu){controlError(f,"fresh_insert_explicit_SDK_parameter_and_GUI_lease_required");return;}
 PluginMenuTraceContext trace{};trace.parameter=r.parameterID;uint64_t requestIdentity=lastRequest;memcpy(trace.identity,&requestIdentity,8);memcpy(trace.identity+8,&r.parameterID,4);pluginMenuTraceEmit(&trace,"menu.operation.target.begin");
 StripStandardTarget target;const char*e=nullptr;if(!mixerAutomationBindingAcquire(channels,r,target,&e)){controlError(f,e);return;}
 pluginMenuTraceEmit(&trace,"menu.operation.target.end");
 struct TargetScope{StripStandardTarget*t;~TargetScope(){stripStandardRelease(*t);}} cleanup{&target};
 int count=slot<int(*)(void*)>(target.controller,8)(target.controller);if(count<1||count>4096){controlError(f,"published_parameter_table_outside_preview_bound");return;}
 pluginMenuTraceEmit(&trace,"menu.operation.SDK_census.begin");ControllerParameterInfo info{};unsigned matches=0;
 for(int i=0;i<count;++i){ControllerParameterInfo p{};if(slot<Result(*)(void*,int32_t,ControllerParameterInfo&)>(target.controller,9)(target.controller,i,p)!=OK){controlError(f,"published_parameter_table_read_failed");return;}if(p.id==r.parameterID){info=p;++matches;}}
 pluginMenuTraceEmit(&trace,"menu.operation.SDK_census.end");if(matches!=1){controlError(f,"unique_published_SDK_parameter_required");return;}
 double normalized=slot<double(*)(void*,uint32_t)>(target.controller,14)(target.controller,r.parameterID);
 if(!std::isfinite(normalized)||normalized<0||normalized>1){controlError(f,"SDK_parameter_value_invalid");return;}
 uintptr_t image=(uintptr_t)GetModuleHandleW(nullptr);
 auto read=[](uintptr_t p,void*out,size_t n){return nativeWindowContextRead(p,out,n);};
 if(!nativeWindowContextBinary(image)||!semantic_window_interface::profile(image,read)){controlError(f,"formal_window_source_profile_required");return;}
 auto fresh=[&](){pluginMenuTraceEmit(&trace,"menu.fresh.target_CAS.begin");if(!mixerAutomationBindingSame(channels,r,target)||slot<int(*)(void*)>(target.controller,8)(target.controller)!=count)return false;
  pluginMenuTraceEmit(&trace,"menu.fresh.target_CAS.end");unsigned found=0;pluginMenuTraceEmit(&trace,"menu.fresh.SDK_info.begin");for(int i=0;i<count;++i){ControllerParameterInfo p{};if(slot<Result(*)(void*,int32_t,ControllerParameterInfo&)>(target.controller,9)(target.controller,i,p)!=OK)return false;if(p.id==r.parameterID){if( compat_pins::compare(&p,&info,sizeof(p)))return false;++found;}}
  pluginMenuTraceEmit(&trace,"menu.fresh.SDK_info.end");double now=slot<double(*)(void*,uint32_t)>(target.controller,14)(target.controller,r.parameterID);return found==1&&! compat_pins::compare(&now,&normalized,sizeof(now));};
 auto window=[&](uintptr_t wanted){native_window_context::Result rows;if(!native_window_context::acquire(image,read,rows))return false;unsigned found=0;uintptr_t vt=0;for(unsigned i=0;i<rows.count;++i)if(rows.rows[i].window==wanted){++found;vt=rows.rows[i].windowVt;}if(found!=1)return false;
  auto type=[&](uintptr_t w){return ((bool(*)(void*))(image+0x4741d30))((void*)w);};
  auto owner=[&](uintptr_t w){return ((uintptr_t(*)(void*))(image+0x475d4e0))((void*)w);};
  auto handle=[&](uintptr_t w){return ((uintptr_t(*)(void*))(image+0x4760e00))((void*)w);};
  auto validate=[](uintptr_t h){DWORD p=0;DWORD thread=GetWindowThreadProcessId((HWND)h,&p);return IsWindow((HWND)h)&&p==GetCurrentProcessId()&&thread==GetCurrentThreadId()&&IsWindowVisible((HWND)h)&&IsWindowEnabled((HWND)h);};
  return semantic_window_interface::inspect(wanted,vt,true,read,type,owner,handle,validate).hwndVerified;};
 plugin_menu_preview::NativeApi<decltype(read),decltype(fresh),decltype(window)> api(image,target.node,read,fresh,window,pluginMenuTraceEmit,&trace);
 auto out=std::make_unique<plugin_menu_preview::Result>();pluginMenuTraceEmit(&trace,"menu.operation.run.begin");plugin_menu_preview::run(api,r.parameterID,true,*out);pluginMenuTraceEmit(&trace,"menu.operation.run.returned");
 fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"menu_available\":%s,\"complete\":%s,\"SDK_parameter_id\":%u,\"parameter_pointer_nonnull\":true,\"context_menu_create_calls\":%u,\"execute_calls\":0,\"popup_calls\":0,\"createView_calls\":0,\"host_window\":\"%llx\",\"host_UPlugView\":\"%llx\",\"official_IPlugView\":\"%llx\",\"menu\":\"%llx\",\"descriptors\":[",out->complete?"true":"false",out->available?"true":"false",out->complete?"true":"false",r.parameterID,out->menuCalls,(unsigned long long)out->window,(unsigned long long)out->hostView,(unsigned long long)out->plugView,(unsigned long long)out->menu);
 if(out->complete)for(int i=0;i<out->count;++i){if(i)fputc(',',f);auto&row=out->rows[i];fprintf(f,"{\"tag\":%d,\"flags\":%d,\"name_utf16_code_units_hex\":\"",row.item.tag,row.item.flags);for(auto c:row.item.name)fprintf(f,"%04x",(unsigned)c);fprintf(f,"\",\"target\":\"%llx\",\"target_canonical\":\"%llx\",\"target_vtable\":\"%llx\"}",(unsigned long long)row.target,(unsigned long long)row.targetCanonical,(unsigned long long)row.targetVT);}
 fputs("],\"error\":",f);if(out->error)jsonString(f,out->error);else fputs("null",f);fputs(",\"identities_request_local_only\":true,\"item_execution_supported\":false}",f);
}

static void inspectPluginParameterContextMenuWire(FILE*f,void*channels,const char*op,bool lease){
 unsigned long long epoch=0;unsigned serial=0,slotIndex=0,param=0;int n=0;
 if(!op||sscanf(op,"inspect_plugin_parameter_context_menu:%llx-%u:slot=%u:parameter_id=%u%n",&epoch,&serial,&slotIndex,&param,&n)!=4||op[n]||!epoch||!serial||slotIndex>15||param>0x7fffffffu){controlError(f,"invalid_plugin_menu_preview_wire");return;}
 char canonical[220];snprintf(canonical,sizeof(canonical),"inspect_plugin_parameter_context_menu:%llx-%u:slot=%u:parameter_id=%u",epoch,serial,slotIndex,param);if(strcmp(op,canonical)){controlError(f,"noncanonical_plugin_menu_preview_wire");return;}
 char binding[300];snprintf(binding,sizeof(binding),"inspect_mixer_automation_parameter_bindings:%llx-%u:section=Inserts:slot=%u:child=0:offset=0:limit=1:parameter_id=%u",epoch,serial,slotIndex,param);MixerAutomationBindingRequest r;if(!mixerAutomationBindingParse(binding,r)){controlError(f,"plugin_menu_preview_binding_parse_failed");return;}inspectPluginParameterContextMenu(f,channels,r,lease);
}
