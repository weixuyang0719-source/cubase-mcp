#include "plugin-manager-binding-pins.hpp"
// Include after window_context_operation.inc. Host UI thread. No arbitrary pointers accepted.
#include "semantic-binding-model.hpp"
#include "semantic-binding-pins.hpp"
#include "semantic-owner-discovery.hpp"
#include "semantic-owner-formal-adapter.inc"
#include "semantic-native-hwnd-query.hpp"
#include "semantic-binding-json.hpp"
#include "semantic-time-native.inc"
#include "semantic-stringlist-native.inc"
#include "semantic-bound-value-native.inc"
namespace semantic_binding_native {
struct Owner{BridgeUnknown*primary=nullptr;uintptr_t window=0,hwnd=0,controller=0;const semantic_binding::Role*role=nullptr;const char*hwndSource=nullptr;};
static void clear(Owner&o){auto p=o.primary;o={};if(p)p->release();}
static bool bind(uintptr_t b,const native_window_context::Row&input,const semantic_binding::Role&r,Owner&out,const char**reason=nullptr){
 auto fail=[&](const char*e){if(reason)*reason=e;return false;};uintptr_t method=0;auto w=input;auto discovery=semantic_owner_discovery::decode(b,w,nativeWindowContextRead);if(!discovery.decoded||!discovery.formalHwndVerified)return fail(discovery.reason);
 if(w.ownerVt!=b+r.ownerVT||!nativeWindowContextRead(w.ownerVt,&method,8)||method!=b+r.qi)return fail("owner_secondary_role_or_QI_slot_mismatch");
 unsigned char iid[16];memcpy(iid,(void*)(b+0x7794438),16);BridgeUnknown*p=nullptr;
 if(((BridgeUnknown*)w.owner)->query(iid,(void**)&p)!=OK||!p){if(p)p->release();return fail("owner_primary_formal_QI_failed");}
 uintptr_t vt=0,cv=0;uintptr_t c=(uintptr_t)p+r.offset;
 if(!nativeWindowContextRead((uintptr_t)p,&vt,8)||vt!=b+r.primaryVT){p->release();return fail("owner_primary_role_mismatch");}
 if(!strcmp(r.family,"plugin_manager")){auto dos=(const IMAGE_DOS_HEADER*)b;auto nt=(const IMAGE_NT_HEADERS*)(b+dos->e_lfanew);if(!plugin_manager_binding::owner(b,nt->OptionalHeader.SizeOfImage,(uintptr_t)p,nativeWindowContextRead)){p->release();return fail("plugin_manager_exact_class_controller_profile_mismatch");}}
 if(!nativeWindowContextRead(c,&cv,8)||(r.offset?cv!=b+0x65bee80:cv!=vt)){p->release();return fail("parameter_controller_role_mismatch");}
 auto after=w;auto final=semantic_owner_discovery::decode(b,after,nativeWindowContextRead);
 if(!final.decoded||!final.formalHwndVerified||after.owner!=w.owner||after.ownerVt!=w.ownerVt||final.formalHwnd!=discovery.formalHwnd){p->release();return fail("formal_UWindow_owner_HWND_changed_during_typed_QI");}
 uintptr_t hwnd=final.formalHwnd;const char*source="formal_UWindow_predicate_GetOwner_GetNativeHandle_fresh_manager";
 out.primary=p;out.role=&r;out.controller=c;out.window=w.window;out.hwnd=hwnd;out.hwndSource=source;if(reason)*reason="typed_owner_QI_controller_HWND_bound";return true;
}
static bool integer(uintptr_t c,int32_t id,uintptr_t expected,int32_t&out){
 auto b=(uintptr_t)GetModuleHandleW(nullptr);using Lookup=uintptr_t(*)(void*,int32_t);uintptr_t record=((Lookup)(b+0x46cf930))((void*)c,id),binding=0;
 if(!record||!nativeWindowContextRead(record,&binding,8)||binding!=expected)return false;
 using Get=int32_t(*)(void*,int32_t);out=((Get)(b+0x46ce010))((void*)c,id);return true;
}
static bool text(uintptr_t b,const semantic_binding::Descriptor&d,wchar_t*out,unsigned cap){
 if(semantic_bound_value_native::role(b,d))return semantic_bound_value_native::text(b,d,out,cap);
 if(semantic_stringlist_native::find(d.vtable-b))return semantic_stringlist_native::text(b,d,out,cap);
 if(d.type!=semantic_binding::Type::String||cap<2)return false;uintptr_t f=0,vt=0;
 if(!nativeWindowContextRead(d.vtable+0x230,&f,8)||f!=b+0x455c4a0||!nativeWindowContextRead(d.binding+0x40,&vt,8)||vt!=b+0x5ec8c78)return false;
 // The proven native CmString wide query may maintain encoding cache; it does not edit the parameter value.
 using Wide=const wchar_t*(*)(void*);const wchar_t*s=((Wide)(b+0x192e480))((void*)(d.binding+0x40));if(!s)return false;
 for(unsigned i=0;i<cap;++i){if(!nativeWindowContextRead((uintptr_t)(s+i),out+i,2))return false;if(!out[i])return true;}return false;
}
static void emit(FILE*f,uintptr_t b,const semantic_binding::Descriptor&d){
 fputs("{\"key\":",f);jsonString(f,d.key);fprintf(f,",\"native_id\":%d,\"record_token\":\"%llx\",\"binding_token\":\"%llx\",\"binding_vtable_rva\":\"%llx\",\"type\":\"%s\",\"integer_value_known\":%s,\"integer_value\":",d.id,(unsigned long long)d.record,(unsigned long long)d.binding,(unsigned long long)(d.vtable-b),semantic_binding::typeName(d.type),d.valueKnown?"true":"false");if(d.valueKnown)fprintf(f,"%d",d.integer);else fputs("null",f);
 fprintf(f,",\"range_known\":%s,\"minimum\":%d,\"maximum\":%d,\"enabled_known\":false,\"enum_options_known\":false",d.rangeKnown?"true":"false",d.minimum,d.maximum);
 fputs(",\"native_value_class\":",f);if(d.nativeClass)jsonString(f,d.nativeClass);else fputs("null",f);
 fprintf(f,",\"derived_value_read_only\":%s,\"native_integer_units_known\":false",d.derivedReadOnly?"true":"false");
 semantic_time_native::emit(f,b,d);
 semantic_bound_value_native::emit(f,b,d);
 wchar_t value[1024]{};char utf8[4096]{};bool tk=text(b,d,value,1024);if(tk)tk=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,-1,utf8,sizeof(utf8),nullptr,nullptr)>0;semanticBindingEmitValidatedText(f,tk,utf8);
 fputs(",\"semantic_kind\":",f);jsonString(f,!strcmp(d.key,"TriggerAudioExport")||!strcmp(d.key,"TriggerAudioExportQueue")?"momentary_export_action_do_not_write_as_ordinary_bool":"requires_family_semantic_contract");fputs(",\"error\":",f);if(d.error)jsonString(f,d.error);else fputs("null",f);fputc('}',f);
}
}
static void inspectSemanticBindingDescriptors(FILE*f,const char*arg){
 unsigned offset=0,limit=8;if(arg&&*arg){int consumed=0;if(sscanf(arg,"offset=%u:limit=%u%n",&offset,&limit,&consumed)!=2||arg[consumed]||!limit||limit>16){controlError(f,"expected_offset_limit_1_to16");return;}}
 uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr);if(!nativeWindowContextBinary(b)||!semantic_binding::profile(b,nativeWindowContextRead)){controlError(f,"unsupported_semantic_binding_binary");return;}
 native_window_context::Result windows;if(!native_window_context::acquire(b,nativeWindowContextRead,windows)){controlError(f,windows.error);return;}
 fputs("\"window_discovery_diagnostics\":[",f);
 for(unsigned i=0;i<windows.count;++i){auto&w=windows.rows[i];auto d=semantic_owner_discovery::decode(b,w,nativeWindowContextRead);if(i)fputc(',',f);NativePlatformDescriptor pd;bool pr=w.platform&&readNativePlatformDescriptor(b,w.platform,nativeWindowContextRead,pd);bool hb=false;
 if(pr){auto live=[](uintptr_t h,uint32_t&pid,uint32_t&tid){DWORD p=0;if(!IsWindow((HWND)h))return false;tid=GetWindowThreadProcessId((HWND)h,&p);pid=p;return tid&&IsWindow((HWND)h);};hb=validateNativePlatformHwnd(pd,GetCurrentProcessId(),live);}
 fprintf(f,"{\"window_token\":\"%llx\",\"window_vtable_rva\":\"%llx\",\"field_layout_decoded\":%s,\"owner_presence_known\":%s,\"owner_token\":\"%llx\",\"owner_vtable_rva\":\"%llx\",\"typed_owner_role_supported\":%s,\"platform_descriptor_read\":%s,\"hwnd_binding_verified\":%s,\"discovery_reason\":",(unsigned long long)w.window,(unsigned long long)(w.windowVt-b),d.fieldLayoutDecoded?"true":"false",d.ownerPresenceKnown?"true":"false",(unsigned long long)w.owner,(unsigned long long)(w.ownerVt?w.ownerVt-b:0),d.ownerSupported?"true":"false",pr?"true":"false",hb?"true":"false");jsonString(f,d.reason);fprintf(f,",\"state_token\":\"%llx\",\"platform_token\":\"%llx\"",(unsigned long long)w.state,(unsigned long long)w.platform);emitNativePlatformDescriptor(f,b,w.platform);uintptr_t rawVt=0,rawFn=0;unsigned char code[16]{};bool haveVt=w.platform&&nativeWindowContextRead(w.platform,&rawVt,8);auto dos=(const IMAGE_DOS_HEADER*)b;auto nt=(const IMAGE_NT_HEADERS*)(b+dos->e_lfanew);uintptr_t size=nt->OptionalHeader.SizeOfImage;bool haveFn=haveVt&&rawVt>=b&&rawVt-b<size&&nativeWindowContextRead(rawVt+0x68,&rawFn,8);bool haveCode=haveFn&&rawFn>=b&&rawFn-b<size&&nativeWindowContextRead(rawFn,code,16);fprintf(f,",\"platform_interface_slot68_rva_known\":%s,\"platform_interface_slot68_rva\":\"%llx\",\"platform_interface_slot68_code16\":",haveFn&&rawFn>=b&&rawFn-b<size?"true":"false",(unsigned long long)(haveFn&&rawFn>=b&&rawFn-b<size?rawFn-b:0));if(haveCode){fputc('"',f);for(unsigned c=0;c<16;++c)fprintf(f,"%02x",code[c]);fputc('"',f);}else fputs("null",f);fputs(",\"typed_binding_result\":",f);const char*bindingReason="not_attempted_owner_role_unsupported_or_unknown";semantic_binding_native::Owner probe;if(d.ownerSupported)for(const auto&r:semantic_binding::roles)if(w.ownerVt==b+r.ownerVT){semantic_binding_native::bind(b,w,r,probe,&bindingReason);break;}jsonString(f,bindingReason);semantic_binding_native::clear(probe);fprintf(f,",\"formal_interface_decoded\":%s,\"formal_UWindow_type_known\":%s,\"formal_is_UWindow\":%s,\"formal_owner_handle_stable\":%s,\"formal_UWindow_handle_available\":%s,\"formal_UWindow_handle\":\"%llx\",\"formal_UWindow_handle_error\":",d.decoded?"true":"false",d.formalTypeKnown?"true":"false",d.formalIsUWindow?"true":"false",d.formalStable?"true":"false",d.formalHwndVerified?"true":"false",(unsigned long long)d.formalHwnd);if(d.formalHwndVerified)fputs("null",f);else jsonString(f,d.reason);fputc('}',f);}
 fputs("],",f);
 fputs("\"ok\":true,\"read_only\":true,\"project_mutation_attempted\":false,\"native_getters_may_maintain_string_encoding_cache\":true,\"owner_source\":\"fresh_native_window_owned_interface_formal_QI_exact_family\",\"owners\":[",f);unsigned count=0;
 for(unsigned wi=0;wi<windows.count;++wi)for(const auto&r:semantic_binding::roles){semantic_binding_native::Owner o;if(!semantic_binding_native::bind(b,windows.rows[wi],r,o))continue;
  if(count++)fputc(',',f);fprintf(f,"{\"family\":\"%s\",\"window_token\":\"%llx\",\"hwnd\":\"%llx\",\"primary_token\":\"%llx\",\"parameter_controller_token\":\"%llx\",\"project_context_verified\":false,",r.family,(unsigned long long)o.window,(unsigned long long)o.hwnd,(unsigned long long)o.primary,(unsigned long long)o.controller);
  fputs("\"hwnd_source\":",f);jsonString(f,o.hwndSource);fputc(',',f);
  auto p=semantic_binding::inspect(b,o.controller,offset,limit,nativeWindowContextRead,semantic_binding_native::integer);
  fprintf(f,"\"page_complete\":%s,\"total\":%u,\"offset\":%u,\"count\":%u,\"error\":",p.complete?"true":"false",p.total,p.offset,p.count);if(p.error)jsonString(f,p.error);else fputs("null",f);fputs(",\"parameters\":[",f);if(p.complete)for(unsigned i=0;i<p.count;++i){if(i)fputc(',',f);semantic_binding_native::emit(f,b,p.rows[i]);}fputs("]}",f);semantic_binding_native::clear(o);
 }
 fprintf(f,"],\"matched_owner_count\":%u,\"known_family_owner_absence_is_not_global_parameter_absence\":true,\"undo_kind\":\"NA_project_read_only\"}",count);
}
// Experimental reversible dialog-value operation. It never commits Repeat or exports audio.
static void writeSemanticRepeatBinding(FILE*f,const char*arg,bool restore){
 unsigned expectedPid=0;unsigned long long hwnd=0;char key[16]{};int value=0,n=0;
 if(!arg||sscanf(arg,"expected_pid=%u:hwnd=%llx:key=%15[^:]:value=%d%n",&expectedPid,&hwnd,key,&value,&n)!=4||arg[n]||!hwnd||(strcmp(key,"count")&&strcmp(key,"virtual"))){controlError(f,"repeat_expected_pid_hwnd_key_value_required");return;}
 if(!expectedPid||expectedPid!=GetCurrentProcessId()){controlError(f,"expected_pid_mismatch_no_binding_access_or_write");return;}
 uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr);if(!nativeWindowContextBinary(b)||!semantic_binding::profile(b,nativeWindowContextRead)){controlError(f,"unsupported_semantic_binding_binary");return;}
 native_window_context::Result windows;if(!native_window_context::acquire(b,nativeWindowContextRead,windows)){controlError(f,windows.error);return;}
 for(unsigned i=0;i<windows.count;++i)semantic_owner_discovery::decode(b,windows.rows[i],nativeWindowContextRead);
 semantic_binding_native::Owner owner;unsigned matches=0;
 for(unsigned wi=0;wi<windows.count;++wi){semantic_binding_native::Owner o;if(semantic_binding_native::bind(b,windows.rows[wi],semantic_binding::roles[0],o)){if(o.hwnd==(uintptr_t)hwnd){++matches;if(matches==1){owner=o;o={};}}semantic_binding_native::clear(o);}}
 if(matches!=1){semantic_binding_native::clear(owner);controlError(f,"fresh_Repeat_owner_hwnd_not_unique_or_unreachable");return;}
 const uintptr_t controller=owner.controller;
 auto resolve=[&](const char*k,semantic_binding::Descriptor&d,const char*&e){native_window_context::Result fresh;if(!native_window_context::acquire(b,nativeWindowContextRead,fresh)){e="fresh_window_list_unavailable";return false;}for(unsigned i=0;i<fresh.count;++i)semantic_owner_discovery::decode(b,fresh.rows[i],nativeWindowContextRead);bool bound=false;for(unsigned i=0;i<fresh.count;++i)if(fresh.rows[i].window==owner.window){semantic_binding_native::Owner o;if(semantic_binding_native::bind(b,fresh.rows[i],*owner.role,o)){bound=o.hwnd==owner.hwnd&&o.primary==owner.primary&&o.controller==controller;semantic_binding_native::clear(o);}break;}if(!bound){e="Repeat_window_owner_binding_changed";return false;}return semantic_binding::resolve(k,[&](unsigned off,unsigned lim){return semantic_binding::inspect(b,controller,off,lim,nativeWindowContextRead,semantic_binding_native::integer);},d,e);};
 using Set=void(*)(void*,int32_t,int32_t);
 auto r=semantic_binding::roundtrip("repeat",key,value,resolve,[&](int32_t id,int32_t v){((Set)(b+0x46ce090))((void*)controller,id,v);},restore);
 fprintf(f,"\"ok\":%s,\"read_only\":false,\"scope\":\"live_Repeat_dialog_ordinary_value_no_commit\",\"set_attempted\":%s,\"requested_readback\":%s,\"observed_value_changed\":%s,\"restore_attempted\":%s,\"restored\":%s,\"restoration_required\":%s,\"before\":%d,\"requested\":%d,\"after\":%d,\"action_dispatched\":false,\"dialog_committed\":false,\"shared_copy_created\":false,\"undo_kind\":\"compensation_same_fresh_dialog_value\",\"error\":",r.ok?"true":"false",r.setAttempted?"true":"false",r.changedReadback?"true":"false",r.changedReadback&&r.before!=r.after?"true":"false",r.restoreAttempted?"true":"false",r.restored?"true":"false",restore&&r.setAttempted&&!r.restored?"true":"false",r.before,r.requested,r.after);if(r.error)jsonString(f,r.error);else fputs("null",f);fprintf(f,",\"requested_policy\":\"%s\",\"owner_pin_retained_across_requests\":false}",restore?"restore_before_value":"keep_requested_dialog_value_explicit_compensation_available");semantic_binding_native::clear(owner);
}

static void testSemanticRepeatBindingRoundtrip(FILE*f,const char*arg){writeSemanticRepeatBinding(f,arg,true);}
static void setSemanticRepeatBindingValue(FILE*f,const char*arg){writeSemanticRepeatBinding(f,arg,false);}
