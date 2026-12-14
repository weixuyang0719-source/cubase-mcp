#pragma once
static bool historyCommandTreeBinary(const unsigned char*h){unsigned char bytes[256]{};
static constexpr const auto& p0 = ::compat_pins::tokens.k303;
if(!nativeWindowContextRead((uintptr_t)h+0x46aa870,bytes,sizeof(p0))|| compat_pins::compare(bytes,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k304;
if(!nativeWindowContextRead((uintptr_t)h+0x46ab550,bytes,sizeof(p1))|| compat_pins::compare(bytes,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k267;
if(!nativeWindowContextRead((uintptr_t)h+0x3660f30,bytes,sizeof(p2))|| compat_pins::compare(bytes,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k305;
if(!nativeWindowContextRead((uintptr_t)h+0x365c250,bytes,sizeof(p3))|| compat_pins::compare(bytes,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k306;
if(!nativeWindowContextRead((uintptr_t)h+0x316c0c0,bytes,sizeof(p4))|| compat_pins::compare(bytes,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k307;
if(!nativeWindowContextRead((uintptr_t)h+0x316c160,bytes,sizeof(p5))|| compat_pins::compare(bytes,p5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k308;
if(!nativeWindowContextRead((uintptr_t)h+0x4586a60,bytes,sizeof(p6))|| compat_pins::compare(bytes,p6,sizeof(p6)))return false;
return true;}
