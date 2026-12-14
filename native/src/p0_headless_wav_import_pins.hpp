#pragma once
namespace p0_headless_wav_import {
namespace profile_native {
static constexpr struct BytePin { uintptr_t rva; const char* bytes; } pins[] = {
    {0x31bec0f, ::compat_pins::tokens.k1427},
    {0x31bed44, ::compat_pins::tokens.k1428},
    {0x31cc10d, ::compat_pins::tokens.k1429},
    {0x31bf3c0, ::compat_pins::tokens.k1430},
    {0x31bf440, ::compat_pins::tokens.k1431},
    {0x31c880c, ::compat_pins::tokens.k1432},
    {0x28d3975, ::compat_pins::tokens.k1433},
    {0x28e1b38, ::compat_pins::tokens.k1434},
    {0x28e25c8, ::compat_pins::tokens.k1435},
    {0x28e26c8, ::compat_pins::tokens.k1436},
    {0x28e28c7, ::compat_pins::tokens.k1437},
    {0x28e29d0, ::compat_pins::tokens.k1438},
    {0x2389986, ::compat_pins::tokens.k1439},
    {0x23899d3, ::compat_pins::tokens.k1440},
    {0x2389eea, ::compat_pins::tokens.k1441},
    {0x239f52d, ::compat_pins::tokens.k1442},
    {0x48095cd, ::compat_pins::tokens.k1443},
    {0x480d88f, ::compat_pins::tokens.k1444},
    {0x238beef, ::compat_pins::tokens.k1445},
    {0x5fa2290, ::compat_pins::tokens.k1446},
    {0x25f0660, ::compat_pins::tokens.k1447},
    {0x238d3f0, ::compat_pins::tokens.k1448},
    {0x238d490, ::compat_pins::tokens.k1449},
    {0x23a20f0, ::compat_pins::tokens.k1450},
    {0x23a22fa, ::compat_pins::tokens.k1451},
    {0x480b4f0, ::compat_pins::tokens.k1452},
    {0x4809930, ::compat_pins::tokens.k1453},
    {0x4809af4, ::compat_pins::tokens.k1454},
    {0x480f7d0, ::compat_pins::tokens.k1455},
    {0x480f950, ::compat_pins::tokens.k1456},
    {0x480f980, ::compat_pins::tokens.k1457},
    {0x480f990, ::compat_pins::tokens.k1458},
    {0x480fe20, ::compat_pins::tokens.k1459},
    {0x1e33fa0, ::compat_pins::tokens.k1460},
    {0x21e5230, ::compat_pins::tokens.k1461},
    {0x21e4f70, ::compat_pins::tokens.k1462},
    {0x45bdce0, ::compat_pins::tokens.k1463},
    {0x21e4920, ::compat_pins::tokens.k1464},
    {0x21e4ce0, ::compat_pins::tokens.k1465},
    {0x21ea102, ::compat_pins::tokens.k1466},
    {0x221c5d0, ::compat_pins::tokens.k1467},
    {0x221b88e, ::compat_pins::tokens.k1468},
    {0x22204f6, ::compat_pins::tokens.k1469},
    {0x1e28814, ::compat_pins::tokens.k1470},
    {0x318c840, ::compat_pins::tokens.k1471},
    {0x38b0bd3, ::compat_pins::tokens.k1472},
    {0x1e83d90, ::compat_pins::tokens.k1473},
    {0x21e5ae0, ::compat_pins::tokens.k1474},
};
static constexpr struct SlotPin { uintptr_t table, slot, target; } vtables[] = {
    {0x5fa2448, 0x1e0, 0x1e83d90}, {0x60f2930, 0xa0, 0x28e2500}, {0x60f2930, 0xa8, 0x28e2820},
    {0x602adf8, 0x38, 0x23ac3e0}, {0x65de7b8, 0x38, 0x48109b0},
    {0x65de888, 0x38, 0x4811d50}, {0x5f97c08, 0x208, 0x1e33fa0},
    {0x5ff9c30, 0x38, 0x21e5ae0}, {0x5ff9c30, 0x40, 0x21e4920}, {0x5ff9c30, 0x48, 0x21e4ce0}, {0x5ff9c30, 0x58, 0x21e5230},
};
static bool qualified(uintptr_t image) {
    if (!image || !audioSourceFileBinary(image)) return false;
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (const auto& pin : pins) {
        auto n = compat_pins::length(pin.bytes);
        const auto* raw = reinterpret_cast<const unsigned char*>(image + pin.rva);
        if (!readableNative(raw, n)) return false;
        if (!n || compat_pins::compare(raw, pin.bytes, n)) return false;
    }
    for (const auto& pin : vtables) {
        void* at = nullptr;
        if (!nativePointerAt((void*)(image + pin.table), pin.slot, &at) ||
            uintptr_t(at) != image + pin.target) return false;
    }
    return true;
}
}
}
