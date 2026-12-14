#pragma once
namespace audio_history_write_profile {
constexpr uintptr_t historyVT=0x6649e50,historyAdd=0x4a7a558,historyRelease=0x4a7b1f8;
template<class Read>bool historyBinary(Read read,uintptr_t base){
{static constexpr const auto& bytes = ::compat_pins::tokens.k69;unsigned char got[sizeof(bytes)]{};if(!read(base+0x4a7a558,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k69;unsigned char got[sizeof(bytes)]{};if(!read(base+0x4a7b1f8,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k70;unsigned char got[sizeof(bytes)]{};if(!read(base+0x4a7a550,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k71;unsigned char got[sizeof(bytes)]{};if(!read(base+0x4a7b1f0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
return true;}
template<class Read>bool submitBinary(Read read,uintptr_t base){
{static constexpr const auto& bytes = ::compat_pins::tokens.k72;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31838a0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k73;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31838d0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
return true;}
}
