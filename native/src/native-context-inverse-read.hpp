#pragma once
#include "native-time-endpoint-frame.hpp"
// Requires existing native-time-roundtrip-candidate.hpp and its verified read/probe dependencies.
// Caller retains fresh formal MEditContext primary and owning Part/root for the complete frame.
struct NativeContextInverseRead{native_time_endpoint::Endpoint endpoint;NativeTimeRoundtrip witness;bool available=false,inputKnown=false,mappingRepeatedStable=false;double projectedScalar=0;const char*error=nullptr;};
namespace native_context_endpoint_read {
// Read the exact stored forward sum. Inverse subtraction is an observation,
// not a precondition: valid native storage can lose a low bit when adding origin.
// Write planners continue to use native_time_endpoint::decode/span unchanged.
template<class From,class To>native_time_endpoint::Endpoint decode(double local,double origin,From from,To to){
 using namespace native_time_endpoint;Endpoint r;r.local=local;r.origin=origin;r.localBits=bits(local);r.originBits=bits(origin);auto fail=[&](const char*s){r.error=s;return r;};
 if(!std::isfinite(local)||!std::isfinite(origin))return fail("nonfinite_native_endpoint");
 r.absolute=local+origin;r.absoluteBits=bits(r.absolute);if(!std::isfinite(r.absolute))return fail("nonfinite_forward_native_endpoint");
 r.storedReconstructionExact=bits(r.absolute-origin)==bits(local);
 r.scalar=to(r.absolute);r.scalarBits=bits(r.scalar);r.projected=from(r.scalar);
 if(!std::isfinite(r.scalar)||!std::isfinite(r.projected))return fail("nonfinite_native_endpoint_mapping");
 double projectedScalar=to(r.projected);if(!std::isfinite(projectedScalar))return fail("nonfinite_projected_endpoint_mapping");
 // Mapping is not injective. These are observations, never READ admission rules.
 r.canonicalIdempotent=bits(r.projected)==r.absoluteBits&&bits(projectedScalar)==r.scalarBits;r.available=true;return r;
}
}
static NativeContextInverseRead readVerifiedContextNativeEndpoint(uintptr_t primary,const unsigned char*host,double storedLocal,NativeTimeReadProfile*profile=nullptr,NativeTimeContextReadScope*scope=nullptr){NativeContextInverseRead r;r.inputKnown=true;r.endpoint.local=storedLocal;r.endpoint.localBits=native_time_endpoint::bits(storedLocal);auto h=(uintptr_t)host;auto calls=nativeTimeVerifiedCalls(h);size_t size=scope?scope->imageSize:timeSnapshotCandidateImageSize(host);
 if(scope&&!scope->qualify(nullptr,timeSnapshotCandidateRead,primary,h,calls,profile)){r.error=scope->error;return r;}
 // This existing query performs the exact PE/profile/mode/first-tempo/provider/descriptor guards
 // before the inverse method below is called. It may perform documented read-side cache maintenance.
 auto guard=scope?scope->guard:queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,primary,h,size,0.0,calls,NativeTimeInput::Seconds,profile);if(!guard.available){r.error=guard.error;return r;}
 auto snap=scope?scope->snapshot:readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,primary,h,size);if(!snap.legacy.available||!snap.origin.observed||snap.origin.coordinate!=guard.contextOriginNative){r.error="retained_context_changed_before_inverse";return r;}
 uintptr_t map=(uintptr_t)snap.legacy.descriptor58.payload8;
 r.endpoint=native_context_endpoint_read::decode(storedLocal,snap.origin.coordinate,[&](double s){return calls.fromScalar((void*)map,s);},[&](double n){return calls.toScalar((void*)map,n);});if(!r.endpoint.available){r.error=r.endpoint.error;return r;}
 r.projectedScalar=calls.toScalar((void*)map,r.endpoint.projected);
 r.witness=scope?scope->query(r.endpoint.scalar):queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,primary,h,size,r.endpoint.scalar,calls,NativeTimeInput::Seconds,profile);
 auto repeated=native_context_endpoint_read::decode(storedLocal,snap.origin.coordinate,[&](double s){return calls.fromScalar((void*)map,s);},[&](double n){return calls.toScalar((void*)map,n);});
 double projectedScalarAgain=calls.toScalar((void*)map,repeated.projected);
 auto witnessAgain=scope?scope->query(r.endpoint.scalar):queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,primary,h,size,r.endpoint.scalar,calls,NativeTimeInput::Seconds,profile);
 auto after=scope?scope->snapshot:readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,primary,h,size);
 auto same=[](const TimeRawDescriptor&a,const TimeRawDescriptor&b){return a.kind==b.kind&&a.payload8==b.payload8&&a.payload16==b.payload16;};
 auto bits=native_time_endpoint::bits;auto&x=r.endpoint;
 r.mappingRepeatedStable=repeated.available&&x.localBits==repeated.localBits&&x.originBits==repeated.originBits&&x.absoluteBits==repeated.absoluteBits&&x.scalarBits==repeated.scalarBits&&bits(x.projected)==bits(repeated.projected)&&x.storedReconstructionExact==repeated.storedReconstructionExact&&x.canonicalIdempotent==repeated.canonicalIdempotent&&std::isfinite(r.projectedScalar)&&bits(r.projectedScalar)==bits(projectedScalarAgain);
 // The roundtrip witness describes PROJECTED native values, not stored native.
 // Keep formal PE/type/provider/tempo checks and compare repeated actual calls.
 bool witnessStable=r.witness.available&&witnessAgain.available&&r.witness.firstPositionUnchanged&&witnessAgain.firstPositionUnchanged&&r.witness.fastMode==witnessAgain.fastMode&&r.witness.fastBpm==witnessAgain.fastBpm&&r.witness.fastMode==guard.fastMode&&r.witness.fastBpm==guard.fastBpm&&bits(r.witness.contextOriginNative)==bits(snap.origin.coordinate)&&bits(witnessAgain.contextOriginNative)==bits(snap.origin.coordinate)&&bits(r.witness.native)==bits(x.projected)&&bits(r.witness.seconds)==bits(r.projectedScalar)&&bits(r.witness.native)==bits(witnessAgain.native)&&bits(r.witness.seconds)==bits(witnessAgain.seconds)&&bits(r.witness.secondNative)==bits(witnessAgain.secondNative);
 r.available=r.mappingRepeatedStable&&witnessStable&&after.legacy.available&&after.origin.observed&&same(after.legacy.descriptor58,snap.legacy.descriptor58)&&same(after.origin.descriptor88,snap.origin.descriptor88)&&bits(after.origin.coordinate)==bits(snap.origin.coordinate);
 r.error=r.available?nullptr:"context_or_repeated_endpoint_mapping_changed";return r;}
