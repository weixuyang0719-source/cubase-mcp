#pragma once
static bool partGeometryBinary(const unsigned char*h){unsigned char actual[512]{};
static constexpr const auto& p0 = ::compat_pins::tokens.k852;
if(!nativeWindowContextRead((uintptr_t)h+0x31a9670,actual,sizeof(p0))|| compat_pins::compare(actual,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k853;
if(!nativeWindowContextRead((uintptr_t)h+0x3187d20,actual,sizeof(p1))|| compat_pins::compare(actual,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k854;
if(!nativeWindowContextRead((uintptr_t)h+0x3188a80,actual,sizeof(p2))|| compat_pins::compare(actual,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k561;
if(!nativeWindowContextRead((uintptr_t)h+0x3188610,actual,sizeof(p3))|| compat_pins::compare(actual,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k855;
if(!nativeWindowContextRead((uintptr_t)h+0x31a8e30,actual,sizeof(p4))|| compat_pins::compare(actual,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k856;
if(!nativeWindowContextRead((uintptr_t)h+0x3187110,actual,sizeof(p5))|| compat_pins::compare(actual,p5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k857;
if(!nativeWindowContextRead((uintptr_t)h+0x3186fe0,actual,sizeof(p6))|| compat_pins::compare(actual,p6,sizeof(p6)))return false;
return true;}
