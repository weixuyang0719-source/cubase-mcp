static bool midiNoteTimeBinary(const unsigned char* host){
static constexpr const auto& b0 = ::compat_pins::tokens.k132;
if(!readableNative(host+0x31a8e30,sizeof(b0))|| compat_pins::compare(host+0x31a8e30,b0,sizeof(b0)))return false;
static constexpr const auto& b1 = ::compat_pins::tokens.k452;
if(!readableNative(host+0x31a90d0,sizeof(b1))|| compat_pins::compare(host+0x31a90d0,b1,sizeof(b1)))return false;
static constexpr const auto& b2 = ::compat_pins::tokens.k72;
if(!readableNative(host+0x31838a0,sizeof(b2))|| compat_pins::compare(host+0x31838a0,b2,sizeof(b2)))return false;
static constexpr const auto& b3 = ::compat_pins::tokens.k453;
if(!readableNative(host+0x3185efc,sizeof(b3))|| compat_pins::compare(host+0x3185efc,b3,sizeof(b3)))return false;
static constexpr const auto& b4 = ::compat_pins::tokens.k454;
if(!readableNative(host+0x3185e50,sizeof(b4))|| compat_pins::compare(host+0x3185e50,b4,sizeof(b4)))return false;
return true;
}