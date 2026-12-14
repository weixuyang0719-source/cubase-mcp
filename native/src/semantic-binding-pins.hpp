#pragma once
namespace semantic_binding {
struct Pin {uintptr_t rva;const unsigned char (&bytes)[16];};
static const Pin pins[]={
{0x46cd910,::compat_pins::tokens.k1189},
{0x46cd970,::compat_pins::tokens.k1190},
{0x46cdca0,::compat_pins::tokens.k1191},
{0x46cf930,::compat_pins::tokens.k1192},
{0x46ce010,::compat_pins::tokens.k1193},
{0x46ce090,::compat_pins::tokens.k1194},
{0x4559040,::compat_pins::tokens.k1195},
{0x4559080,::compat_pins::tokens.k1196},
{0x455bb30,::compat_pins::tokens.k1197},
{0x455c4a0,::compat_pins::tokens.k1198},
{0x192e480,::compat_pins::tokens.k185},
{0x1fb04af,::compat_pins::tokens.k1199},
{0x4818461,::compat_pins::tokens.k1200},
{0x1a5b81d,::compat_pins::tokens.k1201},
{0x23a4b05,::compat_pins::tokens.k1202},
{0x23a4b0f,::compat_pins::tokens.k1203},
{0x23a4b34,::compat_pins::tokens.k1204},
{0x23acb10,::compat_pins::tokens.k1205},
{0x23a9f24,::compat_pins::tokens.k1206},
};
template<class Read>bool profile(uintptr_t b,Read read){unsigned char bytes[16];for(auto&p:pins)if(!read(b+p.rva,bytes,16)|| compat_pins::compare(bytes,p.bytes,16))return false;return true;}
}
