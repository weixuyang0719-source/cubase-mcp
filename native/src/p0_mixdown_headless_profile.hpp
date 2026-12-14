#pragma once
// RE-P0-02 headless Audio Mixdown: stock IAudioExport (factory 0x1fd6db0, setSettings 0x1fd6eb0, export 0x1fd6ef0).
// Cubase 15.0.30.287, PE SHA-256 8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763.
// Generated from the on-disk image by read-only extraction; verified at runtime before any call.
#include "p0_native_pin_verify.hpp"

namespace p0_mixdown_headless_profile {
using p0_native_pin_verify::Pin;
using p0_native_pin_verify::SlotPin;
static constexpr Pin bytePins[] = {
    // factory: new(0x78), ctor 0x1fd7840, returns the +0x10 interface
    {0x1fd6db0, ::compat_pins::tokens.k1562},
    // ctor: refcount 1, interface vtable, default extension "wav", rate 44100.0, format id 3
    {0x1fd7840, ::compat_pins::tokens.k1563},
    // setSettings(this, fmt[0x4c], double rate, int formatId) -> +8 / +0x58 / +0x60
    {0x1fd6eb0, ::compat_pins::tokens.k1564},
    // export prologue and engine precondition (global vt[0x88])
    {0x1fd6ef0, ::compat_pins::tokens.k1565},
    // r8 FObject cast (IID 0x7794438) + isA("VSTChannel") + destination non-null
    {0x1fd6f4f, ::compat_pins::tokens.k1566},
    // destination vt[0x58] format (0 = override), vt[0x30] file name -> param 4, vt[0x38] directory
    {0x1fd70fb, ::compat_pins::tokens.k1567},
    // sample-rate list match -> param 8; format-id list (+0x18) match -> param 9
    {0x1fd72a6, ::compat_pins::tokens.k1568},
    // seconds descriptor 0x75eefc8: param 0xe = start, 0xf = start+length; run 0x1fb9cc0(ctrl,1); return 0 iff param 0x1e
    {0x1fd73f4, ::compat_pins::tokens.k1569},
    // AudioExportWasCanceled predicate: param 0x1e == 1
    {0x1fb3ba0, ::compat_pins::tokens.k1570},
    // run dispatcher: ExportRunning guard ctrl+0x1fa, mode 1 -> 0x1fbd400
    {0x1fb9cc0, ::compat_pins::tokens.k1571},
    // mode-1 runner: consumer 0x1fcd700 result 1 -> param 0x1e, telemetry 0x1fe0400
    {0x1fbd66d, ::compat_pins::tokens.k1572},
    // supported sample-rate list getter (0x18-byte rows, +8 double)
    {0x1ecb080, ::compat_pins::tokens.k1573},
    // sample-format record lookup by +0x18 id
    {0x1eca9c0, ::compat_pins::tokens.k1574},
    // sample-format rows {format,bits,id,size}: 16->2, 24->3, 32f->5
    {0x5fa8180, ::compat_pins::tokens.k1575},
    // class name "VSTChannel"
    {0x5f16670, ::compat_pins::tokens.k1576},
    // canonical seconds TTimeValue descriptor
    {0x75eefc8, ::compat_pins::tokens.k1577},
    // UProgressDialog ctor used by the export run (progress window)
    {0x481ad30, ::compat_pins::tokens.k1578},
};
static constexpr SlotPin slotPins[] = {
    {0x5fc73b8, 0x0, 0x1fd6e80},  // interface QI thunk
    {0x5fc73b8, 0x8, 0x1fd6e8c},  // addRef thunk
    {0x5fc73b8, 0x10, 0x1fd6e98},  // release thunk
    {0x5fc73b8, 0x18, 0x1fd6eb0},  // setSettings
    {0x5fc73b8, 0x20, 0x1fd6ef0},  // export
};
template <class Reader>
inline bool verify(uintptr_t base, Reader&& read, const char** failure = nullptr) {
    return p0_native_pin_verify::verifyTables(base, read, bytePins, slotPins, failure);
}
}  // namespace p0_mixdown_headless_profile
