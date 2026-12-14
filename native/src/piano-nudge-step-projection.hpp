#pragma once
#include "piano-nudge-conversion-pins.hpp"
namespace piano_nudge_step_projection {
struct Step { bool available=false;TimeRawDescriptor descriptor{};double raw=0,canonical=0;const char*error="independent_Seconds_step_not_captured"; };
template<class Read> Step capture(uintptr_t b,const piano_nudge_config_read::State&s,Read read){
 Step out;
 if(!s.available||s.model.link||s.model.follow||s.model.cells[7]!=1||s.model.cells[0]!=1||s.count!=4||s.model.cells[6]<0||s.model.cells[6]>=4)return out;
 if(!piano_nudge_conversion_pins::profile(b,read)){out.error="Nudge_original_descriptor_mapper_profile_mismatch";return out;}
 uintptr_t ownerChild=0,vt=0;if(!read(s.mtime+piano_nudge_config_read::controllerOffset,&ownerChild,8)||ownerChild!=s.controller||!read(s.controller,&vt,8)||vt!=b+0x62c8f50){out.error="Nudge_controller_changed_before_step_query";return out;}
 ((BridgeUnknown*)s.controller)->addRef();struct Pin{uintptr_t p;~Pin(){((BridgeUnknown*)p)->release();}}pin{s.controller};
 TimeRawDescriptor canonical{};if(!read(b+0x75eefc8,&canonical,sizeof(canonical))||canonical.kind!=1){out.error="canonical_descriptor_role_unavailable";return out;}
 double scale=0;memcpy(&scale,&canonical.payload8,8);if(scale!=1.0){out.error="canonical_descriptor_unit_scale_changed";return out;}
 // Original3763ac0 only consults r8/r9 for musical format0. Format1 obtains
 // its native descriptor through the original transport/context constructor.
 auto*p=((void*(*)(void*,void*,void*,void*))(b+0x37b45f0))((void*)s.controller,&out.descriptor,nullptr,nullptr);
 struct Guard{uintptr_t b;void*p;~Guard(){((void(*)(void*))(b+0x33e3980))(p);}}guard{b,&out.descriptor};
 if(p!=&out.descriptor||out.descriptor.kind!=1){out.error="original_Seconds_descriptor_constructor_role_mismatch";return out;}
 out.raw=((double(*)(void*))(b+0x37b3a00))((void*)s.controller);
 using Convert=double(*)(const void*,const void*,double);auto convert=(Convert)(b+0x34349b0);
 out.canonical=convert(&out.descriptor,&canonical,out.raw);
 if(!std::isfinite(out.raw)||!std::isfinite(out.canonical)||out.raw<=0||out.canonical<=0){out.error="original_step_conversion_not_finite_positive";return out;}
 piano_nudge_config_read::State fresh=piano_nudge_config_read::capture(b,s.mtime,read);if(!piano_nudge_config_read::same(s,fresh)){out.error="Nudge_model_changed_during_original_step_conversion";return out;}
 out.available=true;out.error=nullptr;return out;
}
// Query order follows original37893b0: source -> Nudge, after -> target,
// then before -> target. Arithmetic is one unamplified Right step only.
// Supplied target is the fresh Part childDescriptor; equality with the original
// consumer this+c0 descriptor role is not source-proven. This is a projection
// witness, never a stored-coordinate setter, epsilon, or arbitrary-count claim.
inline bool project(uintptr_t b,const Step&s,const TimeRawDescriptor&target,double canonicalStart,double&before,double&after){
 if(!s.available||!std::isfinite(canonicalStart))return false;
 using Convert=double(*)(const void*,const void*,double);auto cv=(Convert)(b+0x34349b0);auto canonical=(const void*)(b+0x75eefc8);
 double in=cv(canonical,&s.descriptor,canonicalStart);after=cv(&s.descriptor,&target,in+s.raw);before=cv(canonical,&target,canonicalStart);
 return std::isfinite(in)&&std::isfinite(before)&&std::isfinite(after);
}
}
