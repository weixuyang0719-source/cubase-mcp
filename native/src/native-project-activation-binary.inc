#pragma once
static bool nativeProjectActivationWriterBinary(uintptr_t image){auto h=(const unsigned char*)image;if(!h)return false;
{static constexpr const auto& b = ::compat_pins::tokens.k539;if(!readableNative(h+0x3227ec0,sizeof(b))|| compat_pins::compare(h+0x3227ec0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k540;if(!readableNative(h+0x28e9de3,sizeof(b))|| compat_pins::compare(h+0x28e9de3,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k541;if(!readableNative(h+0x322a1c0,sizeof(b))|| compat_pins::compare(h+0x322a1c0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k542;if(!readableNative(h+0x322a9a0,sizeof(b))|| compat_pins::compare(h+0x322a9a0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k543;if(!readableNative(h+0x31ca804,sizeof(b))|| compat_pins::compare(h+0x31ca804,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k543;if(!readableNative(h+0x31cd974,sizeof(b))|| compat_pins::compare(h+0x31cd974,b,sizeof(b)))return false;}
{uintptr_t f=0;if(!nativeWindowContextRead(image+0x61e6a68,&f,8)||f!=image+0x322a1c0)return false;}
{uintptr_t f=0;if(!nativeWindowContextRead(image+0x61e6a70,&f,8)||f!=image+0x322a9a0)return false;}
{uintptr_t f=0;if(!nativeWindowContextRead(image+0x61d9168,&f,8)||f!=image+0x31ca804)return false;}
{uintptr_t f=0;if(!nativeWindowContextRead(image+0x61d9170,&f,8)||f!=image+0x31cd974)return false;}
return true;}