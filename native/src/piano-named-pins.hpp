#pragma once
namespace piano_named {
struct Pin{uintptr_t rva;const unsigned char (&bytes)[24];};
static const Pin pins[]={
{0x1af1ed0,::compat_pins::tokens.k924},
{0x1a54060,::compat_pins::tokens.k925},
{0x3784d90,::compat_pins::tokens.k926},
{0x45595f0,::compat_pins::tokens.k927},
{0x455bb40,::compat_pins::tokens.k928},
{0x4559040,::compat_pins::tokens.k929},
{0x198ef68,::compat_pins::tokens.k930},
{0x3790bf8,::compat_pins::tokens.k931},
};
template<class Read>bool profile(uintptr_t b,Read read){unsigned char bytes[24];for(auto&p:pins)if(!read(b+p.rva,bytes,24)|| compat_pins::compare(bytes,p.bytes,24))return false;return true;}
}
