#pragma once
#include <cmath>
#include <cstring>
#include <cstdint>
namespace glue_native_payload {
struct Descriptor{uint32_t kind=0;uint64_t map=0,provider=0;};
struct Coordinate{Descriptor descriptor,originDescriptor,durationDescriptor;double local=0,origin=0,length=0,formalEnd=0;bool descriptorKnown=false,originKnown=false,durationApplicable=false,durationKnown=false,formalEndKnown=false;};
struct Comparison{bool same=false,derivedEndBitsDiffer=false,formalEndBitsDiffer=false;double beforeGlobal=0,afterGlobal=0,beforeDerivedEnd=0,afterDerivedEnd=0;const char*error=nullptr;};
static bool bits(double a,double b){return ! compat_pins::compare(&a,&b,8);}
static bool descriptor(const Descriptor&a,const Descriptor&b){return a.kind==b.kind&&a.map==b.map&&a.provider==b.provider;}
static Comparison compare(const Coordinate&a,const Coordinate&b){Comparison r;auto fail=[&](const char*e){r.error=e;return r;};
 if(!a.descriptorKnown||!b.descriptorKnown||!a.originKnown||!b.originKnown||!descriptor(a.descriptor,b.descriptor)||!descriptor(a.originDescriptor,b.originDescriptor))return fail("Glue_native_descriptor_or_map_identity_changed");
 if(!std::isfinite(a.local)||!std::isfinite(b.local)||!std::isfinite(a.origin)||!std::isfinite(b.origin))return fail("Glue_stored_native_start_or_origin_unreadable");
 r.beforeGlobal=a.local+a.origin;r.afterGlobal=b.local+b.origin;if(!std::isfinite(r.beforeGlobal)||!std::isfinite(r.afterGlobal)||!bits(r.beforeGlobal,r.afterGlobal))return fail("Glue_exact_global_native_start_changed");
 if(a.durationApplicable!=b.durationApplicable)return fail("Glue_native_duration_role_changed");
 if(a.durationApplicable){if(!a.durationKnown||!b.durationKnown||!descriptor(a.durationDescriptor,b.durationDescriptor)||!std::isfinite(a.length)||!std::isfinite(b.length)||a.length<0||b.length<0||!bits(a.length,b.length))return fail("Glue_exact_stored_native_length_or_descriptor_changed");
  r.beforeDerivedEnd=(a.local+a.length)+a.origin;r.afterDerivedEnd=(b.local+b.length)+b.origin;if(!std::isfinite(r.beforeDerivedEnd)||!std::isfinite(r.afterDerivedEnd))return fail("Glue_native_derived_end_nonfinite");r.derivedEndBitsDiffer=!bits(r.beforeDerivedEnd,r.afterDerivedEnd);
  r.formalEndBitsDiffer=a.formalEndKnown&&b.formalEndKnown&&!bits(a.formalEnd,b.formalEnd);
 }r.same=true;return r;
}
}
