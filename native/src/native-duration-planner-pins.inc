#pragma once
static bool nativeDurationPlannerBinary(const unsigned char*h){
static constexpr const auto& p0 = ::compat_pins::tokens.k534;
if(!readableNative(h+0x3188a80,sizeof(p0))|| compat_pins::compare(h+0x3188a80,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k535;
if(!readableNative(h+0x3187c10,sizeof(p1))|| compat_pins::compare(h+0x3187c10,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k35;
if(!readableNative(h+0x1bc0420,sizeof(p2))|| compat_pins::compare(h+0x1bc0420,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k33;
if(!readableNative(h+0x31969b0,sizeof(p3))|| compat_pins::compare(h+0x31969b0,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k536;
if(!readableNative(h+0x3186ef0,sizeof(p4))|| compat_pins::compare(h+0x3186ef0,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k537;
if(!readableNative(h+0x1bb0e40,sizeof(p5))|| compat_pins::compare(h+0x1bb0e40,p5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k538;
if(!readableNative(h+0x1580fb0,sizeof(p6))|| compat_pins::compare(h+0x1580fb0,p6,sizeof(p6)))return false;
return true;}