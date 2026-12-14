#pragma once
static bool existingDeleteBinary(const unsigned char*h){if(!h)return false;
{static constexpr const auto& b = ::compat_pins::tokens.k1152;if(!readableNative(h+0x3183bf0,sizeof(b))|| compat_pins::compare(h+0x3183bf0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1153;if(!readableNative(h+0x3183d36,sizeof(b))|| compat_pins::compare(h+0x3183d36,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1154;if(!readableNative(h+0x3183d6d,sizeof(b))|| compat_pins::compare(h+0x3183d6d,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1155;if(!readableNative(h+0x316ec18,sizeof(b))|| compat_pins::compare(h+0x316ec18,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1156;if(!readableNative(h+0x3995bce,sizeof(b))|| compat_pins::compare(h+0x3995bce,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1157;if(!readableNative(h+0x3995c5b,sizeof(b))|| compat_pins::compare(h+0x3995c5b,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1158;if(!readableNative(h+0x3995c8d,sizeof(b))|| compat_pins::compare(h+0x3995c8d,b,sizeof(b)))return false;}
return true;}