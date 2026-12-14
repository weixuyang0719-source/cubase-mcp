#pragma once

namespace p0_mixdown_config {
struct BytePin { uintptr_t rva; const char* hex; };
// Cubase 15.0.30.287. Compare the exact native constructors, release
// chain, string and attribute calls and linear format records.
static constexpr BytePin bytePins[] = {
    {0x4ccb324, ::compat_pins::tokens.k1517},
    {0x1fc23b0, ::compat_pins::tokens.k1518},
    {0x1fc2568, ::compat_pins::tokens.k1519},
    {0x1970760, ::compat_pins::tokens.k1520},
    {0x1fa96d0, ::compat_pins::tokens.k1521},
    {0x1fa7d36, ::compat_pins::tokens.k1522},
    {0x5fc21f8, ::compat_pins::tokens.k1523},
    {0x39cc450, ::compat_pins::tokens.k1524},
    {0x39cc940, ::compat_pins::tokens.k1525},
    {0x192e480, ::compat_pins::tokens.k1526},
    {0x1fd3a70, ::compat_pins::tokens.k1527},
    {0x1fd3b40, ::compat_pins::tokens.k1528},
    {0x1fd39a0, ::compat_pins::tokens.k1529},
    {0x1fd3a20, ::compat_pins::tokens.k1530},
    {0x1fd3af0, ::compat_pins::tokens.k1531},
    {0x1fd3950, ::compat_pins::tokens.k1532},
    {0x1fd37c0, ::compat_pins::tokens.k1533},
    {0x1fd4100, ::compat_pins::tokens.k1534},
    {0x44bcfc0, ::compat_pins::tokens.k1535},
    {0x44bd250, ::compat_pins::tokens.k1536},
    {0x44bd340, ::compat_pins::tokens.k1537},
    {0x44bd484, ::compat_pins::tokens.k1538},
    {0x20058dd, ::compat_pins::tokens.k1539},
    {0x2005942, ::compat_pins::tokens.k1540},
    {0x20059ae, ::compat_pins::tokens.k1541},
    {0x2005a15, ::compat_pins::tokens.k1542},
    {0x5fc2468, ::compat_pins::tokens.k1543},
    {0x5fc2400, ::compat_pins::tokens.k1544},
    {0x5fc2478, ::compat_pins::tokens.k1545},
    {0x5fc2438, ::compat_pins::tokens.k1546},
    {0x5fa81a0, ::compat_pins::tokens.k1547},
    {0x5fa81b0, ::compat_pins::tokens.k1548},
    {0x5fa81c0, ::compat_pins::tokens.k1549},
    {0x1fc2650, ::compat_pins::tokens.k1550},
    {0x1fc2730, ::compat_pins::tokens.k1551},
    {0x1fca770, ::compat_pins::tokens.k1552},
    {0x1fca0f0, ::compat_pins::tokens.k1553},
    {0x5fc4020, ::compat_pins::tokens.k1554},
};
struct SlotPin { uintptr_t table; size_t index; uintptr_t target; };
static constexpr SlotPin slotPins[] = {
    {0x5fc21d8, 0, 0x19706e0},
    {0x5fc21e0, 0, 0x1fa96d0},
    {0x658dca0, 4, 0x44bd250},
    {0x658dca0, 5, 0x44bd340},
    {0x5fc4000, 0, 0x19706e0},
    {0x5fc4008, 0, 0x1fca770},
};
}
