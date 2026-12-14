#pragma once
namespace audio_seconds_profile {
static bool supported(const unsigned char*h){unsigned char actual[449]{};
static constexpr const auto& p0 = ::compat_pins::tokens.k74;
if(!nativeWindowContextRead((uintptr_t)h+0x3188950,actual,sizeof(p0))|| compat_pins::compare(actual,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k75;
if(!nativeWindowContextRead((uintptr_t)h+0x34349b0,actual,sizeof(p1))|| compat_pins::compare(actual,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k76;
if(!nativeWindowContextRead((uintptr_t)h+0x75eefc8,actual,sizeof(p2))|| compat_pins::compare(actual,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k77;
if(!nativeWindowContextRead((uintptr_t)h+0x31dc87d,actual,sizeof(p3))|| compat_pins::compare(actual,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k78;
if(!nativeWindowContextRead((uintptr_t)h+0x5f238b8,actual,sizeof(p4))|| compat_pins::compare(actual,p4,sizeof(p4)))return false;
return true;}
}
