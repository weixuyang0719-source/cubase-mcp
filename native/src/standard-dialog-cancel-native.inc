#pragma once
#include "standard-dialog-cancel-core.hpp"
#include "standard-dialog-action-pins.hpp"
// Internal integration candidate, not a public route. Resolver MUST freshly bind
// the current routing scope from actual native registry+HWND+engine context on the
// serialized host UI callback. It may not cache/retain a UStandardDialog stack scope.
struct VerifiedRepeatCancelNative{
 using Fresh=standard_dialog_action::Fresh;
 using Resolve=bool(*)(void*,Fresh&);
 uintptr_t image;Resolve resolver;void*context;BridgeUnknown*ownerPin=nullptr;
 alignas(8) unsigned char message[0x40]{};bool messageLive=false;
 VerifiedRepeatCancelNative(uintptr_t b,Resolve get,void*c):image(b),resolver(get),context(c){}
 bool profile(){unsigned char bytes[16];for(auto&p:standard_dialog_action::pins)if(!nativeWindowContextRead(image+p.rva,bytes,16)|| compat_pins::compare(bytes,p.bytes,16))return false;return true;}
 bool fresh(Fresh&out){out={};if(!resolver||!resolver(context,out)||out.pid!=GetCurrentProcessId()||!out.exactRepeat||!out.currentRoutingScopeVerified||!out.projectVerified)return false;uintptr_t scopeVT=0,ownerVT=0,primaryVT=0,fn=0;
  if(!nativeWindowContextRead(out.scope,&scopeVT,8)||scopeVT!=image+0x65cc6c0||!nativeWindowContextRead(out.scope+0x78,&fn,8)||fn!=out.owner)return false;
  if(!nativeWindowContextRead(out.owner,&ownerVT,8)||ownerVT!=image+0x62d4b60||out.owner<0x10||!nativeWindowContextRead(out.owner-0x10,&primaryVT,8)||primaryVT!=image+0x62d4a90)return false;
  return nativeWindowContextRead(scopeVT+0xb0,&fn,8)&&fn==image+0x4772280&&nativeWindowContextRead(scopeVT+0x3c8,&fn,8)&&fn==image+0x475ea80&&nativeWindowContextRead(ownerVT+0x18,&fn,8)&&fn==image+0x198eeb0&&nativeWindowContextRead(primaryVT+0xb0,&fn,8)&&fn==image+0x45509e0;
 }
 bool pinOwner(const Fresh&s){uintptr_t vt=0,a=0,r=0;if(ownerPin||!nativeWindowContextRead(s.owner,&vt,8)||vt!=image+0x62d4b60||!nativeWindowContextRead(vt+8,&a,8)||a!=image+0x198cf68||!nativeWindowContextRead(vt+16,&r,8)||r!=image+0x198ef88)return false;ownerPin=(BridgeUnknown*)s.owner;ownerPin->addRef();return true;}
 void releaseOwner(){if(ownerPin){ownerPin->release();ownerPin=nullptr;}}
 bool constructCancelMessage(){if(messageLive)return false;using Construct=void*(*)(void*,const char*);void*p=((Construct)(image+0x4555d10))(message,"modal cancel");messageLive=p==message;return messageLive;}
 int dispatchOwner(const Fresh&s){using Send=int(*)(void*,void*);return ((Send)(image+0x198eeb0))((void*)s.owner,message);}
 int dispatchScopeCancel(const Fresh&s){using Handle=int(*)(void*,void*);return ((Handle)(image+0x4772280))((void*)s.scope,message);}
 bool closeScope(const Fresh&s){using Close=bool(*)(void*);return ((Close)(image+0x475ea80))((void*)s.scope);}
 void destroyMessage(){if(messageLive){((void(*)(void*))(image+0x4555db0))(message);messageLive=false;}}
};
