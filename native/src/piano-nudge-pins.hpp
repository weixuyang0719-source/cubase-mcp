#pragma once
namespace piano_nudge_pins {
template<class Read> bool profile(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k938;unsigned char a0[sizeof(p0)]{};if(!read(b+0x3792470,a0,sizeof(a0))|| compat_pins::compare(a0,p0,sizeof(a0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k939;unsigned char a1[sizeof(p1)]{};if(!read(b+0x37be145,a1,sizeof(a1))|| compat_pins::compare(a1,p1,sizeof(a1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k940;unsigned char a2[sizeof(p2)]{};if(!read(b+0x37b3230,a2,sizeof(a2))|| compat_pins::compare(a2,p2,sizeof(a2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k941;unsigned char a3[sizeof(p3)]{};if(!read(b+0x37b4040,a3,sizeof(a3))|| compat_pins::compare(a3,p3,sizeof(a3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k942;unsigned char a4[sizeof(p4)]{};if(!read(b+0x37b5110,a4,sizeof(a4))|| compat_pins::compare(a4,p4,sizeof(a4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k943;unsigned char a5[sizeof(p5)]{};if(!read(b+0x37b46c0,a5,sizeof(a5))|| compat_pins::compare(a5,p5,sizeof(a5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k944;unsigned char a6[sizeof(p6)]{};if(!read(b+0x37b52d0,a6,sizeof(a6))|| compat_pins::compare(a6,p6,sizeof(a6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k945;unsigned char a7[sizeof(p7)]{};if(!read(b+0x37b55e0,a7,sizeof(a7))|| compat_pins::compare(a7,p7,sizeof(a7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k946;unsigned char a8[sizeof(p8)]{};if(!read(b+0x37b57d0,a8,sizeof(a8))|| compat_pins::compare(a8,p8,sizeof(a8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k947;unsigned char a9[sizeof(p9)]{};if(!read(b+0x37b3bf0,a9,sizeof(a9))|| compat_pins::compare(a9,p9,sizeof(a9)))return false;
static constexpr const auto& p10 = ::compat_pins::tokens.k948;unsigned char a10[sizeof(p10)]{};if(!read(b+0x46d2b80,a10,sizeof(a10))|| compat_pins::compare(a10,p10,sizeof(a10)))return false;
static constexpr const auto& p11 = ::compat_pins::tokens.k949;unsigned char a11[sizeof(p11)]{};if(!read(b+0x46d3520,a11,sizeof(a11))|| compat_pins::compare(a11,p11,sizeof(a11)))return false;
static constexpr const auto& p12 = ::compat_pins::tokens.k870;unsigned char a12[sizeof(p12)]{};if(!read(b+0x45595f0,a12,sizeof(a12))|| compat_pins::compare(a12,p12,sizeof(a12)))return false;
static constexpr const auto& p13 = ::compat_pins::tokens.k950;unsigned char a13[sizeof(p13)]{};if(!read(b+0x455bb40,a13,sizeof(a13))|| compat_pins::compare(a13,p13,sizeof(a13)))return false;
static constexpr const auto& p14 = ::compat_pins::tokens.k937;unsigned char a14[sizeof(p14)]{};if(!read(b+0x37b3a00,a14,sizeof(a14))|| compat_pins::compare(a14,p14,sizeof(a14)))return false;
static constexpr const auto& p15 = ::compat_pins::tokens.k936;unsigned char a15[sizeof(p15)]{};if(!read(b+0x37b45f0,a15,sizeof(a15))|| compat_pins::compare(a15,p15,sizeof(a15)))return false;
static constexpr const auto& p16 = ::compat_pins::tokens.k951;unsigned char a16[sizeof(p16)]{};if(!read(b+0x37d9e10,a16,sizeof(a16))|| compat_pins::compare(a16,p16,sizeof(a16)))return false;
return true;}
}
