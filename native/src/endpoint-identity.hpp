#pragma once
#include <cmath>
namespace native_endpoint_identity {
struct Input {double before=0,start=0,end=0,stageEnd=0,origin=0,stagedLength=0,stageSeconds=0,beforeSeconds=0,startSeconds=0,endSeconds=0,stageEndSeconds=0;bool descriptorIdentity=false,retainedFreshContext=false,explicitDuration=false,move=false;};
struct Result {bool accepted=false,rawLengthExact=false;double desiredLength=0,actualEnd=0,actualStageEnd=0;const char*error="not_assessed";};
// Maps must be exact verified native calls from one retained, unchanged descriptor/tempo generation.
// This accepts a canonical endpoint identity, never a raw native length identity.
template<class From,class To> Result assess(const Input&i,From from,To to){Result r;auto fail=[&](const char*e){r.error=e;return r;};
 const double values[]={i.before,i.start,i.end,i.stageEnd,i.origin,i.stagedLength,i.stageSeconds,i.beforeSeconds,i.startSeconds,i.endSeconds,i.stageEndSeconds};for(double x:values)if(!std::isfinite(x))return fail("nonfinite_endpoint_input");
 if(!i.descriptorIdentity||!i.retainedFreshContext)return fail("fresh_same_mapping_required");
 if(i.move&&!i.explicitDuration)return fail("move_requires_explicit_duration");
 if(!i.explicitDuration)return fail("duration_endpoint_policy_not_selected");
 r.desiredLength=i.end-i.start;r.rawLengthExact=r.desiredLength==i.stagedLength;
 if(!(i.end>i.start)||!(i.stageEnd>i.before)||!std::isfinite(r.desiredLength)||!(r.desiredLength>0)||!(i.stagedLength>0)||!(i.stageSeconds>0))return fail("nonpositive_or_collapsed_span");
 r.actualEnd=i.start+i.stagedLength;r.actualStageEnd=i.before+i.stagedLength;
 if(r.actualEnd!=i.end||r.actualStageEnd!=i.stageEnd)return fail("absolute_endpoint_identity_failed");
 const double xs[]={i.before,i.start,i.end,i.stageEnd};const double seconds[]={i.beforeSeconds,i.startSeconds,i.endSeconds,i.stageEndSeconds};
 for(unsigned k=0;k<4;++k){double scalar=to(xs[k]);if(!std::isfinite(scalar)||scalar!=seconds[k]||from(scalar)!=xs[k]||to(from(scalar))!=scalar)return fail("native_endpoint_not_canonical_idempotent");
 double local=xs[k]-i.origin;if(!std::isfinite(local)||local+i.origin!=xs[k])return fail("origin_reconstruction_failed");}
 const double localA=i.start-i.origin,localE=i.end-i.origin,localB=i.before-i.origin,localT=i.stageEnd-i.origin;
 if(!(localE>localA)||!(localT>localB)||localA+i.stagedLength!=localE||localB+i.stagedLength!=localT)return fail("local_endpoint_identity_failed");
 if(i.beforeSeconds+i.stageSeconds!=i.stageEndSeconds)return fail("staging_scalar_endpoint_identity_failed");
 // Re-evaluate endpoints independently: reject changed mapping or non-idempotent callbacks.
 for(unsigned k=0;k<4;++k)if(from(seconds[k])!=xs[k]||to(xs[k])!=seconds[k])return fail("native_mapping_changed");
 r.accepted=true;r.error=nullptr;return r;
}

// Supply only freshly acquired, profile-proved stored native values, never scalar Get20/22 output.
// Exact length-to-planned comparison is additional storage proof, separate from E-A identity.
template<class From,class To>bool verifyStoredReadback(const Input&i,double storedLocalStart,double storedNativeLength,From from,To to){
 if(!assess(i,from,to).accepted||!std::isfinite(storedLocalStart)||!std::isfinite(storedNativeLength)||storedNativeLength!=i.stagedLength||storedLocalStart!=i.start-i.origin)return false;
 const double localEnd=storedLocalStart+storedNativeLength,absStart=storedLocalStart+i.origin,absEnd=localEnd+i.origin;
 return localEnd==i.end-i.origin&&absStart==i.start&&absEnd==i.end&&absStart+storedNativeLength==i.end&&to(absStart)==i.startSeconds&&to(absEnd)==i.endSeconds&&from(to(absStart))==absStart&&from(to(absEnd))==absEnd;
}
}
