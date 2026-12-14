#pragma once
// Same original Curve QI and retaining store getters/setters across concrete families.
static bool midiFamilyCurveBinary(const unsigned char*h){if(!h)return false;
static constexpr const auto& b0 = ::compat_pins::tokens.k206;if(!readableNative(h+0x1bbef10,sizeof(b0))|| compat_pins::compare(h+0x1bbef10,b0,sizeof(b0)))return false;
static constexpr const auto& b1 = ::compat_pins::tokens.k207;if(!readableNative(h+0x1bbeb60,sizeof(b1))|| compat_pins::compare(h+0x1bbeb60,b1,sizeof(b1)))return false;
static constexpr const auto& b2 = ::compat_pins::tokens.k208;if(!readableNative(h+0x1bbede0,sizeof(b2))|| compat_pins::compare(h+0x1bbede0,b2,sizeof(b2)))return false;
static constexpr const auto& b3 = ::compat_pins::tokens.k209;if(!readableNative(h+0x315c880,sizeof(b3))|| compat_pins::compare(h+0x315c880,b3,sizeof(b3)))return false;
static constexpr const auto& b4 = ::compat_pins::tokens.k210;if(!readableNative(h+0x315c8c0,sizeof(b4))|| compat_pins::compare(h+0x315c8c0,b4,sizeof(b4)))return false;
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3d5e0),24,&f)||f!=h+0x315c880)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3d5e0),32,&f)||f!=h+0x315c8c0)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3dba0),24,&f)||f!=h+0x315c880)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3dba0),32,&f)||f!=h+0x315c8c0)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3ca60),24,&f)||f!=h+0x315c880)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3ca60),32,&f)||f!=h+0x315c8c0)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3c4a0),24,&f)||f!=h+0x315c880)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3c4a0),32,&f)||f!=h+0x315c8c0)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3d020),24,&f)||f!=h+0x315c880)return false;}
{void*f=nullptr;if(!nativePointerAt((void*)(h+0x5f3d020),32,&f)||f!=h+0x315c8c0)return false;}
return true;}
