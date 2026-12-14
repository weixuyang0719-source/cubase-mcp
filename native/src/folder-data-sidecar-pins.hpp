#pragma once
namespace folder_data_sidecar_pins {template<class Read>bool profile(Read&read,uintptr_t image){
static constexpr const auto& p0 = ::compat_pins::tokens.k241;
static constexpr const auto& p1 = ::compat_pins::tokens.k242;
static constexpr const auto& p2 = ::compat_pins::tokens.k243;
static constexpr const auto& p3 = ::compat_pins::tokens.k244;
static constexpr const auto& p4 = ::compat_pins::tokens.k245;
static constexpr const auto& p5 = ::compat_pins::tokens.k246;
static constexpr const auto& p6 = ::compat_pins::tokens.k247;
static constexpr const auto& p7 = ::compat_pins::tokens.k248;
static constexpr const auto& p8 = ::compat_pins::tokens.k249;
auto bytes=[&](uintptr_t r,const unsigned char*p,size_t n){unsigned char got[256]{};return n<=sizeof(got)&&read(image+r,got,n)&&! compat_pins::compare(got,p,n);};return bytes(0x17e3690,p0,sizeof(p0))&&bytes(0x3220f90,p1,sizeof(p1))&&bytes(0x321c34b,p2,sizeof(p2))&&bytes(0x321c56f,p3,sizeof(p3))&&bytes(0x31b8578,p4,sizeof(p4))&&bytes(0x31b8970,p5,sizeof(p5))&&bytes(0x19b73d0,p6,sizeof(p6))&&bytes(0x31b99cd,p7,sizeof(p7))&&bytes(0x60f03b8,p8,sizeof(p8));}}
