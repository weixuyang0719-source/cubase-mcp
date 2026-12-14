#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
namespace endpoint_native_addition {
inline uint64_t bits(double x){uint64_t b;memcpy(&b,&x,8);return b;}
struct Observation{bool available=false,reconstructionExact=false,endAdvances=false;double start=0,length=0,end=0,reconstructedLength=0,roundingResidual=0;};
// Matches the actual 313e6f0/313e75b scalar double ADDSD operation.
// Inverse subtraction is an observation, never a prerequisite for availability.
inline Observation add(double start,double length){Observation r;r.start=start;r.length=length;r.end=start+length;r.reconstructedLength=r.end-start;r.roundingResidual=r.reconstructedLength-length;r.available=std::isfinite(start)&&std::isfinite(length)&&length>0&&std::isfinite(r.end);r.endAdvances=r.available&&r.end>start;r.reconstructionExact=r.available&&bits(r.reconstructedLength)==bits(length);return r;}
}
