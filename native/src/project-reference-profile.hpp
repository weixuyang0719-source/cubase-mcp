#pragma once
#include <cstdint>
#include <cstring>
namespace project_reference_profile {
constexpr uintptr_t managerVT=0x61e6a60,managerAdd=0x322a1c0,managerRelease=0x322a9a0,rootVT=0x61d9160,rootQuery=0x31cd924,rootAdd=0x31ca804,rootRelease=0x31cd974;
template<class Read>bool binary(Read read,uintptr_t base){
{static constexpr const auto& bytes = ::compat_pins::tokens.k541;unsigned char got[sizeof(bytes)]{};if(!read(base+0x322a1c0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k542;unsigned char got[sizeof(bytes)]{};if(!read(base+0x322a9a0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k1116;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31cd924,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k543;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31ca804,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k543;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31cd974,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k1117;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31ca7f0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k1118;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31cd960,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
return true;}
}
