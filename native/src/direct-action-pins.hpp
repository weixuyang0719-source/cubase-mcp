#pragma once
namespace direct_piano_action {
struct Pin{uintptr_t rva;const unsigned char (&bytes)[16];};
static const Pin directPins[]={
{0x4555d10,::compat_pins::tokens.k176},
{0x4555db0,::compat_pins::tokens.k177},
{0x4555e70,::compat_pins::tokens.k178},
{0x48c5d60,::compat_pins::tokens.k179},
{0x4725176,::compat_pins::tokens.k180},
{0x48c5970,::compat_pins::tokens.k181},
{0x47acc00,::compat_pins::tokens.k182},
{0x46ab4b3,::compat_pins::tokens.k183},
{0x49323b0,::compat_pins::tokens.k184},
{0x49325a0,::compat_pins::tokens.k179},
{0x192e430,::compat_pins::tokens.k185},
};
static constexpr uintptr_t actionTextGetter=0x192e430;
template<class Read>bool directProfile(uintptr_t b,Read read){unsigned char got[16];for(auto&p:directPins)if(!read(b+p.rva,got,16)|| compat_pins::compare(got,p.bytes,16))return false;return true;}
}
