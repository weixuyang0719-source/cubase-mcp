#pragma once
static bool nativeTimeRoundtripBinary(void*c,TimeSnapshotRead rd,uintptr_t host){
static constexpr const auto& b0 = ::compat_pins::tokens.k544;
unsigned char a0[sizeof(b0)]={};if(!rd(c,host+0x31dc430,a0,sizeof(a0))|| compat_pins::compare(a0,b0,sizeof(b0)))return false;
static constexpr const auto& b1 = ::compat_pins::tokens.k545;
unsigned char a1[sizeof(b1)]={};if(!rd(c,host+0x31dc850,a1,sizeof(a1))|| compat_pins::compare(a1,b1,sizeof(b1)))return false;
static constexpr const auto& b2 = ::compat_pins::tokens.k546;
unsigned char a2[sizeof(b2)]={};if(!rd(c,host+0x31df2e0,a2,sizeof(a2))|| compat_pins::compare(a2,b2,sizeof(b2)))return false;
static constexpr const auto& b3 = ::compat_pins::tokens.k547;
unsigned char a3[sizeof(b3)]={};if(!rd(c,host+0x31dbab0,a3,sizeof(a3))|| compat_pins::compare(a3,b3,sizeof(b3)))return false;
static constexpr const auto& b4 = ::compat_pins::tokens.k548;
unsigned char a4[sizeof(b4)]={};if(!rd(c,host+0x3168af0,a4,sizeof(a4))|| compat_pins::compare(a4,b4,sizeof(b4)))return false;
static constexpr const auto& b5 = ::compat_pins::tokens.k549;
unsigned char a5[sizeof(b5)]={};if(!rd(c,host+0x31e4d30,a5,sizeof(a5))|| compat_pins::compare(a5,b5,sizeof(b5)))return false;
return true;}