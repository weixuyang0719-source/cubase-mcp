#pragma once
namespace piano_inspector_pins {
template<class Read> bool profile(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k326;
unsigned char a0[sizeof(p0)]{};if(!read(b+0x1a560d0,a0,sizeof(a0))|| compat_pins::compare(a0,p0,sizeof(a0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k327;
unsigned char a1[sizeof(p1)]{};if(!read(b+0x1a5b590,a1,sizeof(a1))|| compat_pins::compare(a1,p1,sizeof(a1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k328;
unsigned char a2[sizeof(p2)]{};if(!read(b+0x1a67380,a2,sizeof(a2))|| compat_pins::compare(a2,p2,sizeof(a2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k329;
unsigned char a3[sizeof(p3)]{};if(!read(b+0x1a675b0,a3,sizeof(a3))|| compat_pins::compare(a3,p3,sizeof(a3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k330;
unsigned char a4[sizeof(p4)]{};if(!read(b+0x1a9c8f0,a4,sizeof(a4))|| compat_pins::compare(a4,p4,sizeof(a4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k331;
unsigned char a5[sizeof(p5)]{};if(!read(b+0x1a67730,a5,sizeof(a5))|| compat_pins::compare(a5,p5,sizeof(a5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k332;
unsigned char a6[sizeof(p6)]{};if(!read(b+0x1a9c940,a6,sizeof(a6))|| compat_pins::compare(a6,p6,sizeof(a6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k333;
unsigned char a7[sizeof(p7)]{};if(!read(b+0x1a9d4d0,a7,sizeof(a7))|| compat_pins::compare(a7,p7,sizeof(a7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k334;
unsigned char a8[sizeof(p8)]{};if(!read(b+0x1a9d520,a8,sizeof(a8))|| compat_pins::compare(a8,p8,sizeof(a8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k335;
unsigned char a9[sizeof(p9)]{};if(!read(b+0x1a9d530,a9,sizeof(a9))|| compat_pins::compare(a9,p9,sizeof(a9)))return false;
static constexpr const auto& p10 = ::compat_pins::tokens.k336;
unsigned char a10[sizeof(p10)]{};if(!read(b+0x455bb30,a10,sizeof(a10))|| compat_pins::compare(a10,p10,sizeof(a10)))return false;
static constexpr const auto& p11 = ::compat_pins::tokens.k337;
unsigned char a11[sizeof(p11)]{};if(!read(b+0x455bb80,a11,sizeof(a11))|| compat_pins::compare(a11,p11,sizeof(a11)))return false;
static constexpr const auto& p12 = ::compat_pins::tokens.k338;
unsigned char a12[sizeof(p12)]{};if(!read(b+0x455bb90,a12,sizeof(a12))|| compat_pins::compare(a12,p12,sizeof(a12)))return false;
static constexpr const auto& p13 = ::compat_pins::tokens.k339;
unsigned char a13[sizeof(p13)]{};if(!read(b+0x4559080,a13,sizeof(a13))|| compat_pins::compare(a13,p13,sizeof(a13)))return false;
static constexpr const auto& p14 = ::compat_pins::tokens.k340;
unsigned char a14[sizeof(p14)]{};if(!read(b+0x4559090,a14,sizeof(a14))|| compat_pins::compare(a14,p14,sizeof(a14)))return false;
static constexpr const auto& p15 = ::compat_pins::tokens.k341;
unsigned char a15[sizeof(p15)]{};if(!read(b+0x45590a0,a15,sizeof(a15))|| compat_pins::compare(a15,p15,sizeof(a15)))return false;
static constexpr const auto& binding0 = ::compat_pins::tokens.k342;
unsigned char actualBinding0[sizeof(binding0)]{};if(!read(b+0x1a577f0,actualBinding0,sizeof(actualBinding0))|| compat_pins::compare(actualBinding0,binding0,sizeof(binding0)))return false;
static constexpr const auto& binding1 = ::compat_pins::tokens.k343;
unsigned char actualBinding1[sizeof(binding1)]{};if(!read(b+0x1a57810,actualBinding1,sizeof(actualBinding1))|| compat_pins::compare(actualBinding1,binding1,sizeof(binding1)))return false;
static constexpr const auto& binding2 = ::compat_pins::tokens.k344;
unsigned char actualBinding2[sizeof(binding2)]{};if(!read(b+0x1aef281,actualBinding2,sizeof(actualBinding2))|| compat_pins::compare(actualBinding2,binding2,sizeof(binding2)))return false;
static constexpr const auto& scaleEnum0 = ::compat_pins::tokens.k345;
unsigned char actualScaleEnum0[sizeof(scaleEnum0)]{};if(!read(b+0x1aa1430,actualScaleEnum0,sizeof(actualScaleEnum0))|| compat_pins::compare(actualScaleEnum0,scaleEnum0,sizeof(actualScaleEnum0)))return false;
static constexpr const auto& scaleEnum1 = ::compat_pins::tokens.k346;
unsigned char actualScaleEnum1[sizeof(scaleEnum1)]{};if(!read(b+0x4499980,actualScaleEnum1,sizeof(actualScaleEnum1))|| compat_pins::compare(actualScaleEnum1,scaleEnum1,sizeof(actualScaleEnum1)))return false;
static constexpr const auto& scaleEnum2 = ::compat_pins::tokens.k347;
unsigned char actualScaleEnum2[sizeof(scaleEnum2)]{};if(!read(b+0x449d0c0,actualScaleEnum2,sizeof(actualScaleEnum2))|| compat_pins::compare(actualScaleEnum2,scaleEnum2,sizeof(actualScaleEnum2)))return false;
static constexpr const auto& scaleEnum3 = ::compat_pins::tokens.k348;
unsigned char actualScaleEnum3[sizeof(scaleEnum3)]{};if(!read(b+0x1a9c405,actualScaleEnum3,sizeof(actualScaleEnum3))|| compat_pins::compare(actualScaleEnum3,scaleEnum3,sizeof(actualScaleEnum3)))return false;
static constexpr const auto& scaleEnum4 = ::compat_pins::tokens.k349;
unsigned char actualScaleEnum4[sizeof(scaleEnum4)]{};if(!read(b+0x1a9c5ba,actualScaleEnum4,sizeof(actualScaleEnum4))|| compat_pins::compare(actualScaleEnum4,scaleEnum4,sizeof(actualScaleEnum4)))return false;
static constexpr const auto& scaleEnum5 = ::compat_pins::tokens.k350;
unsigned char actualScaleEnum5[sizeof(scaleEnum5)]{};if(!read(b+0x1a9c5fc,actualScaleEnum5,sizeof(actualScaleEnum5))|| compat_pins::compare(actualScaleEnum5,scaleEnum5,sizeof(actualScaleEnum5)))return false;
return true;}
}
