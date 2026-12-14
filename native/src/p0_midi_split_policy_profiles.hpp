#pragma once

namespace p0_midi_split_policy {
struct CodePin {
    uintptr_t rva;
    size_t size;
    uint64_t fnv1a;
};

struct VtablePin {
    uintptr_t table;
    size_t offset;
    uintptr_t target;
};

// Cubase Pro 15.0.30.287 x64. These windows cover the stock predicate,
// its borrowed call site, the Part clone route and the Note branch.
static constexpr CodePin codePins[] = {
    {0x01bc0430, 0x043, 0x1d0137a6890e63b9ULL},
    {0x01bc9440, 0x0d9, 0x425effdc006907efULL},
    {0x031baf00, 0x020, 0x5d1be7e90ea21f44ULL},
    {0x031bb510, 0x37a, 0x80fb5cf4090fe599ULL},
    {0x031bb890, 0x280, 0x8a3c03324a926d34ULL},
    {0x01bc4c10, 0x3e7, 0x8cee09dfb426fe39ULL},
    {0x01ba9500, 0x0e2, 0x2ea8fd8d1561a2cdULL},
    {0x01bb2850, 0x006, 0xb1e0cf42e034384cULL},
    {0x05ed4fe8, 0x00b, 0xf9aadfa099e97f71ULL},
    {0x05ede970, 0x00c, 0x4f715adc32ceb652ULL},
    {0x05ed62d8, 0x008, 0xc835c445e20c6874ULL},
};

static constexpr VtablePin vtablePins[] = {
    {0x05f3f960, 0x0c8, 0x01bbfc90},
    {0x05f3f960, 0x228, 0x01bc0410},
    {0x05f3f960, 0x230, 0x01bc0400},
    {0x05f3f960, 0x268, 0x01bc0430},
    {0x05f3f960, 0x3a8, 0x01bc4c10},
    {0x05f3b8f8, 0x038, 0x01ba9500},
    {0x05f3b8f8, 0x0c8, 0x01bb0e30},
    {0x05f3b8f8, 0x110, 0x01ba84b0},
    {0x05f3b8f8, 0x118, 0x01bad660},
    {0x05f3bdd0, 0x018, 0x01bb2850},
    {0x05f40018, 0x000, 0x01bc7810},
    {0x05f40018, 0x008, 0x01bc9440},
};
}
