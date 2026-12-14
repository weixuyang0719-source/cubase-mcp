#pragma once
static bool tempoContextProviderBinary(const unsigned char*h){
static constexpr const auto& p0 = ::compat_pins::tokens.k1265;
if(!readableNative(h+0x31952f0,sizeof(p0))|| compat_pins::compare(h+0x31952f0,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k17;
if(!readableNative(h+0x31956d0,sizeof(p1))|| compat_pins::compare(h+0x31956d0,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k1266;
if(!readableNative(h+0x3186360,sizeof(p2))|| compat_pins::compare(h+0x3186360,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k253;
if(!readableNative(h+0x31eb980,sizeof(p3))|| compat_pins::compare(h+0x31eb980,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k1267;
if(!readableNative(h+0x3195e80,sizeof(p4))|| compat_pins::compare(h+0x3195e80,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k1268;
if(!readableNative(h+0x44fbad0,sizeof(p5))|| compat_pins::compare(h+0x44fbad0,p5,sizeof(p5)))return false;
return true;}