#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
namespace plugin_selector1530 {
constexpr uintptr_t primaryVT=0x6178a98,parameterVT=0x6178cd8,serviceVT=0x60f9978,uidVT=0x5ec8d30;
struct Pin{uintptr_t rva;const unsigned char*bytes;size_t size;};
static constexpr const auto& p0 = ::compat_pins::tokens.k1026;
static constexpr const auto& p1 = ::compat_pins::tokens.k1027;
static constexpr const auto& p2 = ::compat_pins::tokens.k1028;
static constexpr const auto& p3 = ::compat_pins::tokens.k1029;
static constexpr const auto& p4 = ::compat_pins::tokens.k1030;
static constexpr const auto& p5 = ::compat_pins::tokens.k1031;
static constexpr const auto& p6 = ::compat_pins::tokens.k1032;
static constexpr const auto& p7 = ::compat_pins::tokens.k1033;
static constexpr const auto& p8 = ::compat_pins::tokens.k1034;
static constexpr const auto& p9 = ::compat_pins::tokens.k1035;
static constexpr const auto& p10 = ::compat_pins::tokens.k886;
static constexpr const auto& p11 = ::compat_pins::tokens.k352;
static constexpr const auto& p12 = ::compat_pins::tokens.k949;
static constexpr const auto& p13 = ::compat_pins::tokens.k1036;
static constexpr const auto& p14 = ::compat_pins::tokens.k1037;
static constexpr const auto& p15 = ::compat_pins::tokens.k1038;
static constexpr const auto& p16 = ::compat_pins::tokens.k1039;
static const Pin pins[]={{0x44f7730,p0,sizeof(p0)},{0x16fdc60,p1,sizeof(p1)},{0x2912cf0,p2,sizeof(p2)},{0x2912930,p3,sizeof(p3)},{0x2912ab0,p4,sizeof(p4)},{0x2c39040,p5,sizeof(p5)},{0x2c390d0,p6,sizeof(p6)},{0x455be20,p7,sizeof(p7)},{0x455aa20,p8,sizeof(p8)},{0x455be60,p9,sizeof(p9)},{0x455bb40,p10,sizeof(p10)},{0x4559620,p11,sizeof(p11)},{0x46d3520,p12,sizeof(p12)},{0x45590d0,p13,sizeof(p13)},{0x2c38c90,p14,sizeof(p14)},{0x2c3a460,p15,sizeof(p15)},{0x19ddba8,p16,sizeof(p16)}};
template<class Read>bool binary(Read read,uintptr_t b){unsigned char got[512];for(auto&p:pins)if(p.size>sizeof(got)||!read(b+p.rva,got,p.size)|| compat_pins::compare(got,p.bytes,p.size))return false;return true;}
template<class Read>bool word(Read read,uintptr_t p,uintptr_t&out){return p&&read(p,&out,sizeof(out));}
template<class Read>bool method(Read read,uintptr_t b,uintptr_t vt,int i,uintptr_t expected){uintptr_t f=0;return word(read,vt+i*8,f)&&f==b+expected;}
template<class Read>bool parameter(Read read,uintptr_t b,uintptr_t p){uintptr_t vt=0,primary=0;int32_t minimum=-1,maximum=-1;
 return p>=0x10&&binary(read,b)&&word(read,p,vt)&&vt==b+parameterVT&&word(read,p-0x10,primary)&&primary==b+primaryVT&&
 method(read,b,vt,0,0x19ddba8)&&method(read,b,vt,28,0x455be20)&&method(read,b,vt,29,0x455aa20)&&
 method(read,b,primary,6,0x2c3a460)&&method(read,b,primary,27,0x455bb40)&&method(read,b,primary,33,0x46d3520)&&method(read,b,primary,34,0x455be60)&&method(read,b,primary,44,0x4559620)&&
 read(p-0x10+0x44,&minimum,4)&&minimum==0&&read(p-0x10+0x48,&maximum,4)&&maximum>=0;}
template<class Read>bool service(Read read,uintptr_t b,uintptr_t p){uintptr_t vt=0;return binary(read,b)&&word(read,p,vt)&&vt==b+serviceVT&&method(read,b,vt,0,0x2912f0c)&&method(read,b,vt,1,0x2912e98)&&method(read,b,vt,2,0x2912f28)&&method(read,b,vt,8,0x2912930)&&method(read,b,vt,9,0x2912ab0);}
}
