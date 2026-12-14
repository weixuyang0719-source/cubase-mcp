#pragma once
namespace piano_length_quantize {
static bool profile(uintptr_t b){
 static constexpr const auto& p0 = ::compat_pins::tokens.k913;
 unsigned char r0[sizeof(p0)]{};if(!nativeWindowContextRead(b+0x1bf86c0,r0,sizeof(r0))|| compat_pins::compare(r0,p0,sizeof(p0)))return false;
 static constexpr const auto& p1 = ::compat_pins::tokens.k914;
 unsigned char r1[sizeof(p1)]{};if(!nativeWindowContextRead(b+0x1bf8740,r1,sizeof(r1))|| compat_pins::compare(r1,p1,sizeof(p1)))return false;
 static constexpr const auto& p2 = ::compat_pins::tokens.k915;
 unsigned char r2[sizeof(p2)]{};if(!nativeWindowContextRead(b+0x1bf87c0,r2,sizeof(r2))|| compat_pins::compare(r2,p2,sizeof(p2)))return false;
 static constexpr const auto& p3 = ::compat_pins::tokens.k916;
 unsigned char r3[sizeof(p3)]{};if(!nativeWindowContextRead(b+0x37f99b0,r3,sizeof(r3))|| compat_pins::compare(r3,p3,sizeof(p3)))return false;
 static constexpr const auto& p4 = ::compat_pins::tokens.k917;
 unsigned char r4[sizeof(p4)]{};if(!nativeWindowContextRead(b+0x37f9a00,r4,sizeof(r4))|| compat_pins::compare(r4,p4,sizeof(p4)))return false;
 static constexpr const auto& p5 = ::compat_pins::tokens.k918;
 unsigned char r5[sizeof(p5)]{};if(!nativeWindowContextRead(b+0x455a5f0,r5,sizeof(r5))|| compat_pins::compare(r5,p5,sizeof(p5)))return false;
 static constexpr const auto& p6 = ::compat_pins::tokens.k919;
 unsigned char r6[sizeof(p6)]{};if(!nativeWindowContextRead(b+0x45595f0,r6,sizeof(r6))|| compat_pins::compare(r6,p6,sizeof(p6)))return false;
 static constexpr const auto& p7 = ::compat_pins::tokens.k920;
 unsigned char r7[sizeof(p7)]{};if(!nativeWindowContextRead(b+0x5f0f184,r7,sizeof(r7))|| compat_pins::compare(r7,p7,sizeof(p7)))return false;
return true;}
}
