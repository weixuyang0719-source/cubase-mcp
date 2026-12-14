#pragma once
static bool editorActiveContextBinary(const unsigned char*h){if(!h)return false;
{static constexpr const auto& b = ::compat_pins::tokens.k186;if(!readableNative(h+0x3788980,sizeof(b))|| compat_pins::compare(h+0x3788980,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k187;if(!readableNative(h+0x3788b20,sizeof(b))|| compat_pins::compare(h+0x3788b20,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k188;if(!readableNative(h+0x3789c43,sizeof(b))|| compat_pins::compare(h+0x3789c43,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k189;if(!readableNative(h+0x378ab60,sizeof(b))|| compat_pins::compare(h+0x378ab60,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k190;if(!readableNative(h+0x4693c40,sizeof(b))|| compat_pins::compare(h+0x4693c40,b,sizeof(b)))return false;}
return true;}