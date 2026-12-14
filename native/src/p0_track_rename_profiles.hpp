#pragma once

namespace p0_track_rename {
static bool bytes(const unsigned char* image, uintptr_t rva, const char* hex) {
    const auto count = compat_pins::length(hex);
    const auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    if (!readableNative(image + rva, count)) return false;
    if (!count || compat_pins::compare(image + rva, hex, count)) return false;
    return true;
}

static bool slotMatches(BridgeUnknown* object, int index, const unsigned char* fn) {
    void* table = nullptr;
    void* entry = nullptr;
    return nativePointerAt(object, 0, &table) && nativePointerAt(table, index * sizeof(void*), &entry) && entry == fn;
}

static bool vtableMatches(BridgeUnknown* object, const unsigned char* vtable) {
    void* observed = nullptr;
    return nativePointerAt(object, 0, &observed) && observed == vtable;
}

static bool binary(const unsigned char* image) {
    return bytes(image, 0x31a8710, ::compat_pins::tokens.k1711)
        && bytes(image, 0x31a87e3, ::compat_pins::tokens.k1712)
        && bytes(image, 0x3225702, ::compat_pins::tokens.k1713)
        && bytes(image, 0x3225814, ::compat_pins::tokens.k1714)
        && bytes(image, 0x3225866, ::compat_pins::tokens.k1715)
        && bytes(image, 0x3173bf0, ::compat_pins::tokens.k1716)
        && bytes(image, 0x31c6417, ::compat_pins::tokens.k1717)
        && bytes(image, 0x319536c, ::compat_pins::tokens.k1718)
        && bytes(image, 0x31956fc, ::compat_pins::tokens.k1719)
        && bytes(image, 0x1b72c50, ::compat_pins::tokens.k1404)
        && bytes(image, 0x31baef0, ::compat_pins::tokens.k1664)
        && bytes(image, 0x31eb980, ::compat_pins::tokens.k1664)
        && bytes(image, 0x3183740, ::compat_pins::tokens.k1720);
}
}
