#pragma once
// Deploy 36/37. Real host primitives for bridge-edit-ambient.hpp (Cubase 15.0.30). Every address is pinned (vtable
// slots or leading code bytes) at open; every native call is SEH-guarded through bridge_edit::sehFilter (a fault is
// recorded as a HOST FAULT and the transaction makes no further host call).
//
// Layout (disassembled, build 37): the aggregate object's constructor 0x3183690 writes the primary vtable 0x61d3b68 at
// base+0, the edit-aggregate interface vtable 0x61d3c30 at base+0x10 (= the iface the broker returns), mode at
// base+0x20 (= iface+0x10), creation mode at base+0x24, macro at base+0x28 (= iface+0x18).
// 0x3183740(base, cmd): mode 0 append only; mode 1 -> 0x316b430(cmd) [setState(0); ok = do(); if ok setState(1)]
// and append the cmd WHATEVER ok was; mode 2 execute then release.
#include "bridge-edit-ambient.hpp"

namespace bridge_edit_host {

static uintptr_t image() { return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)); }
static bool codeIs(uintptr_t rva, const unsigned char* bytes, size_t n) {
    unsigned char have[32]{};
    return n <= sizeof(have) && nativeWindowContextRead(image() + rva, have, n) && ! compat_pins::compare(have, bytes, n);
}
static bool vtIs(void* object, uintptr_t vtRva) {
    void* vt = nullptr;
    return object && nativePointerAt(object, 0, &vt) && reinterpret_cast<uintptr_t>(vt) == image() + vtRva;
}
static bool slotIs(void* object, int index, uintptr_t rva) {
    void *vt = nullptr, *fn = nullptr;
    return nativePointerAt(object, 0, &vt) && nativePointerAt(vt, size_t(index) * sizeof(void*), &fn) &&
           reinterpret_cast<uintptr_t>(fn) == image() + rva;
}

static bool profile() {
    static constexpr const auto& add = ::compat_pins::tokens.k136;  // 0x3183740
    static constexpr const auto& exec = ::compat_pins::tokens.k137;  // 0x316b430
    static constexpr const auto& alloc = ::compat_pins::tokens.k138;                                // 0x4ccb324
    static constexpr const auto& entry = ::compat_pins::tokens.k139;  // 0x46aa870
    static constexpr const auto& label = ::compat_pins::tokens.k140;              // 0x46aaaa0
    static constexpr const auto& undo = ::compat_pins::tokens.k141;   // 0x316e420
    static constexpr const auto& state = ::compat_pins::tokens.k142;  // 0x316e8f0
    return codeIs(0x3183740, add, sizeof(add)) && codeIs(0x316b430, exec, sizeof(exec)) && codeIs(0x4ccb324, alloc, sizeof(alloc)) &&
           codeIs(0x46aa870, entry, sizeof(entry)) && codeIs(0x46aaaa0, label, sizeof(label)) && codeIs(0x316e420, undo, sizeof(undo)) &&
           codeIs(0x316e8f0, state, sizeof(state));
}
// L7: the base (iface - 0x10) carries the primary vtable the constructor 0x3183690 writes.
static bool aggregateProfile(void* edit) {
    void* base = edit ? reinterpret_cast<unsigned char*>(edit) - 0x10 : nullptr;
    return vtIs(edit, 0x61d3c30) && vtIs(base, 0x61d3b68) && slotIs(edit, 3, 0x31838a0) && slotIs(edit, 4, 0x31838d0) && slotIs(edit, 5, 0x31839b0);
}
static bool readMode(void* edit, int32_t& mode) { return nativeWindowContextRead(reinterpret_cast<uintptr_t>(edit) + 0x10, &mode, 4); }

static bool sehSetMode(void* edit, int mode) {
    __try { using F = Result (*)(void*, int); return slot<F>(edit, 3)(edit, mode) == OK; }
    __except (bridge_edit::sehFilter(GetExceptionInformation(), "aggregate_setMode")) { return false; }
}
static void sehRelease(void* unknown, const char* where) {
    __try { if (unknown) reinterpret_cast<BridgeUnknown*>(unknown)->release(); }
    __except (bridge_edit::sehFilter(GetExceptionInformation(), where)) {}
}
static bool openAggregate(void** out, int* originalMode) {
    *out = nullptr; *originalMode = 0;
    if (!liveBroker || !profile()) return false;
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    BridgeUnknown* edit = nullptr;
    if (slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, reinterpret_cast<void**>(&edit)) != OK || !edit) return false;
    void* macro = nullptr;
    int32_t before = -1;
    if (!aggregateProfile(edit) || !nativePointerAt(edit, 0x18, &macro) || macro || !readMode(edit, before)) { sehRelease(edit, "aggregate_release"); return false; }
    if (!sehSetMode(edit, 1)) { sehRelease(edit, "aggregate_release"); return false; }
    int32_t mode = -1;
    if (!readMode(edit, mode) || mode != 1) { sehSetMode(edit, before); sehRelease(edit, "aggregate_release"); return false; }
    *out = edit; *originalMode = before;
    return true;
}
static void releaseAggregate(void* edit, int originalMode) {   // M3: restore the mode the broker handed us
    void* macro = nullptr;
    if (nativePointerAt(edit, 0x18, &macro) && !macro) sehSetMode(edit, originalMode);
    sehRelease(edit, "aggregate_release");
}
static bool sameClass(void* edit) { return aggregateProfile(edit); }
static bool ambientModeIsExecute(void* edit) { int32_t m = -1; return readMode(edit, m) && m == 1; }
static void* takeQueued(void* edit) {
    void* macro = nullptr;
    if (!nativePointerAt(edit, 0x18, &macro) || !macro) return nullptr;
    *reinterpret_cast<void**>(reinterpret_cast<unsigned char*>(edit) + 0x18) = nullptr;   // Submit does the same
    return macro;
}
static bool addExecuted(void* aggregate, void* macro) {
    __try {
        using F = void (*)(void*, void*);
        reinterpret_cast<F>(image() + 0x3183740)(reinterpret_cast<unsigned char*>(aggregate) - 0x10, macro);   // takes the reference
        return true;
    } __except (bridge_edit::sehFilter(GetExceptionInformation(), "ambient_join_0x3183740")) { return false; }
}
// The state query the host's own macro undo uses on every child (0x316e49d: [child+0x10]->vt[0x20]()).
// N8 (build 38): the child must be the stock MMacroCommand (vt 0x5ee1460, the class 0x316c160 creates for every
// aggregate) before the virtual call; any other class answers -2 (not done = failed child = rollback only).
static int sehChildState(void* child) {
    __try {
        void* iface = reinterpret_cast<unsigned char*>(child) + 0x10;
        using F = int (*)(void*);
        return slot<F>(iface, 4)(iface);
    } __except (bridge_edit::sehFilter(GetExceptionInformation(), "child_state")) { return -1; }
}
static int childState(void* child) {
    if (!child || !vtIs(child, 0x5ee1460)) return -2;
    return sehChildState(child);
}
static bool ambientMacroClassOk(void* aggregate) {
    void* macro = nullptr;
    return nativePointerAt(aggregate, 0x18, &macro) && macro && vtIs(macro, 0x5ee1460) && slotIs(macro, 0xd0 / 8, 0x316e420) &&
           slotIs(macro, 0xe0 / 8, 0x316e8f0);
}
static void* sehShadow(const wchar_t* label) {
    __try {
        using New = void* (*)(size_t);
        using Ctor = void* (*)(void*, void*, void*);
        using Label = void (*)(void*, const wchar_t*);
        void* mem = reinterpret_cast<New>(image() + 0x4ccb324)(0xc0);
        if (!mem) return nullptr;
        void* entry = reinterpret_cast<Ctor>(image() + 0x46aa870)(mem, nullptr, nullptr);
        reinterpret_cast<Label>(image() + 0x46aaaa0)(entry, label);
        *reinterpret_cast<int32_t*>(reinterpret_cast<unsigned char*>(entry) + 0x40) = 1;   // done, never pushed
        return entry;
    } __except (bridge_edit::sehFilter(GetExceptionInformation(), "shadow_entry")) { return nullptr; }
}
static void* newShadow(const wchar_t* label) {
    void* e = sehShadow(label);
    if (e && !supportedHistoryEntry(e)) { sehRelease(e, "shadow_release"); return nullptr; }   // L4: no leak
    return e;
}
static void releaseEntry(void* e) { sehRelease(e, "shadow_release"); }
static bool submitAmbient(void* aggregate, void* project, const wchar_t* label) {
    __try { using F = void (*)(void*, void*, const wchar_t*); slot<F>(aggregate, 4)(aggregate, project, label); return true; }
    __except (bridge_edit::sehFilter(GetExceptionInformation(), "ambient_submit")) { return false; }
}
static bool hasAmbientMacro(void* aggregate) { void* m = nullptr; return nativePointerAt(aggregate, 0x18, &m) && m; }
static bool sehRollback(void* macro) {
    __try {
        using Undo = bool (*)(void*);
        using State = void (*)(void*, int);
        slot<Undo>(macro, 0xd0 / 8)(macro);          // MMacroCommand undo: children with state 1, in reverse (0x316e420)
        slot<State>(macro, 0xe0 / 8)(macro, 2);      // undone
        return true;
    } __except (bridge_edit::sehFilter(GetExceptionInformation(), "ambient_rollback")) { return false; }
}
static bool rollbackAmbient(void* aggregate) {
    void* macro = nullptr;
    if (!nativePointerAt(aggregate, 0x18, &macro) || !macro) return true;
    if (!vtIs(macro, 0x5ee1460) || !slotIs(macro, 0xd0 / 8, 0x316e420) || !slotIs(macro, 0xe0 / 8, 0x316e8f0)) return false;   // left in place (H2)
    const bool ok = sehRollback(macro);
    if (!ok) return false;                            // host fault: leave everything as it is
    *reinterpret_cast<void**>(reinterpret_cast<unsigned char*>(aggregate) + 0x18) = nullptr;
    sehRelease(macro, "ambient_macro_release");
    return true;
}
static void retainProject(void* p) {
    __try { reinterpret_cast<BridgeUnknown*>(p)->addRef(); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "project_addref")) {}
}
static void releaseProject(void* p) { sehRelease(p, "project_release"); }
static void originalSubmit(void* edit, void* project, const wchar_t* label) {
    using Submit = void (*)(void*, void*, const wchar_t*);
    slot<Submit>(edit, 4)(edit, project, label);
}

}  // namespace bridge_edit_host

namespace bridge_transaction {
static const bridge_edit::Native* editNative() {
    using namespace bridge_edit_host;
    static const bridge_edit::Native n{openAggregate, releaseAggregate, takeQueued, sameClass, ambientModeIsExecute, addExecuted, childState,
                                       ambientMacroClassOk, newShadow, releaseEntry, submitAmbient, rollbackAmbient, hasAmbientMacro,
                                       retainProject, releaseProject, originalSubmit};
    return &n;
}
}  // namespace bridge_transaction
