#pragma once
#include <cmath>
namespace fixed_anchor_end {
struct Result{bool available=false;double requestedStart=0,requestedDuration=0,requestedEnd=0,acceptedEnd=0,acceptedDuration=0,acceptedNativeEnd=0,deltaSeconds=0;const char*error=nullptr;};
// The supplied anchor is read from stored native coordinates, not reconstructed from LLM seconds.
// Only the requested end is canonicalized. No epsilon, grid, PPQ or caller-crafted lattice.
template<class Query>Result canonicalize(double anchorScalar,double duration,Query query){
 Result r;r.requestedStart=anchorScalar;r.requestedDuration=duration;r.requestedEnd=anchorScalar+duration;
 auto fail=[&](const char*e){r.error=e;return r;};if(!std::isfinite(anchorScalar)||!std::isfinite(duration)||duration<=0||!std::isfinite(r.requestedEnd)||r.requestedEnd<=anchorScalar)return fail("finite_positive_fixed_anchor_duration_required");
 auto q=query(r.requestedEnd);if(!q.available)return fail(q.error?q.error:"requested_end_native_mapping_unavailable");
 auto again=query(q.seconds);if(!again.available||q.native!=q.secondNative||again.native!=q.native||again.seconds!=q.seconds||again.secondNative!=q.native)return fail("accepted_end_native_mapping_not_stable_idempotent");
 r.acceptedEnd=q.seconds;r.acceptedNativeEnd=q.native;r.acceptedDuration=q.seconds-anchorScalar;r.deltaSeconds=r.acceptedDuration-duration;
 if(!std::isfinite(r.acceptedDuration)||r.acceptedDuration<=0||anchorScalar+r.acceptedDuration!=r.acceptedEnd)return fail("accepted_fixed_anchor_duration_not_exactly_reconstructible");
 r.available=true;return r;
}
}
