#pragma once
namespace unified_track_color {
inline constexpr uintptr_t readIndexRva = 0x31aab70;
inline constexpr uintptr_t writeIndexRva = 0x31aabe0;
inline constexpr uintptr_t clearOverrideRva = 0x31aab10;

template<class Read>bool binary(uintptr_t image,Read read){
{static constexpr const auto& expected = ::compat_pins::tokens.k1371;unsigned char actual[sizeof(expected)]{};if(!read(image+readIndexRva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1372;unsigned char actual[sizeof(expected)]{};if(!read(image+writeIndexRva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1373;unsigned char actual[sizeof(expected)]{};if(!read(image+clearOverrideRva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1374;unsigned char actual[sizeof(expected)]{};if(!read(image+0x4755650,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1375;unsigned char actual[sizeof(expected)]{};if(!read(image+0x3842700,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1376;unsigned char actual[sizeof(expected)]{};if(!read(image+0x28b4f85,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1377;unsigned char actual[sizeof(expected)]{};if(!read(image+0x75f7fa8,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1378;unsigned char actual[sizeof(expected)]{};if(!read(image+0x75ed6f4,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1379;unsigned char actual[sizeof(expected)]{};if(!read(image+0x5fdddf0,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
return true;}
}
