#pragma once
static bool mixdownProjectedBinary(uintptr_t b){
{static constexpr const auto& p = ::compat_pins::tokens.k56;unsigned char got[sizeof(p)]{};if(!nativeWindowContextRead(b+0x34349b0,got,sizeof(got))|| compat_pins::compare(got,p,sizeof(p)))return false;}
{static constexpr const auto& p = ::compat_pins::tokens.k459;unsigned char got[sizeof(p)]{};if(!nativeWindowContextRead(b+0x3435400,got,sizeof(got))|| compat_pins::compare(got,p,sizeof(p)))return false;}
return true;}
