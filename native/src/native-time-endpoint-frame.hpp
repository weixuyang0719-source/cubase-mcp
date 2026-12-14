#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
namespace native_time_endpoint {
struct Endpoint{bool available=false,storedReconstructionExact=false,canonicalIdempotent=false;double local=0,origin=0,absolute=0,scalar=0,projected=0;uint64_t localBits=0,originBits=0,absoluteBits=0,scalarBits=0;const char*error=nullptr;};
inline uint64_t bits(double x){uint64_t u=0;memcpy(&u,&x,8);return u;}
// Arithmetic is permitted only in the SAME native descriptor. No seconds offset arithmetic.
// A representationally lossy endpoint is returned as failure, never silently epsilon-accepted.
template<class From,class To>Endpoint decode(double local,double origin,From from,To to){Endpoint r;r.local=local;r.origin=origin;r.localBits=bits(local);r.originBits=bits(origin);auto fail=[&](const char*s){r.error=s;return r;};if(!std::isfinite(local)||!std::isfinite(origin))return fail("nonfinite_native_endpoint");r.absolute=local+origin;r.absoluteBits=bits(r.absolute);if(!std::isfinite(r.absolute)||r.absolute-origin!=local)return fail("native_origin_reconstruction_not_exact");r.storedReconstructionExact=true;r.scalar=to(r.absolute);r.scalarBits=bits(r.scalar);r.projected=from(r.scalar);if(!std::isfinite(r.scalar)||!std::isfinite(r.projected)||r.projected!=r.absolute||to(r.projected)!=r.scalar)return fail("native_endpoint_not_canonical_idempotent");r.canonicalIdempotent=true;r.available=true;return r;}
struct Span{Endpoint start,end;bool available=false;double storedLength=0;const char*error=nullptr;};
template<class From,class To>Span span(double local,double length,double origin,From from,To to){Span r;r.storedLength=length;if(!std::isfinite(length)||length<=0){r.error="positive_Note_or_Part_length_required_CC_has_no_length";return r;}double end=local+length;if(!std::isfinite(end)||end-local!=length){r.error="stored_native_endpoint_addition_not_exact";return r;}r.start=decode(local,origin,from,to);r.end=decode(end,origin,from,to);r.available=r.start.available&&r.end.available&&r.end.absolute>r.start.absolute;r.error=r.available?nullptr:"endpoint_pair_unavailable";return r;}
}
