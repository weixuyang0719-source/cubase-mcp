#pragma once
#include "formal-selection-binding.hpp"
#include "formal-event-selection.hpp"
#include "formal-selection-binary.inc"
#include "formal-selection-plan.hpp"
#include "formal-selection-execute.hpp"
// Must be included after production readableNative/nativeWindowContextRead and
// existing event-primary-selection.hpp. The caller fresh-resolves/pins project,
// Part(s), and every event primary, and executes synchronously on the host thread.
static bool formalSelectionNativeBool(uintptr_t primary,uintptr_t method,bool&out){out=((bool(__fastcall*)(void*))method)((void*)primary);return true;}
static bool formalSelectionNativeChange(const FormalMidiSelectionBinding&b,const FormalSelectionEvent&event,bool desired,bool&nativeReturn){
 if(!formalSelectionWriterBinary((const unsigned char*)b.image))return false;FormalMidiSelectionBinding now;if(!bindFormalMidiSelectionStore(b.image,b.view,nativeWindowContextRead,now)||!sameFormalMidiSelectionBinding(b,now))return false;
 FormalEventSelectionRead observed;if(!readFormalEventSelection(b.image,event.primary,event.eventId,nativeWindowContextRead,formalSelectionNativeBool,observed)||observed.family!=event.family)return false;
 nativeReturn=((bool(__fastcall*)(void*,void*))(b.image+(desired?0x374d4f0:0x374d550)))((void*)b.store,(void*)event.primary);return true;
}
static bool formalSelectionNativeNotify(const FormalMidiSelectionBinding&b,bool before){
 if(!formalSelectionWriterBinary((const unsigned char*)b.image))return false;FormalMidiSelectionBinding now;if(!bindFormalMidiSelectionStore(b.image,b.view,nativeWindowContextRead,now)||!sameFormalMidiSelectionBinding(b,now))return false;
 ((void(__fastcall*)(void*))(b.image+(before?0x478d8b0:0x478d8d0)))((void*)b.store);return true;
}
static bool formalSelectionNativePinStore(const FormalMidiSelectionBinding&b){
 if(!formalSelectionWriterBinary((const unsigned char*)b.image))return false;FormalMidiSelectionBinding now;if(!bindFormalMidiSelectionStore(b.image,b.view,nativeWindowContextRead,now)||!sameFormalMidiSelectionBinding(b,now))return false;
 ((unsigned(__fastcall*)(void*))(b.image+0x39c19a0))((void*)b.store);return true;
}
static void formalSelectionNativeReleasePinnedStore(const FormalMidiSelectionBinding&b){((unsigned(__fastcall*)(void*))(b.image+0x39c19c0))((void*)b.store);}

#include "formal-selection-context.hpp"
struct FormalNativeContextCallback {
 uintptr_t image=0;const FormalSelectionContextMember*members=nullptr;unsigned memberCount=0;FormalSelectionContextCapture*capture=nullptr;
 static bool __fastcall receive(void*primary,void*context,void*userdata){auto&c=*(FormalNativeContextCallback*)userdata;return captureFormalSelectionContextItem(c.image,(uintptr_t)primary,(uintptr_t)context,c.members,c.memberCount,nativeWindowContextRead,*c.capture);}
};
static bool formalSelectionNativeEnumerateContext(const FormalMidiSelectionBinding&b,const FormalSelectionContextMember*members,unsigned memberCount,FormalSelectionContextCapture&out){
 out={};if(!formalSelectionWriterBinary((const unsigned char*)b.image)){out.error="unsupported_formal_selection_binary";return false;}
 FormalMidiSelectionBinding current;if(!bindFormalMidiSelectionStore(b.image,b.view,nativeWindowContextRead,current)||!sameFormalMidiSelectionBinding(b,current)){out.error="formal_source_changed_before_context_enumeration";return false;}
 uintptr_t fn=0;if(!nativeWindowContextRead(b.contextVT+0x40,&fn,8)||fn!=b.image+0x1ab4a20){out.error="context_traversal_method_not_exact";return false;}
 FormalNativeContextCallback capture{b.image,members,memberCount,&out};using Callback=bool(__fastcall*)(void*,void*,void*);using Enumerate=void(__fastcall*)(void*,Callback,void*);
 ((Enumerate)fn)((void*)(b.view+0x158),FormalNativeContextCallback::receive,&capture);
 if(out.error)return false;if(!bindFormalMidiSelectionStore(b.image,b.view,nativeWindowContextRead,current)||!sameFormalMidiSelectionBinding(b,current)){out.error="formal_source_changed_after_context_enumeration";return false;}
 // complete means native context traversal completed, not that filters exposed
 // every stored Part event. Join with fresh full snapshots before planning.
 out.complete=true;return true;
}
#include "formal-selection-lease.hpp"

// User-authorized selection setting may initialize the editor's own selection
// through its proven getter. Never allocate a guessed object or change Range mode.
static bool formalSelectionNativeAcquireBinding(uintptr_t image,uintptr_t view,FormalMidiSelectionBinding&out,bool&nativeGetterCalled){
 nativeGetterCalled=false;if(!formalSelectionWriterBinary((const unsigned char*)image)){out={};out.error="unsupported_formal_selection_binary";return false;}
 return acquireFormalMidiSelectionBinding(image,view,nativeWindowContextRead,[](uintptr_t v,uintptr_t method,uintptr_t&returned){using Get=void*(__fastcall*)(void*);returned=(uintptr_t)((Get)method)((void*)v);return true;},out,nativeGetterCalled);
}

// Complete native backend for executeFormalSelection. The integrator supplies
// freshScopeGuard, which re-resolves current project/window/unit/Part and proves
// full native musical payload + sibling equality using held formal references.
// It must not compare selection flags as musical payload and must not call Undo.
struct FormalSelectionNativeRuntime {
 FormalMidiSelectionBinding binding{};FormalSelectionStoreLease storeLease;
 const FormalSelectionEvent*rows=nullptr;unsigned count=0;const FormalSelectionPlan*plan=nullptr;
 const FormalSelectionContextMember*members=nullptr;unsigned memberCount=0;
 void*guardContext=nullptr;bool(*freshScopeGuard)(void*)=nullptr;bool nativeGetterCalled=false;
 FormalSelectionContextCapture lastContext;
 bool initialize(uintptr_t image,uintptr_t view,const FormalSelectionEvent*r,unsigned n,const FormalSelectionPlan&p,const FormalSelectionContextMember*m,unsigned mn,void*context,bool(*guard)(void*)){
  rows=r;count=n;plan=&p;members=m;memberCount=mn;guardContext=context;freshScopeGuard=guard;
  if(!guard||!guard(context)||!p.complete||n!=p.rowCount||n>formalSelectionCap||mn>128||(!m&&mn))return false;
  if(!formalSelectionNativeAcquireBinding(image,view,binding,nativeGetterCalled)||!guard(context))return false;
  return storeLease.acquire(binding,formalSelectionNativePinStore,formalSelectionNativeReleasePinnedStore)&&validate();
 }
 bool validate(){
  if(!storeLease.owned||!freshScopeGuard||!freshScopeGuard(guardContext))return false;
  FormalMidiSelectionBinding current;if(!bindFormalMidiSelectionStore(binding.image,binding.view,nativeWindowContextRead,current)||!sameFormalMidiSelectionBinding(binding,current))return false;
  // The PKey context is a filtered note projection. Fresh typed member identities, not visibility, authorize E0/F0.
  return true;
 }
 bool readSelected(unsigned i,bool&value){
  if(i>=count||!rows[i].selectedKnown||!formalSelectionWriterBinary((const unsigned char*)binding.image))return false;
  FormalEventSelectionRead r;if(!readFormalEventSelection(binding.image,rows[i].primary,rows[i].eventId,nativeWindowContextRead,formalSelectionNativeBool,r)||r.family!=rows[i].family)return false;value=r.selected;return true;
 }
 bool begin(){return freshScopeGuard&&freshScopeGuard(guardContext)&&formalSelectionNativeNotify(binding,true);}
 bool end(){return freshScopeGuard&&freshScopeGuard(guardContext)&&formalSelectionNativeNotify(binding,false);}
 bool change(unsigned i,bool desired,bool&nativeReturn){return i<count&&freshScopeGuard&&freshScopeGuard(guardContext)&&formalSelectionNativeChange(binding,rows[i],desired,nativeReturn);}
};
