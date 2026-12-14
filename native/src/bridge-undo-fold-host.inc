#pragma once
// Deploy 35. Real host primitives for bridge-undo-fold.hpp (Cubase 15.0.30 only; every address pinned below and
// re-checked on each open). Every native call is SEH-guarded; a fault reports false and the fold stops.
#include "bridge-undo-fold.hpp"
#include "bridge-edit-ambient.hpp"

namespace bridge_undo_fold_host {

static uintptr_t image() { return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)); }

static bool codeIs(uintptr_t rva, const unsigned char* bytes, size_t n) {
    unsigned char have[32]{};
    return n <= sizeof(have) && nativeWindowContextRead(image() + rva, have, n) && ! compat_pins::compare(have, bytes, n);
}

// History vtable 0x6649e50 slots 7/10/14 and the two entry routines, as disassembled from Cubase15.exe.
static bool profile(void* history) {
    void* vt = nullptr;
    if (!nativePointerAt(history, 0, &vt) || reinterpret_cast<uintptr_t>(vt) != image() + 0x6649e50) return false;
    const struct { size_t slot; uintptr_t rva; } slots[] = {{4, 0x4a775f0}, {5, 0x4a77820}, {7, 0x4a77a50}, {8, 0x4a77a70}, {10, 0x4a77b30}, {14, 0x4a77db0}};
    for (const auto& s : slots) {
        void* fn = nullptr;
        if (!nativePointerAt(vt, s.slot * sizeof(void*), &fn) || reinterpret_cast<uintptr_t>(fn) != image() + s.rva) return false;
    }
    static constexpr const auto& move = ::compat_pins::tokens.k143;
    static constexpr const auto& label = ::compat_pins::tokens.k140;
    static constexpr const auto& unlink = ::compat_pins::tokens.k144;
    return codeIs(0x46abb50, move, sizeof(move)) && codeIs(0x46aaaa0, label, sizeof(label)) && codeIs(0x4a87570, unlink, sizeof(unlink));
}

static bool entryLifetime(void* entry) {
    void *vt = nullptr, *add = nullptr, *rel = nullptr;
    return supportedHistoryEntry(entry) && nativePointerAt(entry, 0, &vt) && nativePointerAt(vt, 8, &add) && nativePointerAt(vt, 16, &rel) &&
           reinterpret_cast<uintptr_t>(add) == image() + 0x39c19a0 && reinterpret_cast<uintptr_t>(rel) == image() + 0x39c19c0;
}

static bool sehFlag(void* history, int slotIndex) {
    __try { using F = bool (*)(void*); return slot<F>(history, slotIndex)(history); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) { return true; }
}
static void* sehTop(void* history) {
    // The REAL stack top, never a shadow (this file is excluded from the d36 codemod).
    __try { using F = void* (*)(void*); return slot<F>(history, 7)(history); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) { return nullptr; }
}
static void* sehNodeEntry(void* node) {
    __try { using F = void* (*)(void*); return slot<F>(node, 1)(node); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) { return reinterpret_cast<void*>(1); }
}
static bool sehMove(void* into, void* from) {
    __try { using F = bool (*)(void*, void*); reinterpret_cast<F>(image() + 0x46abb50)(into, from); return true; }
    __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) { return false; }
}
static bool sehLabel(void* entry, const wchar_t* text) {
    __try { using F = void (*)(void*, const wchar_t*); reinterpret_cast<F>(image() + 0x46aaaa0)(entry, text); return true; }
    __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) { return false; }
}
static bool sehRemove(void* history, void* entry) {
    __try { using F = bool (*)(void*, void*); return slot<F>(history, 10)(history, entry); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) { return false; }
}
static bool sehAddRef(void* entry) {
    __try { reinterpret_cast<BridgeUnknown*>(entry)->addRef(); return true; } __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) { return false; }
}
static void sehRelease(void* entry) {
    __try { reinterpret_cast<BridgeUnknown*>(entry)->release(); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) {}
}

static bool open(bridge_undo_fold::Session& s) {
    s = bridge_undo_fold::Session{};
    BridgeUnknown* project = currentProjectOwned();
    if (!project) { s.openError = "no_current_project"; return false; }
    const char* why = nullptr;
    void* history = checkedProjectHistory(project, &why);
    if (!history) { project->release(); s.openError = why ? why : "project_history_unavailable"; return false; }
    void* top = sehTop(history);
    if (top && !(entryLifetime(top) && sehAddRef(top))) { project->release(); s.openError = "unsupported_pre_transaction_history_entry"; return false; }
    s.project = project; s.history = history; s.preTop = top;
    if (!profile(history)) s.openError = "unsupported_history_fold_profile";
    else if (sehFlag(history, 14)) s.openError = "history_inhibited_or_grouped_at_open";
    else s.bracketable = true;
    return true;
}
static void close(bridge_undo_fold::Session& s) {
    if (s.preTop) sehRelease(s.preTop);
    if (s.project) reinterpret_cast<BridgeUnknown*>(s.project)->release();
    s = bridge_undo_fold::Session{};
}
static bool sameHistory(const bridge_undo_fold::Session& s) {
    BridgeUnknown* now = currentProjectOwned();
    const char* why = nullptr;
    const bool same = now && now == s.project && checkedProjectHistory(now, &why) == s.history;
    if (now) now->release();
    return same;
}
static unsigned pending() { return collectNativeActivationPending().count; }
static bool inhibited(void* h) { return sehFlag(h, 14); }
static void* top(void* h) { return sehTop(h); }
static void* currentNode(void* h) { void* n = nullptr; return nativePointerAt(h, 0x88, &n) ? n : nullptr; }
static void* olderNode(void* n) { void* o = nullptr; return nativePointerAt(n, 0x10, &o) ? o : nullptr; }
static void* nodeEntry(void* n) { return sehNodeEntry(n); }   // 1 = fault: never matches, never foldable
static bool foldable(void* e) {
    int32_t state = 0;
    return entryLifetime(e) && nativeWindowContextRead(reinterpret_cast<uintptr_t>(e) + 0x40, &state, 4) && state == 1;
}
static bool retain(void* e) { return entryLifetime(e) && sehAddRef(e); }
static void release(void* e) { sehRelease(e); }
static bool move(void* into, void* from) { return sehMove(into, from); }
static bool label(void* e, const wchar_t* t) { return sehLabel(e, t); }
static bool remove(void* h, void* e) { return sehRemove(h, e); }
static bool labelled(void* e, const wchar_t* t) { return ownedHistoryLabel(e, t, 1); }
static void* sehRedoTop(void* h) {
    __try { using F = void* (*)(void*); return slot<F>(h, 8)(h); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_redo_top")) { return reinterpret_cast<void*>(1); }
}
static bool sehUndo(void* h) {
    __try { using F = bool (*)(void*); return slot<F>(h, 5)(h); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "history_fold_host")) { return false; }
}
static void* redoTop(void* h) { return profile(h) ? sehRedoTop(h) : reinterpret_cast<void*>(1); }
static bool undo(void* h) { return profile(h) && sehUndo(h); }

}  // namespace bridge_undo_fold_host

namespace bridge_transaction {
static const bridge_undo_fold::Host& undoHost() {
    using namespace bridge_undo_fold_host;
    static const bridge_undo_fold::Host h{open, close, sameHistory, pending, inhibited, top, currentNode, olderNode, nodeEntry,
                                          foldable, retain, release, move, label, remove, labelled, redoTop, undo};
    return h;
}
}  // namespace bridge_transaction
