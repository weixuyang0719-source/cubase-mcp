#pragma once
namespace piano_inspector_length_pins {
template<class Read> bool profile(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k878;
unsigned char a0[sizeof(p0)]{};if(!read(b+0x1bb2a10,a0,sizeof(a0))|| compat_pins::compare(a0,p0,sizeof(a0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k879;
unsigned char a1[sizeof(p1)]{};if(!read(b+0x1bb2a40,a1,sizeof(a1))|| compat_pins::compare(a1,p1,sizeof(a1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k880;
unsigned char a2[sizeof(p2)]{};if(!read(b+0x1b75fd0,a2,sizeof(a2))|| compat_pins::compare(a2,p2,sizeof(a2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k881;
unsigned char a3[sizeof(p3)]{};if(!read(b+0x1b762e0,a3,sizeof(a3))|| compat_pins::compare(a3,p3,sizeof(a3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k882;
unsigned char a4[sizeof(p4)]{};if(!read(b+0x1b89020,a4,sizeof(a4))|| compat_pins::compare(a4,p4,sizeof(a4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k883;
unsigned char a5[sizeof(p5)]{};if(!read(b+0x1b86dd0,a5,sizeof(a5))|| compat_pins::compare(a5,p5,sizeof(a5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k884;
unsigned char a6[sizeof(p6)]{};if(!read(b+0x1b81e6d,a6,sizeof(a6))|| compat_pins::compare(a6,p6,sizeof(a6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k885;
unsigned char a7[sizeof(p7)]{};if(!read(b+0x1b8240c,a7,sizeof(a7))|| compat_pins::compare(a7,p7,sizeof(a7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k886;
unsigned char a8[sizeof(p8)]{};if(!read(b+0x455bb40,a8,sizeof(a8))|| compat_pins::compare(a8,p8,sizeof(a8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k351;
unsigned char a9[sizeof(p9)]{};if(!read(b+0x45595f0,a9,sizeof(a9))|| compat_pins::compare(a9,p9,sizeof(a9)))return false;
static constexpr const auto& p10 = ::compat_pins::tokens.k887;
unsigned char a10[sizeof(p10)]{};if(!read(b+0x4559310,a10,sizeof(a10))|| compat_pins::compare(a10,p10,sizeof(a10)))return false;
static constexpr const auto& p11 = ::compat_pins::tokens.k888;
unsigned char a11[sizeof(p11)]{};if(!read(b+0x4559350,a11,sizeof(a11))|| compat_pins::compare(a11,p11,sizeof(a11)))return false;
static constexpr const auto& p12 = ::compat_pins::tokens.k889;
unsigned char a12[sizeof(p12)]{};if(!read(b+0x46ce270,a12,sizeof(a12))|| compat_pins::compare(a12,p12,sizeof(a12)))return false;
static constexpr const auto& p13 = ::compat_pins::tokens.k890;
unsigned char a13[sizeof(p13)]{};if(!read(b+0x46ab460,a13,sizeof(a13))|| compat_pins::compare(a13,p13,sizeof(a13)))return false;
static constexpr const auto& p14 = ::compat_pins::tokens.k891;
unsigned char a14[sizeof(p14)]{};if(!read(b+0x46ab060,a14,sizeof(a14))|| compat_pins::compare(a14,p14,sizeof(a14)))return false;
return true;}
}
