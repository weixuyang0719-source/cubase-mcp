#pragma once
// Numeric unit equivalence only. Original33e46c0 compares kind/scale first;
// for kind10 equal positive finite scales it returns the scalar unchanged.
// payload16 is not part of this kind's numeric conversion; each owning frame
// retains its existing independent full descriptor stability guard.
namespace audio_sample_unit_join {
inline bool sameKind10Scale(const TimeRawDescriptor&a,const TimeRawDescriptor&b){double x=0,y=0;memcpy(&x,&a.payload8,8);memcpy(&y,&b.payload8,8);return a.kind==10&&b.kind==10&&std::isfinite(x)&&x>0&&std::isfinite(y)&&y>0&&a.payload8==b.payload8;}
inline bool sourceOwn(const TimeRawDescriptor&source,const TimeRawDescriptor&own,const TimeRawDescriptor&origin,float rate){if(!std::isfinite(rate)||rate<=0||!sameKind10Scale(source,own)||!sameKind10Scale(own,origin))return false;double expected=1./(double)rate;uint64_t raw=0;memcpy(&raw,&expected,8);return source.payload8==raw;}
}
