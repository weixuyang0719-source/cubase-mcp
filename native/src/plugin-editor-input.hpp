#pragma once
// Deploy 30: generic in-process input for ONE window the bridge owns (the plug-in editor of an open bridge editor
// receipt, or -- for dismiss_plugin_dialog method=real_click -- a plug-in-owned dialog). This is how a person loads a
// preset in any plug-in's own browser: click the search box, type, pick a result. No plug-in specific code.
//
// Two input methods, chosen per sequence by the caller and reported per step:
//   message  Window messages to this process's own windows on the host UI thread. Mouse: POSTED to the deepest
//            visible child under the editor-client point (coordinates mapped into it), so they run from the host's
//            own message loop in order. Keyboard: SENT straight to the focused window inside the editor (never
//            through the host loop, so no host accelerator / key command sees them); modifiers via a temporary
//            thread keyboard state; WM_CHAR for a key comes from TranslateMessage exactly as for real input.
//            Works off-screen and while Cubase is in the background IF the plug-in's framework reads the
//            message parameters (VSTGUI, JUCE: inference). Frameworks that read the hardware state
//            (GetAsyncKeyState / GetCursorPos) ignore it (Qt: inference matching the live Kontakt dialog).
//   input    SendInput (the system input queue): the real thing. Needs the window ON SCREEN and not covered at
//            the point; a click activates the window (the foreground moves to Cubase). The cursor position and the
//            foreground window are saved and restored at the end; the sequence aborts if the physical mouse moves
//            or a physical button is down (a person is using the machine). Keyboard steps need the foreground
//            to be this window and the focus inside it at that moment.
//   virtual  (deploy 31) Messages SENT one atom per tick in the order real hardware produces them (NCHITTEST,
//            SETCURSOR, MOUSEMOVE before a button; KEYDOWN, CHAR, KEYUP to the focus), while the plug-in module's own
//            device-state reads (GetCursorPos, GetMessagePos, GetAsyncKeyState, GetKeyboardState, GetForegroundWindow,
//            GetFocus, GetActiveWindow, GetCapture, WindowFromPoint, TrackMouseEvent, ...) answer from the virtual
//            pointer and keys (plugin-virtual-input.hpp). The real cursor, foreground and other apps are untouched;
//            the editor may stay parked off-screen.
// Pacing (deploy 31, all methods): a step waits (bounded) until no posted/input message is queued, and Enter is
// followed by at least 400 ms before the next step / 500 ms before the end (the build-30 Nexus crash came while
// Nexus processed an Enter; see NOTES "Deploy 31").
// Every step is checked again when it runs: window alive, visible, ENABLED (a plug-in dialog that opened disables
// the editor -> abort), point inside the client area. Steps run from a UI-thread timer, one per tick, so the
// plug-in processes each before the next. Nothing here runs inside a mailbox handler except validation.
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include "plugin-virtual-input.hpp"

namespace plugin_editor_input {

enum class Kind { Move, Click, DoubleClick, RightClick, Drag, Wheel, Text, Key, Wait };
enum class Method { Message, Input, Virtual };
struct Step {
    Kind kind = Kind::Wait;
    int x = 0, y = 0, x2 = 0, y2 = 0, delta = 0, ms = 0;
    UINT vk = 0; bool ctrl = false, shift = false;
    std::wstring text;
};
struct StepResult {
    bool done = false, ok = false; const char* error = nullptr; const char* via = nullptr;
    HWND target = nullptr; POINT local{}; DWORD atMs = 0;
    HWND focusAfter = nullptr; bool focusInside = false; HWND foregroundAt = nullptr;
};
struct Image { int w = 0, h = 0; bool printed = false; std::vector<uint32_t> px; };
struct Diff { bool measured = false, sizeChanged = false; size_t changed = 0, total = 0; RECT bboxClient{}; };

inline const char* kindName(Kind k) {
    switch (k) { case Kind::Move: return "move"; case Kind::Click: return "click"; case Kind::DoubleClick: return "dclick";
    case Kind::RightClick: return "rclick"; case Kind::Drag: return "drag"; case Kind::Wheel: return "wheel"; case Kind::Text: return "text";
    case Kind::Key: return "key"; default: return "wait"; }
}

// ---- wire parsing (one whitespace-free token; steps separated by ';', fields by ',') -------------------------------
//   move@x,y  click@x,y  dclick@x,y  rclick@x,y  drag@x,y,x2,y2  wheel@x,y,delta  text@<utf16 hex>  key@[ctrl+][shift+]name
//   wait@ms        x,y = editor CLIENT pixels; delta = wheel units (120 = one notch, negative = towards the user)
inline UINT keyByName(const std::string& n) {
    struct K { const char* n; UINT vk; };
    static const K named[] = {{"enter", VK_RETURN}, {"esc", VK_ESCAPE}, {"escape", VK_ESCAPE}, {"tab", VK_TAB}, {"space", VK_SPACE},
        {"backspace", VK_BACK}, {"delete", VK_DELETE}, {"up", VK_UP}, {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT},
        {"home", VK_HOME}, {"end", VK_END}, {"pgup", VK_PRIOR}, {"pgdn", VK_NEXT}};
    for (auto& k : named) if (n == k.n) return k.vk;
    if (n.size() == 1 && n[0] >= 'a' && n[0] <= 'z') return UINT('A' + (n[0] - 'a'));
    if (n.size() == 1 && n[0] >= '0' && n[0] <= '9') return UINT(n[0]);
    if (n.size() >= 2 && n.size() <= 3 && n[0] == 'f') { int v = atoi(n.c_str() + 1); if (v >= 1 && v <= 12) return UINT(VK_F1 + v - 1); }
    return 0;
}
inline bool hexUtf16(const std::string& s, std::wstring& out) {
    out.clear();
    if (s.empty() || s.size() % 4 || s.size() > 4 * 256) return false;
    for (size_t i = 0; i < s.size(); i += 4) {
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) { char c = s[i + k]; unsigned d = c >= '0' && c <= '9' ? unsigned(c - '0') : c >= 'a' && c <= 'f' ? unsigned(c - 'a' + 10) : 99u; if (d > 15) return false; v = v * 16 + d; }
        if (v < 0x20 && v != '\t') return false;   // no control characters in typed text (Enter is a key step)
        out.push_back(wchar_t(v));
    }
    return true;
}
inline bool ints(const std::string& s, int* v, int n) {
    size_t at = 0;
    for (int i = 0; i < n; ++i) {
        size_t end = s.find(',', at); if (i == n - 1) { if (end != std::string::npos) return false; end = s.size(); } else if (end == std::string::npos) return false;
        std::string f = s.substr(at, end - at); if (f.empty() || f.size() > 6) return false;
        size_t k = f[0] == '-' ? 1 : 0; if (k == f.size()) return false;
        for (size_t j = k; j < f.size(); ++j) if (f[j] < '0' || f[j] > '9') return false;
        v[i] = atoi(f.c_str()); at = end + 1;
    }
    return true;
}
// Returns nullptr on success, else the reason.
inline const char* parseSteps(const std::string& wire, std::vector<Step>& out) {
    out.clear();
    if (wire.empty()) return "steps_required";
    size_t at = 0; int totalWait = 0;
    while (at <= wire.size()) {
        size_t end = wire.find(';', at); if (end == std::string::npos) end = wire.size();
        std::string t = wire.substr(at, end - at);
        size_t sign = t.find('@'); if (sign == std::string::npos || sign == 0) return "step_must_be_kind_at_arguments";
        std::string k = t.substr(0, sign), a = t.substr(sign + 1);
        Step s; int v[4]{};
        if (k == "move" || k == "click" || k == "dclick" || k == "rclick") {
            if (!ints(a, v, 2)) return "pointer_step_needs_x_y";
            s.kind = k == "move" ? Kind::Move : k == "click" ? Kind::Click : k == "dclick" ? Kind::DoubleClick : Kind::RightClick; s.x = v[0]; s.y = v[1];
        } else if (k == "drag") { if (!ints(a, v, 4)) return "drag_needs_x_y_x2_y2"; s.kind = Kind::Drag; s.x = v[0]; s.y = v[1]; s.x2 = v[2]; s.y2 = v[3]; }
        else if (k == "wheel") { if (!ints(a, v, 3) || !v[2] || v[2] < -2400 || v[2] > 2400) return "wheel_needs_x_y_nonzero_delta_within_20_notches"; s.kind = Kind::Wheel; s.x = v[0]; s.y = v[1]; s.delta = v[2]; }
        else if (k == "text") { if (!hexUtf16(a, s.text)) return "text_must_be_1_to_256_utf16_code_units_hex_no_control_chars"; s.kind = Kind::Text; }
        else if (k == "key") {
            std::string n = a;
            while (true) {
                if (n.rfind("ctrl+", 0) == 0 && !s.ctrl) { s.ctrl = true; n = n.substr(5); }
                else if (n.rfind("shift+", 0) == 0 && !s.shift) { s.shift = true; n = n.substr(6); }
                else break;
            }
            s.vk = keyByName(n); if (!s.vk) return "unknown_key_name"; s.kind = Kind::Key;
        } else if (k == "wait") { if (!ints(a, v, 1) || v[0] < 0 || v[0] > 5000) return "wait_ms_0_to_5000"; s.kind = Kind::Wait; s.ms = v[0]; totalWait += v[0]; }
        else return "unknown_step_kind";
        out.push_back(s);
        if (out.size() > 128) return "at_most_128_steps";
        if (end == wire.size()) break;
        at = end + 1; if (at == wire.size()) return "empty_trailing_step";
    }
    // Deploy 34: 60 s per sequence (was 15 s); the per-step idle pump keeps Cubase responsive meanwhile.
    if (totalWait > 60000) return "total_wait_at_most_60000_ms";
    return nullptr;
}

// ---- geometry ------------------------------------------------------------------------------------------------------
struct Hit { HWND window = nullptr; POINT local{}; };
inline Hit deepest(HWND root, POINT client) {
    Hit h{root, client};
    for (int d = 0; d < 24; ++d) {
        HWND child = ChildWindowFromPointEx(h.window, h.local, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
        if (!child || child == h.window) break;
        MapWindowPoints(h.window, child, &h.local, 1); h.window = child;
    }
    return h;
}
inline bool insideClient(HWND root, int x, int y) { RECT c{}; return GetClientRect(root, &c) && x >= 0 && y >= 0 && x < c.right && y < c.bottom; }
inline bool within(HWND root, HWND w) { return w && (w == root || IsChild(root, w)); }
inline UINT dpiOf(HWND w) {
    using Fn = UINT(WINAPI*)(HWND);
    static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    return fn && w ? fn(w) : 96u;
}

// ---- capture (PrintWindow PW_RENDERFULLCONTENT into memory; optional .bmp) ------------------------------------------
inline bool capture(HWND w, Image& img) {
    img = Image{};
    RECT r{}; if (!IsWindow(w) || !GetWindowRect(w, &r)) return false;
    const int cw = r.right - r.left, ch = r.bottom - r.top;
    if (cw <= 0 || ch <= 0 || cw > 8192 || ch > 8192 || IsIconic(w)) return false;
    // Deploy 31: a parked (off-screen) editor is not repainted by anything; invalidate it with all children and paint
    // NOW so the print shows the current state. Plug-ins that draw from their own GPU timer (Direct2D/DirectComposition)
    // may still show the last composed frame: compare result 0 for a visible change is then a capture limit.
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    HDC screen = GetDC(nullptr); HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = cw; bi.bmiHeader.biHeight = -ch;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr; HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dib && bits) {
        HGDIOBJ old = SelectObject(mem, dib);
        // Measured offline: the FIRST PW_RENDERFULLCONTENT print of a window that was never composed returns an all-black
        // image; the second is correct. A uniform image is therefore printed once more.
        for (int attempt = 0; attempt < 2; ++attempt) {
            img.printed = PrintWindow(w, mem, 2 /*PW_RENDERFULLCONTENT*/) != FALSE; GdiFlush();
            if (!img.printed) break;
            const uint32_t* p = static_cast<const uint32_t*>(bits); const size_t n = size_t(cw) * ch; bool uniform = true;
            for (size_t i = 1; i < n && uniform; ++i) uniform = (p[i] & 0xffffff) == (p[0] & 0xffffff);
            if (!uniform) break;
        }
        if (img.printed) { img.w = cw; img.h = ch; img.px.assign(static_cast<uint32_t*>(bits), static_cast<uint32_t*>(bits) + size_t(cw) * ch); }
        SelectObject(mem, old);
    }
    if (dib) DeleteObject(dib);
    DeleteDC(mem); ReleaseDC(nullptr, screen);
    return img.printed;
}
inline bool writeBmp(const std::wstring& path, const Image& img) {
    if (!img.printed || img.px.empty()) return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BITMAPINFOHEADER ih{}; ih.biSize = sizeof(ih); ih.biWidth = img.w; ih.biHeight = -img.h; ih.biPlanes = 1; ih.biBitCount = 32; ih.biCompression = BI_RGB;
    BITMAPFILEHEADER fh{}; fh.bfType = 0x4d42; fh.bfOffBits = sizeof(fh) + sizeof(ih); fh.bfSize = fh.bfOffBits + DWORD(img.px.size() * 4);
    DWORD done = 0;
    const bool ok = WriteFile(file, &fh, sizeof(fh), &done, nullptr) && WriteFile(file, &ih, sizeof(ih), &done, nullptr) &&
                    WriteFile(file, img.px.data(), DWORD(img.px.size() * 4), &done, nullptr) && done == DWORD(img.px.size() * 4);
    CloseHandle(file);
    return ok;
}
// Changed pixels (RGB) and their bounding box, in the window's CLIENT coordinates (the capture includes the frame).
inline Diff compare(HWND w, const Image& a, const Image& b) {
    Diff d;
    if (!a.printed || !b.printed) return d;
    d.measured = true;
    if (a.w != b.w || a.h != b.h) { d.sizeChanged = true; return d; }
    d.total = a.px.size();
    long l = LONG_MAX, t = LONG_MAX, r = -1, btm = -1;
    for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) {
        const size_t i = size_t(y) * a.w + x;
        if ((a.px[i] & 0xffffff) != (b.px[i] & 0xffffff)) { ++d.changed; if (x < l) l = x; if (y < t) t = y; if (x > r) r = x; if (y > btm) btm = y; }
    }
    if (d.changed) {
        RECT wr{}; GetWindowRect(w, &wr); POINT o{0, 0}; ClientToScreen(w, &o);
        const long ox = o.x - wr.left, oy = o.y - wr.top;
        d.bboxClient = RECT{l - ox, t - oy, r + 1 - ox, btm + 1 - oy};
    }
    return d;
}

// ---- one sequence at a time ------------------------------------------------------------------------------------------
struct Sequence {
    unsigned long long number = 0; HWND root = nullptr; Method method = Method::Message;
    std::vector<Step> steps; std::vector<StepResult> results; size_t next = 0;
    int state = 0;   // 0 none, 1 running, 2 finished, 3 aborted
    const char* abortReason = nullptr;
    DWORD startedAt = 0, endedAt = 0; int gapMs = 40, settleMs = 200; DWORD waitUntil = 0; bool settling = false;
    Image before, after; Diff diff; std::wstring capturePrefix; bool beforeWritten = false, afterWritten = false;
    POINT cursorBefore{}; bool cursorSaved = false, cursorRestored = false, cursorMovedByUser = false;
    HWND foregroundBefore = nullptr, activeBefore = nullptr; bool foregroundChanged = false, foregroundRestored = false, activeRestored = false;
    POINT expectCursor{}; bool expectKnown = false;
    UINT_PTR timer = 0;
    // deploy 31: virtual method atoms of the current step, pacing counters
    struct Atom { int kind = 0; int x = 0, y = 0; bool right = false; int delta = 0; UINT vk = 0; wchar_t ch = 0; bool ctrl = false, shift = false; };
    std::vector<HMODULE> virtualModules;   // tests: explicit module list; empty = the editor's plug-in modules
    std::vector<Atom> atoms; size_t atom = 0; unsigned atomsDelivered = 0, idleDeferrals = 0, deferThisStep = 0; bool lastWasEnter = false;
    std::function<void()> onBegin, onEnd;     // e.g. unpark / repark the editor (input method)
    std::function<void(const char*)> journal; // durable journal line (phase)
};
enum AtomKind { AHover = 1, ADown, AUp, ADoubleDown, AWheel, AModsDown, AKeyDown, AKeyUp, AModsUp, ATypeChar };
inline Sequence& current() { static auto* s = new Sequence(); return *s; }
inline bool running() { return current().state == 1; }

// SendInput helpers -----------------------------------------------------------------------------------------------------
inline INPUT mouseAt(POINT screen, DWORD flags, DWORD data = 0) {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    INPUT in{}; in.type = INPUT_MOUSE;
    in.mi.dx = LONG(((screen.x - vx) * 65535LL + (vw > 1 ? (vw - 1) / 2 : 0)) / (vw > 1 ? vw - 1 : 1));
    in.mi.dy = LONG(((screen.y - vy) * 65535LL + (vh > 1 ? (vh - 1) / 2 : 0)) / (vh > 1 ? vh - 1 : 1));
    in.mi.dwFlags = flags | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK; in.mi.mouseData = data;
    return in;
}
inline INPUT keyInput(UINT vk, bool up, wchar_t unicode = 0) {
    INPUT in{}; in.type = INPUT_KEYBOARD;
    if (unicode) { in.ki.wScan = unicode; in.ki.dwFlags = KEYEVENTF_UNICODE | (up ? KEYEVENTF_KEYUP : 0); return in; }
    in.ki.wVk = WORD(vk); in.ki.wScan = WORD(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    const bool extended = vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT || vk == VK_DELETE;
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    return in;
}
inline bool buttonsSwapped() { return GetSystemMetrics(SM_SWAPBUTTON) != 0; }
// Offline tests set this: every SendInput is refused at the last moment, whatever the checks before it decided.
inline bool& sendInputBlocked() { static bool blocked = false; return blocked; }
inline UINT send(std::vector<INPUT>& in) { return sendInputBlocked() ? 0u : SendInput(UINT(in.size()), in.data(), sizeof(INPUT)); }
// A screen point is usable for real input only if a monitor shows it: WindowFromPoint alone also answers for
// off-screen parts of a window, and absolute SendInput coordinates are clamped to the desktop edge.
inline bool onMonitor(POINT p) { return MonitorFromPoint(p, MONITOR_DEFAULTTONULL) != nullptr; }

inline LPARAM keyLparam(UINT vk, bool up) {
    const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    LPARAM l = 1 | (LPARAM(scan & 0xff) << 16);
    if (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT || vk == VK_DELETE) l |= LPARAM(1) << 24;
    if (up) l |= (LPARAM(1) << 30) | (LPARAM(1) << 31);
    return l;
}

// One step, message method. Returns the result (done=true).
inline StepResult runMessage(HWND root, const Step& s) {
    StepResult r; r.done = true; r.via = "window_messages";
    auto post = [&](HWND h, UINT m, WPARAM w, LPARAM l) { return PostMessageW(h, m, w, l) != FALSE; };
    if (s.kind == Kind::Text || s.kind == Kind::Key) {
        HWND focus = GetFocus();
        if (!within(root, focus)) { r.error = "focus_not_inside_the_window_click_a_text_field_first"; return r; }
        r.target = focus;
        if (s.kind == Kind::Text) {
            r.via = "SendMessage_WM_CHAR_to_focus";
            for (wchar_t c : s.text) SendMessageW(focus, WM_CHAR, WPARAM(c), 1);
            r.ok = true;
        } else {
            r.via = "SendMessage_WM_KEYDOWN_TranslateMessage_WM_KEYUP_to_focus";
            BYTE saved[256]{}, state[256]{};
            const bool haveState = GetKeyboardState(saved) != FALSE;
            memcpy(bridgeTrivialBytes(state), saved, sizeof(state));
            if (s.ctrl) { state[VK_CONTROL] = state[VK_LCONTROL] = 0x80; }
            if (s.shift) { state[VK_SHIFT] = state[VK_LSHIFT] = 0x80; }
            if (haveState && (s.ctrl || s.shift)) SetKeyboardState(state);
            if (s.ctrl) SendMessageW(focus, WM_KEYDOWN, VK_CONTROL, keyLparam(VK_CONTROL, false));
            if (s.shift) SendMessageW(focus, WM_KEYDOWN, VK_SHIFT, keyLparam(VK_SHIFT, false));
            MSG m{}; m.hwnd = focus; m.message = WM_KEYDOWN; m.wParam = s.vk; m.lParam = keyLparam(s.vk, false);
            SendMessageW(focus, WM_KEYDOWN, s.vk, m.lParam);
            TranslateMessage(&m);   // posts the WM_CHAR a real key would produce (Enter -> '\r', Ctrl+A -> 0x01)
            SendMessageW(focus, WM_KEYUP, s.vk, keyLparam(s.vk, true));
            if (s.shift) SendMessageW(focus, WM_KEYUP, VK_SHIFT, keyLparam(VK_SHIFT, true));
            if (s.ctrl) SendMessageW(focus, WM_KEYUP, VK_CONTROL, keyLparam(VK_CONTROL, true));
            if (haveState && (s.ctrl || s.shift)) SetKeyboardState(saved);
            r.ok = true;
        }
        return r;
    }
    if (s.kind == Kind::Wait) { r.ok = true; r.via = "wait"; return r; }
    if (!insideClient(root, s.x, s.y) || (s.kind == Kind::Drag && !insideClient(root, s.x2, s.y2))) { r.error = "point_outside_client_area"; return r; }
    const Hit h = deepest(root, POINT{s.x, s.y});
    r.target = h.window; r.local = h.local;
    const LPARAM at = MAKELPARAM(h.local.x, h.local.y);
    bool ok = post(h.window, WM_MOUSEMOVE, 0, at);
    switch (s.kind) {
    case Kind::Move: break;
    case Kind::Click: ok = ok && post(h.window, WM_LBUTTONDOWN, MK_LBUTTON, at) && post(h.window, WM_LBUTTONUP, 0, at); break;
    case Kind::RightClick: ok = ok && post(h.window, WM_RBUTTONDOWN, MK_RBUTTON, at) && post(h.window, WM_RBUTTONUP, 0, at); break;
    case Kind::DoubleClick: {
        const bool dbl = (GetClassLongPtrW(h.window, GCL_STYLE) & CS_DBLCLKS) != 0;
        ok = ok && post(h.window, WM_LBUTTONDOWN, MK_LBUTTON, at) && post(h.window, WM_LBUTTONUP, 0, at) &&
             post(h.window, dbl ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN, MK_LBUTTON, at) && post(h.window, WM_LBUTTONUP, 0, at);
        if (!dbl) r.via = "window_messages_class_without_CS_DBLCLKS_second_down";
        break;
    }
    case Kind::Drag: {
        // Capture semantics: every message goes to the window under the press, in its coordinates.
        ok = ok && post(h.window, WM_LBUTTONDOWN, MK_LBUTTON, at);
        POINT a{s.x, s.y}, b{s.x2, s.y2}; MapWindowPoints(root, h.window, &a, 1); MapWindowPoints(root, h.window, &b, 1);
        for (int i = 1; i <= 8 && ok; ++i) {
            const int x = a.x + (b.x - a.x) * i / 8, y = a.y + (b.y - a.y) * i / 8;
            ok = post(h.window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y));
        }
        ok = ok && post(h.window, WM_LBUTTONUP, 0, MAKELPARAM(b.x, b.y));
        break;
    }
    case Kind::Wheel: {
        POINT screen{s.x, s.y}; ClientToScreen(root, &screen);
        ok = ok && post(h.window, WM_MOUSEWHEEL, MAKEWPARAM(0, short(s.delta)), MAKELPARAM(short(screen.x), short(screen.y)));
        break;
    }
    default: break;
    }
    r.ok = ok; if (!ok) r.error = "post_failed";
    return r;
}

// One step, SendInput method.
inline StepResult runInput(HWND root, const Step& s, Sequence& q) {
    StepResult r; r.done = true; r.via = "SendInput";
    if (s.kind == Kind::Wait) { r.ok = true; r.via = "wait"; return r; }
    if (s.kind == Kind::Text || s.kind == Kind::Key) {
        HWND fg = GetForegroundWindow(); r.foregroundAt = fg;
        if (!fg || GetAncestor(fg, GA_ROOT) != root) { r.error = "keyboard_input_needs_this_window_in_the_foreground_click_it_first"; return r; }
        HWND focus = GetFocus(); r.target = focus;
        if (!within(root, focus)) { r.error = "focus_not_inside_the_window_click_a_text_field_first"; return r; }
        std::vector<INPUT> in;
        if (s.kind == Kind::Text) {
            // Deploy 31: a character the layout has a key for is typed as that key (VK + Shift), like a person does;
            // KEYEVENTF_UNICODE (VK_PACKET through the text services) only for the rest.
            bool packet = false;
            for (wchar_t c : s.text) {
                const SHORT k = VkKeyScanW(c);
                const bool keyed = k != -1 && (HIBYTE(k) & ~1) == 0;
                if (!keyed) { packet = true; in.push_back(keyInput(0, false, c)); in.push_back(keyInput(0, true, c)); continue; }
                const bool sh = (HIBYTE(k) & 1) != 0;
                if (sh) in.push_back(keyInput(VK_SHIFT, false));
                in.push_back(keyInput(LOBYTE(k), false)); in.push_back(keyInput(LOBYTE(k), true));
                if (sh) in.push_back(keyInput(VK_SHIFT, true));
            }
            r.via = packet ? "SendInput_layout_keys_and_KEYEVENTF_UNICODE" : "SendInput_layout_keys";
        }
        else {
            if (s.ctrl) in.push_back(keyInput(VK_CONTROL, false));
            if (s.shift) in.push_back(keyInput(VK_SHIFT, false));
            in.push_back(keyInput(s.vk, false)); in.push_back(keyInput(s.vk, true));
            if (s.shift) in.push_back(keyInput(VK_SHIFT, true));
            if (s.ctrl) in.push_back(keyInput(VK_CONTROL, true));
            r.via = "SendInput_virtual_keys";
        }
        r.ok = send(in) == UINT(in.size());
        if (!r.ok) r.error = sendInputBlocked() ? "SendInput_blocked_by_test_switch" : "SendInput_blocked_UIPI_or_desktop_locked";
        return r;
    }
    if (!insideClient(root, s.x, s.y) || (s.kind == Kind::Drag && !insideClient(root, s.x2, s.y2))) { r.error = "point_outside_client_area"; return r; }
    POINT screen{s.x, s.y}; ClientToScreen(root, &screen);
    if (!onMonitor(screen)) { r.error = "window_not_on_screen_or_covered_at_this_point"; return r; }
    if (s.kind == Kind::Drag) { POINT end{s.x2, s.y2}; ClientToScreen(root, &end); if (!onMonitor(end)) { r.error = "window_not_on_screen_or_covered_at_this_point"; return r; } HWND u2 = WindowFromPoint(end); if (!u2 || GetAncestor(u2, GA_ROOT) != root) { r.error = "window_not_on_screen_or_covered_at_this_point"; return r; } }
    HWND under = WindowFromPoint(screen);
    if (!within(root, under) && !(under && GetAncestor(under, GA_ROOT) == root)) { r.error = "window_not_on_screen_or_covered_at_this_point"; return r; }
    const Hit h = deepest(root, POINT{s.x, s.y}); r.target = h.window; r.local = h.local;
    const bool swap = buttonsSwapped();
    const DWORD down = swap ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN, up = swap ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
    const DWORD rdown = swap ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_RIGHTDOWN, rup = swap ? MOUSEEVENTF_LEFTUP : MOUSEEVENTF_RIGHTUP;
    std::vector<INPUT> in{mouseAt(screen, MOUSEEVENTF_MOVE)};
    POINT last = screen;
    switch (s.kind) {
    case Kind::Move: break;
    case Kind::Click: in.push_back(mouseAt(screen, down)); in.push_back(mouseAt(screen, up)); break;
    case Kind::RightClick: in.push_back(mouseAt(screen, rdown)); in.push_back(mouseAt(screen, rup)); break;
    case Kind::DoubleClick: for (int i = 0; i < 2; ++i) { in.push_back(mouseAt(screen, down)); in.push_back(mouseAt(screen, up)); } break;
    case Kind::Drag: {
        POINT b{s.x2, s.y2}; ClientToScreen(root, &b);
        in.push_back(mouseAt(screen, down));
        for (int i = 1; i <= 8; ++i) in.push_back(mouseAt(POINT{screen.x + (b.x - screen.x) * i / 8, screen.y + (b.y - screen.y) * i / 8}, MOUSEEVENTF_MOVE));
        in.push_back(mouseAt(b, up)); last = b;
        break;
    }
    case Kind::Wheel: in.push_back(mouseAt(screen, MOUSEEVENTF_WHEEL, DWORD(s.delta))); break;
    default: break;
    }
    r.ok = send(in) == UINT(in.size());
    if (!r.ok) { r.error = sendInputBlocked() ? "SendInput_blocked_by_test_switch" : "SendInput_blocked_UIPI_or_desktop_locked"; return r; }
    q.expectCursor = last; q.expectKnown = true;
    return r;
}

// ---- virtual method (deploy 31) ------------------------------------------------------------------------------------
inline std::vector<Sequence::Atom> expand(const Step& s) {
    using A = Sequence::Atom;
    std::vector<A> a;
    auto at = [&](int kind, int x, int y, bool right = false) { A v; v.kind = kind; v.x = x; v.y = y; v.right = right; a.push_back(v); };
    switch (s.kind) {
    case Kind::Move: at(AHover, s.x, s.y); break;
    case Kind::Click: at(AHover, s.x, s.y); at(ADown, s.x, s.y); at(AUp, s.x, s.y); break;
    case Kind::RightClick: at(AHover, s.x, s.y); at(ADown, s.x, s.y, true); at(AUp, s.x, s.y, true); break;
    case Kind::DoubleClick: at(AHover, s.x, s.y); at(ADown, s.x, s.y); at(AUp, s.x, s.y); at(ADoubleDown, s.x, s.y); at(AUp, s.x, s.y); break;
    case Kind::Drag:
        at(AHover, s.x, s.y); at(ADown, s.x, s.y);
        for (int i = 1; i <= 8; ++i) at(AHover, s.x + (s.x2 - s.x) * i / 8, s.y + (s.y2 - s.y) * i / 8);
        at(AUp, s.x2, s.y2); break;
    case Kind::Wheel: { at(AHover, s.x, s.y); A v; v.kind = AWheel; v.x = s.x; v.y = s.y; v.delta = s.delta; a.push_back(v); break; }
    case Kind::Key: {
        A m; m.ctrl = s.ctrl; m.shift = s.shift;
        if (s.ctrl || s.shift) { m.kind = AModsDown; a.push_back(m); }
        A d; d.kind = AKeyDown; d.vk = s.vk; a.push_back(d);
        A u; u.kind = AKeyUp; u.vk = s.vk; a.push_back(u);
        if (s.ctrl || s.shift) { m.kind = AModsUp; a.push_back(m); }
        break;
    }
    case Kind::Text: for (wchar_t c : s.text) { A v; v.kind = ATypeChar; v.ch = c; a.push_back(v); } break;
    default: break;
    }
    return a;
}
inline WPARAM mkFlags() {
    const BYTE* k = plugin_virtual_input::state().keys; WPARAM w = 0;
    if (k[VK_LBUTTON] & 0x80) w |= MK_LBUTTON;
    if (k[VK_RBUTTON] & 0x80) w |= MK_RBUTTON;
    if (k[VK_SHIFT] & 0x80) w |= MK_SHIFT;
    if (k[VK_CONTROL] & 0x80) w |= MK_CONTROL;
    return w;
}
// One atom. Fills r.target/r.local on the step's first pointer atom. Returns nullptr or the error.
inline const char* deliverAtom(HWND root, const Sequence::Atom& a, StepResult& r) {
    auto& v = plugin_virtual_input::state();
    if (a.kind >= AModsDown) {
        HWND realFocus = GetFocus();
        HWND focus = within(root, realFocus) ? realFocus : (v.focus && IsWindow(v.focus) && within(root, v.focus) ? v.focus : nullptr);
        if (!focus) return "focus_not_inside_the_window_click_a_text_field_first";
        if (!r.target) r.target = focus;
        auto keyMsg = [&](UINT vk, bool up) { v.keys[vk] = up ? 0 : 0x80; SendMessageW(focus, up ? WM_KEYUP : WM_KEYDOWN, vk, keyLparam(vk, up)); };
        // Deploy 34: JUCE's WM_KEYDOWN handler PEEKS the queue for a following WM_CHAR and, finding none, synthesises
        // the character itself -- so a WM_CHAR SENT after the key-down arrived twice. For JUCE windows (class "JUCE_*")
        // the character is POSTED before the key-down (where a real TranslateMessage would have queued it) and the
        // message loop delivers it once; other toolkits keep the sent order that build 31 verified.
        wchar_t focusClass[16]{}; GetClassNameW(focus, focusClass, 16);
        const bool juce = !_wcsnicmp(focusClass, L"JUCE_", 5);
        auto charMsg = [&](wchar_t ch, LPARAM lp, bool beforeKeyDown) {
            if (juce == beforeKeyDown) { if (juce) PostMessageW(focus, WM_CHAR, WPARAM(ch), lp); else SendMessageW(focus, WM_CHAR, WPARAM(ch), lp); }
        };
        auto mods = [&](bool up) {
            if (a.ctrl) { v.keys[VK_LCONTROL] = up ? 0 : 0x80; keyMsg(VK_CONTROL, up); }
            if (a.shift) { v.keys[VK_LSHIFT] = up ? 0 : 0x80; keyMsg(VK_SHIFT, up); }
        };
        switch (a.kind) {
        case AModsDown: mods(false); break;
        case AModsUp: mods(true); break;
        case AKeyDown: {
            BYTE ks[256]{}; memcpy(ks, v.keys, 256); ks[a.vk] = 0x80;
            wchar_t buf[4]{};
            // flag 4: do not change the keyboard state of the thread (dead keys) -- Windows 10 1607+.
            const int n = ToUnicodeEx(a.vk, MapVirtualKeyW(a.vk, MAPVK_VK_TO_VSC), ks, buf, 4, 4, GetKeyboardLayout(0));
            if (n == 1) charMsg(buf[0], keyLparam(a.vk, false), true);
            keyMsg(a.vk, false);
            if (n == 1) charMsg(buf[0], keyLparam(a.vk, false), false);
            break;
        }
        case AKeyUp: keyMsg(a.vk, true); break;
        case ATypeChar: {
            const SHORT k = VkKeyScanW(a.ch);
            const bool keyed = k != -1 && (HIBYTE(k) & ~1) == 0;
            if (!keyed) { SendMessageW(focus, WM_CHAR, WPARAM(a.ch), 1); break; }
            const UINT vk = LOBYTE(k); const bool sh = (HIBYTE(k) & 1) != 0;
            if (sh) { v.keys[VK_LSHIFT] = 0x80; keyMsg(VK_SHIFT, false); }
            charMsg(a.ch, keyLparam(vk, false), true);
            keyMsg(vk, false);
            charMsg(a.ch, keyLparam(vk, false), false);
            keyMsg(vk, true);
            if (sh) { v.keys[VK_LSHIFT] = 0; keyMsg(VK_SHIFT, true); }
            break;
        }
        default: break;
        }
        return nullptr;
    }
    if (!insideClient(root, a.x, a.y)) return "point_outside_client_area";
    POINT screen{a.x, a.y}; ClientToScreen(root, &screen);
    v.cursor = screen;
    const bool held = ((v.keys[VK_LBUTTON] | v.keys[VK_RBUTTON]) & 0x80) != 0;
    HWND realCapture = GetCapture();
    HWND target = held ? (within(root, realCapture) ? realCapture : v.capture) : nullptr;
    if (!target || !IsWindow(target)) target = deepest(root, POINT{a.x, a.y}).window;
    POINT local = screen; ScreenToClient(target, &local);
    if (!r.target) { r.target = target; r.local = local; }
    const LPARAM lp = MAKELPARAM(local.x, local.y);
    auto hitAndCursor = [&](UINT mouseMsg) {
        if (held) return;   // a captured pointer gets no hit test / cursor messages
        const LRESULT ht = SendMessageW(target, WM_NCHITTEST, 0, MAKELPARAM(screen.x, screen.y));
        SendMessageW(target, WM_SETCURSOR, WPARAM(target), MAKELPARAM(LOWORD(ht), mouseMsg));
    };
    switch (a.kind) {
    case AHover: hitAndCursor(WM_MOUSEMOVE); SendMessageW(target, WM_MOUSEMOVE, mkFlags(), lp); break;
    case ADown: case ADoubleDown: {
        const UINT vk = a.right ? VK_RBUTTON : VK_LBUTTON;
        UINT msg = a.right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN;
        if (a.kind == ADoubleDown && (GetClassLongPtrW(target, GCL_STYLE) & CS_DBLCLKS)) msg = a.right ? WM_RBUTTONDBLCLK : WM_LBUTTONDBLCLK;
        hitAndCursor(msg);
        v.keys[vk] = 0x80; v.capture = target;
        if (!within(root, GetFocus())) v.focus = target;
        SendMessageW(target, msg, mkFlags(), lp);
        if (within(root, GetFocus())) v.focus = GetFocus();
        break;
    }
    case AUp: {
        const UINT vk = a.right ? VK_RBUTTON : VK_LBUTTON;
        v.keys[vk] = 0;
        SendMessageW(target, a.right ? WM_RBUTTONUP : WM_LBUTTONUP, mkFlags(), lp);
        v.capture = nullptr;
        break;
    }
    case AWheel: hitAndCursor(WM_MOUSEWHEEL); SendMessageW(target, WM_MOUSEWHEEL, MAKEWPARAM(mkFlags(), short(a.delta)), MAKELPARAM(short(screen.x), short(screen.y))); break;
    default: break;
    }
    return nullptr;
}

inline void finish(Sequence& q, int state, const char* reason) {
    if (q.timer) { KillTimer(nullptr, q.timer); q.timer = 0; }
    q.state = state; q.abortReason = reason; q.endedAt = GetTickCount();
    if (q.root && IsWindow(q.root) && capture(q.root, q.after)) {
        q.diff = compare(q.root, q.before, q.after);
        if (!q.capturePrefix.empty()) q.afterWritten = writeBmp(q.capturePrefix + L"-after.bmp", q.after);
    }
    if (q.method == Method::Virtual) plugin_virtual_input::end();   // leave + held buttons released, slots restored
    if (q.method == Method::Input) {
        if (q.cursorSaved) { q.cursorRestored = SetCursorPos(q.cursorBefore.x, q.cursorBefore.y) != FALSE; }
        HWND fg = GetForegroundWindow();
        q.foregroundChanged = fg != q.foregroundBefore;
        if (q.foregroundChanged && q.foregroundBefore && IsWindow(q.foregroundBefore)) {
            DWORD pid = 0; GetWindowThreadProcessId(fg, &pid);
            if (pid == GetCurrentProcessId()) SetForegroundWindow(q.foregroundBefore);
            q.foregroundRestored = GetForegroundWindow() == q.foregroundBefore;
        }
        if (q.activeBefore && IsWindow(q.activeBefore) && GetActiveWindow() != q.activeBefore && IsWindowEnabled(q.activeBefore)) SetActiveWindow(q.activeBefore);
        q.activeRestored = GetActiveWindow() == q.activeBefore;
    }
    if (q.onEnd) q.onEnd();
    if (q.journal) q.journal(state == 2 ? "sequence_finished" : "sequence_aborted");
}

inline void CALLBACK tick(HWND, UINT, UINT_PTR id, DWORD) {
    Sequence& q = current();
    if (id != q.timer || q.state != 1) { KillTimer(nullptr, id); return; }
    const DWORD now = GetTickCount();
    if (q.waitUntil && int(now - q.waitUntil) < 0) return;
    q.waitUntil = 0;
    if (!q.root || !IsWindow(q.root) || !IsWindowVisible(q.root)) { finish(q, 3, "window_gone"); return; }
    if (q.settling) { finish(q, 2, nullptr); return; }
    if (!IsWindowEnabled(q.root)) { finish(q, 3, "window_disabled_a_modal_dialog_is_up_inspect_plugin_windows"); return; }
    if (q.method == Method::Input) {
        if (GetAsyncKeyState(VK_LBUTTON) < 0 || GetAsyncKeyState(VK_RBUTTON) < 0) {
            // A button still down from our own previous step would have been released by its own 'up'; held = a person.
            finish(q, 3, "a_physical_mouse_button_is_down_someone_is_using_the_mouse"); return;
        }
        if (q.expectKnown) { POINT c{}; GetCursorPos(&c); if (labs(c.x - q.expectCursor.x) > 2 || labs(c.y - q.expectCursor.y) > 2) { q.cursorMovedByUser = true; finish(q, 3, "the_mouse_was_moved_by_someone_else"); return; } }
    }
    // Pacing: let the plug-in drain what it posted itself (bounded: 3 ticks per step / atom).
    if (HIWORD(GetQueueStatus(QS_POSTMESSAGE | QS_INPUT)) && q.deferThisStep < 3) { ++q.deferThisStep; ++q.idleDeferrals; return; }
    q.deferThisStep = 0;
    if (q.method == Method::Virtual && q.atom > 0 && q.atom < q.atoms.size()) {
        StepResult& r = q.results[q.next];
        if (const char* e = deliverAtom(q.root, q.atoms[q.atom], r)) { r.ok = false; r.error = e; ++q.next; finish(q, 3, "step_failed"); return; }
        ++q.atom; ++q.atomsDelivered;
        if (q.atom < q.atoms.size()) return;
        HWND focus = GetFocus(); r.focusAfter = focus; r.focusInside = within(q.root, focus);
        q.lastWasEnter = q.steps[q.next].kind == Kind::Key && q.steps[q.next].vk == VK_RETURN;
        ++q.next; q.atoms.clear(); q.atom = 0;
        if (q.lastWasEnter) q.waitUntil = now + 400;
        return;
    }
    if (q.next > 0) { HWND fNow = GetFocus(); q.results[q.next - 1].focusAfter = fNow; q.results[q.next - 1].focusInside = within(q.root, fNow); }
    if (q.next >= q.steps.size()) { q.settling = true; q.waitUntil = now + DWORD(q.lastWasEnter && q.settleMs < 500 ? 500 : q.settleMs); return; }
    const Step& s = q.steps[q.next];
    StepResult r;
    if (q.method == Method::Virtual && s.kind != Kind::Wait) {
        r.done = true; r.ok = true;
        r.via = plugin_virtual_input::session().installed ? "virtual_messages_device_state_hooked" : "virtual_messages_device_state_NOT_hooked";
        q.atoms = expand(s); q.atom = 0;
        if (q.atoms.empty()) { r.ok = false; r.error = "nothing_to_deliver"; }
        else if (const char* e = deliverAtom(q.root, q.atoms[0], r)) { r.ok = false; r.error = e; }
        else { q.atom = 1; ++q.atomsDelivered; }
        r.atMs = now - q.startedAt; r.foregroundAt = GetForegroundWindow();
        q.results[q.next] = r;
        if (!r.ok) { ++q.next; q.atoms.clear(); finish(q, 3, "step_failed"); return; }
        if (q.atom < q.atoms.size()) return;   // more atoms on the next ticks
        HWND focus = GetFocus(); q.results[q.next].focusAfter = focus; q.results[q.next].focusInside = within(q.root, focus);
        q.lastWasEnter = s.kind == Kind::Key && s.vk == VK_RETURN;
        ++q.next; q.atoms.clear(); q.atom = 0;
        if (q.lastWasEnter) q.waitUntil = now + 400;
        return;
    }
    if (q.method == Method::Virtual) { r.done = true; r.ok = true; r.via = "wait"; }
    else r = q.method == Method::Message ? runMessage(q.root, s) : runInput(q.root, s, q);
    r.atMs = now - q.startedAt;
    HWND focus = GetFocus(); r.focusAfter = focus; r.focusInside = within(q.root, focus);
    if (!r.foregroundAt) r.foregroundAt = GetForegroundWindow();
    q.results[q.next] = r;
    ++q.next;
    if (!r.ok) { finish(q, 3, "step_failed"); return; }
    q.lastWasEnter = s.kind == Kind::Key && s.vk == VK_RETURN;
    if (s.kind == Kind::Wait) q.waitUntil = now + DWORD(s.ms);
    else if (q.lastWasEnter) q.waitUntil = now + 400;
}

// Validates nothing about ownership (the caller does); starts the timer. Returns nullptr or the refusal.
inline const char* start(Sequence&& fresh) {
    Sequence& q = current();
    if (q.state == 1) return "an_input_sequence_is_still_running";
    if (q.timer) KillTimer(nullptr, q.timer);
    q = std::move(fresh);
    q.results.assign(q.steps.size(), StepResult{});
    q.startedAt = GetTickCount(); q.state = 1;
    if (q.method == Method::Input) {
        q.cursorSaved = GetCursorPos(&q.cursorBefore) != FALSE;
        q.foregroundBefore = GetForegroundWindow(); q.activeBefore = GetActiveWindow();
    }
    if (q.onBegin) q.onBegin();
    if (q.method == Method::Virtual) {
        // Hooks go in before the first image so the 'before' print sees the same answers as the steps.
        if (const char* e = plugin_virtual_input::begin(q.root, q.virtualModules.empty() ? nullptr : q.virtualModules.data(), q.virtualModules.size())) {
            q.state = 0; if (q.onEnd) q.onEnd(); return e;
        }
        plugin_virtual_input::activate();
    }
    capture(q.root, q.before);
    if (!q.capturePrefix.empty()) q.beforeWritten = writeBmp(q.capturePrefix + L"-before.bmp", q.before);
    q.timer = SetTimer(nullptr, 0, UINT(q.gapMs), tick);
    if (!q.timer) { q.state = 0; if (q.method == Method::Virtual) plugin_virtual_input::end(); if (q.onEnd) q.onEnd(); return "ui_thread_timer_unavailable"; }
    if (q.journal) q.journal("sequence_started");
    return nullptr;
}
// Bridge stop / editor close: end a running sequence now (restores cursor, foreground, placement).
inline void stop(const char* why) { Sequence& q = current(); if (q.state == 1) finish(q, 3, why); else if (q.timer) { KillTimer(nullptr, q.timer); q.timer = 0; } }

}  // namespace plugin_editor_input
