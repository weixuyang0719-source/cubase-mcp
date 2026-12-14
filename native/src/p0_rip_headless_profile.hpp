#pragma once
// Ticket 4 headless Render in Place, Cubase 15.0.30.287.
// PE SHA-256 8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763.
#include "p0_native_pin_verify.hpp"

namespace p0_rip_headless_profile {
using p0_native_pin_verify::Pin;
using p0_native_pin_verify::SlotPin;
static constexpr Pin bytePins[] = {
    // Detached stock RenderOptions construction
    {0x2027370, ::compat_pins::tokens.k1602},
    // RenderOptions destruction through the +0xb8 implementation
    {0x20274d0, ::compat_pins::tokens.k1603},
    // Source preparation and full-source range
    {0x202adf0, ::compat_pins::tokens.k1604},
    // Previous bridge render history label
    {0x5fcebe8, ::compat_pins::tokens.k1605},
    // RenderOptions UID used by normal in-place rendering
    {0x2027c00, ::compat_pins::tokens.k1606},
    // Prepared source list and render mode accessors
    {0x2027a30, ::compat_pins::tokens.k1607},
    // Stock reImportResults option uses flag 5
    {0x20289b4, ::compat_pins::tokens.k1608},
    // File re-import requires flag 5 before it creates a result track
    {0x201f959, ::compat_pins::tokens.k1609},
    // FFile constructor stores native path kind before parsing its path
    {0x45ca920, ::compat_pins::tokens.k1499},
    // The render destination stores a copied FFile
    {0x2229720, ::compat_pins::tokens.k1610},
    // FFile copy preserves the directory kind
    {0x45cb200, ::compat_pins::tokens.k1611},
    // Normal render command construction and submission without a settings window
    {0x2038440, ::compat_pins::tokens.k1612},
    // MRenderCommand owned history submission
    {0x2026bd0, ::compat_pins::tokens.k1613},
    // First execution consumes the borrowed settings and owns the resulting Undo/Redo data
    {0x2026480, ::compat_pins::tokens.k1614},
    // Stock flags default to zero and default sample format comes from the engine
    {0x20270f0, ::compat_pins::tokens.k1615},
    // RenderOptions flag setter
    {0x20275b0, ::compat_pins::tokens.k1616},
    // Signal path level setter
    {0x2027610, ::compat_pins::tokens.k1617},
    // Render destination descriptor accessor
    {0x2027680, ::compat_pins::tokens.k1618},
    // RenderOptions flag getter
    {0x20275c0, ::compat_pins::tokens.k1619},
    // Stock track eligibility predicate
    {0x202eae0, ::compat_pins::tokens.k1620},
    // History label CmString construction
    {0x39cc450, ::compat_pins::tokens.k1621},
};
static constexpr SlotPin slotPins[] = {
    {0x5fcf700, 0x00, 0x20275b0},
    {0x5fcf700, 0x08, 0x20275c0},
    {0x5fcf700, 0x10, 0x2027600},
    {0x5fcf700, 0x18, 0x2027610},
    {0x5fcf700, 0x40, 0x2027680},
    {0x6002370, 0x10, 0x22296b0},
    {0x6002370, 0x18, 0x2229720},
    {0x6002370, 0x20, 0x2229730},
    {0x6002370, 0x28, 0x222a3f0},
    {0x6002370, 0x30, 0x222a3e0},
    {0x5fcf2b0, 0x38, 0x2026690},
    {0x5fcf2b0, 0xc8, 0x2026480},
};
template <class Reader>
inline bool verify(uintptr_t base, Reader&& read, const char** failure = nullptr) {
    return p0_native_pin_verify::verifyTables(base, read, bytePins, slotPins, failure);
}
}  // namespace p0_rip_headless_profile
