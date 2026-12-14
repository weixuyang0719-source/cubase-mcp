#pragma once

namespace p0_mixdown_destination {
// The stock file constructor and release path used by Audio Mixdown.
static constexpr p0_mixdown_config::BytePin destinationPins[] = {
    {0x18df84e, ::compat_pins::tokens.k1493},
    {0x45c5798, ::compat_pins::tokens.k1494},
    {0x45c57d3, ::compat_pins::tokens.k1495},
    {0x45c55d0, ::compat_pins::tokens.k1496},
    {0x1fce4da, ::compat_pins::tokens.k1497},
    {0x1fce54e, ::compat_pins::tokens.k1498},
    {0x45ca920, ::compat_pins::tokens.k1499},
    {0x45cb420, ::compat_pins::tokens.k1500},
    {0x45cb5e5, ::compat_pins::tokens.k1501},
    {0x45cd0e0, ::compat_pins::tokens.k1502},
    {0x45bd740, ::compat_pins::tokens.k1503},
    {0x45bdce0, ::compat_pins::tokens.k1504},
    {0x39cc120, ::compat_pins::tokens.k1505},
    {0x39cc940, ::compat_pins::tokens.k1506},
    {0x192e480, ::compat_pins::tokens.k1507},
    {0x45bc030, ::compat_pins::tokens.k1508},
    {0x45bfe30, ::compat_pins::tokens.k1509},
    {0x45bfebb, ::compat_pins::tokens.k1510},
    {0x45bcf60, ::compat_pins::tokens.k1511},
    {0x45bb7b0, ::compat_pins::tokens.k1512},
    {0x45bb860, ::compat_pins::tokens.k1513},
    {0x45c09e0, ::compat_pins::tokens.k1514},
    {0x39c19c0, ::compat_pins::tokens.k1515},
    {0x45cdd60, ::compat_pins::tokens.k1516},
};
static constexpr p0_mixdown_config::SlotPin destinationSlots[] = {
    {0x65a0fe0, 69, 0x45c55d0},
    {0x65a17b8, 2, 0x45c09e0},
    {0x65a17b8, 4, 0x45cdd60},
    {0x65a17b8, 30, 0x45bcf60},
    {0x65a17b8, 46, 0x45bd740},
    {0x65a17b8, 48, 0x45cd0e0},
    {0x65a0708, 2, 0x45c0df0},
    {0x65a0708, 10, 0x45bf870},
};
}
