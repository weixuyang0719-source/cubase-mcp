#pragma once
static bool noteExpressionAttributesBinary(const unsigned char*h){unsigned char b[640]{};
static constexpr const auto& p0 = ::compat_pins::tokens.k565;
if(!nativeWindowContextRead((uintptr_t)h+0x4554a60,b,sizeof(p0))|| compat_pins::compare(b,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k267;
if(!nativeWindowContextRead((uintptr_t)h+0x1fac980,b,sizeof(p1))|| compat_pins::compare(b,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k566;
if(!nativeWindowContextRead((uintptr_t)h+0x1faa3a0,b,sizeof(p2))|| compat_pins::compare(b,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k567;
if(!nativeWindowContextRead((uintptr_t)h+0x1972fa0,b,sizeof(p3))|| compat_pins::compare(b,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k568;
if(!nativeWindowContextRead((uintptr_t)h+0x1972c20,b,sizeof(p4))|| compat_pins::compare(b,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k569;
if(!nativeWindowContextRead((uintptr_t)h+0x31a8360,b,sizeof(p5))|| compat_pins::compare(b,p5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k570;
if(!nativeWindowContextRead((uintptr_t)h+0x31a84e2,b,sizeof(p6))|| compat_pins::compare(b,p6,sizeof(p6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k571;
if(!nativeWindowContextRead((uintptr_t)h+0x456f530,b,sizeof(p7))|| compat_pins::compare(b,p7,sizeof(p7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k572;
if(!nativeWindowContextRead((uintptr_t)h+0x456f590,b,sizeof(p8))|| compat_pins::compare(b,p8,sizeof(p8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k573;
if(!nativeWindowContextRead((uintptr_t)h+0x1bb3340,b,sizeof(p9))|| compat_pins::compare(b,p9,sizeof(p9)))return false;
static constexpr const auto& p10 = ::compat_pins::tokens.k574;
if(!nativeWindowContextRead((uintptr_t)h+0x75bef14,b,sizeof(p10))|| compat_pins::compare(b,p10,sizeof(p10)))return false;
return true;}
