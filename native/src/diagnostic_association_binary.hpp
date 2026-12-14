#pragma once
static bool diagnosticEditorAssociationChildRoleBinary(const unsigned char* h){
static constexpr const auto& b0 = ::compat_pins::tokens.k16;
if(!readableNative(h+0x31952f0,sizeof(b0))|| compat_pins::compare(h+0x31952f0,b0,sizeof(b0)))return false;
static constexpr const auto& b1 = ::compat_pins::tokens.k17;
if(!readableNative(h+0x31956d0,sizeof(b1))|| compat_pins::compare(h+0x31956d0,b1,sizeof(b1)))return false;
static constexpr const auto& b2 = ::compat_pins::tokens.k18;
if(!readableNative(h+0x3186360,sizeof(b2))|| compat_pins::compare(h+0x3186360,b2,sizeof(b2)))return false;
static constexpr const auto& b3 = ::compat_pins::tokens.k19;
if(!readableNative(h+0x3185f50,sizeof(b3))|| compat_pins::compare(h+0x3185f50,b3,sizeof(b3)))return false;
return true;}