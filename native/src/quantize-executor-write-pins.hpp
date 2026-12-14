#pragma once
static bool quantizeExecutorWriteBinary(uintptr_t b){unsigned char data[192]{};
static constexpr const auto& p0 = ::compat_pins::tokens.k1133;
if(!nativeWindowContextRead(b+0x37b7270,data,sizeof(p0))|| compat_pins::compare(data,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k1131;
if(!nativeWindowContextRead(b+0x37b75b3,data,sizeof(p1))|| compat_pins::compare(data,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k1134;
if(!nativeWindowContextRead(b+0x37b75fb,data,sizeof(p2))|| compat_pins::compare(data,p2,sizeof(p2)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k1135;
if(!nativeWindowContextRead(b+0x39c19a0,data,sizeof(p4))|| compat_pins::compare(data,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k1136;
if(!nativeWindowContextRead(b+0x39c19c0,data,sizeof(p5))|| compat_pins::compare(data,p5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k1137;
if(!nativeWindowContextRead(b+0x1bf4e0f,data,sizeof(p6))|| compat_pins::compare(data,p6,sizeof(p6)))return false;
return true;}
