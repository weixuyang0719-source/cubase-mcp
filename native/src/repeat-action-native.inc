// Include after nativeWindowContextRead and standard Windows/cstdio headers. Host UI thread.
// New operation candidate: inspect_detached_repeat_action (empty arguments).
// This file is self-contained with its three headers. It NEVER dispatches an action.
#include "repeat-action-core.hpp"
#include "repeat-action-pins.hpp"
#include "repeat-command-route-read.hpp"
namespace repeat_action_native {
struct State {uintptr_t image;};
static bool profile(void* c){auto b=((State*)c)->image;unsigned char got[16]={};
 for(auto&p:repeat_action::pins)if(!nativeWindowContextRead(b+p.rva,got,16)|| compat_pins::compare(got,p.bytes,16))return false;
 uintptr_t methods[7]={};const uintptr_t expected[]={0x39c1910,0x39c19a0,0x39c19c0,0x45508f0,0x3658c60,0x365df60,0x365df50};
 if(!nativeWindowContextRead(b+repeat_action::actionVtable,methods,sizeof(methods)))return false;
 for(unsigned i=0;i<7;++i)if(methods[i]!=b+expected[i])return false;
 unsigned char name[8]={};return nativeWindowContextRead(b+repeat_action::actionClassName,name,8)&&! compat_pins::compare(name,"GAction",8);
}
static void* allocate(void*c,size_t n){using F=void*(*)(size_t);return ((F)(((State*)c)->image+0x4ccb324))(n);}
static void* construct(void*c,void*p,const char*category,const char*command){using F=void*(*)(void*,const char*,const char*);return ((F)(((State*)c)->image+0x46aa870))(p,category,command);}
static bool role(void*c,void*p){uintptr_t vt=0;return nativeWindowContextRead((uintptr_t)p,&vt,8)&&vt==((State*)c)->image+repeat_action::actionVtable;}
static bool setInt(void*c,void*p,const char*k,int64_t v){using F=bool(*)(void*,const char*,int64_t);return ((F)(((State*)c)->image+0x46ab060))(p,k,v);}
static int64_t getInt(void*c,void*p,const char*k){using F=int64_t(*)(void*,const char*);return ((F)(((State*)c)->image+0x46ab190))(p,k);}
static uint32_t release(void*c,void*p){using F=uint32_t(*)(void*);return ((F)(((State*)c)->image+0x39c19c0))(p);}
}
static void inspectDetachedRepeatAction(FILE*f){
 repeat_action_native::State s{(uintptr_t)GetModuleHandleW(nullptr)};
 repeat_action::Api api{&s,repeat_action_native::profile,repeat_action_native::allocate,repeat_action_native::construct,repeat_action_native::role,repeat_action_native::setInt,repeat_action_native::getInt,repeat_action_native::release};
 auto r=repeat_action::probe(api);
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"project_mutation_attempted\":false,\"detached_object_mutated\":%s,\"action_dispatched\":false,\"history_command_attempted\":false,\"undo_kind\":\"NA_detached_private_action_released\",\"profile_verified\":%s,\"constructed\":%s,\"typed_GAction_role_verified\":%s,\"count\":%lld,\"shared\":%lld,\"toggle\":%lld,\"restore\":%lld,\"roundtrip\":%s,\"release_called\":%s,\"release_result\":%u,\"error\":",r.ok?"true":"false",r.constructed?"true":"false",r.profileVerified?"true":"false",r.constructed?"true":"false",r.roleVerified?"true":"false",(long long)r.count,(long long)r.shared,(long long)r.afterToggle,(long long)r.afterRestore,r.readback&&r.toggleReadback&&r.restoredReadback?"true":"false",r.releaseCalled?"true":"false",r.releaseResult);
 if(r.error)fprintf(f,"\"%s\"",r.error);else fputs("null",f);
 fputs(",\"scope\":\"detached_GAction_Edit_Repeat_typed_int64_RepeatCount2_SharedCopies1; no_project_or_Piano_receiver_selected\",\"receiver_role_verified\":false,\"persistent_result\":false",f);
 auto route=r.profileVerified?repeat_action::readCommandProcessor(s.image,nativeWindowContextRead):repeat_action::Route{};
 fprintf(f,",\"native_command_processor_route\":{\"available\":%s,\"source\":\"same_static_holder_read_by_native_command_service_slot7_via_4731f80_4733b30_4734ab0\",\"getter_or_execute_called\":false,\"project_receiver_verified\":false,\"interface_token\":\"%llx\",\"vtable_rva\":",route.available?"true":"false",(unsigned long long)route.interfacePointer);
 if(route.vtable>=s.image&&route.vtable<s.image+repeat_action::imageSize)fprintf(f,"\"%llx\"",(unsigned long long)(route.vtable-s.image));else fputs("null",f);
 fputs(",\"execute_slot5_rva\":",f);if(route.executeMethod>=s.image&&route.executeMethod<s.image+repeat_action::imageSize)fprintf(f,"\"%llx\"",(unsigned long long)(route.executeMethod-s.image));else fputs("null",f);
 fputs(",\"error\":",f);if(route.error)fprintf(f,"\"%s\"",route.error);else fputs("null",f);fputs("}}",f);
}
