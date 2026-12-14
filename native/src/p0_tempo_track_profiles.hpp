#pragma once

namespace p0_tempo {
// Exact original MTempoTrackNode and Tempo editor membership command paths.
static bool addTempoMemberBinary(const unsigned char* image) {
    return vtablePin(image, 0x61dcb80, 70, 0x31eb980)
        && vtablePin(image, 0x6002678, 25, 0x316eac0)
        && vtablePin(image, 0x6002678, 26, 0x316eb30)
        && pinned(image, 0x31dcfe0, ::compat_pins::tokens.k1634)
        && pinned(image, 0x31dd086, ::compat_pins::tokens.k1635)
        && pinned(image, 0x5ed55b8, ::compat_pins::tokens.k1636)
        && pinned(image, 0x31dd1e9, ::compat_pins::tokens.k1637)
        && pinned(image, 0x31db940, ::compat_pins::tokens.k1638)
        && pinned(image, 0x31db98b, ::compat_pins::tokens.k1639)
        && pinned(image, 0x5ed865c, ::compat_pins::tokens.k1640)
        && pinned(image, 0x5f238b8, ::compat_pins::tokens.k1641)
        && pinned(image, 0x316e980, ::compat_pins::tokens.k1642)
        && pinned(image, 0x316ea32, ::compat_pins::tokens.k1643)
        && pinned(image, 0x316eafc, ::compat_pins::tokens.k1644)
        && pinned(image, 0x316eb6a, ::compat_pins::tokens.k1645);
}

static bool deleteTempoMemberBinary(const unsigned char* image) {
    return vtablePin(image, 0x61dcb80, 70, 0x31eb980)
        && vtablePin(image, 0x61dc6a0, 87, 0x31a7020)
        && vtablePin(image, 0x61d3c30, 6, 0x3183bf0)
        && vtablePin(image, 0x61d1608, 25, 0x316ed00)
        && vtablePin(image, 0x61d1608, 26, 0x316ed70)
        && pinned(image, 0x3883c93, ::compat_pins::tokens.k1646)
        && pinned(image, 0x31ded17, ::compat_pins::tokens.k1647)
        && pinned(image, 0x31a7020, ::compat_pins::tokens.k1648)
        && pinned(image, 0x3183cde, ::compat_pins::tokens.k1649)
        && pinned(image, 0x3183d36, ::compat_pins::tokens.k1650)
        && pinned(image, 0x316ebc0, ::compat_pins::tokens.k1651)
        && pinned(image, 0x316ec72, ::compat_pins::tokens.k1652)
        && pinned(image, 0x316ed00, ::compat_pins::tokens.k1653)
        && pinned(image, 0x316ed70, ::compat_pins::tokens.k1654);
}

}
