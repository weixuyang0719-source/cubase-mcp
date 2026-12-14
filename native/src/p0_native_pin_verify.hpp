#pragma once
// Shared byte/vtable pin verifier for Batch B Ticket 4 modules (Cubase 15.0.30.287 only).
// Same rules as p0_project_lifecycle_profile::verify: exact PE identity, then every byte pin, then
// every vtable slot. Reader-parameterised so the offline contract test checks the on-disk image.
#include <stdint.h>
#include <string.h>

namespace p0_native_pin_verify {

constexpr uint32_t ntTimestamp = 0x6a1d4730;
constexpr uint32_t imageSize = 0x824c000;

struct Pin { uintptr_t rva; const char* hex; };
struct SlotPin { uintptr_t table; size_t offset; uintptr_t target; };

inline int nibble(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

template <class Reader, size_t PinCount, size_t SlotCount>
inline bool verifyTables(uintptr_t base, Reader& read, const Pin (&pins)[PinCount], const SlotPin (&slots)[SlotCount],
                         const char** failure) {
    auto fail = [&](const char* why) { if (failure) *failure = why; return false; };
    uint16_t dos = 0, machine = 0, magic = 0;
    uint32_t nt = 0, signature = 0, stamp = 0, size = 0;
    if (!base || !read(base, &dos, 2) || dos != 0x5a4d || !read(base + 0x3c, &nt, 4) || nt < 0x40 || nt > 0x1000 ||
        !read(base + nt, &signature, 4) || signature != 0x4550 || !read(base + nt + 4, &machine, 2) ||
        machine != 0x8664 || !read(base + nt + 8, &stamp, 4) || stamp != ntTimestamp ||
        !read(base + nt + 0x18, &magic, 2) || magic != 0x20b || !read(base + nt + 0x50, &size, 4) || size != imageSize)
        return fail("pe_identity_mismatch");
    for (const auto& pin : pins) {
        const size_t count = compat_pins::length(pin.hex);
        unsigned char actual[512]{};
        if (count > sizeof(actual) || !read(base + pin.rva, actual, count)) return fail("pin_unreadable");
        if (!count || compat_pins::compare(actual, pin.hex, count)) return fail("pin_bytes_mismatch");
    }
    for (const auto& s : slots) {
        uintptr_t actual = 0;
        if (!read(base + s.table + s.offset, &actual, sizeof(actual)) || actual != base + s.target)
            return fail("vtable_slot_mismatch");
    }
    if (failure) *failure = nullptr;
    return true;
}

}  // namespace p0_native_pin_verify
