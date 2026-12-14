#pragma once
namespace folder_sidecar_pins {template<class Read>bool profile(Read&read,uintptr_t image){
static constexpr const auto& p0 = ::compat_pins::tokens.k250;
static constexpr const auto& p1 = ::compat_pins::tokens.k251;
static constexpr const auto& p2 = ::compat_pins::tokens.k252;
static constexpr const auto& p3 = ::compat_pins::tokens.k253;
static constexpr const auto& p4 = ::compat_pins::tokens.k204;
static constexpr const auto& p5 = ::compat_pins::tokens.k254;
auto bytes=[&](uintptr_t r,const unsigned char*p,size_t n){unsigned char got[256]{};return n<=sizeof(got)&&read(image+r,got,n)&&! compat_pins::compare(got,p,n);};return bytes(0x17de24a,p0,sizeof(p0))&&bytes(0x31ef490,p1,sizeof(p1))&&bytes(0x31e9d36,p2,sizeof(p2))&&bytes(0x31eb980,p3,sizeof(p3))&&bytes(0x31a5bb0,p4,sizeof(p4))&&bytes(0x31e9fd0,p5,sizeof(p5));}}
