#pragma once
// RE-P0-09.2/.3 native profile for Cubase 15.0.30.287
// (PE SHA-256 8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763).
// Every address called by p0_project_lifecycle_native.inc is listed here and is compared byte for byte
// (or as an exact vtable slot) before any call. Pure data + a reader-parameterised checker, so the
// standalone contract test validates the same table against the on-disk Cubase15.exe image.
#include <stdint.h>
#include <string.h>

namespace p0_project_lifecycle_profile {

constexpr uint32_t ntTimestamp = 0x6a1d4730;
constexpr uint32_t imageSize = 0x824c000;

// Live objects / tables.
constexpr uintptr_t applicationGlobal = 0x77befa8;         // PSequencerApplication* (stored by ctor 0x46881d0)
constexpr uintptr_t applicationVtable = 0x6100f20;         // base PSequencerApplication vtable (installed at 0x29164e8)
constexpr uintptr_t cubaseApplicationVtable = 0x62fb368;   // concrete derived Cubase app vtable (installed at 0x394f653)
constexpr uintptr_t arrangementVtable = 0x60f1288;         // PArrangement (same table as project-path-native)
constexpr uintptr_t projectVtable = 0x61d8c80;
constexpr uintptr_t projectRootVtable = 0x61d9160;         // Project + 0x98 subobject

// Called functions.
constexpr uintptr_t saveDocument = 0x2919ce0;          // app vt[0x1d0]: bool(app, doc, FFile* or null)
constexpr uintptr_t cprWriter = 0x292cd40;             // tail target of saveDocument for PArrangement
constexpr uintptr_t openDocument = 0x292af90;          // void*(app, FFile*, bool markOldForClose, void*, bool)
constexpr uintptr_t setRecentFileTracking = 0x468a040;  // void(app, unsigned char)
constexpr uintptr_t arrangementSetFile = 0x28d5200;    // arrangement vt[0xd8]
constexpr uintptr_t arrangementGetFile = 0x48f5c20;    // arrangement vt[0xe0]: mov rax,[rcx+0x30]
constexpr uintptr_t documentSetDirty = 0x48f5c60;      // arrangement vt[0xf0]: mov byte [rcx+0x28],1
constexpr uintptr_t openFileService = 0x2918e90;       // app vt[0x178], ServiceAction OpenFile (evidence only)
constexpr size_t arrangementFileOffset = 0x30;
constexpr size_t arrangementDirtyOffset = 0x28;
constexpr size_t recentFileTrackingOffset = 0x15;
constexpr size_t projectFlagsOffset = 0x30;
constexpr uint32_t projectCloseFlags = 0x4008;
constexpr size_t projectDevicesArchiveOffset = 0x148;

struct Pin { uintptr_t rva; const char* hex; };

static constexpr Pin bytePins[] = {
    // saveDocument: file==null -> doc->getFile(); null file returns false (no selector, no dialog);
    // PSkinDocument branch vs PArrangement branch tail-jumps into the CPR writer 0x292cd40.
    {saveDocument,
     ::compat_pins::tokens.k1579},
    // CPR writer prologue (writes SteinbergProject / Arrangement1 / Version chunks).
    {cprWriter, ::compat_pins::tokens.k1580},
    // File > Back up Project worker (fn 0x29538f0): old=doc->getFile(); addRef; doc->setFile(target);
    // ok=app->vt[0x1d0](doc,0); restore doc->setFile(old) when keep or failure. Pinned as the stock
    // precedent for the Save Copy sequence below (not called).
    {0x2954e5a, ::compat_pins::tokens.k1581},
    {arrangementSetFile, ::compat_pins::tokens.k1582},
    // FDocument::setFile base: release old, store, addRef new.
    {0x48f5bd0, ::compat_pins::tokens.k1583},
    {arrangementGetFile, ::compat_pins::tokens.k1404},
    {documentSetDirty, ::compat_pins::tokens.k1584},
    // Dirty test used by the arrange window canClose (0x28e9750): byte +0x28 first.
    {0x28d40f0, ::compat_pins::tokens.k1585},
    // openDocument prologue: r8b -> esi, r9 -> r14, rdx -> rdi.
    {openDocument, ::compat_pins::tokens.k1586},
    // Path supplied: [rsp+0x50] = r8b.
    {0x292b0f4, ::compat_pins::tokens.k1587},
    // A true r8b marks the current project for closure before activation. A zero app+0x15
    // skips the question independently, so r8b can remain false and preserve the current project.
    {0x292c2ad, ::compat_pins::tokens.k1588},
    {0x31c3400, ::compat_pins::tokens.k1589}, // old Project flags |= 0x4008
    {0x292c459, ::compat_pins::tokens.k1590}, // setActiveProject
    {0x292c37c, ::compat_pins::tokens.k1591},
    // setActiveProject calls old Project vt[0x130]. The deactivation implementation skips
    // caching Devices at +0x148 when its root subobject vt[0x90] returns flags bit 3.
    {0x3228048, ::compat_pins::tokens.k1592},
    {0x31c1632, ::compat_pins::tokens.k1593},
    {0x31c33f0, ::compat_pins::tokens.k1594},
    // CPR writer reads the same Devices cache, with the missing-archive path clearing its success flag.
    {0x31c2440, ::compat_pins::tokens.k1595},
    {0x292da76, ::compat_pins::tokens.k1596},
    // Stock scoped precedent: save app+0x15, disable it through the setter, open via app vt[0x178]
    // (which calls openDocument with r8b=0), then restore the original value.
    {setRecentFileTracking, ::compat_pins::tokens.k1597},
    {0x398092b, ::compat_pins::tokens.k1598},
    {0x291900c, ::compat_pins::tokens.k1599},
    // Base PSequencerApplication ctor installs 0x6100f20; concrete derived Cubase app ctor (0x394f640)
    // calls base 0x29164d0 and immediately installs 0x62fb368 (whose slots 0x178 and 0x1d0 are identical).
    {0x29164e2, ::compat_pins::tokens.k1600},
    {0x394f64d, ::compat_pins::tokens.k1601},
};

struct SlotPin { uintptr_t table; size_t offset; uintptr_t target; };
static constexpr SlotPin slotPins[] = {
    {applicationVtable, 0x1d0, saveDocument},
    {applicationVtable, 0x178, openFileService},
    {cubaseApplicationVtable, 0x1d0, saveDocument},
    {cubaseApplicationVtable, 0x178, openFileService},
    {arrangementVtable, 0xd8, arrangementSetFile},
    {arrangementVtable, 0xe0, arrangementGetFile},
    {arrangementVtable, 0xf0, documentSetDirty},
    {projectVtable, 0x130, 0x31c15e0},
    {projectRootVtable, 0x90, 0x31c33f0},
};

inline int nibble(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

// `read(address, buffer, size)` returns false on any unreadable byte. `base` is the module base for the
// live host, or the base of a section-mapped copy for the offline test.
template <class Reader>
inline bool verify(uintptr_t base, Reader&& read, const char** failure = nullptr) {
    auto fail = [&](const char* why) { if (failure) *failure = why; return false; };
    uint16_t dos = 0, machine = 0, magic = 0;
    uint32_t nt = 0, signature = 0, stamp = 0, size = 0;
    if (!base || !read(base, &dos, 2) || dos != 0x5a4d || !read(base + 0x3c, &nt, 4) || nt < 0x40 || nt > 0x1000 ||
        !read(base + nt, &signature, 4) || signature != 0x4550 || !read(base + nt + 4, &machine, 2) ||
        machine != 0x8664 || !read(base + nt + 8, &stamp, 4) || stamp != ntTimestamp ||
        !read(base + nt + 0x18, &magic, 2) || magic != 0x20b || !read(base + nt + 0x50, &size, 4) || size != imageSize)
        return fail("pe_identity_mismatch");
    for (const auto& pin : bytePins) {
        const size_t count = compat_pins::length(pin.hex);
        unsigned char actual[512]{};
        if (count > sizeof(actual) || !read(base + pin.rva, actual, count)) return fail("pin_unreadable");
        if (!count || compat_pins::compare(actual, pin.hex, count)) return fail("pin_bytes_mismatch");
    }
    for (const auto& slot : slotPins) {
        uintptr_t actual = 0;
        if (!read(base + slot.table + slot.offset, &actual, sizeof(actual)) || actual != base + slot.target)
            return fail("vtable_slot_mismatch");
    }
    if (failure) *failure = nullptr;
    return true;
}

}  // namespace p0_project_lifecycle_profile
