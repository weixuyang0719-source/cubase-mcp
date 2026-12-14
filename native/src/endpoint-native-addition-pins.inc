#pragma once
static bool endpointAdditionBinary(const unsigned char*h){
 {static constexpr const auto& b = ::compat_pins::tokens.k201;if(!readableNative(h+0x31882c0,sizeof(b))|| compat_pins::compare(h+0x31882c0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k31;if(!readableNative(h+0x3187b50,sizeof(b))|| compat_pins::compare(h+0x3187b50,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k74;if(!readableNative(h+0x3188950,sizeof(b))|| compat_pins::compare(h+0x3188950,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k30;if(!readableNative(h+0x3187670,sizeof(b))|| compat_pins::compare(h+0x3187670,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k202;if(!readableNative(h+0x1baea10,sizeof(b))|| compat_pins::compare(h+0x1baea10,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k203;if(!readableNative(h+0x1bb29d0,sizeof(b))|| compat_pins::compare(h+0x1bb29d0,b,sizeof(b)))return false;}
 return true;
}
