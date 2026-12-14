#pragma once

namespace p0_tempo {
static bool pinned(const unsigned char* host, uintptr_t rva, const char* hex) {
    const size_t bytes = compat_pins::length(hex);
    if (!readableNative(host + rva, bytes)) return false;
    const auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    if (!bytes || compat_pins::compare(host + rva, hex, bytes)) return false;
    return true;
}

static bool vtablePin(const unsigned char* host, uintptr_t table, int index, uintptr_t function) {
    void* slotAddress = nullptr;
    return nativePointerAt(const_cast<unsigned char*>(host + table), index * sizeof(void*), &slotAddress)
        && slotAddress == host + function;
}

static bool tempoQueueBinary(const unsigned char* host) {
    return pinned(host, 0x4ccb324, ::compat_pins::tokens.k1517)
        && pinned(host, 0x3183740, ::compat_pins::tokens.k1623)
        && pinned(host, 0x31837be, ::compat_pins::tokens.k1624);
}

static bool nodeBpmBinary(const unsigned char* host) {
    return vtablePin(host, 0x61dcb48, 4, 0x31dbef0)
        && pinned(host, 0x31dbef0, ::compat_pins::tokens.k1625)
        && pinned(host, 0x31dbff2, ::compat_pins::tokens.k1626)
        && pinned(host, 0x31df420, ::compat_pins::tokens.k1627)
        && pinned(host, 0x31df4fd, ::compat_pins::tokens.k1628);
}

static bool fixedTempoBinary(const unsigned char* host) {
    return vtablePin(host, 0x61dd1d0, 7, 0x31dca80)
        && vtablePin(host, 0x61dd1d0, 8, 0x31dcb40)
        && vtablePin(host, 0x61dd1d0, 10, 0x31dcc10)
        && pinned(host, 0x31dca80, ::compat_pins::tokens.k1629)
        && pinned(host, 0x31dcb40, ::compat_pins::tokens.k1630) && pinned(host, 0x31dcc10, ::compat_pins::tokens.k1631)
        && pinned(host, 0x31df580, ::compat_pins::tokens.k1632)
        && pinned(host, 0x31df5f0, ::compat_pins::tokens.k1633);
}
}
