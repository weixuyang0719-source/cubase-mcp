#pragma once
namespace piano_nudge_conversion_pins {
template<class Read> bool profile(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k932;unsigned char actual0[sizeof(p0)]{};if(!read(b+0x3433970,actual0,sizeof(actual0))|| compat_pins::compare(actual0,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k933;unsigned char actual1[sizeof(p1)]{};if(!read(b+0x3433c50,actual1,sizeof(actual1))|| compat_pins::compare(actual1,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k934;unsigned char actual2[sizeof(p2)]{};if(!read(b+0x3433cb0,actual2,sizeof(actual2))|| compat_pins::compare(actual2,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k935;unsigned char actual3[sizeof(p3)]{};if(!read(b+0x34349b0,actual3,sizeof(actual3))|| compat_pins::compare(actual3,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k936;unsigned char actual4[sizeof(p4)]{};if(!read(b+0x37b45f0,actual4,sizeof(actual4))|| compat_pins::compare(actual4,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k937;unsigned char actual5[sizeof(p5)]{};if(!read(b+0x37b3a00,actual5,sizeof(actual5))|| compat_pins::compare(actual5,p5,sizeof(p5)))return false;
return true;}
}