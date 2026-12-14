#pragma once
namespace piano_inspector_transpose_extended_pins{template<class Read>bool profile(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k892;unsigned char a0[sizeof(p0)]{};if(!read(b+0x1b75840,a0,sizeof(a0))|| compat_pins::compare(a0,p0,sizeof(a0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k893;unsigned char a1[sizeof(p1)]{};if(!read(b+0x1ba8460,a1,sizeof(a1))|| compat_pins::compare(a1,p1,sizeof(a1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k894;unsigned char a2[sizeof(p2)]{};if(!read(b+0x1bad500,a2,sizeof(a2))|| compat_pins::compare(a2,p2,sizeof(a2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k895;unsigned char a3[sizeof(p3)]{};if(!read(b+0x3187b50,a3,sizeof(a3))|| compat_pins::compare(a3,p3,sizeof(a3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k896;unsigned char a4[sizeof(p4)]{};if(!read(b+0x39c1a70,a4,sizeof(a4))|| compat_pins::compare(a4,p4,sizeof(a4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k897;unsigned char a5[sizeof(p5)]{};if(!read(b+0x1bfd7a0,a5,sizeof(a5))|| compat_pins::compare(a5,p5,sizeof(a5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k898;unsigned char a6[sizeof(p6)]{};if(!read(b+0x1bfef80,a6,sizeof(a6))|| compat_pins::compare(a6,p6,sizeof(a6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k899;unsigned char a7[sizeof(p7)]{};if(!read(b+0x449d070,a7,sizeof(a7))|| compat_pins::compare(a7,p7,sizeof(a7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k900;unsigned char a8[sizeof(p8)]{};if(!read(b+0x449c6d0,a8,sizeof(a8))|| compat_pins::compare(a8,p8,sizeof(a8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k901;unsigned char a9[sizeof(p9)]{};if(!read(b+0x449d240,a9,sizeof(a9))|| compat_pins::compare(a9,p9,sizeof(a9)))return false;
static constexpr const auto& p10 = ::compat_pins::tokens.k902;unsigned char a10[sizeof(p10)]{};if(!read(b+0x449d5c0,a10,sizeof(a10))|| compat_pins::compare(a10,p10,sizeof(a10)))return false;
return true;}}
