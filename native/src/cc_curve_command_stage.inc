#pragma once
#include "cc_curve_command_core.hpp"
#include "family-curve-binary.inc"
#include "cc_curve_command_binary.inc"
static void ccCurveCommandRelease(void* p){if(p)((BridgeUnknown*)p)->release();}
// Caller retains fresh Part/event/context/aggregate until submit and performs full
// precommit, independent shape/mixed readback, history label and Undo verification.
static bool stageCcNativeCurve(BridgeUnknown* event,BridgeUnknown* context,BridgeUnknown* edit,const unsigned char* host,int nativeKind,const float* xyw,const char** error){
 auto fail=[&](const char* e){if(error)*error=e;return false;};
 if(!event||!context||!edit||!host)return fail("curve_requires_scoped_event_context_edit");
 if(!midiFamilyCurveBinary(host)||!ccCurveCommandBinary(host)||!midiControllerRawLayout(host)||!midiNoteTimeEditModeZero(edit,host)||!midiEventValueContext(context,host))return fail("unsupported_curve_binary_mode_or_context");
 int number=0,value=0;double normalized=0;const char* why=nullptr;
 bool ordinary=midiControllerRawFields(event,host,true,&number,&value,&normalized,&why);
 MidiFamilyReadFields family;if(!ordinary&&(!midiFamilyReadCandidate(event,host,family)||(family.statusBase!=0xe0&&family.statusBase!=0xd0&&family.statusBase!=0xa0)))return fail("curve_requires_CC_pitch_bend_or_pressure");
 void*mainVt=nullptr;if(!nativePointerAt((void*)((uintptr_t)event-0x20),0,&mainVt)||(uintptr_t)mainVt<(uintptr_t)host)return fail("curve_primary_identity_failed");
 uintptr_t embedded=midiFamilyCurveEmbeddedRva((uintptr_t)mainVt-(uintptr_t)host);if(!embedded)return fail("curve_family_embedded_identity_failed");
 auto store=ccReadOpaqueStore(nullptr,[](void*,uintptr_t a,void*out,size_t n)->bool{if(!readableNative((void*)a,n))return false;memcpy(out,(void*)a,n);return true;},(uintptr_t)event-0x20,(uintptr_t)host);if(!store.available||!store.payload)return fail("curve_target_requires_explicit_native_owner_for_undo");
 unsigned char primaryId[16];memcpy(primaryId,host+0x7794438,16);BridgeUnknown *ep=nullptr,*cp=nullptr,*curve=nullptr;
 auto cleanup=[&](){if(curve)curve->release();if(cp)cp->release();if(ep)ep->release();};
 unsigned char curveId[16];memcpy(curveId,host+0x75ed440,16);
 if(edit->query(primaryId,(void**)&ep)!=OK||!ep||context->query(primaryId,(void**)&cp)!=OK||!cp||event->query(curveId,(void**)&curve)!=OK||!curve){cleanup();return fail("curve_command_primary_or_curve_qi_failed");}
 void *ev=nullptr,*cv=nullptr,*iv=nullptr;int mode=-1;
 bool valid=(uintptr_t)ep+0x10==(uintptr_t)edit&&nativePointerAt(ep,0,&ev)&&ev==host+0x61d3b68&&nativePointerAt(cp,0,&cv)&&cv==host+0x61d4d78&&(uintptr_t)curve==(uintptr_t)event+0x78&&nativePointerAt(curve,0,&iv)&&iv==host+embedded&&readableNative((char*)ep+0x20,4);
 if(valid)memcpy(&mode,(char*)ep+0x20,4);if(!valid||mode!=0){cleanup();return fail("curve_command_identity_or_mode_failed");}
 // Original native callers obtain the model notification owner from event slot75.
 // MContext primary is a leased mapper: its slot31 has a duration-conversion ABI.
 // Both independent native getters must resolve the same stored event owner.
 void *eventGetter=nullptr,*contextGetter=nullptr,*eventOwner=nullptr,*contextOwner=nullptr;
 static constexpr const auto& eg = ::compat_pins::tokens.k164; static constexpr const auto& cg = ::compat_pins::tokens.k23;
 bool ownerExact=readableNative(host+0x31a6a10,sizeof(eg))&&! compat_pins::compare(host+0x31a6a10,eg,sizeof(eg))&&readableNative(host+0x1b72c50,sizeof(cg))&&! compat_pins::compare(host+0x1b72c50,cg,sizeof(cg))&&nativePointerAt(mainVt,75*8,&eventGetter)&&eventGetter==host+0x31a6a10&&nativePointerAt(cv,26*8,&contextGetter)&&contextGetter==host+0x1b72c50&&nativePointerAt((void*)((uintptr_t)event-0x20),0x38,&eventOwner)&&nativePointerAt(cp,0x30,&contextOwner)&&eventOwner&&eventOwner==contextOwner;
 if(!ownerExact){cleanup();return fail("curve_original_event_notification_owner_mismatch");}
 CcCurveCommandApi api={(void*(*)(size_t))(host+0x4ccb324),(void*(*)(void**,int))(host+0x3163380),(void(*)(void*,const float*))(host+0x31636d0),(void*(*)(void*,void*,void*,void*,void**))(host+0x3162af0),(void(*)(void*,void*))(host+0x3183740),ccCurveCommandRelease};
 bool queued=ccStageCurveCommand(api,(void*)((uintptr_t)event-0x20),curve,eventOwner,ep,nativeKind,xyw,error);cleanup();return queued;
}
