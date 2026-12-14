#pragma once
namespace folder_summary_pins {template<class Read>bool profile(Read&read,uintptr_t image){
static constexpr const auto& p0 = ::compat_pins::tokens.k255;
static constexpr const auto& p1 = ::compat_pins::tokens.k256;
static constexpr const auto& p2 = ::compat_pins::tokens.k257;
static constexpr const auto& p3 = ::compat_pins::tokens.k258;
static constexpr const auto& p4 = ::compat_pins::tokens.k259;
static constexpr const auto& p5 = ::compat_pins::tokens.k260;
static constexpr const auto& p6 = ::compat_pins::tokens.k261;
static constexpr const auto& p7 = ::compat_pins::tokens.k262;
static constexpr const auto& p8 = ::compat_pins::tokens.k263;
static constexpr const auto& p9 = ::compat_pins::tokens.k264;
static constexpr const auto& p10 = ::compat_pins::tokens.k265;
static constexpr const auto& p11 = ::compat_pins::tokens.k266;
static constexpr const auto& p12 = ::compat_pins::tokens.k267;
static constexpr const auto& p13 = ::compat_pins::tokens.k268;
static constexpr const auto& p14 = ::compat_pins::tokens.k248;
static constexpr const auto& p15 = ::compat_pins::tokens.k269;
static constexpr const auto& p16 = ::compat_pins::tokens.k270;
static constexpr const auto& p17 = ::compat_pins::tokens.k271;
auto match=[&](uintptr_t r,const unsigned char*p,size_t n){unsigned char a[256]{};return n<=sizeof(a)&&read(image+r,a,n)&&! compat_pins::compare(a,p,n);};return match(0x17e3640,p0,sizeof(p0))&&match(0x3220f20,p1,sizeof(p1))&&match(0x321ca7e,p2,sizeof(p2))&&match(0x321cb63,p3,sizeof(p3))&&match(0x321c170,p4,sizeof(p4))&&match(0x4555760,p5,sizeof(p5))&&match(0x19cfa30,p6,sizeof(p6))&&match(0x31923c0,p7,sizeof(p7))&&match(0x1a36040,p8,sizeof(p8))&&match(0x1a33c70,p9,sizeof(p9))&&match(0x3192590,p10,sizeof(p10))&&match(0x31925d0,p11,sizeof(p11))&&match(0x19b73c0,p12,sizeof(p12))&&match(0x19af0a0,p13,sizeof(p13))&&match(0x31b99cd,p14,sizeof(p14))&&match(0x31b9a80,p15,sizeof(p15))&&match(0x3167e20,p16,sizeof(p16))&&match(0x61e3258,p17,sizeof(p17));}}
