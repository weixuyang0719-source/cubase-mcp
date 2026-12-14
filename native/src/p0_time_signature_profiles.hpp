#pragma once

namespace p0_time_signature {
struct CodePin { uintptr_t rva; const char* hex; };
struct SlotPin { uintptr_t table; int index; uintptr_t function; };

template <size_t N>
static bool codePins(const unsigned char* image, const CodePin (&pins)[N]) {
    const auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (const auto& pin : pins) {
        const size_t count = compat_pins::length(pin.hex);
        const auto address = image + pin.rva;
        if (!readableNative(address, count)) return false;
        if (!count || compat_pins::compare(address, pin.hex, count)) return false;
    }
    return true;
}

template <size_t N>
static bool slotPins(const unsigned char* image, const SlotPin (&pins)[N]) {
    for (const auto& pin : pins) {
        void* actual = nullptr;
        if (!nativePointerAt((void*)(image + pin.table), pin.index * sizeof(void*), &actual)
                || actual != image + pin.function) return false;
    }
    return true;
}

// Cubase 15.0.30.287. The code windows cover the exact provider, queue and
// native command branches used by the candidate. Table entries are checked
// after relocation against the active module base.
static constexpr CodePin commonCode[] = {
    {0x3183907, ::compat_pins::tokens.k1655},
    {0x5ed9550, ::compat_pins::tokens.k1656},
    {0x31cc300, ::compat_pins::tokens.k1657},
    {0x31bf460, ::compat_pins::tokens.k1658},
    {0x316ac62, ::compat_pins::tokens.k1659},
    {0x4ccb324, ::compat_pins::tokens.k1517},
    {0x31c6400, ::compat_pins::tokens.k1660},
    {0x31952f0, ::compat_pins::tokens.k1661},
    {0x319536c, ::compat_pins::tokens.k1662},
    {0x318643a, ::compat_pins::tokens.k1663},
    {0x1b72c50, ::compat_pins::tokens.k1404},
    {0x31eb980, ::compat_pins::tokens.k1664},
    {0x19cf980, ::compat_pins::tokens.k1665},
    {0x75ed838, ::compat_pins::tokens.k1666},
    {0x31838a0, ::compat_pins::tokens.k1667},
    {0x31838d0, ::compat_pins::tokens.k1668},
    {0x3183973, ::compat_pins::tokens.k1669},
    {0x31837be, ::compat_pins::tokens.k1670},
    {0x316c160, ::compat_pins::tokens.k1671},
    {0x4586b30, ::compat_pins::tokens.k1672},
    {0x4586b85, ::compat_pins::tokens.k1673},
    {0x4581fc0, ::compat_pins::tokens.k1674},
};
static constexpr SlotPin commonSlots[] = {
    {0x61d8c80, 7, 0x31cc300},
    {0x61d9160, 16, 0x31c6400},
    {0x61d4e90, 3, 0x31952f0},
    {0x61d4d78, 26, 0x1b72c50},
    {0x61dac78, 70, 0x31eb980},
    {0x61d3c30, 3, 0x31838a0},
    {0x61d3c30, 4, 0x31838d0},
    {0x5f36738, 28, 0x4586b30},
};

static constexpr CodePin addCode[] = {
    {0x31cf9d3, ::compat_pins::tokens.k1675},
    {0x31ceda0, ::compat_pins::tokens.k1676},
    {0x31a5830, ::compat_pins::tokens.k1677},
    {0x316e980, ::compat_pins::tokens.k1642},
    {0x316ea32, ::compat_pins::tokens.k1643},
    {0x316eafc, ::compat_pins::tokens.k1644},
    {0x316eb6a, ::compat_pins::tokens.k1645},
};
static constexpr SlotPin addSlots[] = {
    {0x61db2a0, 10, 0x31cf8b0},
    {0x6002678, 25, 0x316eac0},
    {0x6002678, 26, 0x316eb30},
};

static constexpr CodePin editCode[] = {
    {0x31cf974, ::compat_pins::tokens.k1678},
    {0x31d1fb0, ::compat_pins::tokens.k1679},
    {0x31d2069, ::compat_pins::tokens.k1680},
    {0x31d2270, ::compat_pins::tokens.k1681},
    {0x31d2551, ::compat_pins::tokens.k1682},
    {0x31d25d7, ::compat_pins::tokens.k1683},
    {0x31d26c0, ::compat_pins::tokens.k1684},
};
static constexpr SlotPin editSlots[] = {
    {0x61db2a0, 10, 0x31cf8b0},
    {0x61d9f90, 25, 0x31d2270},
    {0x61d9f90, 26, 0x31d26c0},
};

static constexpr CodePin removeCode[] = {
    {0x31a7020, ::compat_pins::tokens.k1648},
    {0x3183cde, ::compat_pins::tokens.k1649},
    {0x3183d36, ::compat_pins::tokens.k1650},
    {0x316ebc0, ::compat_pins::tokens.k1651},
    {0x316ec72, ::compat_pins::tokens.k1652},
    {0x316ed00, ::compat_pins::tokens.k1653},
    {0x316ed70, ::compat_pins::tokens.k1654},
};
static constexpr SlotPin removeSlots[] = {
    {0x61d3c30, 6, 0x3183bf0},
    {0x61da7a0, 87, 0x31a7020},
    {0x61d1608, 25, 0x316ed00},
    {0x61d1608, 26, 0x316ed70},
};

}
