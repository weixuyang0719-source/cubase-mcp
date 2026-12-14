#pragma once
// Deploy 31: import-address-table redirection SCOPED TO PLUG-IN MODULES. Shared by
//   plugin_virtual_input   (drive_plugin_editor method=virtual: device-state reads answer from a virtual pointer)
//   plugin_file_activity   (observe_plugin_file_activity: which files a plug-in opens; read only)
//
// What it does: in the import tables of the named modules ONLY (never user32/kernel32 code, never the host exe, never
// another plug-in), slots whose current value is one of the wanted functions are swapped for a hook. Every hook
// forwards to the real function unless its owner says "active on this thread". Installation is all-or-nothing:
// every slot is written and READ BACK, or every slot already written is put back and the install is refused. Restore
// writes the original only where the slot still holds our hook (another hooker's later value is left alone and
// reported). Each hooked module is reference-counted for the life of the patch set, so it cannot be unloaded
// underneath a patched slot; the reference is released after restore. All PE walking runs under SEH.
//
// Not covered (reported per module as patched_slots == 0): functions resolved with GetProcAddress at plug-in start
// (no import slot) and code that calls a second module (e.g. a framework DLL not in the module list). The bridge
// module is pinned at start, so a hook pointer cached by a plug-in stays callable and forwards when inactive.
#include <windows.h>
#include <psapi.h>
#include <cstring>
#include <cwchar>
#include <cstdint>

namespace plugin_iat {

struct Want {
    const char* name;          // export name (for delay-load name matching and reporting)
    void* real[3];             // addresses an already bound slot may hold (user32 / kernel32 / kernelbase / ucrtbase)
    void* hook;                // replacement
    const char* dlls[4];       // delay-load descriptor DLL names (lowercase prefixes) for unbound delay slots
};
struct Slot { void** slot; void* original; void* hook; HMODULE module; int want; bool delay; };

static const size_t kMaxModules = 8, kMaxSlots = 192;
struct PatchSet {
    HMODULE modules[kMaxModules]{}; bool referenced[kMaxModules]{}; unsigned perModule[kMaxModules]{}; size_t moduleCount = 0;
    Slot slots[kMaxSlots]{}; size_t count = 0;
    bool installed = false;
    unsigned restored = 0, leftForeign = 0, readbackFailures = 0, writeFailures = 0;
    const char* error = nullptr;
};

inline bool lowerPrefix(const char* text, const char* prefix) {
    for (; *prefix; ++text, ++prefix) {
        char c = *text; if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (c != *prefix) return false;
    }
    return true;
}

// ---- SEH-guarded primitives (no C++ objects with destructors in these frames) ------------------------------------
inline bool sehWriteSlot(void** slot, void* value) {
    __try {
        DWORD old = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
        InterlockedExchangePointer(slot, value);
        DWORD ignored = 0; VirtualProtect(slot, sizeof(void*), old, &ignored);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
inline bool sehReadSlot(void** slot, void** out) {
    __try { *out = *static_cast<void* volatile*>(slot); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Collect slots of one module. Returns false on a malformed image (nothing recorded for it).
inline bool sehScan(HMODULE image, const Want* wants, int wantCount, Slot* out, size_t cap, size_t* count) {
    __try {
        auto* base = reinterpret_cast<unsigned char*>(image);
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
        const auto& dirImp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (dirImp.VirtualAddress && dirImp.Size) {
            for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dirImp.VirtualAddress); d->Name && d->FirstThunk; ++d) {
                auto* iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + d->FirstThunk);
                for (; iat->u1.Function; ++iat) {
                    void* current = reinterpret_cast<void*>(iat->u1.Function);
                    for (int w = 0; w < wantCount; ++w) {
                        bool match = false;
                        for (void* r : wants[w].real) if (r && r == current) match = true;
                        if (!match) continue;
                        if (*count >= cap) return true;
                        out[(*count)++] = Slot{reinterpret_cast<void**>(&iat->u1.Function), current, wants[w].hook, image, w, false};
                        break;
                    }
                }
            }
        }
        const auto& dirDelay = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
        if (dirDelay.VirtualAddress && dirDelay.Size) {
            for (auto* d = reinterpret_cast<IMAGE_DELAYLOAD_DESCRIPTOR*>(base + dirDelay.VirtualAddress); d->DllNameRVA; ++d) {
                if (!(d->Attributes.RvaBased) || !d->ImportAddressTableRVA || !d->ImportNameTableRVA) continue;
                const char* dll = reinterpret_cast<const char*>(base + d->DllNameRVA);
                auto* iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + d->ImportAddressTableRVA);
                auto* names = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + d->ImportNameTableRVA);
                for (; names->u1.AddressOfData; ++names, ++iat) {
                    if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
                    const char* fn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
                    void* current = reinterpret_cast<void*>(iat->u1.Function);
                    for (int w = 0; w < wantCount; ++w) {
                        bool match = false;
                        for (void* r : wants[w].real) if (r && r == current) match = true;   // already resolved
                        if (!match && !strcmp(fn, wants[w].name))
                            for (const char* dn : wants[w].dlls) if (dn && lowerPrefix(dll, dn)) match = true;   // still the stub
                        if (!match) continue;
                        if (*count >= cap) return true;
                        out[(*count)++] = Slot{reinterpret_cast<void**>(&iat->u1.Function), current, wants[w].hook, image, w, true};
                        break;
                    }
                }
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

inline void restore(PatchSet& p) {
    for (size_t i = p.count; i-- > 0;) {
        Slot& s = p.slots[i];
        void* now = nullptr;
        if (!sehReadSlot(s.slot, &now)) { ++p.leftForeign; continue; }
        if (now != s.hook) { ++p.leftForeign; continue; }   // someone hooked after us: leave theirs, ours forwards anyway
        if (sehWriteSlot(s.slot, s.original) && sehReadSlot(s.slot, &now) && now == s.original) ++p.restored;
        else ++p.writeFailures;
    }
    for (size_t m = 0; m < p.moduleCount; ++m) if (p.referenced[m]) { FreeLibrary(p.modules[m]); p.referenced[m] = false; }
    p.installed = false;
}

// modules[] must be plug-in modules chosen by the caller. All-or-nothing.
inline bool install(PatchSet& p, const HMODULE* modules, size_t moduleCount, const Want* wants, int wantCount) {
    p = PatchSet{};
    for (size_t m = 0; m < moduleCount && p.moduleCount < kMaxModules; ++m) {
        HMODULE held = nullptr;
        // Take a reference (no UNCHANGED_REFCOUNT): the module cannot unload while one of its slots points at us.
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(modules[m]), &held) || held != modules[m]) {
            if (held) FreeLibrary(held);
            continue;
        }
        p.modules[p.moduleCount] = held; p.referenced[p.moduleCount] = true;
        const size_t before = p.count;
        if (!sehScan(held, wants, wantCount, p.slots, kMaxSlots, &p.count)) p.count = before;
        p.perModule[p.moduleCount] = unsigned(p.count - before);
        ++p.moduleCount;
    }
    size_t written = 0;
    for (; written < p.count; ++written) {
        Slot& s = p.slots[written];
        void* back = nullptr;
        if (!sehWriteSlot(s.slot, s.hook)) { ++p.writeFailures; break; }
        if (!sehReadSlot(s.slot, &back) || back != s.hook) { ++p.readbackFailures; ++written; break; }
    }
    if (written != p.count || p.writeFailures || p.readbackFailures) {
        const size_t total = p.count; p.count = written;   // roll back exactly the ones touched
        restore(p);
        p.count = total;
        p.error = "iat_write_or_readback_failed_rolled_back";
        return false;
    }
    p.installed = true;
    return true;
}

// ---- module choice for an editor window ---------------------------------------------------------------------------
inline HMODULE moduleOf(const void* address) {
    HMODULE m = nullptr;
    if (!address || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(address), &m)) return nullptr;
    return m;
}
inline bool pathOf(HMODULE m, wchar_t* out, DWORD cap) { const DWORD n = GetModuleFileNameW(m, out, cap); return n && n < cap; }
inline bool startsWithI(const wchar_t* a, const wchar_t* prefix) { const size_t n = wcslen(prefix); return n && _wcsnicmp(a, prefix, n) == 0; }
inline void dirOf(const wchar_t* path, wchar_t* out, size_t cap) {
    wcsncpy_s(out, cap, path, _TRUNCATE);
    wchar_t* slash = wcsrchr(out, L'\\'); if (slash) slash[1] = 0; else out[0] = 0;
}
// A plug-in module: never the host exe, this bridge or a Windows module; a module inside a ".vst3" bundle (or named
// *.vst3) always counts -- Cubase ships its own VST3 plug-ins inside its install folder; any other module in the
// host's install folder tree is host code (frame windows, UI toolkit) and never counts.
inline bool containsI(const wchar_t* text, const wchar_t* part) {
    const size_t n = wcslen(part);
    for (; *text; ++text) if (!_wcsnicmp(text, part, n)) return true;
    return false;
}
inline bool pluginModule(HMODULE m) {
    if (!m || m == GetModuleHandleW(nullptr) || m == moduleOf(reinterpret_cast<const void*>(&pluginModule))) return false;
    wchar_t path[MAX_PATH * 2]{}, host[MAX_PATH * 2]{}, hostDir[MAX_PATH * 2]{}, win[MAX_PATH]{};
    if (!pathOf(m, path, MAX_PATH * 2) || !pathOf(GetModuleHandleW(nullptr), host, MAX_PATH * 2)) return false;
    if (GetSystemWindowsDirectoryW(win, MAX_PATH) && startsWithI(path, win)) return false;
    if (containsI(path, L".vst3")) return true;
    dirOf(host, hostDir, MAX_PATH * 2);
    if (hostDir[0] && startsWithI(path, hostDir)) return false;
    return true;
}
struct ModuleList { HMODULE m[kMaxModules]{}; size_t n = 0; void add(HMODULE h) { if (!h) return; for (size_t i = 0; i < n; ++i) if (m[i] == h) return; if (n < kMaxModules) m[n++] = h; } };
inline BOOL CALLBACK collectChild(HWND w, LPARAM l) {
    auto* list = reinterpret_cast<ModuleList*>(l);
    HMODULE a = reinterpret_cast<HMODULE>(GetClassLongPtrW(w, GCLP_HMODULE));
    if (pluginModule(a)) list->add(a);
    HMODULE b = moduleOf(reinterpret_cast<const void*>(GetWindowLongPtrW(w, GWLP_WNDPROC)));
    if (pluginModule(b)) list->add(b);
    return list->n < kMaxModules;
}
// The plug-in module(s) behind an editor: class module and window procedure module of the editor and every
// descendant, then every loaded module in the same folder as one of those (framework DLLs shipped with the plug-in).
inline ModuleList editorModules(HWND root) {
    ModuleList list;
    collectChild(root, reinterpret_cast<LPARAM>(&list));
    EnumChildWindows(root, collectChild, reinterpret_cast<LPARAM>(&list));
    const size_t direct = list.n;
    HMODULE all[1024]{}; DWORD needed = 0;
    if (direct && K32EnumProcessModules(GetCurrentProcess(), all, sizeof(all), &needed)) {
        const size_t total = needed / sizeof(HMODULE) < 1024 ? needed / sizeof(HMODULE) : 1024;
        for (size_t d = 0; d < direct; ++d) {
            wchar_t p[MAX_PATH * 2]{}, dir[MAX_PATH * 2]{}; if (!pathOf(list.m[d], p, MAX_PATH * 2)) continue; dirOf(p, dir, MAX_PATH * 2);
            // Deploy 34: expand only INSIDE a .vst3 bundle (framework DLLs shipped with the plug-in). A flat
            // single-file plug-in sits in the shared VST3 folder, whose siblings are OTHER plug-ins.
            if (!containsI(dir, L".vst3\\")) continue;
            for (size_t i = 0; i < total && list.n < kMaxModules; ++i) {
                wchar_t q[MAX_PATH * 2]{}, qd[MAX_PATH * 2]{};
                if (!pathOf(all[i], q, MAX_PATH * 2)) continue; dirOf(q, qd, MAX_PATH * 2);
                if (dir[0] && !_wcsicmp(dir, qd) && pluginModule(all[i])) list.add(all[i]);
            }
        }
    }
    return list;
}

}  // namespace plugin_iat
