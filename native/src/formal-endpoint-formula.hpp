#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
namespace formal_endpoint_formula {
inline uint64_t bits(double value){uint64_t out=0;std::memcpy(&out,&value,8);return out;}
inline uint64_t ordered(uint64_t value){return value>>63?~value:value|uint64_t(1)<<63;}
struct Observation{
 bool gettersKnown=false,startMatchesRow=false,durationMatchesRow=false,formulaVerified=false,mappedKnown=false,matchesMapped=false;
 double start=0,duration=0,end=0,sum=0,mapped=0,delta=0;uint64_t bitDistance=0;
 bool validRead()const{return formulaVerified&&mappedKnown;}
};
// Exact formula of pinned 313dfe0: context GetDuration then GetStart, ADDSD
// GetStart+GetDuration. This is distinct from forward-map(storedStart+length).
// No tolerance, inverse reconstruction, write canonicalization or ULP acceptance threshold.
inline Observation observe(double rowStart,double rowDuration,double getterStart,double getterDuration,double formalEnd,bool mappedKnown,double mapped){
 Observation r;r.start=getterStart;r.duration=getterDuration;r.end=formalEnd;r.mapped=mapped;
 r.gettersKnown=std::isfinite(rowStart)&&std::isfinite(rowDuration)&&std::isfinite(getterStart)&&std::isfinite(getterDuration)&&std::isfinite(formalEnd);
 if(!r.gettersKnown)return r;
 volatile double rounded=getterStart+getterDuration;r.sum=rounded;
 r.startMatchesRow=bits(rowStart)==bits(getterStart);r.durationMatchesRow=bits(rowDuration)==bits(getterDuration);
 r.formulaVerified=r.startMatchesRow&&r.durationMatchesRow&&std::isfinite(r.sum)&&bits(formalEnd)==bits(r.sum);
 r.mappedKnown=mappedKnown&&std::isfinite(mapped);
 if(r.mappedKnown){r.matchesMapped=bits(formalEnd)==bits(mapped);r.delta=formalEnd-mapped;auto a=ordered(bits(formalEnd)),b=ordered(bits(mapped));r.bitDistance=a>=b?a-b:b-a;}
 return r;
}
inline bool same(const Observation&a,const Observation&b){
 return a.gettersKnown==b.gettersKnown&&a.startMatchesRow==b.startMatchesRow&&a.durationMatchesRow==b.durationMatchesRow&&a.formulaVerified==b.formulaVerified&&a.mappedKnown==b.mappedKnown&&a.matchesMapped==b.matchesMapped&&a.bitDistance==b.bitDistance&&bits(a.start)==bits(b.start)&&bits(a.duration)==bits(b.duration)&&bits(a.end)==bits(b.end)&&bits(a.sum)==bits(b.sum)&&bits(a.mapped)==bits(b.mapped)&&bits(a.delta)==bits(b.delta);
}
}
