#pragma once
#include "direct-action-core.hpp"
#include "direct-action-pins.hpp"
// Include AFTER existing piano-tool-operation.inc and repeat-action-native.inc.
// Internal restricted candidate only: no public opcode, no arbitrary recipient token.
// Reuses the strict current Piano context capture, so it currently still requires
// priority1 Piano at preflight; it does not claim a modeless cross-focus API.
namespace direct_piano_action {
struct Native {
 piano_tool_native::Capture&context;BridgeUnknown*ownerPin=nullptr;uintptr_t image=0,recipient=0;const char*error=nullptr;bool originalPostNotifyCalled=false;piano_tool::State baseline;
 explicit Native(piano_tool_native::Capture&c):context(c),image(c.b){}
 ~Native(){clear();}
 void clear(){auto p=ownerPin;ownerPin=nullptr;recipient=0;if(p)p->release();}
 bool acquire(){if(!directProfile(image,nativeWindowContextRead)||!context.get(baseline)){error=context.error?context.error:"direct_Message_recipient_binary_profile_mismatch";return false;}if(piano_tool::active(baseline)!=piano_tool::stateIndex(context.req.expected)){error="expected_current_exclusive_tool_state_mismatch";return false;}auto source=context.original;
  unsigned char iid[16];memcpy(iid,(void*)(image+0x7794438),16);uintptr_t vt=0,qi=0;
  if(!nativeWindowContextRead(source.mtime+0x10,&vt,8)||vt!=image+0x62c5650||!nativeWindowContextRead(vt,&qi,8)||qi!=image+0x3790bf8){error="retained_MTime_primary_QI_profile_mismatch";return false;}
  if(((BridgeUnknown*)(source.mtime+0x10))->query(iid,(void**)&ownerPin)!=OK||!ownerPin||(uintptr_t)ownerPin!=source.mtime){clear();error="retained_MTime_primary_identity_mismatch";return false;}
  recipient=source.mtime+0xb0;
  repeat_action_native::State s{image};if(!repeat_action_native::profile(&s)||!fresh()){clear();error="GAction_or_retained_Piano_profile_failed";return false;}
  return true;
 }
 bool fresh(){if(!ownerPin||!recipient)return false;piano_tool::State now;
  if(!context.get(now)||!piano_tool::same(baseline,now)||context.original.mtime!=(uintptr_t)ownerPin||recipient!=(uintptr_t)ownerPin+0xb0)return false;
  uintptr_t vt=0,fn=0;return nativeWindowContextRead(recipient,&vt,8)&&vt==image+0x6049ef8&&nativeWindowContextRead(vt+0xb0,&fn,8)&&fn==image+0x48c5d60;
 }
 void*allocate(){repeat_action_native::State s{image};return repeat_action_native::allocate(&s,0xc0);}
 void*construct(void*p,const char*command){repeat_action_native::State s{image};return repeat_action_native::construct(&s,p,"Tool",command);}
 bool role(void*p){repeat_action_native::State s{image};return repeat_action_native::role(&s,p);}
 unsigned release(void*p){repeat_action_native::State s{image};return repeat_action_native::release(&s,p);}
 int send(void*action,bool interpret){
  // This call does not use 45f57b0/global receiver or any queued dispatch/pump.
  // Its Message constructor/property/destructor sequence matches 45f57b0.
  alignas(16) unsigned char message[0x40]{};
  using Ctor=void*(*)(void*,const char*);using Put=bool(*)(void*,const char*,void*,bool);using Dtor=void(*)(void*);using Handler=int(*)(void*,void*);
  void*p=((Ctor)(image+0x4555d10))(message,interpret?"Interpret":"CanInterpret");if(p!=message){error="Message_constructor_return_mismatch";return -1;}
  struct Envelope{uintptr_t image;void*p;~Envelope(){((Dtor)(image+0x4555db0))(p);}}envelope{image,p};
  if(!((Put)(image+0x4555e70))(message+0x18,"Action",action,false)){error="Message_borrowed_Action_attachment_failed";return -1;}
  uintptr_t vt=0,fn=0;if(!ownerPin||!nativeWindowContextRead(recipient,&vt,8)||vt!=image+0x6049ef8||!nativeWindowContextRead(vt+0xb0,&fn,8)||fn!=image+0x48c5d60){error="exact_recipient_profile_changed_no_call";return -1;}
  int result=((Handler)fn)((void*)recipient,message);
  if(interpret){
   // Preserve 45f57b0's synchronous post-Interpret observer broadcast, even when
   // the receiver returned nonpositive. It does not select the action receiver.
   using Get=void*(*)(void*);using Service=void*(*)();using Notify=void(*)(void*,void*,void*);
   uintptr_t nameVT=0,categoryVT=0,textFn=0;
   if(!nativeWindowContextRead((uintptr_t)action+0x60,&nameVT,8)||!nativeWindowContextRead((uintptr_t)action+0x48,&categoryVT,8)||nameVT!=image+0x5ec8c78||categoryVT!=nameVT||!nativeWindowContextRead(nameVT+0x10,&textFn,8)||textFn!=image+actionTextGetter){error="post_Interpret_Action_text_role_changed_effect_requires_inspection";return -1;}
   void*service=((Service)(image+0x49323b0))();uintptr_t serviceVT=0,notifyFn=0;
   if((uintptr_t)service!=image+0x77c67d8||!nativeWindowContextRead((uintptr_t)service,&serviceVT,8)||serviceVT!=image+0x6610738||!nativeWindowContextRead(serviceVT+0x10,&notifyFn,8)||notifyFn!=image+0x49325a0){error="post_Interpret_observer_service_role_changed_effect_requires_inspection";return -1;}
   void*name=((Get)textFn)((unsigned char*)action+0x60);void*category=((Get)textFn)((unsigned char*)action+0x48);
   ((Notify)notifyFn)(service,category,name);originalPostNotifyCalled=true;
  }
  return result;
 }
};
// The caller must use piano_tool::target and pass its exact registered key.
// This helper does NOT verify final bank effect or restore; do not expose it
// as a complete user operation without the existing independent state core.
inline direct_owner_action::Result run(Native&ops,const char*name){auto t=piano_tool::target(name);if(!t||!strcmp(name,ops.context.req.expected)){direct_owner_action::Result r;r.error=!t?"unsupported_Tool_command":"same_tool_cycle_refused_use_outer_zero_call_noop";return r;}return direct_owner_action::run(ops,t->key);}
}
