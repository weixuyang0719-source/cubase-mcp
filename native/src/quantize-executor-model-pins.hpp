#pragma once
static bool quantizeExecutionModelBinary(uintptr_t b){unsigned char bytes[512]{};
static constexpr const auto& p0 = ::compat_pins::tokens.k1126;
if(!nativeWindowContextRead(b+0x1a72320,bytes,sizeof(p0))|| compat_pins::compare(bytes,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k1127;
if(!nativeWindowContextRead(b+0x1b81a27,bytes,sizeof(p1))|| compat_pins::compare(bytes,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k1128;
if(!nativeWindowContextRead(b+0x1b848e6,bytes,sizeof(p2))|| compat_pins::compare(bytes,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k1129;
if(!nativeWindowContextRead(b+0x1b84c6f,bytes,sizeof(p3))|| compat_pins::compare(bytes,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k1130;
if(!nativeWindowContextRead(b+0x1bfb270,bytes,sizeof(p4))|| compat_pins::compare(bytes,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k1131;
if(!nativeWindowContextRead(b+0x37b75b3,bytes,sizeof(p5))|| compat_pins::compare(bytes,p5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k1132;
if(!nativeWindowContextRead(b+0x37b77a8,bytes,sizeof(p6))|| compat_pins::compare(bytes,p6,sizeof(p6)))return false;
return true;}
