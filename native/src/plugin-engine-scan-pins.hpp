#pragma once
#include <cstdint>
#include <cstring>
namespace plugin_engine_scan {
template<class Read>bool profile(uintptr_t b,Read read){
 // Full 15.0.30 registry getter; old 15.0.6 RVA 0x2855520 is no longer an entry.
 {static constexpr const auto& e = ::compat_pins::tokens.k987;unsigned char a[sizeof(e)]{};if(!read(b+0x288c6a0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}

 {static constexpr const auto& e = ::compat_pins::tokens.k988;unsigned char a[sizeof(e)]{};if(!read(b+0x28873e0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k989;unsigned char a[sizeof(e)]{};if(!read(b+0x28874f0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k990;unsigned char a[sizeof(e)]{};if(!read(b+0x28a2af8,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k991;unsigned char a[sizeof(e)]{};if(!read(b+0x28a27d9,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k992;unsigned char a[sizeof(e)]{};if(!read(b+0x28a0270,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k993;unsigned char a[sizeof(e)]{};if(!read(b+0x2c3eb30,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k994;unsigned char a[sizeof(e)]{};if(!read(b+0x2887a10,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k995;unsigned char a[sizeof(e)]{};if(!read(b+0x28a26dc,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k996;unsigned char a[sizeof(e)]{};if(!read(b+0x60e5360,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k997;unsigned char a[sizeof(e)]{};if(!read(b+0x28873e0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k998;unsigned char a[sizeof(e)]{};if(!read(b+0x28874f0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k999;unsigned char a[sizeof(e)]{};if(!read(b+0x2888030,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(e)))return false;}
return plugin_manager_scan::actionProfile(b,read);}
}
