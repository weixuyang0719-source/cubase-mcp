#pragma once
namespace piano_snap_type_pins {
template<class Read> bool profile(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k956;unsigned char q0[sizeof(p0)]{};if(!read(b+0x37850b4,q0,sizeof(q0))|| compat_pins::compare(p0,q0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k957;unsigned char q1[sizeof(p1)]{};if(!read(b+0x37c0ad0,q1,sizeof(q1))|| compat_pins::compare(p1,q1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k22;unsigned char q2[sizeof(p2)]{};if(!read(b+0x19fecd0,q2,sizeof(q2))|| compat_pins::compare(p2,q2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k954;unsigned char q3[sizeof(p3)]{};if(!read(b+0x37c0b30,q3,sizeof(q3))|| compat_pins::compare(p3,q3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k958;unsigned char q4[sizeof(p4)]{};if(!read(b+0x2912f40,q4,sizeof(q4))|| compat_pins::compare(p4,q4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k959;unsigned char q5[sizeof(p5)]{};if(!read(b+0x2914020,q5,sizeof(q5))|| compat_pins::compare(p5,q5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k960;unsigned char q6[sizeof(p6)]{};if(!read(b+0x2913560,q6,sizeof(q6))|| compat_pins::compare(p6,q6,sizeof(p6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k961;unsigned char q7[sizeof(p7)]{};if(!read(b+0x29135cc,q7,sizeof(q7))|| compat_pins::compare(p7,q7,sizeof(p7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k962;unsigned char q8[sizeof(p8)]{};if(!read(b+0x37c176b,q8,sizeof(q8))|| compat_pins::compare(p8,q8,sizeof(p8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k963;unsigned char q9[sizeof(p9)]{};if(!read(b+0x1ab0049,q9,sizeof(q9))|| compat_pins::compare(p9,q9,sizeof(p9)))return false;
static constexpr const auto& p10 = ::compat_pins::tokens.k964;unsigned char q10[sizeof(p10)]{};if(!read(b+0x37bdef9,q10,sizeof(q10))|| compat_pins::compare(p10,q10,sizeof(p10)))return false;
static constexpr const auto& p11 = ::compat_pins::tokens.k948;unsigned char q11[sizeof(p11)]{};if(!read(b+0x46d2b80,q11,sizeof(q11))|| compat_pins::compare(p11,q11,sizeof(p11)))return false;
static constexpr const auto& p12 = ::compat_pins::tokens.k949;unsigned char q12[sizeof(p12)]{};if(!read(b+0x46d3520,q12,sizeof(q12))|| compat_pins::compare(p12,q12,sizeof(p12)))return false;
static constexpr const auto& p13 = ::compat_pins::tokens.k870;unsigned char q13[sizeof(p13)]{};if(!read(b+0x45595f0,q13,sizeof(q13))|| compat_pins::compare(p13,q13,sizeof(p13)))return false;
static constexpr const auto& p14 = ::compat_pins::tokens.k950;unsigned char q14[sizeof(p14)]{};if(!read(b+0x455bb40,q14,sizeof(q14))|| compat_pins::compare(p14,q14,sizeof(p14)))return false;
static constexpr const auto& p15 = ::compat_pins::tokens.k965;unsigned char q15[sizeof(p15)]{};if(!read(b+0x4559040,q15,sizeof(q15))|| compat_pins::compare(p15,q15,sizeof(p15)))return false;
static constexpr const auto& p16 = ::compat_pins::tokens.k966;unsigned char q16[sizeof(p16)]{};if(!read(b+0x16fe420,q16,sizeof(q16))|| compat_pins::compare(p16,q16,sizeof(p16)))return false;
return true;}
}
