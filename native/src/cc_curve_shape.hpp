#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
using CcShapeRead=bool(*)(void*,uintptr_t,void*,size_t);
struct CcCurveShape {
 bool available=false, parameterNamesVerified=false;
 const char* ownerClass="unknown";
 const char* error="not_read";
 uintptr_t interpolator=0,interpolatorVtable=0;
 float x=0,y=0,w=0;
 unsigned char ownerBytes[0x28]={};
 size_t ownerSize=0;
};
// Scope and installed-image signature validation belong to the fresh-Part caller.
// No virtual calls, allocations of native objects, writes or cross-request refs.
static CcCurveShape ccReadCurveShape(void* ctx,CcShapeRead read,uintptr_t owner,uintptr_t imageBase){
 CcCurveShape s;uintptr_t vt=0;
 if(!read||!owner||!imageBase||imageBase>UINTPTR_MAX-0x61cfdc0||owner>UINTPTR_MAX-0x28){s.error="invalid_owner_address";return s;}
 if(!read(ctx,owner,&vt,sizeof(vt))){s.error="owner_unreadable";return s;}
 if(vt==imageBase+0x61cfdc0){s.ownerClass="MEventCurveSimple";s.ownerSize=0x18;}
 else if(vt==imageBase+0x5f91908){s.ownerClass="MParamEventCurveRationalBezier";s.ownerSize=0x28;}
 else {s.error="unsupported_curve_owner";return s;}
 if(!read(ctx,owner,s.ownerBytes,s.ownerSize)){s.error="owner_bytes_unreadable";return s;}
 if( compat_pins::compare(s.ownerBytes,&vt,sizeof(vt))){s.error="owner_identity_changed";return s;}
 memcpy(&s.interpolator,s.ownerBytes+0x10,sizeof(s.interpolator));
 if(s.interpolator&&!read(ctx,s.interpolator,&s.interpolatorVtable,sizeof(s.interpolatorVtable))){s.error="interpolator_unreadable";return s;}
 if(s.ownerSize==0x28){
  memcpy(&s.x,s.ownerBytes+0x18,4);memcpy(&s.y,s.ownerBytes+0x1c,4);memcpy(&s.w,s.ownerBytes+0x20,4);
  if(!std::isfinite(s.x)||!std::isfinite(s.y)||!std::isfinite(s.w)){s.error="nonfinite_curve_parameters";return s;}
  s.parameterNamesVerified=true;
 }
 unsigned char finalBytes[0x28]={};
 if(!read(ctx,owner,finalBytes,s.ownerSize)|| compat_pins::compare(finalBytes,s.ownerBytes,s.ownerSize)){s.error="curve_owner_changed_during_capture";return s;}
 uintptr_t finalVt=0;
 if(s.interpolator&&(!read(ctx,s.interpolator,&finalVt,sizeof(finalVt))||finalVt!=s.interpolatorVtable)){s.error="interpolator_identity_changed";return s;}
 s.available=true;s.error=nullptr;return s;
}
