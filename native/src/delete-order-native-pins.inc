#pragma once
static bool deleteOrderBinary(const unsigned char*h){if(!h)return false;
{static constexpr const auto& b = ::compat_pins::tokens.k166;if(!readableNative(h+0x45509f0,sizeof(b))|| compat_pins::compare(h+0x45509f0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k167;if(!readableNative(h+0x4550e00,sizeof(b))|| compat_pins::compare(h+0x4550e00,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k168;if(!readableNative(h+0x4550bd0,sizeof(b))|| compat_pins::compare(h+0x4550bd0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k169;if(!readableNative(h+0x4580e70,sizeof(b))|| compat_pins::compare(h+0x4580e70,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k170;if(!readableNative(h+0x4581fc0,sizeof(b))|| compat_pins::compare(h+0x4581fc0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k171;if(!readableNative(h+0x4582000,sizeof(b))|| compat_pins::compare(h+0x4582000,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k172;if(!readableNative(h+0x316ee10,sizeof(b))|| compat_pins::compare(h+0x316ee10,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k173;if(!readableNative(h+0x316f1c0,sizeof(b))|| compat_pins::compare(h+0x316f1c0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k174;if(!readableNative(h+0x3183740,sizeof(b))|| compat_pins::compare(h+0x3183740,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k175;if(!readableNative(h+0x4ccb324,sizeof(b))|| compat_pins::compare(h+0x4ccb324,b,sizeof(b)))return false;}
return true;}