#pragma once
// Independent installed-PE pins, raw exception directory; no host calls.
static bool apxPointNativeBinary(const unsigned char*host){if(!host)return false;
static constexpr const auto& pin2224480 = ::compat_pins::tokens.k129;
if(!readableNative(host+0x222de30,sizeof(pin2224480))|| compat_pins::compare(host+0x222de30,pin2224480,sizeof(pin2224480)))return false;
static constexpr const auto& pin2222410 = ::compat_pins::tokens.k130;
if(!readableNative(host+0x222bdb0,sizeof(pin2222410))|| compat_pins::compare(host+0x222bdb0,pin2222410,sizeof(pin2222410)))return false;
static constexpr const auto& pin2222b20 = ::compat_pins::tokens.k131;
if(!readableNative(host+0x222c4c0,sizeof(pin2222b20))|| compat_pins::compare(host+0x222c4c0,pin2222b20,sizeof(pin2222b20)))return false;
static constexpr const auto& pin315e9a0 = ::compat_pins::tokens.k132;
if(!readableNative(host+0x31a8e30,sizeof(pin315e9a0))|| compat_pins::compare(host+0x31a8e30,pin315e9a0,sizeof(pin315e9a0)))return false;
static constexpr const auto& pin31395f0 = ::compat_pins::tokens.k133;
if(!readableNative(host+0x31839b0,sizeof(pin31395f0))|| compat_pins::compare(host+0x31839b0,pin31395f0,sizeof(pin31395f0)))return false;
static constexpr const auto& pin3139830 = ::compat_pins::tokens.k134;
if(!readableNative(host+0x3183bf0,sizeof(pin3139830))|| compat_pins::compare(host+0x3183bf0,pin3139830,sizeof(pin3139830)))return false;
static constexpr const auto& pin31125b0 = ::compat_pins::tokens.k135;
if(!readableNative(host+0x315c880,sizeof(pin31125b0))|| compat_pins::compare(host+0x315c880,pin31125b0,sizeof(pin31125b0)))return false;
return true;}