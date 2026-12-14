#pragma once
// Actual 15.0.30.287 command ABI; shared by planner and submission.
namespace audio_trim_command {
constexpr uintptr_t leftCtor=0x3172a00;
constexpr uintptr_t leftDtor=0x3172bd0;
constexpr uintptr_t rightCtor=0x3172c90;
constexpr uintptr_t rightDtor=0x3172e70;
constexpr uintptr_t leftVT=0x61d2260,rightVT=0x61d23b0;
template<class Read>bool binary(Read read,uintptr_t base){
{static constexpr const auto& bytes = ::compat_pins::tokens.k95;unsigned char got[sizeof(bytes)]{};if(!read(base+leftCtor,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k96;unsigned char got[sizeof(bytes)]{};if(!read(base+leftDtor,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k53;unsigned char got[sizeof(bytes)]{};if(!read(base+rightCtor,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k54;unsigned char got[sizeof(bytes)]{};if(!read(base+rightDtor,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
return true;}
}
