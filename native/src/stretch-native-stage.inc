#include "stretch-native-pins.hpp"
#include "stretch-command-plan.hpp"
namespace part_stretch_content {
struct Stage {void*macro=nullptr;stretch_command_plan::Plan plan;double requested=0,accepted=0,mappingDelta=0;bool left=false,factoryReturned=false,queued=false,unknownAllocation=false;const char*error=nullptr;};
static bool readCommand(void*,uintptr_t p,void*out,size_t n){return nativeWindowContextRead(p,out,n);}
static bool macroRole(void*p,const unsigned char*h){uintptr_t vt=0,secondary=0;return p&&nativeWindowContextRead((uintptr_t)p,&vt,8)&&nativeWindowContextRead((uintptr_t)p+0x10,&secondary,8)&&vt==(uintptr_t)h+0x5ee1460&&secondary==(uintptr_t)h+0x5ee1568;}
static void dispose(Stage&s){if(s.macro){((BridgeUnknown*)s.macro)->release();s.macro=nullptr;}}
// Only queues original-factory commands in a private original MMacroCommand.
// Caller MUST separately guard complete project/NE/transport/history frames
// before and after staging and before queue/Submit. This is not a public writer.
static Stage stage(BridgeUnknown*part,BridgeUnknown*parent,const unsigned char*h,double seconds,bool left,const std::vector<stretch_command_plan::Target>&before){
 Stage s;s.requested=seconds;s.left=left;if(!std::isfinite(seconds)||seconds<0||!partStretchContentProfile(h)||!normalLeftProfile(h)||!midiPartConcreteRole(part,h)){s.error="Stretch_finite_project_seconds_and_exact_native_profile_required";return s;}
 auto probe=probeMidiTimeContext(parent,h);auto pc=normalLeftPrimary(parent,h);auto done=[&]{if(pc)pc->release();};
 if(probe.error||!pc||(uintptr_t)pc!=probe.primary_id){s.error="Stretch_retained_parent_primary_context_required";done();return s;}
 auto main=(void*)((uintptr_t)part-0x20);const stretch_command_plan::Target*target=nullptr;for(auto&t:before)if(t.part&&t.object==(uintptr_t)main&&t.owner==probe.owner_id)target=&t;
 if(!target){s.error="Stretch_explicit_Part_target_and_parent_owner_required";done();return s;}
 using Map=double(*)(void*,double);using Get=double(*)(void*,void*);using FactoryGet=void*(*)(void*);using Alloc=void*(*)(size_t);using Ctor=void*(*)(void*);using Factory=bool(*)(void*,void*,void*,void*,double,bool);
 double native=((Map)(h+0x3187110))(pc,seconds);s.accepted=((Map)(h+0x3186fe0))(pc,native);s.mappingDelta=s.accepted-seconds;
 double oldStart=((Get)(h+0x3187670))(pc,main),oldEnd=((Get)(h+0x31882c0))(pc,main);
 if(!std::isfinite(native)||!std::isfinite(s.accepted)||!std::isfinite(oldStart)||!std::isfinite(oldEnd)||oldStart>=oldEnd||s.accepted<0||(left?s.accepted>=oldEnd:s.accepted<=oldStart)||(left?s.accepted==oldStart:s.accepted==oldEnd)){s.error="Stretch_positive_changed_native_span_required";done();return s;}
 void*factory=((FactoryGet)(h+0x3186e10))(pc);uintptr_t vt=0,method=0;const uintptr_t tables[]={0x5f3f590,0x5f3f6e0,0x5f40390,0x5fc00e8,0x5fbf810,0x6145328};bool pinned=false;
 if(factory&&nativeWindowContextRead((uintptr_t)factory,&vt,8)){for(auto x:tables)pinned|=vt==(uintptr_t)h+x;}
 if(!pinned||!nativeWindowContextRead(vt+0x68,&method,8)||method!=(uintptr_t)h+0x1b7a270){s.error="Stretch_formal_parent_factory_slot68_required";done();return s;}
 void*memory=((Alloc)(h+0x4ccb324))(0x58);if(!memory){s.error="Stretch_native_macro_allocation_failed";done();return s;}
 void*macro=((Ctor)(h+0x316c0c0))(memory);if(macro!=memory||!macroRole(macro,h)){s.unknownAllocation=true;s.error="Stretch_native_macro_constructor_role_mismatch_no_unknown_release";done();return s;}s.macro=macro;
 s.factoryReturned=((Factory)method)(factory,main,pc,macro,s.accepted,left);s.plan=stretch_command_plan::decode(readCommand,nullptr,(uintptr_t)macro,(uintptr_t)h,before);done();
 if(!s.factoryReturned||!s.plan.complete){s.error=s.plan.error?s.plan.error:"Stretch_original_factory_refused";dispose(s);return s;}
 // The factory owns all arithmetic and event construction. No setters have
 // been called here; the caller still has to verify that independently.
 return s;
}
static bool queue(Stage&s,BridgeUnknown*mode0,const unsigned char*h){
 if(!s.macro||!s.plan.complete||s.error||s.queued||!partStretchContentProfile(h)||!macroRole(s.macro,h)||!midiNoteTimeEditModeZero(mode0,h)){s.error="Stretch_verified_plan_and_mode0_required";return false;}
 auto primary=normalLeftPrimary(mode0,h);if(!primary||(uintptr_t)primary+0x10!=(uintptr_t)mode0){if(primary)primary->release();s.error="Stretch_mode0_primary_role_mismatch";return false;}
 using Queue=void(*)(void*,void*);((Queue)(h+0x3183740))(primary,s.macro);s.macro=nullptr;s.queued=true;primary->release();return true;
}
}
