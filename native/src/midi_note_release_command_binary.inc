static bool midiNoteReleaseCommandBinary(const unsigned char*host){if(!midiEventChannelBinary(host)||!midiNoteTimeBinary(host))return false;
{static constexpr const auto& b = ::compat_pins::tokens.k450;if(!readableNative(host+0x1a30ae0,sizeof(b))|| compat_pins::compare(host+0x1a30ae0,b,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k451;if(!readableNative(host+0x1b75bb0,sizeof(b))|| compat_pins::compare(host+0x1b75bb0,b,sizeof(b)))return false;}
// Same complete206-byte enqueue pin as current cc_curve_command_binary / normal-left-native-pins.
// Current15.0.30 PE retains RVA3183740; the old release-local copy encoded obsolete
// allocator/callee offsets and0x50 aggregate storage, while the actual shared queue uses0x58.
{static constexpr const auto& b = ::compat_pins::tokens.k157;if(!readableNative(host+0x3183740,sizeof(b))|| compat_pins::compare(host+0x3183740,b,sizeof(b)))return false;}
void*p=nullptr;return nativePointerAt((void*)(host+0x5ed5ff8),25*8,&p)&&p==host+0x1b75bb0;}
