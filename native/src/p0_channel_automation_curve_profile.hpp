#pragma once
#include <cstdint>

namespace p0_channel_automation_curve {
// Cubase 15.0.30.287 only; fixed executable bytes, not relocation-sensitive vtable bytes.
struct CodePin { uintptr_t rva; unsigned n; uint64_t hash; };
constexpr CodePin shapePins[] = {
    {0x229ed88, 0x53, 0x838015b0207b0bfaULL},
    {0x224d1f0, 0x60, 0x42472c12a7d88ce5ULL},
    {0x31eb980, 0x5, 0x7266401ff923bf62ULL},
    {0x3163380, 0x150, 0x9e6e74d22c9002f5ULL},
    {0x31634e0, 0xad, 0x3f97ebfe203882aeULL},
    {0x31636d0, 0x2c, 0xb8855eb42715a2ebULL},
    {0x3162af0, 0x80, 0x97afeb509ec14152ULL},
    {0x3162bd0, 0xaa, 0x4a1094b5aeb86380ULL},
    {0x3183740, 0xce, 0x78e07961f1fe3663ULL},
    {0x316c2a0, 0xf, 0xec1d8145e136dcc0ULL},
    {0x315c880, 0x40, 0xd41a8cf7661d83acULL},
    {0x315c8c0, 0x45, 0x456669d8979e1f72ULL},
    {0x31a9890, 0x20, 0x81ab5c3c1c22e814ULL},
    {0x4ccb324, 0x2e, 0x4b8e0e68d346c3bcULL},
    {0x4586b30, 0x45, 0x7bc6b43bfc2da3baULL},
    {0x316c160, 0x65, 0xa121f118c332731bULL},
    {0x3162c80, 0xa, 0x50491002e2cea322ULL},
};
} // namespace p0_channel_automation_curve
