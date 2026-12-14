#pragma once
#include <cmath>
#include <cstring>
namespace audio_source_unit_domain {
enum class Kind{Unknown,Sample,ParentTimeline};
inline bool descriptorSame(const TimeRawDescriptor&a,const TimeRawDescriptor&b){return a.kind==b.kind&&a.payload8==b.payload8&&a.payload16==b.payload16;}
inline bool sample(const TimeRawDescriptor&a,float rate){double scale=0;memcpy(&scale,&a.payload8,8);return a.kind==10&&std::isfinite(rate)&&rate>0&&std::isfinite(scale)&&scale>0&&scale==1.0/(double)rate;}
inline Kind qualify(const TimeRawDescriptor&source,const TimeRawDescriptor&parent,const TimeRawDescriptor&parentOrigin,const TimeRawDescriptor&own,const TimeRawDescriptor&ownOrigin,float rate){
 if(!sample(own,rate)||!sample(ownOrigin,rate))return Kind::Unknown;
 if(sample(source,rate))return Kind::Sample;
 if(source.kind==0&&source.payload8&&source.payload16&&descriptorSame(source,parent)&&descriptorSame(source,parentOrigin))return Kind::ParentTimeline;
 return Kind::Unknown;
}
}
