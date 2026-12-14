#pragma once
#include "semantic-owner-class.hpp"
namespace plugin_manager_binding {
template<class Read>bool profile(uintptr_t b,Read read){
{static constexpr const auto& e = ::compat_pins::tokens.k1012;unsigned char got[sizeof(e)];if(!read(b+0x28a26b1,got,sizeof(got))|| compat_pins::compare(got,e,sizeof(e)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k1013;unsigned char got[sizeof(e)];if(!read(b+0x28a0250,got,sizeof(got))|| compat_pins::compare(got,e,sizeof(e)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k1014;unsigned char got[sizeof(e)];if(!read(b+0x46cd528,got,sizeof(got))|| compat_pins::compare(got,e,sizeof(e)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k1015;unsigned char got[sizeof(e)];if(!read(b+0x28a2ece,got,sizeof(got))|| compat_pins::compare(got,e,sizeof(e)))return false;}
return true;}
template<class Read>bool owner(uintptr_t b,uintptr_t size,uintptr_t primary,Read read){if(!profile(b,read))return false;auto name=semantic_owner_class::read(b,size,primary,read);return name.known&&name.vtable==b+0x60e51b8&&!strcmp(name.ascii,"PluginManagerUIController");}
}
