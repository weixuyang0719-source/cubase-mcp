#pragma once
// Deploy 31: drive_plugin_editor method=virtual -- window messages a plug-in framework BELIEVES, without touching the
// real cursor, the foreground window or any other application.
//
// Why posted messages were ignored (inference from the build-30 live result on Nexus and the framework sources):
//   * the message parameters say "the mouse is at (x,y) in this window", but the plug-in also asks the SYSTEM:
//     GetMessagePos / GetCursorPos (where is the pointer: far away), WindowFromPoint (which window is under it: not
//     ours), GetAsyncKeyState(VK_LBUTTON) (is the button down: no), GetForegroundWindow / GetActiveWindow / GetFocus
//     (are we the active editor: no) -- and drops the event when the answers disagree;
//   * TrackMouseEvent(TME_LEAVE) on the first move posts WM_MOUSELEAVE AT ONCE when the real pointer is elsewhere,
//     so the framework believes the pointer left before the button message arrives;
//   * WM_CHAR from TranslateMessage depends on the real keyboard state.
// Nexus.vst3 imports exactly these through its import table (measured offline: GetCursorPos, GetMessagePos,
// GetAsyncKeyState, GetKeyboardState, GetForegroundWindow, GetFocus, GetActiveWindow, GetCapture, WindowFromPoint,
// TrackMouseEvent, GetMessageExtraInfo, GetMessageTime; not GetKeyState / GetPhysicalCursorPos / raw input).
//
// The virtual method therefore (1) redirects those import slots of the plug-in module(s) only (plugin-iat-hooks.hpp),
// (2) answers them from a virtual device state -- ONLY on the host UI thread and ONLY while a sequence runs; every
// other caller and every other time gets the real function -- and (3) delivers the messages a real pointer/keyboard
// would produce, synchronously, one atom per UI tick. Everything is put back at sequence end, abort, editor close and
// bridge stop; a static destructor restores as a last resort at module teardown.
#include <windows.h>
#include <atomic>
#include <cstring>
#include "plugin-iat-hooks.hpp"

namespace plugin_virtual_input {

enum Api { ApiGetCursorPos, ApiGetPhysicalCursorPos, ApiGetMessagePos, ApiGetMessageTime, ApiGetAsyncKeyState, ApiGetKeyState,
           ApiGetKeyboardState, ApiGetForegroundWindow, ApiGetActiveWindow, ApiGetFocus, ApiGetCapture, ApiWindowFromPoint,
           ApiTrackMouseEvent, ApiGetMessageExtraInfo, ApiCount };
inline const char* apiName(int a) {
    static const char* const n[] = {"GetCursorPos", "GetPhysicalCursorPos", "GetMessagePos", "GetMessageTime", "GetAsyncKeyState", "GetKeyState",
        "GetKeyboardState", "GetForegroundWindow", "GetActiveWindow", "GetFocus", "GetCapture", "WindowFromPoint", "TrackMouseEvent", "GetMessageExtraInfo"};
    return a >= 0 && a < ApiCount ? n[a] : "?";
}

struct State {
    std::atomic<bool> active{false};
    DWORD thread = 0;
    HWND root = nullptr, focus = nullptr, capture = nullptr, tracked = nullptr;
    POINT cursor{};
    BYTE keys[256]{};
    std::atomic<long> calls[ApiCount]{};
};
inline State& state() { static auto* s = new State(); return *s; }
inline bool on() { State& s = state(); return s.active.load(std::memory_order_acquire) && GetCurrentThreadId() == s.thread; }
inline void count(Api a) { state().calls[a].fetch_add(1, std::memory_order_relaxed); }
inline bool inside(HWND w) { State& s = state(); return w && s.root && (w == s.root || IsChild(s.root, w)); }

// ---- real functions (resolved once from user32) ---------------------------------------------------------------------
struct Real {
    BOOL(WINAPI* getCursorPos)(LPPOINT) = nullptr; BOOL(WINAPI* getPhysicalCursorPos)(LPPOINT) = nullptr;
    DWORD(WINAPI* getMessagePos)() = nullptr; LONG(WINAPI* getMessageTime)() = nullptr;
    SHORT(WINAPI* getAsyncKeyState)(int) = nullptr; SHORT(WINAPI* getKeyState)(int) = nullptr; BOOL(WINAPI* getKeyboardState)(PBYTE) = nullptr;
    HWND(WINAPI* getForegroundWindow)() = nullptr; HWND(WINAPI* getActiveWindow)() = nullptr; HWND(WINAPI* getFocus)() = nullptr; HWND(WINAPI* getCapture)() = nullptr;
    HWND(WINAPI* windowFromPoint)(POINT) = nullptr; BOOL(WINAPI* trackMouseEvent)(LPTRACKMOUSEEVENT) = nullptr; LPARAM(WINAPI* getMessageExtraInfo)() = nullptr;
};
inline Real& real() {
    static Real r = [] {
        Real x; HMODULE u = GetModuleHandleW(L"user32.dll");
        auto get = [u](const char* n) { return u ? reinterpret_cast<void*>(GetProcAddress(u, n)) : nullptr; };
        x.getCursorPos = reinterpret_cast<decltype(x.getCursorPos)>(get("GetCursorPos"));
        x.getPhysicalCursorPos = reinterpret_cast<decltype(x.getPhysicalCursorPos)>(get("GetPhysicalCursorPos"));
        x.getMessagePos = reinterpret_cast<decltype(x.getMessagePos)>(get("GetMessagePos"));
        x.getMessageTime = reinterpret_cast<decltype(x.getMessageTime)>(get("GetMessageTime"));
        x.getAsyncKeyState = reinterpret_cast<decltype(x.getAsyncKeyState)>(get("GetAsyncKeyState"));
        x.getKeyState = reinterpret_cast<decltype(x.getKeyState)>(get("GetKeyState"));
        x.getKeyboardState = reinterpret_cast<decltype(x.getKeyboardState)>(get("GetKeyboardState"));
        x.getForegroundWindow = reinterpret_cast<decltype(x.getForegroundWindow)>(get("GetForegroundWindow"));
        x.getActiveWindow = reinterpret_cast<decltype(x.getActiveWindow)>(get("GetActiveWindow"));
        x.getFocus = reinterpret_cast<decltype(x.getFocus)>(get("GetFocus"));
        x.getCapture = reinterpret_cast<decltype(x.getCapture)>(get("GetCapture"));
        x.windowFromPoint = reinterpret_cast<decltype(x.windowFromPoint)>(get("WindowFromPoint"));
        x.trackMouseEvent = reinterpret_cast<decltype(x.trackMouseEvent)>(get("TrackMouseEvent"));
        x.getMessageExtraInfo = reinterpret_cast<decltype(x.getMessageExtraInfo)>(get("GetMessageExtraInfo"));
        return x;
    }();
    return r;
}

// The deepest visible child of the editor under a SCREEN point (what WindowFromPoint would say if it were on screen).
inline HWND deepestAtScreen(POINT screen) {
    State& s = state(); HWND w = s.root; if (!w) return nullptr;
    for (int d = 0; d < 24; ++d) {
        POINT local = screen; ScreenToClient(w, &local);
        HWND c = ChildWindowFromPointEx(w, local, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
        if (!c || c == w) break;
        w = c;
    }
    return w;
}

// ---- hooks -------------------------------------------------------------------------------------------------------------
inline BOOL WINAPI hGetCursorPos(LPPOINT p) { if (on() && p) { count(ApiGetCursorPos); *p = state().cursor; return TRUE; } return real().getCursorPos(p); }
inline BOOL WINAPI hGetPhysicalCursorPos(LPPOINT p) { if (on() && p) { count(ApiGetPhysicalCursorPos); *p = state().cursor; return TRUE; } return real().getPhysicalCursorPos(p); }
inline DWORD WINAPI hGetMessagePos() { if (on()) { count(ApiGetMessagePos); const POINT c = state().cursor; return DWORD(WORD(SHORT(c.x))) | (DWORD(WORD(SHORT(c.y))) << 16); } return real().getMessagePos(); }
inline LONG WINAPI hGetMessageTime() { if (on()) { count(ApiGetMessageTime); return LONG(GetTickCount()); } return real().getMessageTime(); }
inline SHORT WINAPI hGetAsyncKeyState(int vk) { if (on()) { count(ApiGetAsyncKeyState); return (state().keys[vk & 0xff] & 0x80) ? SHORT(-32768) : SHORT(0); } return real().getAsyncKeyState(vk); }
inline SHORT WINAPI hGetKeyState(int vk) {
    if (on()) { count(ApiGetKeyState); const SHORT toggled = SHORT(real().getKeyState(vk) & 1); return (state().keys[vk & 0xff] & 0x80) ? SHORT(-128 | toggled) : toggled; }
    return real().getKeyState(vk);
}
inline BOOL WINAPI hGetKeyboardState(PBYTE b) {
    const BOOL r = real().getKeyboardState(b);
    if (on() && r && b) { count(ApiGetKeyboardState); const BYTE* k = state().keys; for (int i = 0; i < 256; ++i) b[i] = BYTE((b[i] & 1) | (k[i] & 0x80)); }
    return r;
}
inline HWND WINAPI hGetForegroundWindow() { if (on()) { count(ApiGetForegroundWindow); return state().root; } return real().getForegroundWindow(); }
inline HWND WINAPI hGetActiveWindow() { if (on()) { count(ApiGetActiveWindow); return state().root; } return real().getActiveWindow(); }
inline HWND WINAPI hGetFocus() {
    const HWND f = real().getFocus();
    if (on()) { count(ApiGetFocus); if (inside(f)) return f; State& s = state(); return s.focus && IsWindow(s.focus) ? s.focus : s.root; }
    return f;
}
inline HWND WINAPI hGetCapture() {
    const HWND c = real().getCapture();
    if (on()) { count(ApiGetCapture); if (inside(c)) return c; return state().capture; }
    return c;
}
inline HWND WINAPI hWindowFromPoint(POINT p) {
    if (on()) {
        count(ApiWindowFromPoint);
        RECT r{}; State& s = state();
        if (s.root && GetWindowRect(s.root, &r) && PtInRect(&r, p)) return deepestAtScreen(p);
    }
    return real().windowFromPoint(p);
}
inline BOOL WINAPI hTrackMouseEvent(LPTRACKMOUSEEVENT t) {
    if (on() && t && t->cbSize >= sizeof(TRACKMOUSEEVENT) && !(t->dwFlags & TME_QUERY) && !(t->dwFlags & TME_NONCLIENT) && inside(t->hwndTrack)) {
        // The real call would post WM_MOUSELEAVE at once (the real pointer is elsewhere). Remember the request; the
        // sequence end sends the leave when the virtual pointer goes away.
        count(ApiTrackMouseEvent);
        State& s = state();
        if (t->dwFlags & TME_CANCEL) { if (s.tracked == t->hwndTrack) s.tracked = nullptr; }
        else if (t->dwFlags & TME_LEAVE) s.tracked = t->hwndTrack;
        return TRUE;
    }
    return real().trackMouseEvent(t);
}
inline LPARAM WINAPI hGetMessageExtraInfo() { if (on()) { count(ApiGetMessageExtraInfo); return 0; } return real().getMessageExtraInfo(); }

inline const plugin_iat::Want* wants(int* n) {
    static plugin_iat::Want w[ApiCount];
    static bool built = false;
    if (!built) {
        Real& r = real();
        auto set = [](plugin_iat::Want& x, const char* name, void* re, void* hook) { x = plugin_iat::Want{name, {re, nullptr, nullptr}, hook, {"user32", "ext-ms-win-ntuser", "api-ms-win-ntuser", nullptr}}; };
        set(w[ApiGetCursorPos], "GetCursorPos", reinterpret_cast<void*>(r.getCursorPos), reinterpret_cast<void*>(&hGetCursorPos));
        set(w[ApiGetPhysicalCursorPos], "GetPhysicalCursorPos", reinterpret_cast<void*>(r.getPhysicalCursorPos), reinterpret_cast<void*>(&hGetPhysicalCursorPos));
        set(w[ApiGetMessagePos], "GetMessagePos", reinterpret_cast<void*>(r.getMessagePos), reinterpret_cast<void*>(&hGetMessagePos));
        set(w[ApiGetMessageTime], "GetMessageTime", reinterpret_cast<void*>(r.getMessageTime), reinterpret_cast<void*>(&hGetMessageTime));
        set(w[ApiGetAsyncKeyState], "GetAsyncKeyState", reinterpret_cast<void*>(r.getAsyncKeyState), reinterpret_cast<void*>(&hGetAsyncKeyState));
        set(w[ApiGetKeyState], "GetKeyState", reinterpret_cast<void*>(r.getKeyState), reinterpret_cast<void*>(&hGetKeyState));
        set(w[ApiGetKeyboardState], "GetKeyboardState", reinterpret_cast<void*>(r.getKeyboardState), reinterpret_cast<void*>(&hGetKeyboardState));
        set(w[ApiGetForegroundWindow], "GetForegroundWindow", reinterpret_cast<void*>(r.getForegroundWindow), reinterpret_cast<void*>(&hGetForegroundWindow));
        set(w[ApiGetActiveWindow], "GetActiveWindow", reinterpret_cast<void*>(r.getActiveWindow), reinterpret_cast<void*>(&hGetActiveWindow));
        set(w[ApiGetFocus], "GetFocus", reinterpret_cast<void*>(r.getFocus), reinterpret_cast<void*>(&hGetFocus));
        set(w[ApiGetCapture], "GetCapture", reinterpret_cast<void*>(r.getCapture), reinterpret_cast<void*>(&hGetCapture));
        set(w[ApiWindowFromPoint], "WindowFromPoint", reinterpret_cast<void*>(r.windowFromPoint), reinterpret_cast<void*>(&hWindowFromPoint));
        set(w[ApiTrackMouseEvent], "TrackMouseEvent", reinterpret_cast<void*>(r.trackMouseEvent), reinterpret_cast<void*>(&hTrackMouseEvent));
        set(w[ApiGetMessageExtraInfo], "GetMessageExtraInfo", reinterpret_cast<void*>(r.getMessageExtraInfo), reinterpret_cast<void*>(&hGetMessageExtraInfo));
        built = true;
    }
    *n = ApiCount;
    return w;
}

// ---- session --------------------------------------------------------------------------------------------------------------
struct Session {
    plugin_iat::PatchSet patches;
    plugin_iat::ModuleList modules;
    bool began = false, installed = false;
    unsigned slotsPerApi[ApiCount]{};
    long callsAtEnd[ApiCount]{};
    bool leaveSent = false, buttonsReleased = false;
    const char* error = nullptr;
};
inline Session& session() { static auto* s = new Session(); return *s; }

// Explicit module list (tests) or the editor's own modules. Hooks are installed but answer only after activate().
inline const char* begin(HWND root, const HMODULE* explicitModules = nullptr, size_t explicitCount = 0) {
    Session& z = session();
    if (z.began) return "virtual_input_session_already_open";
    z = Session{};
    if (explicitModules) for (size_t i = 0; i < explicitCount; ++i) z.modules.add(explicitModules[i]);
    else z.modules = plugin_iat::editorModules(root);
    State& s = state();
    s.active.store(false); s.thread = GetCurrentThreadId(); s.root = root; s.focus = nullptr; s.capture = nullptr; s.tracked = nullptr;
    memset(s.keys, 0, sizeof(s.keys));
    for (auto& c : s.calls) c.store(0);
    POINT o{0, 0}; ClientToScreen(root, &o); s.cursor = o;
    z.began = true;
    if (!z.modules.n) { z.error = "no_plugin_module_found_for_the_editor_messages_only"; return nullptr; }
    int n = 0; const plugin_iat::Want* w = wants(&n);
    const bool ok = plugin_iat::install(z.patches, z.modules.m, z.modules.n, w, n);
    if (!ok) { z.error = z.patches.error; return nullptr; }   // messages still run; reported as not hooked
    z.installed = z.patches.count > 0;
    if (!z.installed) z.error = "no_device_state_import_slot_in_the_plugin_modules_statically_bound_or_resolved_at_runtime_messages_only";
    for (size_t i = 0; i < z.patches.count; ++i) ++z.slotsPerApi[z.patches.slots[i].want];
    return nullptr;
}
inline void activate() { if (session().began) state().active.store(true, std::memory_order_release); }
// Sends the leave a real pointer would cause, releases held virtual buttons, deactivates, restores the slots.
inline void end() {
    Session& z = session();
    if (!z.began) return;
    State& s = state();
    if (s.active.load()) {
        // A drag aborted midway: release the button where the virtual pointer is (no stuck capture inside the plug-in).
        const bool held = (s.keys[VK_LBUTTON] | s.keys[VK_RBUTTON]) & 0x80;
        if (held && s.capture && IsWindow(s.capture)) {
            POINT local = s.cursor; ScreenToClient(s.capture, &local);
            const bool left = (s.keys[VK_LBUTTON] & 0x80) != 0;
            s.keys[VK_LBUTTON] = s.keys[VK_RBUTTON] = 0;
            SendMessageW(s.capture, left ? WM_LBUTTONUP : WM_RBUTTONUP, 0, MAKELPARAM(local.x, local.y));
            z.buttonsReleased = true;
        }
        for (int k : {VK_SHIFT, VK_LSHIFT, VK_CONTROL, VK_LCONTROL}) s.keys[k] = 0;
        if (s.tracked && IsWindow(s.tracked)) { const HWND t = s.tracked; s.tracked = nullptr; SendMessageW(t, WM_MOUSELEAVE, 0, 0); z.leaveSent = true; }
    }
    s.active.store(false, std::memory_order_release);
    for (int a = 0; a < ApiCount; ++a) z.callsAtEnd[a] = s.calls[a].load();
    if (z.patches.installed) plugin_iat::restore(z.patches);
    z.began = false;
    s.root = nullptr; s.focus = nullptr; s.capture = nullptr;
}
struct TeardownGuard { ~TeardownGuard() { if (session().began) { state().active.store(false); if (session().patches.installed) plugin_iat::restore(session().patches); } } };
// Process exit / module teardown: never leave a slot pointing into a hook (writes are SEH-guarded).
inline TeardownGuard teardownAtUnload;

}  // namespace plugin_virtual_input
