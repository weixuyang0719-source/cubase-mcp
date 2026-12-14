#pragma once
#include "family-point-duration-model.hpp"
// Exact original non-Note point GetLength(next same concrete class / sentinel).
static uint64_t familyPointBits(double d){uint64_t b=0;memcpy(&b,&d,8);return b;}
static bool familyPointDurationBinary(const unsigned char*h){
 {static constexpr const auto& bytes = ::compat_pins::tokens.k380;if(!readableNative(h+0x31a6730,sizeof(bytes))|| compat_pins::compare(h+0x31a6730,bytes,sizeof(bytes)))return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k381;if(!readableNative(h+0x1baea30,sizeof(bytes))|| compat_pins::compare(h+0x1baea30,bytes,sizeof(bytes)))return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k31;if(!readableNative(h+0x3187b50,sizeof(bytes))|| compat_pins::compare(h+0x3187b50,bytes,sizeof(bytes)))return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k32;if(!readableNative(h+0x31a9020,sizeof(bytes))|| compat_pins::compare(h+0x31a9020,bytes,sizeof(bytes)))return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k382;if(!readableNative(h+0x5f39578,sizeof(bytes))|| compat_pins::compare(h+0x5f39578,bytes,sizeof(bytes)))return false;}
 for(auto vt:{size_t(0x5f3cab8),size_t(0x5f3c4f8),size_t(0x5f3d638),size_t(0x5f3dbf8)}){void*fn=nullptr;if(!nativePointerAt((void*)(h+vt),29*8,&fn)||fn!=h+0x1baea30||!nativePointerAt((void*)(h+vt),0x218,&fn)||fn!=h+0x31a6730)return false;}
 {void*fn=nullptr;if(!nativePointerAt((void*)(h+0x5f3bf38),29*8,&fn)||fn!=h+0x1baea30||!nativePointerAt((void*)(h+0x5f3bf38),0x218,&fn)||fn!=h+0x1bb42a0)return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k383;if(!readableNative(h+0x1bb42a0,sizeof(bytes))|| compat_pins::compare(h+0x1bb42a0,bytes,sizeof(bytes)))return false;}
 for(auto vt:{size_t(0x5f3ce88),size_t(0x5f3c8c8),size_t(0x5f3da08),size_t(0x5f3c308),size_t(0x5f3dfc8)}){void*fn=nullptr;if(!nativePointerAt((void*)(h+vt),22*8,&fn)||fn!=h+0x31a9020)return false;}return true;
}
template<class NativeFrame> static bool verifyFamilyDerivedDurations(const NativeFrame&a,const unsigned char*h){
 if(!familyPointDurationBinary(h))return false;using Length=double(*)(void*);
 struct Rows{const NativeFrame&a;int count()const{return a.all.read.count;}int kind(int i)const{auto*x=midiUnifiedExtra(a.all,a.all.read.rows[i].eventId);return x?x->kind:0;}int key(int i)const{auto*x=midiUnifiedExtra(a.all,a.all.read.rows[i].eventId);return x?x->typedWord:-1;}double start(int i)const{return a.childNativeStart[i];}}rows{a};
 for(int i=0;i<a.all.read.count;++i){auto&r=a.all.read.rows[i];auto*x=midiUnifiedExtra(a.all,r.eventId);if(!x||x->kind<MidiUnifiedProgram)continue;auto observation=family_point_duration_model::derive(rows,i);if(!observation.available)return false;double derived=observation.nativeLength;
  void*primary=(void*)(r.eventId-0x20);double actual=slot<Length>(primary,29)(primary);if(familyPointBits(actual)!=familyPointBits(derived))return false;
 }return true;
}
template<class Frame,class NativeFrame> static bool familyNormalizeDerivedProjection(const Frame&reference,Frame&projection,const NativeFrame&native,const unsigned char*h){
 bool any=false;for(int i=0;i<reference.extraCount;++i){if(reference.extra[i].kind<MidiUnifiedNote||reference.extra[i].kind>MidiUnifiedSysex)return false;any|=reference.extra[i].kind>=MidiUnifiedProgram;}if(!any)return true;
 if(!verifyFamilyDerivedDurations(native,h))return false;
 for(int i=0;i<reference.read.count;++i){auto&r=reference.read.rows[i];auto*x=midiUnifiedExtra(reference,r.eventId);if(!x||x->kind>MidiUnifiedSysex)return false;if(x->kind<MidiUnifiedProgram)continue;auto*y=midiUnifiedExtra(projection,r.eventId);MidiNoteRow*row=nullptr;for(int j=0;j<projection.read.count;++j)if(projection.read.rows[j].eventId==r.eventId)row=&projection.read.rows[j];if(!row||!y||y->kind!=x->kind)return false;row->duration=r.duration;
 }return true;
}
