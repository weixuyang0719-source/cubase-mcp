#pragma once
// Exact named class-registration factory -> original constructor stores.
// Only native class identity; AudioTrackEvent does not imply an Audio rather than
// Group/FX/VCA UI channel. No IsClass slot, factory construction or payload read.
namespace project_track_type {
struct Class{const char*name,*kind;uintptr_t primaryVT,genericVT,pinRVA;const unsigned char*pin;size_t pinSize;};
static constexpr const auto& p0 = ::compat_pins::tokens.k455;
static constexpr const auto& p1 = ::compat_pins::tokens.k1119;
static constexpr const auto& p2 = ::compat_pins::tokens.k1120;
static constexpr const auto& p3 = ::compat_pins::tokens.k1121;
static constexpr const auto& p4 = ::compat_pins::tokens.k1122;
static constexpr const auto& p5 = ::compat_pins::tokens.k647;
static constexpr const auto& p6 = ::compat_pins::tokens.k1123;
static const Class classes[]={
 {"MMidiPartEvent","midi_part",0x5f3f960,0x5f3fd10,0x1bc34ad,p0,sizeof(p0)},
 {"MMidiTrackEvent","native_midi_track_event",0x5f414e8,0x5f419b0,0x1bd10f3,p1,sizeof(p1)},
 {"MInstrumentTrackEvent","native_instrument_track_event",0x5fbf9e0,0x5fbfeb0,0x260d823,p2,sizeof(p2)},
 {"MAudioEvent","audio_event",0x5f968e8,0x5f96c88,0x1e28675,p3,sizeof(p3)},
 {"MAudioPartEvent","audio_part",0x5fa1b80,0x5fa1f30,0x1e831e6,p4,sizeof(p4)},
 {"MAudioTrackEvent","native_audio_track_event_UI_subtype_unassessed",0x5fa2448,0x5fa2908,0x1e8b06a,p5,sizeof(p5)},
 {"MFolderTrack","native_folder_track",0x61e59a8,0x61e5e68,0x3222dbe,p6,sizeof(p6)}};
struct Identity{const Class*type=nullptr;uintptr_t primary=0;bool verified=false;const char*error="native_generic_class_not_in_source_proven_map";};
inline bool same(const Identity&a,const Identity&b){return a.type==b.type&&a.primary==b.primary&&a.verified==b.verified&&((!a.error&&!b.error)||(a.error&&b.error&&!strcmp(a.error,b.error)));}
template<class Read>Identity inspect(uintptr_t base,uintptr_t generic,uintptr_t genericVT,Read read){Identity out;for(auto&c:classes)if(genericVT==base+c.genericVT){out.type=&c;if(generic<0x20){out.error="generic_identity_underflow";return out;}out.primary=generic-0x20;uintptr_t primaryVT=0;unsigned char bytes[64]{};if(c.pinSize>sizeof(bytes)||!read(base+c.pinRVA,bytes,c.pinSize)|| compat_pins::compare(bytes,c.pin,c.pinSize)){out.error="original_class_constructor_stores_changed";return out;}if(!read(out.primary,&primaryVT,8)||primaryVT!=base+c.primaryVT){out.error="generic_and_primary_concrete_class_identity_differ";return out;}out.verified=true;out.error=nullptr;return out;}return out;}
}
