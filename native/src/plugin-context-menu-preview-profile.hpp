#pragma once
#include <cstring>
namespace plugin_menu_preview {
template<class Read>bool profile(Word base,Read read){
{static constexpr const auto& e = ::compat_pins::tokens.k978;unsigned char a[sizeof(e)];if(!read(base+0x2c36c90,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k979;unsigned char a[sizeof(e)];if(!read(base+0x2c37248,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k980;unsigned char a[sizeof(e)];if(!read(base+0x2c18ac0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k981;unsigned char a[sizeof(e)];if(!read(base+0x4741820,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k982;unsigned char a[sizeof(e)];if(!read(base+0x2c29fd0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k983;unsigned char a[sizeof(e)];if(!read(base+0x4862ef0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k984;unsigned char a[sizeof(e)];if(!read(base+0x44fb7b0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k985;unsigned char a[sizeof(e)];if(!read(base+0x44fb7e0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k986;unsigned char a[sizeof(e)];if(!read(base+0x2c081b0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
return true;}
}