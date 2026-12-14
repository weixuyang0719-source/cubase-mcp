#pragma once
static bool quantizeOrdinarySetterBinary(uintptr_t b){
 {static constexpr const auto& v = ::compat_pins::tokens.k314;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x46ce090,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
 {static constexpr const auto& v = ::compat_pins::tokens.k351;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x45595f0,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
 {static constexpr const auto& v = ::compat_pins::tokens.k1139;unsigned char got[sizeof(v)];if(!nativeWindowContextRead(b+0x4559040,got,sizeof(got))|| compat_pins::compare(got,v,sizeof(v)))return false;}
return true;}
