#pragma once
namespace inspector_transpose_config_pins {
template<class Read>bool profile(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k351;
unsigned char a0[sizeof(p0)]{};if(!read(b+0x45595f0,a0,sizeof(a0))|| compat_pins::compare(a0,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k352;
unsigned char a1[sizeof(p1)]{};if(!read(b+0x4559620,a1,sizeof(a1))|| compat_pins::compare(a1,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k332;
unsigned char a2[sizeof(p2)]{};if(!read(b+0x1a9c940,a2,sizeof(a2))|| compat_pins::compare(a2,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k353;
unsigned char a3[sizeof(p3)]{};if(!read(b+0x1a9d4e0,a3,sizeof(a3))|| compat_pins::compare(a3,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k354;
unsigned char a4[sizeof(p4)]{};if(!read(b+0x44998c0,a4,sizeof(a4))|| compat_pins::compare(a4,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k355;
unsigned char a5[sizeof(p5)]{};if(!read(b+0x449d170,a5,sizeof(a5))|| compat_pins::compare(a5,p5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k356;
unsigned char a6[sizeof(p6)]{};if(!read(b+0x449a210,a6,sizeof(a6))|| compat_pins::compare(a6,p6,sizeof(p6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k357;
unsigned char a7[sizeof(p7)]{};if(!read(b+0x449d5c0,a7,sizeof(a7))|| compat_pins::compare(a7,p7,sizeof(p7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k358;
unsigned char a8[sizeof(p8)]{};if(!read(b+0x449a270,a8,sizeof(a8))|| compat_pins::compare(a8,p8,sizeof(p8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k359;
unsigned char a9[sizeof(p9)]{};if(!read(b+0x45590d0,a9,sizeof(a9))|| compat_pins::compare(a9,p9,sizeof(p9)))return false;
{static constexpr const auto& expected = ::compat_pins::tokens.k360;unsigned char got[sizeof(expected)];if(!read(b+0x455fb20,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k361;unsigned char got[sizeof(expected)];if(!read(b+0x39ccfe0,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
return true;}
}
