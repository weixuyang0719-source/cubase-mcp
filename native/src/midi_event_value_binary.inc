static bool midiEventValueBinary(const unsigned char* host){
static constexpr const auto& b0 = ::compat_pins::tokens.k435;
if(!readableNative(host+0x1babc80,sizeof(b0))|| compat_pins::compare(host+0x1babc80,b0,sizeof(b0)))return false;
static constexpr const auto& b1 = ::compat_pins::tokens.k436;
if(!readableNative(host+0x1bbec90,sizeof(b1))|| compat_pins::compare(host+0x1bbec90,b1,sizeof(b1)))return false;
static constexpr const auto& b2 = ::compat_pins::tokens.k437;
if(!readableNative(host+0x1bb1b80,sizeof(b2))|| compat_pins::compare(host+0x1bb1b80,b2,sizeof(b2)))return false;
static constexpr const auto& b3 = ::compat_pins::tokens.k438;
if(!readableNative(host+0x1bb1d10,sizeof(b3))|| compat_pins::compare(host+0x1bb1d10,b3,sizeof(b3)))return false;
static constexpr const auto& b4 = ::compat_pins::tokens.k439;
if(!readableNative(host+0x197a7c0,sizeof(b4))|| compat_pins::compare(host+0x197a7c0,b4,sizeof(b4)))return false;
static constexpr const auto& b5 = ::compat_pins::tokens.k440;
if(!readableNative(host+0x1babdb4,sizeof(b5))|| compat_pins::compare(host+0x1babdb4,b5,sizeof(b5)))return false;
static constexpr const auto& b6 = ::compat_pins::tokens.k441;
if(!readableNative(host+0x1bbed98,sizeof(b6))|| compat_pins::compare(host+0x1bbed98,b6,sizeof(b6)))return false;
static constexpr const auto& b7 = ::compat_pins::tokens.k442;
if(!readableNative(host+0x1bb2850,sizeof(b7))|| compat_pins::compare(host+0x1bb2850,b7,sizeof(b7)))return false;
static constexpr const auto& b8 = ::compat_pins::tokens.k443;
if(!readableNative(host+0x1bb4f70,sizeof(b8))|| compat_pins::compare(host+0x1bb4f70,b8,sizeof(b8)))return false;
static constexpr const auto& b9 = ::compat_pins::tokens.k444;
if(!readableNative(host+0x431bcf0,sizeof(b9))|| compat_pins::compare(host+0x431bcf0,b9,sizeof(b9)))return false;
static constexpr const auto& b10 = ::compat_pins::tokens.k445;
if(!readableNative(host+0x75f8ba0,sizeof(b10))|| compat_pins::compare(host+0x75f8ba0,b10,sizeof(b10)))return false;
static constexpr const auto& b11 = ::compat_pins::tokens.k446;
if(!readableNative(host+0x5ee5bf0,sizeof(b11))|| compat_pins::compare(host+0x5ee5bf0,b11,sizeof(b11)))return false;
static constexpr const auto& b12 = ::compat_pins::tokens.k447;
if(!readableNative(host+0x5ec8dc0,sizeof(b12))|| compat_pins::compare(host+0x5ec8dc0,b12,sizeof(b12)))return false;
static constexpr const auto& inverse0 = ::compat_pins::tokens.k448;
if(!readableNative(host+0x5f28538,8)|| compat_pins::compare(host+0x5f28538,inverse0,8))return false;
// 15.0.30: native inverse 0x431bcf0, MULSD at 0x431bd1e, RIP+0x21eeeba -> 0x650abe0 (1/126).
// This is a native conversion dependency, not a relocated vtable/data block.
static constexpr const auto& inverse1 = ::compat_pins::tokens.k449;
if(!readableNative(host+0x650abe0,8)|| compat_pins::compare(host+0x650abe0,inverse1,8))return false;
static constexpr const auto& inverse2 = ::compat_pins::tokens.k11;
if(!readableNative(host+0x5eccf38,8)|| compat_pins::compare(host+0x5eccf38,inverse2,8))return false;
return true;
}