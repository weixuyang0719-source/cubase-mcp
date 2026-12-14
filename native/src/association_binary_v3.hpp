#pragma once
static bool editorAssociationChildRoleBinaryV3(const unsigned char* h){
static constexpr const auto& b0 = ::compat_pins::tokens.k16;
if(!readableNative(h+0x31952f0,sizeof(b0))|| compat_pins::compare(h+0x31952f0,b0,sizeof(b0)))return false;
static constexpr const auto& b1 = ::compat_pins::tokens.k17;
if(!readableNative(h+0x31956d0,sizeof(b1))|| compat_pins::compare(h+0x31956d0,b1,sizeof(b1)))return false;
static constexpr const auto& b2 = ::compat_pins::tokens.k18;
if(!readableNative(h+0x3186360,sizeof(b2))|| compat_pins::compare(h+0x3186360,b2,sizeof(b2)))return false;
static constexpr const auto& b3 = ::compat_pins::tokens.k19;
if(!readableNative(h+0x3185f50,sizeof(b3))|| compat_pins::compare(h+0x3185f50,b3,sizeof(b3)))return false;
static constexpr const auto& memberBytes = ::compat_pins::tokens.k20;
if(!readableNative(h+0x3782630,sizeof(memberBytes))|| compat_pins::compare(h+0x3782630,memberBytes,sizeof(memberBytes)))return false;
static constexpr const auto& getter0 = ::compat_pins::tokens.k21;
if(!readableNative(h+0x1ba84c0,5)|| compat_pins::compare(h+0x1ba84c0,getter0,5))return false;
static constexpr const auto& getter1 = ::compat_pins::tokens.k22;
if(!readableNative(h+0x1f64110,5)|| compat_pins::compare(h+0x1f64110,getter1,5))return false;
static constexpr const auto& getter2 = ::compat_pins::tokens.k23;
if(!readableNative(h+0x1b72c50,5)|| compat_pins::compare(h+0x1b72c50,getter2,5))return false;
return true;}