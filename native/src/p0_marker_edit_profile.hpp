#pragma once

namespace p0_marker_edit {
static bool exactWriteBuild(const unsigned char* image) {
    return p0_track_rename::bytes(image, 0x26f6d40,
            ::compat_pins::tokens.k1475)
        && p0_track_rename::bytes(image, 0x26f7f60,
            ::compat_pins::tokens.k1476)
        && p0_track_rename::bytes(image, 0x26f8a50,
            ::compat_pins::tokens.k1477)
        && p0_track_rename::bytes(image, 0x26f7050,
            ::compat_pins::tokens.k1478)
        && p0_track_rename::bytes(image, 0x26f8080,
            ::compat_pins::tokens.k1479)
        && p0_track_rename::bytes(image, 0x26fe39f,
            ::compat_pins::tokens.k1480)
        && p0_track_rename::bytes(image, 0x31a8710,
            ::compat_pins::tokens.k1481)
        && p0_track_rename::bytes(image, 0x31a8e30,
            ::compat_pins::tokens.k1482)
        && p0_track_rename::bytes(image, 0x31a90d0,
            ::compat_pins::tokens.k1483)
        && p0_track_rename::bytes(image, 0x31839b0,
            ::compat_pins::tokens.k1484)
        && p0_track_rename::bytes(image, 0x3183bf0,
            ::compat_pins::tokens.k1485)
        && p0_track_rename::bytes(image, 0x31838a0,
            ::compat_pins::tokens.k1486)
        && p0_track_rename::bytes(image, 0x31838d0,
            ::compat_pins::tokens.k1487);
}
}
