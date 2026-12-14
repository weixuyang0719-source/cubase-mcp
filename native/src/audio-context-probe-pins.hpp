#pragma once
static bool audioContextProbeBinary(const unsigned char*h){unsigned char bytes[128]{};
static constexpr const auto& p5eba3a8 = ::compat_pins::tokens.k24;
if(!nativeWindowContextRead((uintptr_t)h+0x5f96d28,bytes,sizeof(p5eba3a8))|| compat_pins::compare(bytes,p5eba3a8,sizeof(p5eba3a8)))return false;
static constexpr const auto& p5eba3b8 = ::compat_pins::tokens.k25;
if(!nativeWindowContextRead((uintptr_t)h+0x5f96d38,bytes,sizeof(p5eba3b8))|| compat_pins::compare(bytes,p5eba3b8,sizeof(p5eba3b8)))return false;
static constexpr const auto& p315e8f0 = ::compat_pins::tokens.k26;
if(!nativeWindowContextRead((uintptr_t)h+0x31a8d80,bytes,sizeof(p315e8f0))|| compat_pins::compare(bytes,p315e8f0,sizeof(p315e8f0)))return false;
static constexpr const auto& p315e970 = ::compat_pins::tokens.k27;
if(!nativeWindowContextRead((uintptr_t)h+0x31a8e00,bytes,sizeof(p315e970))|| compat_pins::compare(bytes,p315e970,sizeof(p315e970)))return false;
static constexpr const auto& p315eb90 = ::compat_pins::tokens.k28;
if(!nativeWindowContextRead((uintptr_t)h+0x31a9020,bytes,sizeof(p315eb90))|| compat_pins::compare(bytes,p315eb90,sizeof(p315eb90)))return false;
static constexpr const auto& p315ec10 = ::compat_pins::tokens.k29;
if(!nativeWindowContextRead((uintptr_t)h+0x31a90a0,bytes,sizeof(p315ec10))|| compat_pins::compare(bytes,p315ec10,sizeof(p315ec10)))return false;
static constexpr const auto& p313d390 = ::compat_pins::tokens.k30;
if(!nativeWindowContextRead((uintptr_t)h+0x3187670,bytes,sizeof(p313d390))|| compat_pins::compare(bytes,p313d390,sizeof(p313d390)))return false;
static constexpr const auto& p313d870 = ::compat_pins::tokens.k31;
if(!nativeWindowContextRead((uintptr_t)h+0x3187b50,bytes,sizeof(p313d870))|| compat_pins::compare(bytes,p313d870,sizeof(p313d870)))return false;
return true;}
