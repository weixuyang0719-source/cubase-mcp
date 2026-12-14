#pragma once
// Current installed 15.0.30 PE Audio Track Class registration/callback; no factory invocation.
// SHA256 8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763
template<class Read>static bool unifiedAudioTrackFactoryProfile(uintptr_t base,Read read){
{static constexpr const auto& expected = ::compat_pins::tokens.k1343;unsigned char actual[sizeof(expected)]{};if(!read(base+0x1e85c10,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1344;unsigned char actual[sizeof(expected)]{};if(!read(base+0x1e898d0,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1345;unsigned char actual[sizeof(expected)]{};if(!read(base+0x1e8b3c0,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1346;unsigned char actual[sizeof(expected)]{};if(!read(base+0x5edec50,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1347;unsigned char actual[sizeof(expected)]{};if(!read(base+0x5f42418,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
return true;}
// Fifth round: stock "Marker" Track Class (current installed 15.0.30 PE, same SHA as above).
// 0x2700260 registers type "Marker" (0x5f849e8) under "Track Class" (0x5f42418) through the same
// registry call 0x4571650 as Audio (0x1e85c5d), with factory callback 0x2700060. The callback
// requires an MRoot parent and builds a detached MMarkerTrackEvent (primary vt 0x60a26f0, the class
// p0_marker_inspect/p0_marker_edit already qualify). No factory invocation here.
template<class Read>static bool unifiedMarkerTrackFactoryProfile(uintptr_t base,Read read){
{static constexpr const auto& expected = ::compat_pins::tokens.k1348;unsigned char actual[sizeof(expected)]{};if(!read(base+0x2700260,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1349;unsigned char actual[sizeof(expected)]{};if(!read(base+0x2700060,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1350;unsigned char actual[sizeof(expected)]{};if(!read(base+0x27001b1,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1351;unsigned char actual[sizeof(expected)]{};if(!read(base+0x5f849e8,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1352;unsigned char actual[sizeof(expected)]{};if(!read(base+0x5ed9550,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1347;unsigned char actual[sizeof(expected)]{};if(!read(base+0x5f42418,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
return true;}
