#pragma once
template<class Read>static bool unifiedTrackFactoryProfile(uintptr_t base,Read read){
{static constexpr const auto& e = ::compat_pins::tokens.k1380;unsigned char a[sizeof(e)];if(!read(base+0x35f6860,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k1381;unsigned char a[sizeof(e)];if(!read(base+0x35f6930,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k1382;unsigned char a[sizeof(e)];if(!read(base+0x35f6ad0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k1383;unsigned char a[sizeof(e)];if(!read(base+0x5ff7bb0,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
{static constexpr const auto& e = ::compat_pins::tokens.k1384;unsigned char a[sizeof(e)];if(!read(base+0x5f7a690,a,sizeof(a))|| compat_pins::compare(a,e,sizeof(a)))return false;}
return true;}
