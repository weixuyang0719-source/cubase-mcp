#pragma once
#include "typed-window-close-core.hpp"
#include "semantic-window-interface.hpp"
namespace semantic_typed_close {
struct Native {
 Request req;NativeProjectActivationRuntime runtime;BridgeUnknown*project=nullptr;semantic_binding_native::Owner held;project_activation_candidate::Snapshot initial;const char*error=nullptr;
 ~Native(){semantic_binding_native::clear(held);if(project)project->release();}
 const char*family(){return req.family==1?"quantize":req.family==2?"audio_mixdown":"plugin_manager";}
 bool profile(){if(req.pid!=GetCurrentProcessId()||!runtime.profile()||!nativeWindowContextBinary(runtime.image)||!semantic_binding::profile(runtime.image,nativeWindowContextRead)||!semantic_window_interface::profile(runtime.image,nativeWindowContextRead))return false;
 // Exact actual profile bytes are generated below in typed-window-close-pins.hpp.
 return pinsOkay();}
 bool pinsOkay();
 bool fresh(Fresh&out){out={};auto s=runtime.snapshot();if(!s.available||s.activeRoot!=req.root||s.busy||s.blocked||runtime.brokerRoot()!=req.root||!runtime.brokerAvailable())return false;
 if(!project){project=currentProjectOwned();if(!project||(uintptr_t)project!=req.root)return false;initial=s;if(!runtime.pin(s.manager,req.root,req.root))return false;}else{auto p=currentProjectOwned();bool same=p&&p==project;if(p)p->release();if(!same||!nativeActivationSameRegistry(initial,s))return false;}
 semantic_binding_native::Owner o;const char*e=nullptr;if(!semantic_options_owner_adapter::acquire(runtime.image,family(),req.hwnd,o,e)){error=e;return false;}bool stable=!held.primary||(held.primary==o.primary&&held.window==o.window&&held.hwnd==o.hwnd&&held.controller==o.controller&&held.role==o.role);
 uintptr_t vt=0,closeFn=0;bool method=nativeWindowContextRead(o.window,&vt,8)&&nativeWindowContextRead(vt+0x3c8,&closeFn,8)&&closeFn==runtime.image+0x475ea80;
 struct Predicate{uintptr_t vt;const char*name;};Predicate predicate{runtime.image+0x65ca2b8,nullptr};auto type=[&](uintptr_t w){return ((bool(*)(const void*,const void*))(runtime.image+0x474ba70))(&predicate,(void*)w);};auto owner=[&](uintptr_t w){return ((uintptr_t(*)(const void*))(runtime.image+0x475d4e0))((void*)w);};auto handle=[&](uintptr_t w){return ((uintptr_t(*)(const void*))(runtime.image+0x4760e00))((void*)w);};auto valid=[&](uintptr_t h){DWORD p=0;auto t=GetWindowThreadProcessId((HWND)h,&p);return IsWindow((HWND)h)&&t==GetCurrentThreadId()&&p==req.pid&&IsWindowVisible((HWND)h)&&IsWindowEnabled((HWND)h);};
 auto window=semantic_window_interface::inspect(o.window,vt,true,nativeWindowContextRead,type,owner,handle,valid);bool bound=window.stable&&window.isUWindow&&window.ownerKnown&&window.owner==(uintptr_t)o.primary+0x10&&window.hwndVerified&&window.hwnd==req.hwnd;
 bool idle=req.family==1,idleKnown=req.family==1;if(req.family==2){semantic_binding::Descriptor running;const char*e=nullptr;bool resolved=semantic_binding::resolve("ExportRunning",[&](unsigned off,unsigned lim){return semantic_binding::inspect(runtime.image,o.controller,off,lim,nativeWindowContextRead,semantic_binding_native::integer);},running,e);if(resolved&&running.id==20&&running.type==semantic_binding::Type::Bool&&running.valueKnown){idleKnown=true;idle=running.integer==0;}}
 if(req.family==3){plugin_manager_scan_native::Held scan;bool read=plugin_manager_scan_native::capture(runtime.image,req.hwnd,(uintptr_t)o.primary,scan);idleKnown=read;idle=read&&scan.allIdle&&scan.trigger.integer==0&&!plugin_manager_scan::gate.active&&!plugin_manager_scan::gate.blocked&&!collectNativeActivationPending().any();}
 auto z=runtime.snapshot();bool registry=nativeActivationSameRegistry(initial,z);if(stable&&method&&bound&&registry)out={req.pid,req.root,o.window,req.hwnd,(uintptr_t)o.primary,o.controller,req.family,true,true,idle,idleKnown};semantic_binding_native::clear(o);return stable&&method&&bound&&registry;}
 bool pin(const Fresh&s){const char*e=nullptr;return semantic_options_owner_adapter::acquire(runtime.image,family(),req.hwnd,held,e)&&(uintptr_t)held.primary==s.primary&&held.window==s.window&&held.controller==s.controller;}
 void release(){semantic_binding_native::clear(held);}
 bool close(const Fresh&s){return ((bool(*)(void*))(runtime.image+0x475ea80))((void*)s.window);}
};
}
#include "typed-window-close-pins.hpp"
inline bool semantic_typed_close::Native::pinsOkay(){unsigned char bytes[40];for(const auto&p:semantic_typed_close::closePins)if(!nativeWindowContextRead(runtime.image+p.rva,bytes,p.size)|| compat_pins::compare(bytes,p.bytes,p.size))return false;return true;}
static void closeSemanticParameterWindow(FILE*f,const char*arg){unsigned pid=0;unsigned long long root=0,hwnd=0;char family[24]{};int n=0;if(!arg||sscanf(arg,"expected_pid=%u:expected_active_root=%llx:family=%23[^:]:hwnd=%llx%n",&pid,&root,family,&hwnd,&n)!=4||arg[n]||!pid||!root||!hwnd||(strcmp(family,"quantize")&&strcmp(family,"audio_mixdown")&&strcmp(family,"plugin_manager"))){controlError(f,"explicit_pid_root_supported_typed_family_hwnd_required");return;}char canonical[200];snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_active_root=%llx:family=%s:hwnd=%llx",pid,root,family,hwnd);if(strcmp(arg,canonical)){controlError(f,"noncanonical_typed_window_close_wire");return;}
 semantic_typed_close::Request req{pid,(uintptr_t)root,(uintptr_t)hwnd,!strcmp(family,"quantize")?1u:!strcmp(family,"audio_mixdown")?2u:3u};semantic_typed_close::Native ops;ops.req=req;auto r=semantic_typed_close::run(req,ops);
 fprintf(f,"\"ok\":%s,\"request_accepted\":%s,\"family\":\"%s\",\"close_called\":%s,\"close_returned\":%s,\"native_modal_result_setter_called\":false,\"modal_cancel_message_sent\":false,\"window_gone_verified\":false,\"music_unchanged_verified\":false,\"effect_verified\":false,\"export_or_apply_setters_called_by_wrapper\":false,\"automatic_retry\":false,\"independent_post_read_required\":true,\"error\":",r.requestAccepted?"true":"false",r.requestAccepted?"true":"false",family,r.closeCalled?"true":"false",r.closeReturned?"true":"false");if(r.error)jsonString(f,r.error);else fputs("null",f);fputc('}',f);}
