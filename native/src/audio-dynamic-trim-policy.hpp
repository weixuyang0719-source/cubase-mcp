#pragma once
#include <cmath>
#include <cstring>
#include <initializer_list>
// Cubase15.0.30 original Trim constructors' equal-kind0 descriptor branch.
// Original constructor remains the writer; this is an independent payload check.
namespace audio_dynamic_trim {
inline bool sameBits(double a,double b){return  compat_pins::compare(&a,&b,sizeof(a))==0;}
template<class Descriptor>bool sameDomain(const Descriptor& source,const Descriptor& parent){
 return source.kind==0&&parent.kind==0&&source.payload8&&source.payload16&&source.payload8==parent.payload8&&source.payload16==parent.payload16;
}
inline bool constructorPayload(bool left,double beforeStart,double beforeLength,double beforeOffset,double target,double actualStart,double actualLength,double actualOffset){
 for(double value:{beforeStart,beforeLength,beforeOffset,target,actualStart,actualLength,actualOffset})if(!std::isfinite(value))return false;
 if(beforeLength<=0||target<=beforeStart)return false;
 const double delta=target-beforeStart;
 if(delta>=beforeLength)return false;
 // Preserve the exact original operation ordering, rather than reassociating
 // doubles or translating raw source offsets into samples or seconds.
 const double length=left?beforeLength-delta:target-beforeStart;
 const double offset=left?beforeOffset+delta:beforeOffset;
 return actualLength>0&&actualLength<beforeLength&&sameBits(actualStart,left?target:beforeStart)&&sameBits(actualLength,length)&&sameBits(actualOffset,offset);
}
}
