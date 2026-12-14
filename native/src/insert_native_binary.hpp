#pragma once
static bool existingPartInsertNativeBinary(const unsigned char*host){
static constexpr const auto& b0 = ::compat_pins::tokens.k133;
if(!readableNative(host+0x31839b0,sizeof(b0))|| compat_pins::compare(host+0x31839b0,b0,sizeof(b0)))return false;
static constexpr const auto& b1 = ::compat_pins::tokens.k73;
if(!readableNative(host+0x31838d0,sizeof(b1))|| compat_pins::compare(host+0x31838d0,b1,sizeof(b1)))return false;
static constexpr const auto& b2 = ::compat_pins::tokens.k318;
if(!readableNative(host+0x316e980,sizeof(b2))|| compat_pins::compare(host+0x316e980,b2,sizeof(b2)))return false;
static constexpr const auto& b3 = ::compat_pins::tokens.k319;
if(!readableNative(host+0x4a77820,sizeof(b3))|| compat_pins::compare(host+0x4a77820,b3,sizeof(b3)))return false;
static constexpr const auto& b4 = ::compat_pins::tokens.k320;
if(!readableNative(host+0x4a77940,sizeof(b4))|| compat_pins::compare(host+0x4a77940,b4,sizeof(b4)))return false;
static constexpr const auto& b5 = ::compat_pins::tokens.k321;
if(!readableNative(host+0x4a77a50,sizeof(b5))|| compat_pins::compare(host+0x4a77a50,b5,sizeof(b5)))return false;
static constexpr const auto& b6 = ::compat_pins::tokens.k322;
if(!readableNative(host+0x4a77a70,sizeof(b6))|| compat_pins::compare(host+0x4a77a70,b6,sizeof(b6)))return false;
static constexpr const auto& b7 = ::compat_pins::tokens.k323;
if(!readableNative(host+0x39c19a0,sizeof(b7))|| compat_pins::compare(host+0x39c19a0,b7,sizeof(b7)))return false;
static constexpr const auto& b8 = ::compat_pins::tokens.k324;
if(!readableNative(host+0x4a7a550,sizeof(b8))|| compat_pins::compare(host+0x4a7a550,b8,sizeof(b8)))return false;
static constexpr const auto& b9 = ::compat_pins::tokens.k325;
if(!readableNative(host+0x4a7b1f0,sizeof(b9))|| compat_pins::compare(host+0x4a7b1f0,b9,sizeof(b9)))return false;
return true;}