#pragma once
namespace piano_grid_pins {
template<class Read> bool profile(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k866;unsigned char a0[sizeof(p0)]{};if(!read(b+0x1a543ee,a0,sizeof(a0))|| compat_pins::compare(a0,p0,sizeof(a0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k867;unsigned char a1[sizeof(p1)]{};if(!read(b+0x1a59d90,a1,sizeof(a1))|| compat_pins::compare(a1,p1,sizeof(a1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k868;unsigned char a2[sizeof(p2)]{};if(!read(b+0x1a59c70,a2,sizeof(a2))|| compat_pins::compare(a2,p2,sizeof(a2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k869;unsigned char a3[sizeof(p3)]{};if(!read(b+0x455c5f0,a3,sizeof(a3))|| compat_pins::compare(a3,p3,sizeof(a3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k870;unsigned char a4[sizeof(p4)]{};if(!read(b+0x45595f0,a4,sizeof(a4))|| compat_pins::compare(a4,p4,sizeof(a4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k352;unsigned char a5[sizeof(p5)]{};if(!read(b+0x4559620,a5,sizeof(a5))|| compat_pins::compare(a5,p5,sizeof(a5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k871;unsigned char a6[sizeof(p6)]{};if(!read(b+0x1af0ab0,a6,sizeof(a6))|| compat_pins::compare(a6,p6,sizeof(a6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k872;unsigned char a7[sizeof(p7)]{};if(!read(b+0x1a51e40,a7,sizeof(a7))|| compat_pins::compare(a7,p7,sizeof(a7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k873;unsigned char a8[sizeof(p8)]{};if(!read(b+0x1a55f90,a8,sizeof(a8))|| compat_pins::compare(a8,p8,sizeof(a8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k874;unsigned char a9[sizeof(p9)]{};if(!read(b+0x382a740,a9,sizeof(a9))|| compat_pins::compare(a9,p9,sizeof(a9)))return false;
static constexpr const auto& p10 = ::compat_pins::tokens.k875;unsigned char a10[sizeof(p10)]{};if(!read(b+0x1ab3b60,a10,sizeof(a10))|| compat_pins::compare(a10,p10,sizeof(a10)))return false;
static constexpr const auto& p11 = ::compat_pins::tokens.k876;unsigned char a11[sizeof(p11)]{};if(!read(b+0x1892b80,a11,sizeof(a11))|| compat_pins::compare(a11,p11,sizeof(a11)))return false;
static constexpr const auto& p12 = ::compat_pins::tokens.k877;unsigned char a12[sizeof(p12)]{};if(!read(b+0x1891aa0,a12,sizeof(a12))|| compat_pins::compare(a12,p12,sizeof(a12)))return false;
return true;}
}
