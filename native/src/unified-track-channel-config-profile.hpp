#pragma once
#include <cstdint>
#include <cstring>
template<class Read>static bool unifiedTrackChannelConfigurationProfile(uintptr_t b,Read read){
 static constexpr const auto& p0 = ::compat_pins::tokens.k1353;
 {unsigned char got[48]{};if(!read(b+0x2206e80,got,sizeof(got))|| compat_pins::compare(got,p0,sizeof(got)))return false;}
 static constexpr const auto& p1 = ::compat_pins::tokens.k1354;
 {unsigned char got[48]{};if(!read(b+0x22085e0,got,sizeof(got))|| compat_pins::compare(got,p1,sizeof(got)))return false;}
 static constexpr const auto& p2 = ::compat_pins::tokens.k1355;
 {unsigned char got[48]{};if(!read(b+0x1d4c010,got,sizeof(got))|| compat_pins::compare(got,p2,sizeof(got)))return false;}
 static constexpr const auto& p3 = ::compat_pins::tokens.k1356;
 {unsigned char got[48]{};if(!read(b+0x1d4c7e0,got,sizeof(got))|| compat_pins::compare(got,p3,sizeof(got)))return false;}
 static constexpr const auto& p4 = ::compat_pins::tokens.k1357;
 {unsigned char got[48]{};if(!read(b+0x45cdfb0,got,sizeof(got))|| compat_pins::compare(got,p4,sizeof(got)))return false;}
 static constexpr const auto& p5 = ::compat_pins::tokens.k1358;
 {unsigned char got[42]{};if(!read(b+0x45cf4d0,got,sizeof(got))|| compat_pins::compare(got,p5,sizeof(got)))return false;}
 static constexpr const auto& p6 = ::compat_pins::tokens.k1359;
 {unsigned char got[48]{};if(!read(b+0x19989c0,got,sizeof(got))|| compat_pins::compare(got,p6,sizeof(got)))return false;}
 static constexpr const auto& p7 = ::compat_pins::tokens.k1360;
 {unsigned char got[48]{};if(!read(b+0x1998210,got,sizeof(got))|| compat_pins::compare(got,p7,sizeof(got)))return false;}
 static constexpr const auto& p8 = ::compat_pins::tokens.k1361;
 {unsigned char got[60]{};if(!read(b+0x3312a60,got,sizeof(got))|| compat_pins::compare(got,p8,sizeof(got)))return false;}
 static constexpr const auto& p9 = ::compat_pins::tokens.k1362;
 {unsigned char got[48]{};if(!read(b+0x1e83dd0,got,sizeof(got))|| compat_pins::compare(got,p9,sizeof(got)))return false;}
 static constexpr const auto& p10 = ::compat_pins::tokens.k1363;
 {unsigned char got[8]{};if(!read(b+0x1bf0030,got,sizeof(got))|| compat_pins::compare(got,p10,sizeof(got)))return false;}
 static constexpr const auto& p11 = ::compat_pins::tokens.k1364;
 {unsigned char got[88]{};if(!read(b+0x28b5cb5,got,sizeof(got))|| compat_pins::compare(got,p11,sizeof(got)))return false;}
 static constexpr const auto& p12 = ::compat_pins::tokens.k1365;
 {unsigned char got[52]{};if(!read(b+0x28b5d0b,got,sizeof(got))|| compat_pins::compare(got,p12,sizeof(got)))return false;}
 static constexpr const auto& p13 = ::compat_pins::tokens.k1366;
 {unsigned char got[24]{};if(!read(b+0x28b5f9b,got,sizeof(got))|| compat_pins::compare(got,p13,sizeof(got)))return false;}
 static constexpr const auto& p14 = ::compat_pins::tokens.k1367;
 {unsigned char got[100]{};if(!read(b+0x456f0f0,got,sizeof(got))|| compat_pins::compare(got,p14,sizeof(got)))return false;}
 return true;
}
