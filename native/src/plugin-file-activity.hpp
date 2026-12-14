#pragma once
// Deploy 31: observe_plugin_file_activity -- passive "what does a preset load open?" probe. READ ONLY.
//
// Redirects, in the import tables of the editor's plug-in module(s) only (plugin-iat-hooks.hpp), the file-open
// functions: CreateFileW/A, CreateFile2, FindFirstFileW/ExW (directory scans of a browser), the CRT opens
// (_wfopen, _wfsopen, fopen, _wfopen_s, fopen_s) and ntdll NtCreateFile / NtOpenFile when imported directly. Each hook
// calls the real function FIRST, unchanged, then records path, access, disposition, result and thread into a fixed
// table (no allocation, no plug-in call, last-error preserved). Sizes are read later by the read action
// (GetFileAttributesExW on the recorded path: the bridge's own metadata read).
// Scope: threads=ui records only the host UI thread, threads=any every thread (loader threads of a plug-in).
// Lifetime: auto-removed at the deadline (UI-thread timer), on action=stop, editor close and bridge stop.
// A plug-in whose files are opened by a separate DLL not in its folder, or through a dynamically resolved pointer,
// shows fewer or no entries (patched_slots per module tells which case it is).
#include <windows.h>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <cstdio>
#include "plugin-iat-hooks.hpp"

namespace plugin_file_activity {

enum Fn { FCreateFileW, FCreateFileA, FCreateFile2, FFindFirstFileW, FFindFirstFileExW, FWfopen, FWfsopen, FFopen, FWfopenS, FFopenS,
          FNtCreateFile, FNtOpenFile, FCount };
inline const char* fnName(int f) {
    static const char* const n[] = {"CreateFileW", "CreateFileA", "CreateFile2", "FindFirstFileW", "FindFirstFileExW", "_wfopen", "_wfsopen", "fopen",
        "_wfopen_s", "fopen_s", "NtCreateFile", "NtOpenFile"};
    return f >= 0 && f < FCount ? n[f] : "?";
}
struct Entry { DWORD tick, thread, access, disposition, error; int fn; bool ok; wchar_t path[520]; };
static const size_t kMaxEntries = 512;
struct Table {
    SRWLOCK lock = SRWLOCK_INIT;
    Entry entries[kMaxEntries];
    size_t count = 0, dropped = 0;
    std::atomic<bool> active{false};
    bool anyThread = false; DWORD uiThread = 0;
    std::atomic<long> calls[FCount]{};
};
inline Table& table() { static auto* t = new Table(); return *t; }
inline bool wanted() { Table& t = table(); return t.active.load(std::memory_order_acquire) && (t.anyThread || GetCurrentThreadId() == t.uiThread); }
inline void record(int fn, const wchar_t* wpath, const char* apath, size_t wlen, DWORD access, DWORD disposition, bool ok, DWORD error) {
    Table& t = table();
    t.calls[fn].fetch_add(1, std::memory_order_relaxed);
    AcquireSRWLockExclusive(&t.lock);
    if (t.count >= kMaxEntries) { ++t.dropped; ReleaseSRWLockExclusive(&t.lock); return; }
    Entry& e = t.entries[t.count++];
    e.tick = GetTickCount(); e.thread = GetCurrentThreadId(); e.access = access; e.disposition = disposition; e.error = error; e.fn = fn; e.ok = ok; e.path[0] = 0;
    __try {
        if (wpath) { size_t n = wlen ? wlen : wcsnlen(wpath, 519); if (n > 519) n = 519; memcpy(e.path, wpath, n * sizeof(wchar_t)); e.path[n] = 0; }
        else if (apath) { const int n = MultiByteToWideChar(CP_ACP, 0, apath, -1, e.path, 519); e.path[n > 0 ? (n < 520 ? n : 519) : 0] = 0; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { e.path[0] = 0; }
    ReleaseSRWLockExclusive(&t.lock);
}

// ---- real functions ---------------------------------------------------------------------------------------------------
struct UnicodeString { USHORT Length, MaximumLength; PWSTR Buffer; };
struct ObjectAttributes { ULONG Length; HANDLE RootDirectory; UnicodeString* ObjectName; ULONG Attributes; PVOID SecurityDescriptor; PVOID SecurityQualityOfService; };
using NtCreateFileFn = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, ObjectAttributes*, PVOID, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
using NtOpenFileFn = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, ObjectAttributes*, PVOID, ULONG, ULONG);
using CreateFile2Fn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, DWORD, void*);
struct Real {
    decltype(&CreateFileW) createFileW = nullptr; decltype(&CreateFileA) createFileA = nullptr; CreateFile2Fn createFile2 = nullptr;
    decltype(&FindFirstFileW) findFirstFileW = nullptr; decltype(&FindFirstFileExW) findFirstFileExW = nullptr;
    FILE*(__cdecl* wfopen)(const wchar_t*, const wchar_t*) = nullptr; FILE*(__cdecl* wfsopen)(const wchar_t*, const wchar_t*, int) = nullptr;
    FILE*(__cdecl* fopen)(const char*, const char*) = nullptr; errno_t(__cdecl* wfopenS)(FILE**, const wchar_t*, const wchar_t*) = nullptr;
    errno_t(__cdecl* fopenS)(FILE**, const char*, const char*) = nullptr; NtCreateFileFn ntCreateFile = nullptr; NtOpenFileFn ntOpenFile = nullptr;
    void* alt[FCount][2]{};   // other addresses a bound slot may hold (kernel32 vs kernelbase)
};
inline Real& real() {
    static Real r = [] {
        Real x;
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll"), kb = GetModuleHandleW(L"kernelbase.dll"), crt = GetModuleHandleW(L"ucrtbase.dll"), nt = GetModuleHandleW(L"ntdll.dll");
        auto get = [](HMODULE m, const char* n) { return m ? reinterpret_cast<void*>(GetProcAddress(m, n)) : nullptr; };
        auto both = [&](int f, const char* n) { void* a = get(kb, n); void* b = get(k32, n); x.alt[f][0] = a; x.alt[f][1] = b; return a ? a : b; };
        x.createFileW = reinterpret_cast<decltype(x.createFileW)>(both(FCreateFileW, "CreateFileW"));
        x.createFileA = reinterpret_cast<decltype(x.createFileA)>(both(FCreateFileA, "CreateFileA"));
        x.createFile2 = reinterpret_cast<CreateFile2Fn>(both(FCreateFile2, "CreateFile2"));
        x.findFirstFileW = reinterpret_cast<decltype(x.findFirstFileW)>(both(FFindFirstFileW, "FindFirstFileW"));
        x.findFirstFileExW = reinterpret_cast<decltype(x.findFirstFileExW)>(both(FFindFirstFileExW, "FindFirstFileExW"));
        x.wfopen = reinterpret_cast<decltype(x.wfopen)>(x.alt[FWfopen][0] = get(crt, "_wfopen"));
        x.wfsopen = reinterpret_cast<decltype(x.wfsopen)>(x.alt[FWfsopen][0] = get(crt, "_wfsopen"));
        x.fopen = reinterpret_cast<decltype(x.fopen)>(x.alt[FFopen][0] = get(crt, "fopen"));
        x.wfopenS = reinterpret_cast<decltype(x.wfopenS)>(x.alt[FWfopenS][0] = get(crt, "_wfopen_s"));
        x.fopenS = reinterpret_cast<decltype(x.fopenS)>(x.alt[FFopenS][0] = get(crt, "fopen_s"));
        x.ntCreateFile = reinterpret_cast<NtCreateFileFn>(x.alt[FNtCreateFile][0] = get(nt, "NtCreateFile"));
        x.ntOpenFile = reinterpret_cast<NtOpenFileFn>(x.alt[FNtOpenFile][0] = get(nt, "NtOpenFile"));
        return x;
    }();
    return r;
}

// ---- hooks (real call first; record only when wanted; last error preserved) ------------------------------------------------
inline HANDLE WINAPI hCreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD fl, HANDLE t) {
    HANDLE h = real().createFileW(p, a, s, sa, d, fl, t);
    if (wanted()) { const DWORD e = GetLastError(); record(FCreateFileW, p, nullptr, 0, a, d, h != INVALID_HANDLE_VALUE, h != INVALID_HANDLE_VALUE ? 0 : e); SetLastError(e); }
    return h;
}
inline HANDLE WINAPI hCreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD fl, HANDLE t) {
    HANDLE h = real().createFileA(p, a, s, sa, d, fl, t);
    if (wanted()) { const DWORD e = GetLastError(); record(FCreateFileA, nullptr, p, 0, a, d, h != INVALID_HANDLE_VALUE, h != INVALID_HANDLE_VALUE ? 0 : e); SetLastError(e); }
    return h;
}
inline HANDLE WINAPI hCreateFile2(LPCWSTR p, DWORD a, DWORD s, DWORD d, void* x) {
    HANDLE h = real().createFile2(p, a, s, d, x);
    if (wanted()) { const DWORD e = GetLastError(); record(FCreateFile2, p, nullptr, 0, a, d, h != INVALID_HANDLE_VALUE, h != INVALID_HANDLE_VALUE ? 0 : e); SetLastError(e); }
    return h;
}
inline HANDLE WINAPI hFindFirstFileW(LPCWSTR p, LPWIN32_FIND_DATAW fd) {
    HANDLE h = real().findFirstFileW(p, fd);
    if (wanted()) { const DWORD e = GetLastError(); record(FFindFirstFileW, p, nullptr, 0, 0, 0, h != INVALID_HANDLE_VALUE, h != INVALID_HANDLE_VALUE ? 0 : e); SetLastError(e); }
    return h;
}
inline HANDLE WINAPI hFindFirstFileExW(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID fd, FINDEX_SEARCH_OPS o, LPVOID f, DWORD fl) {
    HANDLE h = real().findFirstFileExW(p, l, fd, o, f, fl);
    if (wanted()) { const DWORD e = GetLastError(); record(FFindFirstFileExW, p, nullptr, 0, 0, 0, h != INVALID_HANDLE_VALUE, h != INVALID_HANDLE_VALUE ? 0 : e); SetLastError(e); }
    return h;
}
inline FILE* __cdecl hWfopen(const wchar_t* p, const wchar_t* m) { FILE* r = real().wfopen(p, m); if (wanted()) record(FWfopen, p, nullptr, 0, 0, 0, r != nullptr, r ? 0 : 1); return r; }
inline FILE* __cdecl hWfsopen(const wchar_t* p, const wchar_t* m, int sh) { FILE* r = real().wfsopen(p, m, sh); if (wanted()) record(FWfsopen, p, nullptr, 0, 0, 0, r != nullptr, r ? 0 : 1); return r; }
inline FILE* __cdecl hFopen(const char* p, const char* m) { FILE* r = real().fopen(p, m); if (wanted()) record(FFopen, nullptr, p, 0, 0, 0, r != nullptr, r ? 0 : 1); return r; }
inline errno_t __cdecl hWfopenS(FILE** o, const wchar_t* p, const wchar_t* m) { errno_t r = real().wfopenS(o, p, m); if (wanted()) record(FWfopenS, p, nullptr, 0, 0, 0, r == 0, DWORD(r)); return r; }
inline errno_t __cdecl hFopenS(FILE** o, const char* p, const char* m) { errno_t r = real().fopenS(o, p, m); if (wanted()) record(FFopenS, nullptr, p, 0, 0, 0, r == 0, DWORD(r)); return r; }
inline void recordNt(int fn, ObjectAttributes* oa, ACCESS_MASK a, ULONG d, LONG st) {
    const wchar_t* b = nullptr; size_t n = 0;
    __try { if (oa && oa->ObjectName && oa->ObjectName->Buffer) { b = oa->ObjectName->Buffer; n = oa->ObjectName->Length / sizeof(wchar_t); } } __except (EXCEPTION_EXECUTE_HANDLER) { b = nullptr; }
    record(fn, b, nullptr, b ? (n ? n : 1) : 0, a, d, st >= 0, st >= 0 ? 0 : DWORD(st));
}
inline LONG NTAPI hNtCreateFile(PHANDLE h, ACCESS_MASK a, ObjectAttributes* oa, PVOID io, PLARGE_INTEGER sz, ULONG at, ULONG sh, ULONG d, ULONG o, PVOID ea, ULONG el) {
    const LONG st = real().ntCreateFile(h, a, oa, io, sz, at, sh, d, o, ea, el);
    if (wanted()) { const DWORD e = GetLastError(); recordNt(FNtCreateFile, oa, a, d, st); SetLastError(e); }
    return st;
}
inline LONG NTAPI hNtOpenFile(PHANDLE h, ACCESS_MASK a, ObjectAttributes* oa, PVOID io, ULONG sh, ULONG o) {
    const LONG st = real().ntOpenFile(h, a, oa, io, sh, o);
    if (wanted()) { const DWORD e = GetLastError(); recordNt(FNtOpenFile, oa, a, 0, st); SetLastError(e); }
    return st;
}

inline const plugin_iat::Want* wants(int* n) {
    static plugin_iat::Want w[FCount];
    static bool built = false;
    if (!built) {
        Real& r = real();
        auto set = [&](int f, void* hook, const char* d0, const char* d1, const char* d2) {
            w[f] = plugin_iat::Want{fnName(f), {r.alt[f][0], r.alt[f][1], nullptr}, hook, {d0, d1, d2, nullptr}};
        };
        const char* k = "kernel32"; const char* kb = "kernelbase"; const char* af = "api-ms-win-core-file";
        set(FCreateFileW, reinterpret_cast<void*>(&hCreateFileW), k, kb, af);
        set(FCreateFileA, reinterpret_cast<void*>(&hCreateFileA), k, kb, af);
        set(FCreateFile2, reinterpret_cast<void*>(&hCreateFile2), k, kb, af);
        set(FFindFirstFileW, reinterpret_cast<void*>(&hFindFirstFileW), k, kb, af);
        set(FFindFirstFileExW, reinterpret_cast<void*>(&hFindFirstFileExW), k, kb, af);
        const char* crt = "ucrtbase"; const char* acrt = "api-ms-win-crt-stdio";
        set(FWfopen, reinterpret_cast<void*>(&hWfopen), crt, acrt, nullptr);
        set(FWfsopen, reinterpret_cast<void*>(&hWfsopen), crt, acrt, nullptr);
        set(FFopen, reinterpret_cast<void*>(&hFopen), crt, acrt, nullptr);
        set(FWfopenS, reinterpret_cast<void*>(&hWfopenS), crt, acrt, nullptr);
        set(FFopenS, reinterpret_cast<void*>(&hFopenS), crt, acrt, nullptr);
        set(FNtCreateFile, reinterpret_cast<void*>(&hNtCreateFile), "ntdll", nullptr, nullptr);
        set(FNtOpenFile, reinterpret_cast<void*>(&hNtOpenFile), "ntdll", nullptr, nullptr);
        built = true;
    }
    *n = FCount;
    return w;
}

// ---- observation ------------------------------------------------------------------------------------------------------------
struct Observation {
    unsigned long long number = 0; HWND editor = nullptr;
    plugin_iat::PatchSet patches; plugin_iat::ModuleList modules;
    bool running = false; DWORD startedAt = 0, deadline = 0, endedAt = 0; const char* endReason = nullptr;
    UINT_PTR timer = 0;
};
inline Observation& current() { static auto* o = new Observation(); return *o; }
inline void stop(const char* why) {
    Observation& o = current();
    if (o.timer) { KillTimer(nullptr, o.timer); o.timer = 0; }
    if (!o.running) return;
    table().active.store(false, std::memory_order_release);
    if (o.patches.installed) plugin_iat::restore(o.patches);
    o.running = false; o.endedAt = GetTickCount(); o.endReason = why;
}
inline void CALLBACK expire(HWND, UINT, UINT_PTR id, DWORD) {
    Observation& o = current();
    if (id != o.timer) { KillTimer(nullptr, id); return; }
    if (int(GetTickCount() - o.deadline) >= 0) stop("deadline");
}
// Returns nullptr or the refusal. explicitModules for tests.
inline const char* start(HWND editor, unsigned durationMs, bool anyThread, unsigned long long number, const HMODULE* explicitModules = nullptr, size_t explicitCount = 0) {
    Observation& o = current();
    if (o.running) return "a_file_activity_observation_is_running_stop_it_first";
    if (durationMs < 100 || durationMs > 120000) return "duration_ms_100_to_120000";
    o = Observation{};
    if (explicitModules) for (size_t i = 0; i < explicitCount; ++i) o.modules.add(explicitModules[i]);
    else o.modules = plugin_iat::editorModules(editor);
    if (!o.modules.n) return "no_plugin_module_found_for_the_editor";
    Table& t = table();
    AcquireSRWLockExclusive(&t.lock); t.count = 0; t.dropped = 0; ReleaseSRWLockExclusive(&t.lock);
    for (auto& c : t.calls) c.store(0);
    t.anyThread = anyThread; t.uiThread = GetCurrentThreadId();
    int n = 0; const plugin_iat::Want* w = wants(&n);
    if (!plugin_iat::install(o.patches, o.modules.m, o.modules.n, w, n)) return o.patches.error ? o.patches.error : "install_failed";
    o.timer = SetTimer(nullptr, 0, 250, expire);
    if (!o.timer) { plugin_iat::restore(o.patches); return "ui_thread_timer_unavailable"; }
    o.number = number; o.editor = editor; o.running = true; o.startedAt = GetTickCount(); o.deadline = o.startedAt + durationMs;
    t.active.store(true, std::memory_order_release);
    return nullptr;
}
struct TeardownGuard { ~TeardownGuard() { if (current().running) { table().active.store(false); if (current().patches.installed) plugin_iat::restore(current().patches); } } };
inline TeardownGuard teardownAtUnload;

}  // namespace plugin_file_activity
