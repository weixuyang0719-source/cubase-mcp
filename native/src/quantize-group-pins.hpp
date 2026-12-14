#pragma once
static bool quantizeGroupSetterBinary(uintptr_t b){
 {static constexpr const auto& v = ::compat_pins::tokens.k314;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x46ce090,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
 {static constexpr const auto& v = ::compat_pins::tokens.k351;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x45595f0,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
 {static constexpr const auto& v = ::compat_pins::tokens.k1139;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x4559040,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
{static constexpr const auto& v = ::compat_pins::tokens.k886;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x455bb40,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
{static constexpr const auto& v = ::compat_pins::tokens.k1140;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x1bfcc50,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
{static constexpr const auto& v = ::compat_pins::tokens.k1141;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x45590d0,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
{static constexpr const auto& v = ::compat_pins::tokens.k352;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x4559620,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
return true;}

template<class Read>static bool quantizeGroupRole(uintptr_t b,const semantic_binding::Descriptor&d,Read read){
 if(d.id!=30000&&d.id!=30001&&d.id!=30002)return true;
 uintptr_t vt=d.id==30000?0x5f43d80:d.id==30001?0x62c9370:0x5f44b68;
 const char*key=d.id==30000?"quantizegrid":d.id==30001?"quantizetype":"gridtype";
 if(d.vtable!=b+vt||strcmp(d.key,key)||!d.valueKnown||!d.rangeKnown)return false;
 auto slot=[&](uintptr_t off,uintptr_t expected){uintptr_t f=0;return read(d.vtable+off,&f,8)&&f==b+expected;};
 if(!slot(0xd8,d.id==30002?0x1bfcc50:0x455bb40)||!slot(0x108,0x45590d0)||!slot(0x160,0x4559620)||!slot(0x50,0x455a350))return false;
 uintptr_t sv=0,fn=0;return read(d.binding+0x10,&sv,8)&&sv==b+vt+0x258&&read(sv+0x30,&fn,8)&&fn==b+0x45595f0;
}
