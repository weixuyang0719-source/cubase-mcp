#pragma once
#include "endpoint-identity.hpp"
#include "native-duration-planner-pins.inc"
#include "native-duration-compensation-core.hpp"
struct EffectiveDurationDescriptor {bool available=false,fallback=false;uintptr_t pointer=0,provider=0,associated=0,associatedVtable=0,getter=0;TimeRawDescriptor descriptor{};const char*error="not_acquired";};
// No unknown virtual call. Provider route is replayed only after exact actual PE identities;
// associated-object getter supports only literal, side-effect-free pointer/address loads.
static EffectiveDurationDescriptor readEffectiveDurationDescriptor(uintptr_t primaryContext,uintptr_t primaryNote,const unsigned char*h){
 EffectiveDurationDescriptor r;uintptr_t cv=0,nv=0,owner=0,ov=0,fn=0,pv=0;
 auto ptr=[&](uintptr_t a,uintptr_t&v){return timeSnapshotCandidateRead(nullptr,a,&v,8);};
 if(!nativeDurationPlannerBinary(h)||!ptr(primaryContext,cv)||cv!=(uintptr_t)h+0x61d4d78||!ptr(primaryNote,nv)||nv!=(uintptr_t)h+0x5f3b8f8){r.error="context_note_profile_mismatch";return r;}
 if(!ptr(cv+0xf0,fn)||fn!=(uintptr_t)h+0x3187670||!ptr(nv+0xd8,fn)||fn!=(uintptr_t)h+0x1baea10){r.error="duration_current_start_getter_profile_mismatch";return r;}
 if(!ptr(primaryContext+0x28,owner)){r.error="descriptor_owner_unreadable";return r;}
 if(!owner){r.fallback=true;r.pointer=primaryContext+0x58;}
 else {
  if(!ptr(owner,ov)||ov!=(uintptr_t)h+0x5f3f960||!ptr(ov+0x2a8,fn)||fn!=(uintptr_t)h+0x1bc0420){r.error="duration_owner_provider_profile_unassessed";return r;}
  r.provider=(uintptr_t)h+0x76ec7b0;
  if(!ptr(r.provider,pv)||pv!=(uintptr_t)h+0x5f3f6e0||!ptr(pv+0x20,fn)||fn!=(uintptr_t)h+0x31969b0||!ptr(nv+0x230,fn)||fn!=(uintptr_t)h+0x1bb0e40||!ptr(primaryNote+0x90,r.associated)){r.error="duration_provider_or_associated_profile_mismatch";return r;}
  if(!r.associated){r.fallback=true;r.pointer=primaryContext+0x58;}
  else {
   if(!ptr(r.associated,r.associatedVtable)||!ptr(r.associatedVtable+0x100,r.getter)){r.error="associated_descriptor_getter_unreadable";return r;}
   size_t image=timeSnapshotCandidateImageSize(h);if(r.getter<(uintptr_t)h||r.getter+8>(uintptr_t)h+image){r.error="associated_descriptor_getter_outside_image";return r;}
   unsigned char b[8];if(!timeSnapshotCandidateRead(nullptr,r.getter,b,8)){r.error="associated_descriptor_getter_bytes_unreadable";return r;}
   int32_t offset=0;bool address=false,load=false;
   if(b[0]==0x48&&(b[1]==0x8d||b[1]==0x8b)&&b[2]==0x81&&b[7]==0xc3){memcpy(&offset,b+3,4);address=b[1]==0x8d;load=!address;}
   else if(b[0]==0x48&&(b[1]==0x8d||b[1]==0x8b)&&b[2]==0x41&&b[4]==0xc3){offset=(int8_t)b[3];address=b[1]==0x8d;load=!address;}
   else {r.error="associated_descriptor_getter_semantics_unassessed";return r;}
   if(offset<0||offset>0x10000){r.error="associated_descriptor_offset_unassessed";return r;}r.pointer=r.associated+(uintptr_t)offset;
   if(load&&!ptr(r.pointer,r.pointer)){r.error="associated_descriptor_pointer_unreadable";return r;}
  }
 }
 if(!r.pointer||!timeSnapshotCandidateRead(nullptr,r.pointer,&r.descriptor,sizeof(r.descriptor))){r.error="effective_descriptor_unreadable";return r;}r.available=true;r.error=nullptr;return r;
}
struct NativeDurationPlan {bool available=false;double beforeStart=0,desiredStart=0,desiredEnd=0,desiredNativeLength=0,stagingSeconds=0,stagedNativeLength=0;bool endpointIdentityAccepted=false;native_endpoint_identity::Input endpointInput{};double storedLocalStart=0,storedNativeLength=0;bool snapped=false;double requestedStart=0,requestedEnd=0;/*build 50*/bool storedNativeRead=false,storedEndpointAccepted=false;bool endpointsQueried=false,stagingQueried=false;double beforeNative=0,startNative=0,endNative=0,stageBaseSeconds=0,stageEndSeconds=0,stageBaseReprojectNative=0,stageEndReprojectNative=0,stageReprojectSpan=0,disagreementNative=0;EffectiveDurationDescriptor effective;const char*error="not_planned";};
// Build 50 (live build 46: 22 of 64 items refused canonical_endpoints_required -- requested seconds that do not
// round-trip exactly through the host's seconds->native query): with snap=true a requested start/end is replaced by the
// canonical seconds of the native position the host itself maps it to, when that canonical value is a fixed point of
// the query (seconds and native both reproduce) and lies within 1e-6 s of the request (far below half a tick). The
// caller then uses the snapped values as the exact read-back target; plan.snapped / requestedStart / requestedEnd say so.
static constexpr double kNativeDurationSnapSeconds=1e-6;
static NativeDurationPlan planVerifiedNativeDuration(uintptr_t primaryContext,uintptr_t primaryNote,const unsigned char*h,double beforeStart,double desiredStart,double desiredEnd,bool snapToCanonical=false){
 NativeDurationPlan r;r.beforeStart=beforeStart;r.desiredStart=desiredStart;r.desiredEnd=desiredEnd;r.requestedStart=desiredStart;r.requestedEnd=desiredEnd;
 if(!std::isfinite(beforeStart)||!std::isfinite(desiredStart)||!std::isfinite(desiredEnd)||desiredEnd<=desiredStart){r.error="invalid_finite_endpoints";return r;}
 r.effective=readEffectiveDurationDescriptor(primaryContext,primaryNote,h);if(!r.effective.available){r.error=r.effective.error;return r;}
 auto snap=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,primaryContext,(uintptr_t)h,timeSnapshotCandidateImageSize(h));auto&d=r.effective.descriptor;auto&c=snap.legacy.descriptor58;
 if(!snap.legacy.available||!snap.legacy.providerAbsent||d.kind!=c.kind||d.payload8!=c.payload8||d.payload16!=c.payload16){r.error="effective_descriptor_differs_from_verified_context_mapping";return r;}
 auto calls=nativeTimeVerifiedCalls((uintptr_t)h);auto query=[&](double s){return queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,primaryContext,(uintptr_t)h,timeSnapshotCandidateImageSize(h),s,calls);};
 auto b=query(beforeStart),a=query(desiredStart),e=query(desiredEnd);if(!b.available||!a.available||!e.available){r.error="endpoint_native_query_unavailable";return r;}
 if(snapToCanonical&&b.seconds==beforeStart&&(a.seconds!=desiredStart||e.seconds!=desiredEnd)){
  auto a2=query(a.seconds),e2=query(e.seconds);
  const bool fixed=a2.available&&e2.available&&a2.seconds==a.seconds&&e2.seconds==e.seconds&&a2.native==a.native&&e2.native==e.native&&a2.secondNative==a2.native&&e2.secondNative==e2.native;
  if(fixed&&std::fabs(a.seconds-desiredStart)<=kNativeDurationSnapSeconds&&std::fabs(e.seconds-desiredEnd)<=kNativeDurationSnapSeconds&&e.seconds>a.seconds){r.snapped=true;r.desiredStart=desiredStart=a.seconds;r.desiredEnd=desiredEnd=e.seconds;a=a2;e=e2;}
 }
 if(b.seconds!=beforeStart||a.seconds!=desiredStart||e.seconds!=desiredEnd){r.error="canonical_endpoints_required";return r;}
 r.endpointsQueried=true;r.beforeNative=b.native;r.startNative=a.native;r.endNative=e.native;r.desiredNativeLength=e.native-a.native;if(!std::isfinite(r.desiredNativeLength)||r.desiredNativeLength<=0){r.error="invalid_native_span";return r;}
 uintptr_t map=(uintptr_t)d.payload8;auto compensation=computeNativeDurationCompensation((void*)map,calls.toScalar,b.native,a.native,e.native);if(!compensation.available){r.error=compensation.error;return r;}r.stagingSeconds=compensation.stagingSeconds;r.stageBaseSeconds=calls.toScalar((void*)map,b.native);r.stageEndSeconds=calls.toScalar((void*)map,b.native+r.desiredNativeLength);r.stageBaseReprojectNative=calls.fromScalar((void*)map,r.stageBaseSeconds);r.stageEndReprojectNative=calls.fromScalar((void*)map,r.stageEndSeconds);r.stageReprojectSpan=r.stageEndReprojectNative-r.stageBaseReprojectNative;r.stagingQueried=true;
 if(!std::isfinite(r.stagingSeconds)||r.stagingSeconds<=0){r.error="nonpositive_staging_duration";return r;}
 // Exact signature is proven by 315ed71..315ed7a: rcx retained primary context,
 // rdx concrete Note primary, xmm2 seconds. This conversion stages no command.
 using DurationConvert=double(*)(void*,void*,double);
 r.stagedNativeLength=((DurationConvert)(h+0x3187c10))((void*)primaryContext,(void*)primaryNote,r.stagingSeconds);
 r.disagreementNative=r.stagedNativeLength-r.desiredNativeLength;native_endpoint_identity::Input ep;ep.before=b.native;ep.start=a.native;ep.end=e.native;ep.stageEnd=r.stageEndReprojectNative;ep.origin=b.contextOriginNative;ep.stagedLength=r.stagedNativeLength;ep.stageSeconds=r.stagingSeconds;ep.beforeSeconds=b.seconds;ep.startSeconds=a.seconds;ep.endSeconds=e.seconds;ep.stageEndSeconds=r.stageEndSeconds;
 ep.descriptorIdentity=b.contextOriginNative==a.contextOriginNative&&a.contextOriginNative==e.contextOriginNative&&b.secondNative==b.native&&a.secondNative==a.native&&e.secondNative==e.native&&r.stageBaseReprojectNative==b.native;
 ep.retainedFreshContext=true;ep.explicitDuration=true;
 r.endpointInput=ep;auto verdict=native_endpoint_identity::assess(ep,[&](double seconds){return calls.fromScalar((void*)map,seconds);},[&](double native){return calls.toScalar((void*)map,native);});
 if(!verdict.accepted){r.error=verdict.error;return r;}r.endpointIdentityAccepted=true;r.available=true;r.error=nullptr;return r;
}


