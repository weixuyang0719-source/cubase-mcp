#pragma once
static bool tempoProviderCurveTypeBinary(const unsigned char*h){
static constexpr const auto& p0 = ::compat_pins::tokens.k1275;
if(!readableNative(h+0x31dc090,sizeof(p0))|| compat_pins::compare(h+0x31dc090,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k1276;
if(!readableNative(h+0x31e3ce0,sizeof(p1))|| compat_pins::compare(h+0x31e3ce0,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k1277;
if(!readableNative(h+0x31df660,sizeof(p2))|| compat_pins::compare(h+0x31df660,p2,sizeof(p2)))return false;
return true;}
