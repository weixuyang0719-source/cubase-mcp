#pragma once
#include <cstdint>
#include <cstring>
namespace plugin_manager_scan {
template<class Read>bool actionProfile(uintptr_t b,Read read){
 {static constexpr const auto& expected = ::compat_pins::tokens.k1016;unsigned char actual[sizeof(expected)]{};if(!read(b+0x28a2afc,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k991;unsigned char actual[sizeof(expected)]{};if(!read(b+0x28a27d9,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1017;unsigned char actual[sizeof(expected)]{};if(!read(b+0x2888090,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1018;unsigned char actual[sizeof(expected)]{};if(!read(b+0x28880a0,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1019;unsigned char actual[sizeof(expected)]{};if(!read(b+0x2887e80,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1020;unsigned char actual[sizeof(expected)]{};if(!read(b+0x288a520,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1021;unsigned char actual[sizeof(expected)]{};if(!read(b+0x28699a5,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1022;unsigned char actual[sizeof(expected)]{};if(!read(b+0x286e360,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k314;unsigned char actual[sizeof(expected)]{};if(!read(b+0x46ce090,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1023;unsigned char actual[sizeof(expected)]{};if(!read(b+0x44fae30,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1024;unsigned char actual[sizeof(expected)]{};if(!read(b+0x44faed0,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1025;unsigned char actual[sizeof(expected)]{};if(!read(b+0x44fac60,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
return true;}
}
