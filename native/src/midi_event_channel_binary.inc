// Exact PE guards for ordinary stored MIDI1 Note/CC channel.
static bool midiEventChannelBinaryUncached(const unsigned char*host);
// Build 48: memoised for the current read stretch (was re-checked per event, per snapshot).
static bool midiEventChannelBinary(const unsigned char*host){static NativePinMemo memo;return memo.get(host,[&]{return midiEventChannelBinaryUncached(host);});}
static bool midiEventChannelBinaryUncached(const unsigned char*host){
 if(!midiEventValueBinary(host))return false;
 {static constexpr const auto& bytes = ::compat_pins::tokens.k427;if(!readableNative(host+0x1bb19f0,sizeof(bytes))|| compat_pins::compare(host+0x1bb19f0,bytes,sizeof(bytes)))return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k428;if(!readableNative(host+0x1b75970,sizeof(bytes))|| compat_pins::compare(host+0x1b75970,bytes,sizeof(bytes)))return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k429;if(!readableNative(host+0x1bb40e0,sizeof(bytes))|| compat_pins::compare(host+0x1bb40e0,bytes,sizeof(bytes)))return false;}
 {const unsigned char bytes[]={15,182,65,32,195};if(!readableNative(host+0x1baea90,sizeof(bytes))|| compat_pins::compare(host+0x1baea90,bytes,sizeof(bytes)))return false;}
 {const unsigned char bytes[]={131,250,15,119,3,136,81,96,195};if(!readableNative(host+0x1baeaa0,sizeof(bytes))|| compat_pins::compare(host+0x1baeaa0,bytes,sizeof(bytes)))return false;}
 {const unsigned char bytes[]={51,192,195};if(!readableNative(host+0x1bb2280,sizeof(bytes))|| compat_pins::compare(host+0x1bb2280,bytes,sizeof(bytes)))return false;}
 void*p=nullptr;for(size_t vt:{size_t(0x5f3bdd0),size_t(0x5f3d550)}){if(!nativePointerAt((void*)(host+vt),4*8,&p)||p!=host+0x1baea90||!nativePointerAt((void*)(host+vt),5*8,&p)||p!=host+0x1bb19f0)return false;}
 if(!nativePointerAt((void*)(host+0x5f3bdd0),10*8,&p)||p!=host+0x1bb40e0||!nativePointerAt((void*)(host+0x5f3d550),10*8,&p)||p!=host+0x1bb2280)return false;
 if(!nativePointerAt((void*)(host+0x5ee25f0),25*8,&p)||p!=host+0x1b75970)return false;return true;
}
