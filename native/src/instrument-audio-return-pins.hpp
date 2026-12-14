#pragma once
// Cubase15.0.30: complete source collector/unwrap and directory readers;
// these bind slot+698, processUnit+200, +40 traversal and exact role strings.
namespace instrument_audio_return_pins {template<class Read>bool profile(Read&read,uintptr_t image){
static constexpr const auto& p0 = ::compat_pins::tokens.k362;
static constexpr const auto& p1 = ::compat_pins::tokens.k363;
static constexpr const auto& p2 = ::compat_pins::tokens.k364;
static constexpr const auto& p3 = ::compat_pins::tokens.k365;
static constexpr const auto& p4 = ::compat_pins::tokens.k366;
static constexpr const auto& p5 = ::compat_pins::tokens.k367;
static constexpr const auto& p6 = ::compat_pins::tokens.k368;
static constexpr const auto& p7 = ::compat_pins::tokens.k369;
static constexpr const auto& p8 = ::compat_pins::tokens.k370;
static constexpr const auto& p9 = ::compat_pins::tokens.k371;
static constexpr const auto& p10 = ::compat_pins::tokens.k372;
auto bytes=[&](uintptr_t r,const unsigned char*p,size_t n){unsigned char got[64]{};return n<=sizeof(got)&&read(image+r,got,n)&&! compat_pins::compare(got,p,n);};return bytes(0x1d6d750,p0,sizeof(p0))&&bytes(0x1d6d790,p1,sizeof(p1))&&bytes(0x1d6d7d0,p2,sizeof(p2))&&bytes(0x1d6d810,p3,sizeof(p3))&&bytes(0x36ef600,p4,sizeof(p4))&&bytes(0x36ef640,p5,sizeof(p5))&&bytes(0x371ba70,p6,sizeof(p6))&&bytes(0x371bca0,p7,sizeof(p7))&&bytes(0x6017288,p8,sizeof(p8))&&bytes(0x6085350,p9,sizeof(p9))&&bytes(0x5f7e208,p10,sizeof(p10));}}
