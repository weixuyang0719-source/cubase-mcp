#pragma once
#include "fixed-anchor-end-canonicalization.hpp"
#include "native-context-inverse-read.hpp"
struct FixedAnchorDurationMetadata{bool requested=false,storedAnchorVerified=false,storedStartBitsPreserved=false;double observedGetterStart=0,storedLocalStart=0,storedNativeLength=0,canonicalAnchorScalar=0;fixed_anchor_end::Result target;const char*error=nullptr;};
static NativeDurationPlan planCanonicalFixedAnchorDuration(uintptr_t context,uintptr_t primary,const unsigned char*h,double observedStart,double requestedDuration,FixedAnchorDurationMetadata&meta){
 meta={};meta.requested=true;meta.observedGetterStart=observedStart;NativeDurationPlan plan;
 auto fail=[&](const char*e){meta.error=e;plan.available=false;plan.endpointIdentityAccepted=false;plan.error=e;return plan;};
 auto effective=readEffectiveDurationDescriptor(context,primary,h);if(!effective.available)return fail(effective.error);
 uintptr_t vt=0,startGetter=0,lengthGetter=0;auto rd=[&](uintptr_t address,void*out,size_t n){return timeSnapshotCandidateRead(nullptr,address,out,n);};
 if(!rd(primary,&vt,8)||!rd(vt+27*8,&startGetter,8)||startGetter!=(uintptr_t)h+0x1baea10||!rd(vt+29*8,&lengthGetter,8)||lengthGetter!=(uintptr_t)h+0x1bb29d0||!rd(primary+0x58,&meta.storedLocalStart,8)||!rd(primary+0xb8,&meta.storedNativeLength,8)||!std::isfinite(meta.storedNativeLength)||meta.storedNativeLength<=0)return fail("profile_verified_stored_note_start_length_required");
 auto anchor=readVerifiedContextNativeEndpoint(context,h,meta.storedLocalStart);if(!anchor.available)return fail(anchor.error);
 meta.storedAnchorVerified=true;meta.canonicalAnchorScalar=anchor.endpoint.scalar;
 auto calls=nativeTimeVerifiedCalls((uintptr_t)h);auto query=[&](double seconds){return queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,context,(uintptr_t)h,timeSnapshotCandidateImageSize(h),seconds,calls);};
 meta.target=fixed_anchor_end::canonicalize(meta.canonicalAnchorScalar,requestedDuration,query);if(!meta.target.available)return fail(meta.target.error);
 plan=planVerifiedNativeDuration(context,primary,h,meta.canonicalAnchorScalar,meta.canonicalAnchorScalar,meta.target.acceptedEnd);
 if(!plan.available)return fail(plan.error);
 if(plan.endpointInput.before!=anchor.endpoint.absolute||plan.endpointInput.start!=anchor.endpoint.absolute||plan.endpointInput.start-plan.endpointInput.origin!=meta.storedLocalStart||plan.endpointInput.end!=meta.target.acceptedNativeEnd)return fail("stored_native_anchor_or_canonical_end_changed_during_plan");
 if(plan.stagedNativeLength>meta.storedNativeLength)return fail("canonicalized_trim_would_extend_stored_native_note");
 meta.error=nullptr;return plan;
}
