#pragma once
#include <cstdint>

namespace p0_track_move {
static bool extraTrackConstructors(const unsigned char* image);

static bool exactBuild(const unsigned char* image) {
    return p0_track_rename::bytes(image, 0x3184060,
            ::compat_pins::tokens.k1693)
        && p0_track_rename::bytes(image, 0x316f2e0,
            ::compat_pins::tokens.k1694)
        && p0_track_rename::bytes(image, 0x316f3d0,
            ::compat_pins::tokens.k1695)
        && p0_track_rename::bytes(image, 0x31a6a10,
            ::compat_pins::tokens.k1696)
        && p0_track_rename::bytes(image, 0x3165420,
            ::compat_pins::tokens.k1697)
        && p0_track_rename::bytes(image, 0x28ffbb0,
            ::compat_pins::tokens.k1698)
        // Build 58: MFolderTrack::isDevFolder ('DevF') and additional track-class constructor pins (FX, Group, VCA, Sampler, Drum, Marker, Chord, Arranger, Tempo, Signature, Ruler, Transpose, Video).
        && p0_track_rename::bytes(image, 0x31f7a00,
            ::compat_pins::tokens.k1699)
        && extraTrackConstructors(image);
}

// Also used by attached track color. Keep all original constructor checks
// in their original order, independent of the edit operation's own pins.
static bool extraTrackConstructors(const unsigned char* image) {
    // Build 59 (R107): 53-byte MDeviceTrackEvent ctor pin (0x3215388..0x32153bc) directly pins mov dword ptr [rdi+0x1b0], r14d.
    return p0_track_rename::bytes(image, 0x3215388,
            ::compat_pins::tokens.k1700)
        && p0_track_rename::bytes(image, 0x2ac2afd,
            ::compat_pins::tokens.k1701)
        && p0_track_rename::bytes(image, 0x1f96043,
            ::compat_pins::tokens.k1702)
        && p0_track_rename::bytes(image, 0x26fd070,
            ::compat_pins::tokens.k1703)
        && p0_track_rename::bytes(image, 0x24f455d,
            ::compat_pins::tokens.k1704)
        && p0_track_rename::bytes(image, 0x285b705,
            ::compat_pins::tokens.k1705)
        && p0_track_rename::bytes(image, 0x31dc27c,
            ::compat_pins::tokens.k1706)
        && p0_track_rename::bytes(image, 0x31cf628,
            ::compat_pins::tokens.k1707)
        && p0_track_rename::bytes(image, 0x37d4de6,
            ::compat_pins::tokens.k1708)
        && p0_track_rename::bytes(image, 0x2b22c93,
            ::compat_pins::tokens.k1709)
        && p0_track_rename::bytes(image, 0x2b2a78e,
            ::compat_pins::tokens.k1710);
}

struct ExtraMovableTrackClass {
    uintptr_t genericVT;
    uintptr_t primaryVT;
    bool isDeviceTrack;
};
static constexpr ExtraMovableTrackClass kExtraMovableTracks[] = {
    { 0x61e3fd8, 0x61e3b18, true  }, // MDeviceTrackEvent (admit roles 1=Group, 7=FX, 10=VCA only)
    { 0x6145b20, 0x6145640, false }, // MSamplerTrackEvent
    { 0x5fc0708, 0x5fc0238, false }, // MDrumTrackEvent
    { 0x60a2bb0, 0x60a26f0, false }, // MMarkerTrackEvent
    { 0x6059268, 0x6058da8, false }, // MChordTrackEvent
    { 0x60db4b8, 0x60daff8, false }, // MPlayRangeTrackEvent (Arranger)
    { 0x61dd068, 0x61dcb80, false }, // MTempoTrackEvent
    { 0x61db138, 0x61dac78, false }, // MSignatureTrackEvent
    { 0x62cdcf8, 0x62cd838, false }, // MTimeScaleTrack (Ruler)
    { 0x6155c78, 0x61557b8, false }, // MTransposeTrackEvent
    { 0x6158d90, 0x61588d0, false }, // MVideoTrackEvent
};
static constexpr uintptr_t kDevFolderCheckRva = 0x31f7a00;
static constexpr uintptr_t kFolderPrimaryVTRva = 0x61e59a8;
static constexpr int32_t kDeviceRoleGroup = 1;
static constexpr int32_t kDeviceRoleFx = 7;
static constexpr int32_t kDeviceRoleVca = 10;
}
