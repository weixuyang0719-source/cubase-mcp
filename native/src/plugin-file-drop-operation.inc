#pragma once
// Deploy 26: load a plug-in's OWN sound file (.nki, .SerumPreset, .vital, Battery kit, Nexus .fxp, ...) by
// delivering it to the plug-in editor's registered OLE drop target -- the in-process equivalent of dragging
// the file from Explorer onto the open editor. See plugin-file-drop.hpp for the mechanism.
//
// Composition with the existing Instrument state receipt (instrument-preset-state-*):
//   1. instrument_preset_state:action=capture:...           archives the full original component+controller state
//   2. drop_file_on_plugin_editor:...receipt=<that receipt>  pre-write checks, journal, QUEUES the gesture
//      (the gesture runs from the host's own message loop, never inside this mailbox handler, so a plug-in dialog
//      it raises is an ordinary modal loop the mailbox and the UI lane keep answering through)
//   3. observe_plugin_file_drop:...                           re-captures until two reads agree (async loaders)
//   4. instrument_preset_state:action=restore | settle keep=1 the existing single restore / explicit keep
//   inspect_plugin_drop_targets[:window=H]                    READ ONLY census (memory reads, no target calls)
//
// Deploy 28: (a) relaxed receipts (component-only, unstable state) are accepted through the state core;
// (b) receipt=0 + state=none: a drop with NO state receipt for plug-ins whose state cannot be captured -- the
//     state is read once before (if readable) only to report a change measure; restore is unavailable;
// (c) align=cursor: the editor is moved under the real cursor for the gesture (VSTGUI hit-tests GetCursorPos);
// (d) Explorer formats + COPY|MOVE|LINK; the source file is re-checked after the gesture (never moved by us).
//
// What this never does: open or close an editor, move/activate/focus a window, send input, call DoDragDrop,
// post WM_DROPFILES, or touch any process other than this one.
#include "plugin-file-drop.hpp"

namespace plugin_file_drop_native {
using namespace plugin_file_drop;

struct Pending {
    // 0 none, 1 queued, 2 running, 3 returned, 4 not delivered (validation failed before any target call)
    int state = 0;
    unsigned long long request = 0, receipt = 0, generation = 0;
    HWND root = nullptr; int x = 0, y = 0;
    Target target; HMODULE plugin = nullptr;
    std::wstring path; std::string sha256;
    Gesture gesture; unsigned getDataCalls = 0, setDataCalls = 0;
    DWORD queuedAt = 0, startedAt = 0, returnedAt = 0;
    HWND foregroundBefore = nullptr, foregroundAfter = nullptr, activeBefore = nullptr, activeAfter = nullptr;
    const char* error = nullptr;
    // deploy 28
    bool stateless = false, alignCursor = false, aligned = false, positionRestored = false, cursorMoved = false;
    POINT cursor{}; RECT savedRect{};
    std::vector<unsigned char> beforeComp, beforeCont; bool beforeKnown = false, beforeComponentOnly = false;
    WIN32_FILE_ATTRIBUTE_DATA fileBefore{}; bool fileBeforeKnown = false, fileIntact = true, fileChecked = false;
    std::string formats;   // JSON array: offered formats with query/get counts, then unoffered formats asked for
    // deploy 29
    std::shared_ptr<Gesture> live;          // written while the gesture runs (readable from a nested mailbox request)
    std::vector<HWND> rootsBefore;          // visible top-level windows at queue time (plug-in dialogs = new ones)
    bool onscreen = false, scan = false, unparked = false, reparked = false;
    DWORD timing[4]{};                      // ms: validation+points, gesture, (unused), total
};
static Pending& pending() { static auto* p = new Pending(); return *p; }
static unsigned long long generation = 1;
static const UINT gestureMessage = WM_APP + 0x5b;
static HWND messageWindow = nullptr;

static void journal(const char* phase, const Pending& p, const char* detail) {
    wchar_t path[1024];
    swprintf_s(path, L"%lsplugin-file-drop-journal.jsonl", bridgeDir);
    FILE* j = nullptr;
    _wfopen_s(&j, path, L"ab");
    if (!j) return;
    fprintf(j, "{\"request\":%llu,\"receipt\":%llu,\"phase\":\"%s\",\"tick_ms\":%llu,\"root\":\"%p\",\"target_window\":\"%p\",\"target\":\"%p\",\"x\":%d,\"y\":%d,"
               "\"enter\":%s,\"over\":%s,\"drop\":%s,\"leave\":%s,\"faulted\":%s,\"drop_result\":%ld,\"drop_effect\":%lu,\"stage\":",
            p.request, p.receipt, phase, GetTickCount64(), (void*)p.root, (void*)p.target.window, (void*)p.target.object, p.x, p.y,
            p.gesture.enterCalled ? "true" : "false", p.gesture.overCalled ? "true" : "false", p.gesture.dropCalled ? "true" : "false",
            p.gesture.leaveCalled ? "true" : "false", p.gesture.faulted ? "true" : "false", (long)p.gesture.dropResult, p.gesture.dropEffect);
    jsonString(j, p.gesture.stage);
    fputs(",\"file_sha256\":", j); jsonString(j, p.sha256.c_str());
    fputs(",\"detail\":", j); jsonString(j, detail);
    fputs("}\n", j);
    fflush(j); _commit(_fileno(j)); fclose(j);
}
// Same durability as the archive, checked: the queue is refused if this line cannot be committed.
static bool journalDurable(const char* phase, const Pending& p, const char* detail) {
    wchar_t path[1024];
    swprintf_s(path, L"%lsplugin-file-drop-journal.jsonl", bridgeDir);
    FILE* j = nullptr;
    if (_wfopen_s(&j, path, L"ab") || !j) return false;
    fprintf(j, "{\"request\":%llu,\"receipt\":%llu,\"phase\":\"%s\",\"tick_ms\":%llu,\"root\":\"%p\",\"target_window\":\"%p\",\"target\":\"%p\",\"x\":%d,\"y\":%d,\"file_sha256\":",
            p.request, p.receipt, phase, GetTickCount64(), (void*)p.root, (void*)p.target.window, (void*)p.target.object, p.x, p.y);
    jsonString(j, p.sha256.c_str());
    fputs(",\"detail\":", j); jsonString(j, detail); fputs("}\n", j);
    const bool good = !ferror(j) && fflush(j) == 0 && _commit(_fileno(j)) == 0;
    return fclose(j) == 0 && good;
}

static void emitWidePath(FILE* f, const wchar_t* text) {
    fputc('"', f);
    for (int i = 0; text && text[i] && i < 1024; ++i) {
        const unsigned c = (unsigned short)text[i];
        if (c == '"' || c == '\\') { fputc('\\', f); fputc(int(c), f); }
        else if (c < 0x20 || c >= 0x7f) fprintf(f, "\\u%04x", c);
        else fputc(int(c), f);
    }
    fputc('"', f);
}
static void emitModule(FILE* f, HMODULE m) {
    if (!m) { fputs("null", f); return; }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(m, path, MAX_PATH);
    emitWidePath(f, path);
}
static void inspect(FILE* f, const char* arg) {
    Census c;
    if (arg && *arg) {
        unsigned long long h = 0; int used = 0;
        if (sscanf_s(arg, "window=%llx%n", &h, &used) != 1 || arg[used] || !h) { controlError(f, "inspect_plugin_drop_targets_argument_must_be_window_hex"); return; }
        c.only = HWND(uintptr_t(h));
        if (!ownVisibleTopLevel(c.only)) { controlError(f, "window_is_not_a_visible_top_level_window_of_this_process"); return; }
    }
    EnumWindows(collectRoot, LPARAM(&c));
    const HMODULE host = GetModuleHandleW(nullptr);
    fprintf(f, "\"ok\":true,\"read_only\":true,\"target_calls\":0,\"property\":\"OleDropTargetInterface\",\"roots_truncated\":%s,\"disabled_visible_roots\":%d,\"roots\":[",
            c.truncated ? "true" : "false", disabledVisibleRoots());
    bool firstRoot = true;
    for (int i = 0; i < c.rootCount; ++i) {
        HWND r = c.roots[i];
        auto targets = targetsUnder(r);
        if (targets.list.empty() && !c.only) continue;
        if (!firstRoot) fputc(',', f);
        firstRoot = false;
        wchar_t cls[128]{}, title[512]{};
        GetClassNameW(r, cls, 128); GetWindowTextW(r, title, 512);
        RECT wr{}, cr{}; GetWindowRect(r, &wr); GetClientRect(r, &cr);
        POINT origin{0, 0}; ClientToScreen(r, &origin);
        fprintf(f, "{\"window\":\"%llx\",\"class\":", (unsigned long long)uintptr_t(r)); emitWidePath(f, cls);
        fputs(",\"title\":", f); emitWidePath(f, title);
        fprintf(f, ",\"enabled\":%s,\"iconic\":%s,\"ui_thread\":%s,\"window_rect\":[%ld,%ld,%ld,%ld],\"client_size\":[%ld,%ld],"
                   "\"client_origin_in_window_capture\":[%ld,%ld],\"targets_truncated\":%s,\"targets\":[",
                IsWindowEnabled(r) ? "true" : "false", IsIconic(r) ? "true" : "false",
                GetWindowThreadProcessId(r, nullptr) == GetCurrentThreadId() ? "true" : "false",
                wr.left, wr.top, wr.right, wr.bottom, cr.right, cr.bottom, origin.x - wr.left, origin.y - wr.top,
                targets.truncated ? "true" : "false");
        bool firstTarget = true;
        for (auto& t : targets.list) {
            if (!firstTarget) fputc(',', f);
            firstTarget = false;
            wchar_t tc[128]{}; GetClassNameW(t.window, tc, 128);
            RECT tr{}; GetWindowRect(t.window, &tr);
            POINT tl{tr.left, tr.top}, br{tr.right, tr.bottom};
            ScreenToClient(r, &tl); ScreenToClient(r, &br);
            fprintf(f, "{\"window\":\"%llx\",\"class\":", (unsigned long long)uintptr_t(t.window)); emitWidePath(f, tc);
            fprintf(f, ",\"visible\":%s,\"rect_in_root_client\":[%ld,%ld,%ld,%ld],\"vtable_readable\":%s,\"host_code\":%s,\"code_module\":",
                    IsWindowVisible(t.window) ? "true" : "false", tl.x, tl.y, br.x, br.y, t.readable ? "true" : "false",
                    t.module == host ? "true" : "false");
            emitModule(f, t.module);
            fputs(",\"window_class_module\":", f);
            emitModule(f, HMODULE(GetClassLongPtrW(t.window, GCLP_HMODULE)));
            fputc('}', f);
        }
        fputs("]}", f);
    }
    fputs("],\"note\":\"x,y for drop_file_on_plugin_editor are client coordinates of the root window; a ui_capture image starts at window_rect, so subtract client_origin_in_window_capture\"}", f);
}

// ---- deferred gesture (host message loop, UI thread) ------------------------------------------------------
static bool sameFile(const WIN32_FILE_ATTRIBUTE_DATA& a, const WIN32_FILE_ATTRIBUTE_DATA& b) {
    return a.nFileSizeHigh == b.nFileSizeHigh && a.nFileSizeLow == b.nFileSizeLow &&
           a.ftLastWriteTime.dwLowDateTime == b.ftLastWriteTime.dwLowDateTime && a.ftLastWriteTime.dwHighDateTime == b.ftLastWriteTime.dwHighDateTime;
}
static std::string formatsJson(const FileDataObject& data) {
    std::string out = "{\"offered\":[";
    for (size_t i = 0; i < data.offered.size(); ++i) {
        const auto& o = data.offered[i];
        out += (i ? ",{\"format\":\"" : "{\"format\":\"") + std::string(o.name) + "\",\"bytes\":" + std::to_string(o.bytes.size()) +
               ",\"QueryGetData\":" + std::to_string(o.queries) + ",\"GetData\":" + std::to_string(o.gets) + "}";
    }
    out += "],\"asked_not_offered\":[";
    for (unsigned i = 0; i < data.unofferedCount; ++i) {
        std::string name = formatName(data.unofferedAsked[i]);
        for (char& c : name) if (c == '"' || c == '\\') c = '?';
        out += (i ? ",\"" : "\"") + name + "\"";
    }
    out += "],\"EnumFormatEtc_calls\":" + std::to_string(data.enumCalls) + "}";
    return out;
}
static void runGesture() {
    auto& p = pending();
    if (p.state != 1) return;
    const unsigned long long mine = p.generation;
    p.state = 2; p.startedAt = GetTickCount();
    auto* owned = instrument_preset_state_native::owned().get();
    auto restorePosition = [&]() {
        if (p.aligned && !p.positionRestored && IsWindow(p.root)) p.positionRestored = restoreWindowPosition(p.root, p.savedRect);
    };
    auto repark = [&]() {
        if (p.unparked && !p.reparked && IsWindow(p.root)) { RECT ignored{}; p.reparked = p0_background_plugin_load::parkOffscreen(p.root, ignored); }
    };
    auto finishUndelivered = [&](const char* error) {
        restorePosition();
        repark();
        p.error = error; p.state = 4; p.returnedAt = GetTickCount();
        bool reverted = p.stateless;
        if (!p.stateless)
            if (auto* r = instrument_preset_state_native::owned().get(); r && r->core.number == p.receipt && r->archive)
                reverted = instrument_preset_state::revertQueued(r->core, *r->archive);
        journal(p.stateless ? "not_delivered_stateless" : reverted ? "not_delivered_reverted" : "not_delivered_revert_failed", p, error);
    };
    if (!p.stateless && (!owned || owned->core.number != p.receipt || owned->core.phase != instrument_preset_state::Receipt::DropQueued)) {
        finishUndelivered("receipt_changed_before_gesture"); return;
    }
    if (!ownVisibleTopLevel(p.root) || !IsWindowEnabled(p.root) || IsIconic(p.root) || disabledVisibleRoots()) {
        finishUndelivered("editor_window_gone_hidden_disabled_or_host_modal_before_gesture"); return;
    }
    // place=onscreen: a bridge-parked editor goes back to where the host put it for the gesture only.
    const auto editor = p0_background_plugin_load::editorOwned();
    if (p.onscreen) {
        if (!editor || editor->window != p.root || !editor->parked) { finishUndelivered("place_onscreen_needs_the_bridge_parked_editor_of_this_window"); return; }
        p.unparked = p0_background_plugin_load::unpark(p.root, editor->originalRect);
        if (!p.unparked) { finishUndelivered("unpark_for_gesture_failed"); return; }
    }
    if (p.alignCursor) {
        p.aligned = alignPointToCursor(p.root, p.x, p.y, p.savedRect, p.cursor);
        if (!p.aligned) { finishUndelivered("align_to_cursor_failed_window_not_moved"); return; }
    }
    // Same thread as the target: nothing can run between this re-validation and the first call.
    const Hit h = hitTest(p.root, p.x, p.y);
    if (!h.inside || !h.target.object || !sameTarget(h.target, p.target) || h.target.module != p.plugin) {
        repark(); finishUndelivered("drop_target_changed_before_gesture"); return;
    }
    std::vector<ScanPoint> points{{h.target.object, h.target.window, POINT{p.x, p.y}, h.screen}};
    if (p.scan && !p.aligned) {   // align=cursor moves the window for ONE point: no scan with it
        for (auto c : candidatePoints(p.root, p.plugin).points) {
            if (c.x == p.x && c.y == p.y) continue;
            const Hit extra = hitTest(p.root, int(c.x), int(c.y));
            if (extra.inside && extra.target.object && extra.target.readable && extra.target.module == p.plugin)
                points.push_back({extra.target.object, extra.target.window, c, extra.screen});
        }
    }
    p.timing[0] = GetTickCount() - p.startedAt;
    p.foregroundBefore = GetForegroundWindow(); p.activeBefore = GetActiveWindow();
    p.fileBeforeKnown = GetFileAttributesExW(p.path.c_str(), GetFileExInfoStandard, &p.fileBefore) != FALSE;
    journal("gesture_begin", p, nullptr);
    auto* data = new (std::nothrow) FileDataObject(p.path);
    if (!data) { finishUndelivered("data_object_allocation_failed"); return; }
    auto live = std::make_shared<Gesture>();
    p.live = live;
    InterlockedIncrement(&gestureDepth());
    deliverScan(points, data, *live);   // Drop may run a plug-in modal loop (e.g. Kontakt "Content Missing")
    InterlockedDecrement(&gestureDepth());
    const Gesture g = *live;
    // Bridge stop or a new request may have replaced everything while a plug-in dialog was up.
    if (pending().generation != mine) { data->Release(); return; }
    p.timing[1] = GetTickCount() - p.startedAt - p.timing[0];
    if (p.aligned) { POINT now{}; GetCursorPos(&now); p.cursorMoved = now.x != p.cursor.x || now.y != p.cursor.y; }
    restorePosition();
    repark();
    p.gesture = g; p.getDataCalls = data->getDataCalls; p.setDataCalls = data->setDataCalls;
    p.formats = formatsJson(*data);
    data->Release();
    WIN32_FILE_ATTRIBUTE_DATA after{};
    p.fileChecked = p.fileBeforeKnown;
    p.fileIntact = !p.fileBeforeKnown || (GetFileAttributesExW(p.path.c_str(), GetFileExInfoStandard, &after) && sameFile(p.fileBefore, after));
    p.foregroundAfter = GetForegroundWindow(); p.activeAfter = GetActiveWindow();
    p.returnedAt = GetTickCount();
    if (!g.anyCall()) { finishUndelivered("no_target_call_made"); return; }
    bool persisted = p.stateless;
    if (!p.stateless)
        if (auto* r = instrument_preset_state_native::owned().get(); r && r->core.number == p.receipt && r->archive)
            persisted = instrument_preset_state::markReturned(r->core, g.dropCalled, *r->archive);
    p.state = 3;
    p.error = g.faulted ? "access_violation_inside_plugin_drop_target_state_unknown" :
              !g.dropCalled ? "plugin_refused_the_file_at_this_point_no_Drop_called" :
              FAILED(g.dropResult) ? "plugin_Drop_returned_failure" :
              !p.fileIntact ? "source_file_changed_during_gesture_inspect_it" :
              !persisted ? "returned_phase_journal_failed" : nullptr;
    journal("gesture_returned", p, p.error);
}
static LRESULT CALLBACK messageProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == gestureMessage) { runGesture(); return 0; }
    return DefWindowProcW(h, m, w, l);
}
static bool ensureMessageWindow() {
    if (messageWindow && IsWindow(messageWindow)) return true;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&messageProc, &self);
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = messageProc; wc.hInstance = self; wc.lpszClassName = L"CodexMultiBridgePluginFileDrop";
    RegisterClassExW(&wc);
    messageWindow = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, self, nullptr);
    return messageWindow != nullptr;
}

static void refuse(FILE* f, const char* error) {
    fputs("\"ok\":false,\"read_only\":true,\"queued\":false,\"target_calls\":0,\"mutation_submitted\":false,\"error\":", f);
    jsonString(f, error); fputc('}', f);
}

static void drop(FILE* f, unsigned long long id, const char* text) {
    DropWire w;
    if (!text || !parseDrop(text, w)) { refuse(f, "closed_drop_file_on_plugin_editor_wire_required"); return; }
    if (w.pid != GetCurrentProcessId()) { refuse(f, "expected_pid_mismatch"); return; }
    if (GetCurrentThreadId() != bridgeThread) { refuse(f, "host_UI_thread_required"); return; }
    APTTYPE apartment{}; APTTYPEQUALIFIER qualifier{};
    if (CoGetApartmentType(&apartment, &qualifier) != S_OK || (apartment != APTTYPE_MAINSTA && apartment != APTTYPE_STA)) { refuse(f, "single_threaded_OLE_apartment_required"); return; }
    if (pending().state == 1 || pending().state == 2) { refuse(f, "a_plugin_file_drop_is_still_queued_or_running"); return; }
    if (!w.stateless && (!instrument_preset_state_native::pending() || instrument_preset_state_native::pendingSerial() != w.receipt)) { refuse(f, "exact_captured_Instrument_state_receipt_required_or_receipt_0_state_none"); return; }
    const auto file = identify(w.path);
    if (!file.ok) { refuse(f, file.error); return; }
    if (file.sha256 != w.sha256) { refuse(f, "exact_drop_file_SHA256_required"); return; }
    const HWND root = HWND(uintptr_t(w.window));
    if (!ownVisibleTopLevel(root) || !IsWindowEnabled(root) || IsIconic(root)) { refuse(f, "visible_enabled_restored_top_level_editor_window_of_this_process_required"); return; }
    if (GetWindowThreadProcessId(root, nullptr) != GetCurrentThreadId()) { refuse(f, "editor_window_not_on_host_UI_thread"); return; }
    if (disabledVisibleRoots()) { refuse(f, "host_modal_state_or_disabled_window_present"); return; }

    char scope[180]{};
    sprintf_s(scope, "expected_pid=%u:expected_root=%llx:track_ref=%llx", w.pid, (unsigned long long)w.root, (unsigned long long)w.track);
    instrument_preset_state_native::withSession(f, scope, [&](instrument_preset_state_native::FormalSessionOps& ops, const vst_instrument_routing::Instrument& target,
                                                             BridgeUnknown*, auto&, auto& read, uintptr_t image, uint64_t) {
        auto* receiptOwner = instrument_preset_state_native::owned().get();
        const void* componentObject = nullptr;
        if (!w.stateless) {
            auto& r = *receiptOwner;
            ops.component = r.component; ops.controller = r.controller; ops.componentOnlyMode = r.core.componentOnly ? 1 : 0;
            if (!(ops.identity.processorFuid == r.core.original.identity.processorFuid) || ops.identity.project != r.core.original.identity.project ||
                ops.identity.track != r.core.original.identity.track || ops.identity.device != r.core.original.identity.device) {
                refuse(f, "original_same_project_Instrument_instance_required"); return;
            }
            componentObject = r.component;
        } else {
            // A held receipt on THIS instrument must be used (or settled) instead: a stateless drop would move the
            // state under it. A receipt on another instrument is unaffected.
            if (receiptOwner && receiptOwner->core.original.identity.device == ops.identity.device) {
                refuse(f, "this_Instrument_has_a_state_receipt_drop_with_it_or_settle_it_first"); return;
            }
            const auto roles = instrument_state_reader::borrowed(read, image, target);   // memory reads only
            if (!roles.complete) { refuse(f, "pinned_Instrument_component_role_unreadable"); return; }
            componentObject = reinterpret_cast<const void*>(roles.componentBorrowed);
        }
        // The plug-in binary = module holding the code of the Instrument's own IComponent.
        uintptr_t vt = 0, entries[7]{};
        HMODULE plugin = readVtable(componentObject, &vt, entries) ? moduleOf(vt) : nullptr;
        if (!plugin || plugin == GetModuleHandleW(nullptr) || moduleOf(entries[0]) != plugin) { refuse(f, "plugin_binary_of_the_Instrument_unidentified"); return; }
        // This slot's own editor flag (APluginSlot +0x3e8, the "e" button) must read open.
        const uintptr_t edit = target.slot + 0x3e8 + 0x10;
        bool editorOpen = false;
        if (target.slot && p0_insert_slot_profile::binary(image, read) && p0_insert_slot_profile::member(image, target.slot, edit, 0x3e8, read)) {
            const float raw = instrumentLoadRaw((BridgeUnknown*)edit);
            editorOpen = raw == 1.0f;
            if (raw != 0.0f && raw != 1.0f) { refuse(f, "slot_editor_flag_unreadable"); return; }
        } else { refuse(f, "slot_editor_flag_unreadable"); return; }
        if (!editorOpen) { refuse(f, "open_editor_of_this_Instrument_required_bridge_does_not_open_editors"); return; }
        // Exactly one open editor window of this plug-in binary in the process, and it is the named window:
        // two open Kontakt editors would make the window -> instance binding ambiguous.
        // Binding window -> instance: the bridge's own editor receipt for THIS device and window (deploy 27);
        // otherwise exactly one open editor of this plug-in binary in the process (deploy 26 rule).
        const auto editor = p0_background_plugin_load::editorOwned();
        const bool boundByReceipt = editor && editor->window == root && editor->original.device == target.device;
        if (!boundByReceipt) {
            HWND firstRoot = nullptr;
            const int roots = rootsWithModule(plugin, &firstRoot);
            if (roots != 1 || firstRoot != root) { refuse(f, roots > 1 ? "several_open_editors_of_this_plugin_binary_instance_ambiguous" : "named_window_holds_no_drop_target_of_this_plugin_binary"); return; }
        }
        const Hit h = hitTest(root, w.x, w.y);
        if (!h.inside) { refuse(f, "point_outside_editor_window_client_area"); return; }
        if (!h.target.object) { refuse(f, "no_registered_drop_target_at_this_point"); return; }
        if (!h.target.readable || h.target.module != plugin) { refuse(f, h.target.module == GetModuleHandleW(nullptr) ? "point_resolves_to_a_host_drop_target_not_the_plugin" : "drop_target_at_point_is_not_this_plugin_binary"); return; }

        auto& p = pending();
        p = Pending{};
        p.generation = ++generation; p.request = id; p.receipt = w.receipt; p.root = root; p.x = w.x; p.y = w.y;
        p.target = h.target; p.plugin = plugin; p.path = w.path; p.sha256 = file.sha256;
        p.stateless = w.stateless; p.alignCursor = w.alignCursor; p.onscreen = w.onscreen; p.scan = w.scan;
        p.rootsBefore = visibleRoots();
        if (w.stateless) {
            // Reference read for the change measure only (getState, read only). Unreadable -> no measure, still allowed.
            instrument_state_reader::Snapshot s;
            if (ops.read && ops.read(s) && s.complete && s.state.componentComplete) {
                p.beforeKnown = true; p.beforeComponentOnly = !s.state.controllerComplete;
                p.beforeComp = s.state.component; if (s.state.controllerComplete) p.beforeCont = s.state.controller;
            }
            // A plug-in may not expose a baseline. A lost owner or a failed
            // read window during getState must not queue a drop to a stale editor.
            if (!ops.current()) { p = Pending{}; refuse(f, "instrument_owner_changed_nothing_queued"); return; }
            if (!journalDurable("queued_stateless", p, p.beforeKnown ? "reference_state_read" : "reference_state_unreadable") || !ensureMessageWindow()) {
                p = Pending{}; refuse(f, "durable_drop_journal_or_message_window_unavailable_nothing_queued"); return;
            }
            p.state = 1; p.queuedAt = GetTickCount();
            if (!PostMessageW(messageWindow, gestureMessage, 0, 0)) { journal("post_failed_stateless", p, nullptr); p = Pending{}; refuse(f, "post_failed_nothing_queued"); return; }
            fprintf(f, "\"ok\":true,\"read_only\":false,\"queued\":true,\"runs_on\":\"host_ui_thread_message_loop\",\"target_calls\":0,\"receipt_id\":0,"
                       "\"state_receipt\":\"none\",\"restore_available\":false,\"reference_state_read\":%s,\"reference_component_bytes\":%zu,"
                       "\"window\":\"%llx\",\"target_window\":\"%llx\",\"screen_point\":[%ld,%ld],\"align_cursor\":%s,\"offered_effects\":\"COPY|MOVE|LINK\","
                       "\"file_bytes\":%llu,\"file_sha256\":\"%s\",\"plugin_module\":",
                    p.beforeKnown ? "true" : "false", p.beforeComp.size(), (unsigned long long)uintptr_t(root), (unsigned long long)uintptr_t(h.target.window),
                    h.screen.x, h.screen.y, w.alignCursor ? "true" : "false", file.bytes, file.sha256.c_str());
            emitModule(f, plugin);
            fputs(",\"effect_verified\":false,\"next\":\"observe_plugin_file_drop receipt=0 (change measure only; no restore)\",\"error\":null}", f);
            return;
        }
        auto& r = *receiptOwner;
        auto queued = instrument_preset_state::queueExternal(ops, r.core, *r.archive);
        if (!queued.ok) { p = Pending{}; refuse(f, queued.error.c_str()); return; }
        if (!journalDurable("queued", p, nullptr) || !ensureMessageWindow()) {
            const bool reverted = instrument_preset_state::revertQueued(r.core, *r.archive);
            p = Pending{};
            refuse(f, reverted ? "durable_drop_journal_or_message_window_unavailable_nothing_queued" : "drop_journal_failed_and_receipt_revert_failed_inspect_receipt");
            return;
        }
        p.state = 1; p.queuedAt = GetTickCount();
        if (!PostMessageW(messageWindow, gestureMessage, 0, 0)) {
            const bool reverted = instrument_preset_state::revertQueued(r.core, *r.archive);
            journal(reverted ? "post_failed_reverted" : "post_failed_revert_failed", p, nullptr);
            p = Pending{};
            refuse(f, reverted ? "post_failed_nothing_queued" : "post_failed_and_receipt_revert_failed_inspect_receipt");
            return;
        }
        fprintf(f, "\"ok\":true,\"read_only\":false,\"queued\":true,\"runs_on\":\"host_ui_thread_message_loop\",\"target_calls\":0,\"receipt_id\":%llu,\"phase\":%u,"
                   "\"window\":\"%llx\",\"target_window\":\"%llx\",\"deepest_window\":\"%llx\",\"depth\":%d,\"screen_point\":[%ld,%ld],\"offered_effects\":\"COPY|MOVE|LINK\",\"state_unstable\":%s,\"controller_state\":\"%s\",\"align_cursor\":%s,"
                   "\"file_bytes\":%llu,\"file_sha256\":\"%s\",\"editor_open\":true,\"editor_opened_by_bridge\":false,\"plugin_module\":",
                (unsigned long long)w.receipt, (unsigned)r.core.phase, (unsigned long long)uintptr_t(root), (unsigned long long)uintptr_t(h.target.window),
                (unsigned long long)uintptr_t(h.deepest), h.depth, h.screen.x, h.screen.y, r.core.unstable ? "true" : "false",
                r.core.componentOnly ? "absent" : "present", w.alignCursor ? "true" : "false", file.bytes, file.sha256.c_str());
        emitModule(f, plugin);
        fputs(",\"effect_verified\":false,\"next\":\"observe_plugin_file_drop until stable, then instrument_preset_state restore or settle keep=1\",\"error\":null}", f);
    });
}

static void emitWindows(FILE* f, const std::vector<PluginWindow>& list) {
    fputc('[', f);
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& w = list[i];
        fprintf(f, "%s{\"window\":\"%llx\",\"class\":", i ? "," : "", (unsigned long long)uintptr_t(w.window));
        emitWidePath(f, w.cls.c_str());
        fputs(",\"title\":", f); emitWidePath(f, w.title.c_str());
        fprintf(f, ",\"owner\":\"%llx\",\"owned_by_editor\":%s,\"new_since_drop_queued\":%s,\"enabled\":%s,\"likely_modal\":%s,\"rect\":[%ld,%ld,%ld,%ld],\"texts\":[",
                (unsigned long long)uintptr_t(w.owner), w.ownedByEditor ? "true" : "false", w.isNew ? "true" : "false", w.enabled ? "true" : "false",
                w.owner && !w.ownerEnabled ? "true" : "false", w.rect.left, w.rect.top, w.rect.right, w.rect.bottom);
        for (size_t k = 0; k < w.texts.size(); ++k) { if (k) fputc(',', f); emitWidePath(f, w.texts[k].c_str()); }
        fputs("],\"child_classes\":[", f);
        for (size_t k = 0; k < w.childClasses.size(); ++k) { if (k) fputc(',', f); emitWidePath(f, w.childClasses[k].c_str()); }
        fprintf(f, "],\"text_complete\":%s}", w.texts.empty() && !w.childClasses.empty() ? "false" : "null");
    }
    fputc(']', f);
}
static void emitGesture(FILE* f) {
    const auto& p = pending();
    static const char* const names[] = {"none", "queued", "running", "returned", "not_delivered"};
    fprintf(f, "\"gesture\":{\"request\":%llu,\"receipt\":%llu,\"state\":\"%s\",\"stage\":", p.request, p.receipt, names[p.state < 0 || p.state > 4 ? 0 : p.state]);
    jsonString(f, p.gesture.stage);
    fprintf(f, ",\"DragEnter_called\":%s,\"DragEnter_result\":%ld,\"DragEnter_effect\":%lu,\"DragOver_called\":%s,\"DragOver_result\":%ld,\"DragOver_effect\":%lu,"
               "\"Drop_called\":%s,\"Drop_result\":%ld,\"Drop_effect\":%lu,\"DragLeave_called\":%s,\"access_violation_contained\":%s,\"GetData_calls\":%u,\"SetData_calls\":%u,"
               "\"running_ms\":%lu,\"foreground_changed\":%s,\"active_window_changed\":%s,\"error\":",
            p.gesture.enterCalled ? "true" : "false", (long)p.gesture.enterResult, p.gesture.enterEffect,
            p.gesture.overCalled ? "true" : "false", (long)p.gesture.overResult, p.gesture.overEffect,
            p.gesture.dropCalled ? "true" : "false", (long)p.gesture.dropResult, p.gesture.dropEffect,
            p.gesture.leaveCalled ? "true" : "false", p.gesture.faulted ? "true" : "false", p.getDataCalls, p.setDataCalls,
            p.state == 2 ? (unsigned long)(GetTickCount() - p.startedAt) : 0ul,
            p.state == 3 && p.foregroundAfter != p.foregroundBefore ? "true" : "false",
            p.state == 3 && p.activeAfter != p.activeBefore ? "true" : "false");
    jsonString(f, p.error);
    // deploy 29: live view (the gesture may be inside the plug-in's Drop right now) + every point tried
    const Gesture& g = p.live ? *p.live : p.gesture;
    fprintf(f, ",\"drop_in_progress\":%s,\"live_stage\":", p.state == 2 ? "true" : "false");
    jsonString(f, g.stage);
    fputs(",\"attempts\":[", f);
    for (size_t i = 0; i < g.attempts.size(); ++i) {
        const auto& a = g.attempts[i];
        fprintf(f, "%s{\"client\":[%ld,%ld],\"screen\":[%ld,%ld],\"target_window\":\"%llx\",\"DragEnter_result\":%ld,\"DragEnter_effect\":%lu,"
                   "\"DragOver_called\":%s,\"DragOver_result\":%ld,\"DragOver_effect\":%lu,\"accepted\":%s}",
                i ? "," : "", a.client.x, a.client.y, a.screen.x, a.screen.y, (unsigned long long)uintptr_t(a.targetWindow), (long)a.enterResult, a.enterEffect,
                a.overCalled ? "true" : "false", (long)a.overResult, a.overEffect, a.accepted ? "true" : "false");
    }
    fprintf(f, "],\"Drop_called_live\":%s,\"timing_ms\":{\"queue_to_start\":%lu,\"validation_and_points\":%lu,\"gesture\":%lu},\"place_onscreen\":%s,\"unparked_for_gesture\":%s,\"reparked\":%s,\"plugin_windows\":",
            g.dropCalled ? "true" : "false", p.startedAt && p.queuedAt ? (unsigned long)(p.startedAt - p.queuedAt) : 0ul, (unsigned long)p.timing[0],
            p.state == 2 ? (unsigned long)(GetTickCount() - p.startedAt - p.timing[0]) : (unsigned long)p.timing[1],
            p.onscreen ? "true" : "false", p.unparked ? "true" : "false", p.reparked ? "true" : "false");
    emitWindows(f, p.root ? pluginWindows(p.rootsBefore, p.root) : std::vector<PluginWindow>{});
    fprintf(f, ",\"stateless\":%s,\"align_cursor\":%s,\"aligned\":%s,\"position_restored\":%s,\"cursor_moved_during_gesture\":%s,\"cursor\":[%ld,%ld],"
               "\"offered_effects\":%lu,\"target_chose_move\":%s,\"source_file_checked\":%s,\"source_file_intact\":%s,\"formats\":%s}",
            p.stateless ? "true" : "false", p.alignCursor ? "true" : "false", p.aligned ? "true" : "false", p.positionRestored ? "true" : "false",
            p.cursorMoved ? "true" : "false", p.cursor.x, p.cursor.y, p.gesture.offered,
            (p.gesture.dropEffect & DROPEFFECT_MOVE) && !(p.gesture.dropEffect & DROPEFFECT_COPY) ? "true" : "false",
            p.fileChecked ? "true" : "false", p.fileIntact ? "true" : "false", p.formats.empty() ? "null" : p.formats.c_str());
}

static void observe(FILE* f, const char* text) {
    ObserveWire w;
    if (!text || !parseObserve(text, w)) { refuse(f, "closed_observe_plugin_file_drop_wire_required"); return; }
    if (w.pid != GetCurrentProcessId()) { refuse(f, "expected_pid_mismatch"); return; }
    const auto& p = pending();
    if (p.receipt != w.receipt || !p.state || p.stateless != (w.receipt == 0)) { refuse(f, "no_plugin_file_drop_for_this_receipt"); return; }
    // While the gesture runs (e.g. a plug-in dialog inside Drop), never call into the plug-in.
    if (p.state == 1 || p.state == 2) {
        // Never call into the plug-in while its Drop is running (it may be inside its own modal dialog).
        const auto windows = p.root ? pluginWindows(p.rootsBefore, p.root) : std::vector<PluginWindow>{};
        bool modal = false; for (auto& pw : windows) modal |= pw.owner && !pw.ownerEnabled;
        fprintf(f, "\"ok\":true,\"read_only\":true,\"state_read\":false,\"drop_in_progress\":true,\"plugin_dialog_up\":%s,", modal ? "true" : "false");
        emitGesture(f);
        fputs(modal ? ",\"error\":\"plugin_dialog_waiting_for_an_answer_see_plugin_windows_then_dismiss_plugin_dialog_or_ask_the_user\"}"
                    : ",\"error\":\"gesture_still_queued_or_running_observe_later\"}", f);
        return;
    }
    char stateScope[180]{};
    sprintf_s(stateScope, "expected_pid=%u:expected_root=%llx:track_ref=%llx", w.pid, (unsigned long long)w.root, (unsigned long long)w.track);
    if (p.stateless) {
        // Change measure only: two fresh reads (read noise) against the reference read taken before the drop.
        instrument_preset_state_native::withSession(f, stateScope, [&](instrument_preset_state_native::FormalSessionOps& ops, const vst_instrument_routing::Instrument&,
                                                                      BridgeUnknown*, auto&, auto&, uintptr_t, uint64_t) {
            instrument_state_reader::Snapshot a, b;
            const bool readA = ops.read && ops.read(a) && a.complete && a.state.componentComplete;
            const bool readB = readA && ops.read(b) && b.complete && b.state.componentComplete;
            instrument_preset_state::State before{p.beforeComp, p.beforeCont, p.beforeKnown}, now{}, again{};
            if (readA) { now.comp = a.state.component; if (a.state.controllerComplete) now.cont = a.state.controller; now.complete = true; }
            if (readB) { again.comp = b.state.component; if (b.state.controllerComplete) again.cont = b.state.controller; again.complete = true; }
            const auto change = instrument_preset_state::diff(before, now), noise = instrument_preset_state::diff(now, again);
            fprintf(f, "\"ok\":%s,\"read_only\":true,\"state_read\":%s,\"receipt_id\":0,\"state_receipt\":\"none\",\"restore_available\":false,"
                       "\"reference_state_read\":%s,\"change\":{\"differing_bytes\":%zu,\"component_bytes\":[%zu,%zu],\"controller_bytes\":[%zu,%zu]},"
                       "\"read_noise\":{\"measured\":%s,\"differing_bytes\":%zu,\"length_stable\":%s},\"reference_component_sha256\":",
                    readA ? "true" : "false", readA ? "true" : "false", p.beforeKnown ? "true" : "false",
                    p.beforeKnown && readA ? change.differingBytes : 0, change.compA, change.compB, change.contA, change.contB,
                    readB ? "true" : "false", readB ? noise.differingBytes : 0, readB && noise.lengthStable() ? "true" : "false");
            jsonString(f, p.beforeKnown ? instrument_preset_state_native::hash(p.beforeComp).c_str() : nullptr);
            fputs(",\"current_component_sha256\":", f); jsonString(f, readA ? instrument_preset_state_native::hash(now.comp).c_str() : nullptr);
            fputs(",\"acceptance_basis\":\"caller decides from change vs read_noise; NOT proof the intended sound loaded\",", f);
            emitGesture(f);
            fputs(",\"error\":", f); jsonString(f, readA ? nullptr : "plugin_state_unreadable_now_gesture_result_only");
            fputc('}', f);
        });
        return;
    }
    if (!instrument_preset_state_native::pending() || instrument_preset_state_native::pendingSerial() != w.receipt) { refuse(f, "exact_Instrument_state_receipt_required"); return; }
    instrument_preset_state_native::withSession(f, stateScope, [&](instrument_preset_state_native::FormalSessionOps& ops, const vst_instrument_routing::Instrument&,
                                                             BridgeUnknown*, auto&, auto&, uintptr_t, uint64_t) {
        auto& r = *instrument_preset_state_native::owned();
        ops.component = r.component; ops.controller = r.controller; ops.componentOnlyMode = r.core.componentOnly ? 1 : 0;
        if (!(ops.identity.processorFuid == r.core.original.identity.processorFuid) || ops.identity.device != r.core.original.identity.device) {
            refuse(f, "original_same_project_Instrument_instance_required"); return;
        }
        using instrument_preset_state::Receipt;
        instrument_preset_state::ExternalObservation x;
        const bool observable = r.core.phase == Receipt::DropReturned || r.core.phase == Receipt::DropNotDelivered ||
                                ((r.core.phase == Receipt::Applied || r.core.phase == Receipt::ApplyPartialKnown) && !r.core.restoreAttempts);
        if (observable) x = instrument_preset_state::observeExternal(ops, r.core, *r.archive, w.acceptUnchanged);
        fprintf(f, "\"ok\":%s,\"read_only\":%s,\"state_read\":true,\"receipt_id\":%llu,\"phase\":%u,\"stable\":%s,\"state_changed_from_original\":%s,\"back_to_untouched_capture\":%s,",
                observable && x.outcome.ok ? "true" : "false", observable && x.outcome.ok ? "false" : "true", (unsigned long long)r.core.number, (unsigned)r.core.phase,
                x.stable ? "true" : "false", x.changed ? "true" : "false", x.settledToCaptured ? "true" : "false");
        fputs("\"original_component_sha256\":", f); jsonString(f, instrument_preset_state_native::hash(r.core.original.state.comp).c_str());
        fputs(",\"current_component_sha256\":", f); jsonString(f, r.core.expectedKnown ? instrument_preset_state_native::hash(r.core.expected.state.comp).c_str() : nullptr);
        fputs(",\"original_controller_sha256\":", f); jsonString(f, instrument_preset_state_native::hash(r.core.original.state.cont).c_str());
        fputs(",\"current_controller_sha256\":", f); jsonString(f, r.core.expectedKnown ? instrument_preset_state_native::hash(r.core.expected.state.cont).c_str() : nullptr);
        fprintf(f, ",\"state_unstable\":%s,\"controller_state\":\"%s\",\"change_decided\":%s,\"change_from_original\":{\"differing_bytes\":%zu,\"component_bytes\":[%zu,%zu],\"controller_bytes\":[%zu,%zu]},"
                   "\"read_noise\":{\"differing_bytes\":%zu,\"length_stable\":%s},\"capture_read_noise\":{\"differing_bytes\":%zu,\"length_stable\":%s}",
                r.core.unstable ? "true" : "false", r.core.componentOnly ? "absent" : "present", x.changeDecided ? "true" : "false",
                x.fromOriginal.differingBytes, x.fromOriginal.compA, x.fromOriginal.compB, x.fromOriginal.contA, x.fromOriginal.contB,
                x.readNoise.differingBytes, x.readNoise.lengthStable() ? "true" : "false",
                r.core.captureNoise.differingBytes, r.core.captureNoise.lengthStable() ? "true" : "false");
        fputs(r.core.unstable ? ",\"acceptance_basis\":\"state is not byte-stable on this plug-in: compare change_from_original with read_noise / capture_read_noise; NOT proof the intended sound loaded\","
                              : ",\"acceptance_basis\":\"plug-in state bytes changed and stable over two reads; NOT proof the intended sound loaded (verify program name / parameters / render)\",", f);
        emitGesture(f);
        fputs(",\"error\":", f);
        jsonString(f, !observable ? "receipt_not_in_an_observable_drop_phase" : (x.outcome.error.empty() ? nullptr : x.outcome.error.c_str()));
        fputc('}', f);
    });
}

// ---- deploy 30: input sequence bookkeeping (shared by dismiss real_click and drive_plugin_editor) -----------------
static unsigned long long& inputSequenceSerial() { static unsigned long long n = 0; return n; }
static const char* methodName(plugin_editor_input::Method m) {
    return m == plugin_editor_input::Method::Input ? "input" : m == plugin_editor_input::Method::Virtual ? "virtual" : "message";
}
static void inputJournal(unsigned long long sequence, const char* phase, const char* kind) {
    wchar_t path[1024]{};
    swprintf_s(path, L"%lsplugin-editor-journal.jsonl", bridgeDir);
    FILE* file = nullptr;
    if (_wfopen_s(&file, path, L"ab") || !file) return;
    const auto& q = plugin_editor_input::current();
    fprintf(file, "{\"input_sequence\":%llu,\"kind\":\"%s\",\"phase\":\"%s\",\"tick_ms\":%llu,\"window\":\"%p\",\"method\":\"%s\",\"steps_done\":%zu,\"abort\":",
            sequence, kind, phase, GetTickCount64(), (void*)q.root, methodName(q.method), q.next);
    jsonString(file, q.abortReason);
    fputs("}\n", file);
    pluginJournalCommit(file, ferror(file) ? -1 : 0);
    fclose(file);
}
// inspect_plugin_windows[:window=EDITOR]  READ ONLY: windows owned by a plug-in editor (or by EDITOR), plus the ones
// new since the last queued drop. For plug-in dialogs (Kontakt "Content Missing") that the host dialog census
// does not list.
static HMODULE nonHostTargetModule(HWND root) {
    const HMODULE host = GetModuleHandleW(nullptr);
    for (auto& t : targetsUnder(root).list) if (t.module && t.module != host) return t.module;
    return nullptr;
}
static bool ownedByPluginEditor(HWND w) {
    HWND o = GetWindow(w, GW_OWNER);
    for (int i = 0; o && i < 8; ++i, o = GetWindow(o, GW_OWNER)) if (nonHostTargetModule(o)) return true;
    return false;
}
// Deploy 30: ONE ownership rule for inspect_plugin_windows, inspect_host_dialogs and dismiss_plugin_dialog.
//   bridge_editor  the window of the open bridge editor receipt (close it with close_plugin_editor)
//   plugin_dialog  owned (owner chain, 8 levels) by the bridge editor or by any window that holds a plug-in drop
//                  target, or new since the last queued drop. Its OWN drop target no longer matters (build 29
//                  refused Kontakt's "Content Missing" dialog because it contains one).
//   plugin_editor  not owned by a plug-in window but holds a plug-in drop target: an editor the bridge did not open
//   host           anything else
enum class Ownership { Host, BridgeEditor, PluginDialog, OtherEditor };
static HWND bridgeEditorWindow() {
    auto r = p0_background_plugin_load::editorOwned();
    return r && r->window && IsWindow(r->window) ? r->window : nullptr;
}
static bool newSinceDrop(HWND h) {
    const auto& p = pending();
    if (!p.state) return false;
    for (HWND b : p.rootsBefore) if (b == h) return false;
    return true;
}
static Ownership classify(HWND h) {
    const HWND editor = bridgeEditorWindow();
    if (editor && h == editor) return Ownership::BridgeEditor;
    if ((editor && ownedBy(h, editor)) || ownedByPluginEditor(h) || newSinceDrop(h)) return Ownership::PluginDialog;
    if (nonHostTargetModule(h)) return Ownership::OtherEditor;
    return Ownership::Host;
}
static const char* ownershipName(Ownership o) {
    return o == Ownership::BridgeEditor ? "bridge_editor" : o == Ownership::PluginDialog ? "plugin_dialog" : o == Ownership::OtherEditor ? "plugin_editor" : "host";
}
static std::vector<PluginWindow> listPluginWindows(HWND editor) {
    std::vector<PluginWindow> out;
    for (HWND h : visibleRoots()) {
        if (h == editor) continue;
        const Ownership o = classify(h);
        if ((editor && ownedBy(h, editor)) || o == Ownership::PluginDialog) {
            if (out.size() < 16) out.push_back(describeWindow(h, editor ? editor : bridgeEditorWindow(), newSinceDrop(h)));
        }
    }
    return out;
}
static void emitOwnedWindows(FILE* f, const std::vector<PluginWindow>& list) {
    fputc('[', f);
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& w = list[i];
        RECT c{}; GetClientRect(w.window, &c);
        fprintf(f, "%s{\"window\":\"%llx\",\"ownership\":\"%s\",\"plugin_owned\":true,\"class\":", i ? "," : "", (unsigned long long)uintptr_t(w.window), ownershipName(classify(w.window)));
        emitWidePath(f, w.cls.c_str());
        fputs(",\"title\":", f); emitWidePath(f, w.title.c_str());
        fprintf(f, ",\"title_utf16_hex\":\"");
        for (wchar_t ch : w.title) fprintf(f, "%04x", unsigned(ch));
        fprintf(f, "\",\"owner\":\"%llx\",\"owned_by_bridge_editor\":%s,\"new_since_drop_queued\":%s,\"enabled\":%s,\"likely_modal\":%s,\"rect\":[%ld,%ld,%ld,%ld],\"client_size\":[%ld,%ld],\"dpi\":%u,\"texts\":[",
                (unsigned long long)uintptr_t(w.owner), w.ownedByEditor ? "true" : "false", w.isNew ? "true" : "false", w.enabled ? "true" : "false",
                w.owner && !w.ownerEnabled ? "true" : "false", w.rect.left, w.rect.top, w.rect.right, w.rect.bottom, c.right, c.bottom, plugin_editor_input::dpiOf(w.window));
        for (size_t k = 0; k < w.texts.size(); ++k) { if (k) fputc(',', f); emitWidePath(f, w.texts[k].c_str()); }
        fputs("],\"child_classes\":[", f);
        for (size_t k = 0; k < w.childClasses.size(); ++k) { if (k) fputc(',', f); emitWidePath(f, w.childClasses[k].c_str()); }
        fprintf(f, "],\"text_complete\":%s}", w.texts.empty() && !w.childClasses.empty() ? "false" : "null");
    }
    fputc(']', f);
}
static void inspectWindows(FILE* f, const char* arg) {
    HWND editor = nullptr;
    if (arg && *arg) {
        unsigned long long h = 0; int used = 0;
        if (sscanf_s(arg, "window=%llx%n", &h, &used) != 1 || arg[used] || !h || !ownVisibleTopLevel(HWND(uintptr_t(h)))) { controlError(f, "inspect_plugin_windows_argument_must_be_a_visible_top_level_window_hex"); return; }
        editor = HWND(uintptr_t(h));
    }
    const auto list = listPluginWindows(editor);
    const HWND be = bridgeEditorWindow();
    fprintf(f, "\"ok\":true,\"read_only\":true,\"disabled_visible_roots\":%d,\"drop_in_progress\":%s,\"gesture_depth\":%ld,\"bridge_editor_window\":\"%llx\",\"bridge_editor_enabled\":%s,\"input_sequence_running\":%s,\"windows\":",
            disabledVisibleRoots(), pending().state == 2 ? "true" : "false", (long)gestureDepth(), (unsigned long long)uintptr_t(be), be && IsWindowEnabled(be) ? "true" : "false",
            plugin_editor_input::running() ? "true" : "false");
    emitOwnedWindows(f, list);
    fputs(",\"ownership_rule\":\"plugin_dialog = owned by the bridge editor or by a window holding a plug-in drop target, or new since the last queued drop; the same rule dismiss_plugin_dialog applies\","
          "\"note\":\"texts are child window texts; frameworks that draw their own controls expose only the title\",\"error\":null}", f);
}

// Deploy 30: prefix of inspect_host_dialogs (members first, the host census follows in the same object). Host-side
// census entries carry plugin_owned too (hostControlPluginOwnedHook).
static bool pluginOwnedForCensus(HWND h) { const Ownership o = classify(h); return o == Ownership::PluginDialog || o == Ownership::BridgeEditor || o == Ownership::OtherEditor; }
static const bool censusHookInstalled = (hostControlPluginOwnedHook = &pluginOwnedForCensus, true);
static void inspectHostDialogsWithPlugins(FILE* f, const char* argument) {
    const auto list = listPluginWindows(nullptr);
    bool modal = false; for (auto& w : list) modal |= w.owner && !w.ownerEnabled;
    fprintf(f, "\"plugin_modal_up\":%s,\"plugin_owned_windows\":", modal ? "true" : "false");
    emitOwnedWindows(f, list);
    fputc(',', f);
    inspectHostDialogs(f, argument);
}

// dismiss_plugin_dialog:window=H:method=escape|close|cancel_command|click[:x=X:y=Y]
//                       window=H:method=real_click:x=X:y=Y:title_hex=<UTF-16 hex of the exact dialog title>
// Only a plug-in's own dialog (ownership rule above); never a host window, never an editor; only go-away semantics.
// real_click (deploy 30) is a REAL mouse click (SendInput) for frameworks that ignore posted clicks (Kontakt/Qt-like):
// only after escape AND close were posted to this same dialog >= 300 ms earlier and it is still there; the point
// must be on screen and not covered; a labelled child under the point must carry a go-away label; a custom-drawn
// body (no child) is accepted with the exact expected title. Cursor and foreground are saved and restored.
struct DismissHistory { HWND dialog = nullptr; DWORD escapeAt = 0, closeAt = 0; };
static DismissHistory& dismissHistory() { static auto* h = new DismissHistory(); return *h; }
static void dismissDialog(FILE* f, const char* arg) {
    unsigned long long h = 0; char method[24]{}; int x = -1, y = -1, used = 0;
    const int n = arg ? sscanf_s(arg, "window=%llx:method=%23[a-z_]%n", &h, method, unsigned(sizeof(method)), &used) : 0;
    if (n != 2) { refuse(f, "dismiss_plugin_dialog_wire_window_hex_and_method_required"); return; }
    const char* rest = arg + used;
    const bool real = !strcmp(method, "real_click");
    std::wstring expectedTitle;
    if (*rest) {
        int more = 0;
        if (sscanf_s(rest, ":x=%d:y=%d%n", &x, &y, &more) != 2) { refuse(f, "dismiss_plugin_dialog_optional_x_y_only"); return; }
        rest += more;
        if (real) {
            if (strncmp(rest, ":title_hex=", 11)) { refuse(f, "real_click_needs_x_y_and_title_hex"); return; }
            std::string hex(rest + 11);
            if (hex.empty() || hex.size() % 4 || hex.size() > 1024) { refuse(f, "title_hex_must_be_utf16_code_unit_hex"); return; }
            for (size_t i = 0; i < hex.size(); i += 4) {
                unsigned v = 0;
                for (int k = 0; k < 4; ++k) { char c = hex[i + k]; unsigned d = c >= '0' && c <= '9' ? unsigned(c - '0') : c >= 'a' && c <= 'f' ? unsigned(c - 'a' + 10) : 99u; if (d > 15) { refuse(f, "title_hex_must_be_lowercase_utf16_hex"); return; } v = v * 16 + d; }
                expectedTitle.push_back(wchar_t(v));
            }
        } else if (*rest) { refuse(f, "dismiss_plugin_dialog_optional_x_y_only"); return; }
    }
    const DismissMethod m = real ? DismissMethod::Click : parseDismissMethod(method);
    if (m == DismissMethod::None) { refuse(f, "method_must_be_escape_close_cancel_command_click_or_real_click"); return; }
    if ((m == DismissMethod::Click) != (x >= 0 && y >= 0)) { refuse(f, "click_needs_x_y_and_only_click_takes_them"); return; }
    const HWND dialog = HWND(uintptr_t(h));
    if (!ownVisibleTopLevel(dialog) || GetWindowThreadProcessId(dialog, nullptr) != GetCurrentThreadId()) { refuse(f, "visible_top_level_window_of_this_process_on_the_UI_thread_required"); return; }
    const Ownership own = classify(dialog);
    if (own == Ownership::BridgeEditor) { refuse(f, "window_is_the_bridge_editor_use_close_plugin_editor"); return; }
    if (own == Ownership::OtherEditor) { refuse(f, "window_is_a_plugin_editor_not_owned_by_a_plugin_window_refused"); return; }
    if (own != Ownership::PluginDialog) { refuse(f, "not_a_plugin_owned_dialog_host_dialogs_use_the_host_dialog_rules"); return; }
    const auto described = describeWindow(dialog, bridgeEditorWindow(), newSinceDrop(dialog));
    auto& hist = dismissHistory();
    if (hist.dialog != dialog) hist = DismissHistory{dialog};
    if (!real) {
        const auto r = dismiss(dialog, m, x, y);
        if (r.posted && m == DismissMethod::Escape) hist.escapeAt = GetTickCount();
        if (r.posted && m == DismissMethod::Close) hist.closeAt = GetTickCount();
        fprintf(f, "\"ok\":%s,\"read_only\":%s,\"posted\":%s,\"method\":\"%s\",\"ownership\":\"plugin_dialog\",\"receiver\":\"%llx\",\"label\":",
                r.posted && !r.error ? "true" : "false", r.posted ? "false" : "true", r.posted ? "true" : "false", method, (unsigned long long)uintptr_t(r.receiver));
        emitWidePath(f, r.label.c_str());
        fputs(",\"dialog\":", f);
        emitOwnedWindows(f, {described});
        fputs(",\"effect_verified\":false,\"verify_with\":\"inspect_plugin_windows (window gone) and observe_plugin_file_drop (gesture returned)\","
              "\"note\":\"Qt-like dialogs read mouse buttons from the hardware state: a posted click is expected to do nothing there; use real_click after escape and close\",\"error\":", f);
        jsonString(f, r.error);
        fputc('}', f);
        return;
    }
    // ---- real_click ----
    const DWORD now = GetTickCount();
    if (!hist.escapeAt || !hist.closeAt) { refuse(f, "real_click_only_after_escape_and_close_were_posted_to_this_dialog"); return; }
    if (now - hist.escapeAt < 300 || now - hist.closeAt < 300) { refuse(f, "wait_300ms_after_escape_and_close_before_real_click"); return; }
    if (described.title != expectedTitle) { refuse(f, "dialog_title_differs_from_title_hex"); return; }
    if (!IsWindowEnabled(dialog)) { refuse(f, "dialog_disabled_another_modal_window_is_above_it"); return; }
    if (!plugin_editor_input::insideClient(dialog, x, y)) { refuse(f, "point_outside_dialog_client_area"); return; }
    if (plugin_editor_input::running()) { refuse(f, "an_input_sequence_is_still_running"); return; }
    POINT screen{x, y}; ClientToScreen(dialog, &screen);
    HWND under = WindowFromPoint(screen);
    if (!plugin_editor_input::onMonitor(screen) || !under || GetAncestor(under, GA_ROOT) != dialog) { refuse(f, "dialog_not_on_screen_or_covered_at_the_point"); return; }
    const auto hit = plugin_editor_input::deepest(dialog, POINT{x, y});
    wchar_t label[128]{}; if (hit.window != dialog) GetWindowTextW(hit.window, label, 128);
    if (hit.window != dialog && label[0] && !safeDismissLabel(label)) { refuse(f, "labelled_control_under_point_is_not_an_ignore_cancel_close_label"); return; }
    plugin_editor_input::Sequence q;
    q.number = ++inputSequenceSerial(); q.root = dialog; q.method = plugin_editor_input::Method::Input; q.gapMs = 30; q.settleMs = 250;
    plugin_editor_input::Step s; s.kind = plugin_editor_input::Kind::Click; s.x = x; s.y = y; q.steps.push_back(s);
    q.journal = [n = q.number](const char* phase) { inputJournal(n, phase, "dismiss_real_click"); };
    inputJournal(q.number, "before_real_click", "dismiss_real_click");
    const char* error = plugin_editor_input::start(std::move(q));
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"queued\":%s,\"method\":\"real_click\",\"ownership\":\"plugin_dialog\",\"input_sequence\":%llu,\"screen_point\":[%ld,%ld],\"control_under_point\":\"%llx\",\"label\":",
            error ? "false" : "true", error ? "true" : "false", error ? "false" : "true", inputSequenceSerial(), screen.x, screen.y, (unsigned long long)uintptr_t(hit.window));
    emitWidePath(f, label);
    fputs(",\"dialog\":", f);
    emitOwnedWindows(f, {described});
    fputs(",\"safeguard\":\"exact title + plug-in ownership + point on screen and uncovered; labelled control must be a go-away label\","
          "\"foreground\":\"a real click activates Cubase; the previous foreground window and the cursor are restored after the click (see inspect_plugin_editor_input)\","
          "\"effect_verified\":false,\"verify_with\":\"inspect_plugin_editor_input:sequence=N then inspect_plugin_windows (window gone)\",\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

// Deploy 31: the virtual method's hook receipt (modules, slots per API, calls the plug-in made, restore result).
static void emitVirtualHooks(FILE* f) {
    const auto& z = plugin_virtual_input::session();
    const auto& s = plugin_virtual_input::state();
    fprintf(f, "\"virtual_hooks\":{\"session_open\":%s,\"installed\":%s,\"modules\":[", z.began ? "true" : "false", z.installed ? "true" : "false");
    for (size_t i = 0; i < z.modules.n; ++i) {
        wchar_t path[MAX_PATH * 2]{}; GetModuleFileNameW(z.modules.m[i], path, MAX_PATH * 2);
        const wchar_t* name = wcsrchr(path, L'\\'); name = name ? name + 1 : path;
        unsigned slots = 0; for (size_t k = 0; k < z.patches.moduleCount; ++k) if (z.patches.modules[k] == z.modules.m[i]) slots = z.patches.perModule[k];
        fprintf(f, "%s{\"module\":", i ? "," : ""); emitWidePath(f, name); fprintf(f, ",\"patched_slots\":%u}", slots);
    }
    fputs("],\"apis\":{", f);
    for (int a = 0; a < plugin_virtual_input::ApiCount; ++a)
        fprintf(f, "%s\"%s\":{\"slots\":%u,\"calls\":%ld}", a ? "," : "", plugin_virtual_input::apiName(a), z.slotsPerApi[a], z.began ? s.calls[a].load() : z.callsAtEnd[a]);
    fprintf(f, "},\"restored_slots\":%u,\"slots_left_to_a_later_hooker\":%u,\"write_failures\":%u,\"readback_failures\":%u,\"mouse_leave_sent\":%s,\"held_buttons_released\":%s,\"note\":",
            z.patches.restored, z.patches.leftForeign, z.patches.writeFailures, z.patches.readbackFailures, z.leaveSent ? "true" : "false", z.buttonsReleased ? "true" : "false");
    jsonString(f, z.error ? z.error : "hooks answer only on the host UI thread while this sequence runs; calls = how often the plug-in asked (0 for an API = it does not consult it)");
    fputs("},", f);
}

// drive_plugin_editor:editor_receipt=N:method=message|input|virtual:settle=MS:capture=<UTF-16 hex path prefix>|-:steps=<steps>
// MUTATING (plug-in UI input; the plug-in decides what it does). Only the window of the open bridge editor receipt.
// Queues the steps (see plugin-editor-input.hpp for the step syntax and the two methods), captures the editor image
// before (now) and after (settle ms after the last step), and answers at once; read the outcome with
// inspect_plugin_editor_input:sequence=N. Coordinates are editor CLIENT pixels; client_size + dpi are returned so
// per-plug-in positions kept as fractions stay valid across editor sizes and monitors.
static void emitEditorGeometry(FILE* f, HWND w) {
    RECT c{}, r{}; GetClientRect(w, &c); GetWindowRect(w, &r);
    const UINT dpi = plugin_editor_input::dpiOf(w);
    fprintf(f, "\"client_size\":[%ld,%ld],\"window_rect\":[%ld,%ld,%ld,%ld],\"dpi\":%u,\"scale\":%.4f", c.right, c.bottom, r.left, r.top, r.right, r.bottom, dpi, dpi / 96.0);
}
static void driveEditor(FILE* f, unsigned long long id, const char* arg) {
    unsigned long long receipt = 0; char method[12]{}; unsigned settle = 0; int used = 0;
    if (!arg || sscanf_s(arg, "editor_receipt=%llu:method=%11[a-z]:settle=%u%n", &receipt, method, unsigned(sizeof(method)), &settle, &used) != 3) { refuse(f, "drive_plugin_editor_wire_editor_receipt_method_settle_capture_steps"); return; }
    const char* rest = arg + used;
    if (strncmp(rest, ":capture=", 9)) { refuse(f, "capture_field_required_hex_prefix_or_dash"); return; }
    rest += 9;
    const char* stepsAt = strstr(rest, ":steps=");
    if (!stepsAt) { refuse(f, "steps_field_required_last"); return; }
    const std::string captureHex(rest, stepsAt), stepsWire(stepsAt + 7);
    const bool input = !strcmp(method, "input"), virt = !strcmp(method, "virtual");
    if (!input && !virt && strcmp(method, "message")) { refuse(f, "method_must_be_message_input_or_virtual"); return; }
    if (settle > 5000) { refuse(f, "settle_ms_at_most_5000"); return; }
    std::wstring prefix;
    if (captureHex != "-") {
        if (!plugin_editor_input::hexUtf16(captureHex, prefix) || prefix.size() < 4 || prefix[1] != L':' || (prefix[2] != L'\\' && prefix[2] != L'/')) { refuse(f, "capture_prefix_must_be_absolute_path_utf16_hex_or_dash"); return; }
    }
    std::vector<plugin_editor_input::Step> steps;
    if (const char* e = plugin_editor_input::parseSteps(stepsWire, steps)) { refuse(f, e); return; }
    auto record = p0_background_plugin_load::editorOwned();
    if (!record || record->number != receipt) { refuse(f, "exact_open_bridge_editor_receipt_required"); return; }
    const HWND root = record->window;
    if (!root || !IsWindow(root) || !IsWindowVisible(root)) { refuse(f, "editor_window_not_identified_call_inspect_plugin_editor"); return; }
    if (GetWindowThreadProcessId(root, nullptr) != GetCurrentThreadId()) { refuse(f, "editor_window_not_on_the_host_UI_thread"); return; }
    if (classify(root) != Ownership::BridgeEditor) { refuse(f, "window_is_not_the_bridge_editor"); return; }
    if (!IsWindowEnabled(root)) { refuse(f, "editor_disabled_a_modal_dialog_is_up_answer_it_first"); return; }
    if (gestureDepth() > 0 || pending().state == 1 || pending().state == 2) { refuse(f, "plugin_file_drop_gesture_in_progress"); return; }
    if (plugin_editor_input::running()) { refuse(f, "an_input_sequence_is_still_running"); return; }
    for (size_t i = 0; i < steps.size(); ++i) {
        const auto& s = steps[i];
        const bool pointer = s.kind != plugin_editor_input::Kind::Text && s.kind != plugin_editor_input::Kind::Key && s.kind != plugin_editor_input::Kind::Wait;
        if (pointer && (!plugin_editor_input::insideClient(root, s.x, s.y) || (s.kind == plugin_editor_input::Kind::Drag && !plugin_editor_input::insideClient(root, s.x2, s.y2)))) {
            refuse(f, "a_step_point_is_outside_the_editor_client_area"); return;
        }
    }
    plugin_editor_input::Sequence q;
    q.number = ++inputSequenceSerial(); q.root = root;
    q.method = input ? plugin_editor_input::Method::Input : virt ? plugin_editor_input::Method::Virtual : plugin_editor_input::Method::Message;
    q.steps = std::move(steps); q.settleMs = int(settle); q.capturePrefix = prefix;
    if (virt) q.gapMs = 15;   // one atom per tick
    q.journal = [n = q.number](const char* phase) { inputJournal(n, phase, "drive_plugin_editor"); };
    struct Park { bool unparked = false, reparked = false; };
    auto park = std::make_shared<Park>();
    if (input && record->parked) {
        q.onBegin = [record, park]() { park->unparked = p0_background_plugin_load::unpark(record->window, record->originalRect); };
        q.onEnd = [record, park]() { if (park->unparked && IsWindow(record->window)) { RECT ignored{}; park->reparked = p0_background_plugin_load::parkOffscreen(record->window, ignored); } };
    }
    inputJournal(q.number, "before_drive", "drive_plugin_editor");
    (void)id;
    const size_t count = q.steps.size();
    const char* error = plugin_editor_input::start(std::move(q));
    const auto& now = plugin_editor_input::current();
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"queued\":%s,\"input_sequence\":%llu,\"editor_receipt\":%llu,\"method\":\"%s\",\"steps\":%zu,\"settle_ms\":%u,\"parked_offscreen\":%s,\"unparked_for_input\":%s,",
            error ? "false" : "true", error ? "true" : "false", error ? "false" : "true", error ? 0ull : now.number, receipt, method, count, settle,
            record->parked ? "true" : "false", park->unparked ? "true" : "false");
    emitEditorGeometry(f, root);
    fprintf(f, ",\"before_capture\":{\"printed\":%s,\"size\":[%d,%d],\"written\":%s},\"cursor_saved\":%s,",
            !error && now.before.printed ? "true" : "false", error ? 0 : now.before.w, error ? 0 : now.before.h, !error && now.beforeWritten ? "true" : "false",
            !error && now.cursorSaved ? "true" : "false");
    if (virt) emitVirtualHooks(f);
    fputs("\"coordinates\":\"editor client pixels (window client area); keep per-plug-in positions as fractions of client_size\","
          "\"effect_verified\":false,\"verify_with\":\"inspect_plugin_editor_input:sequence=N (after image diff, per-step results) plus a state read\",\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void inspectInput(FILE* f, const char* arg) {
    unsigned long long n = 0; int used = 0;
    if (!arg || sscanf_s(arg, "sequence=%llu%n", &n, &used) != 1 || arg[used]) { controlError(f, "inspect_plugin_editor_input_wire_sequence_N"); return; }
    const auto& q = plugin_editor_input::current();
    if (!n || q.number != n) { fputs("\"ok\":false,\"read_only\":true,\"error\":\"no_input_sequence_with_this_number_only_the_last_is_kept\"}", f); return; }
    static const char* const states[] = {"none", "running", "finished", "aborted"};
    fprintf(f, "\"ok\":true,\"read_only\":true,\"input_sequence\":%llu,\"state\":\"%s\",\"method\":\"%s\",\"window\":\"%llx\",\"window_alive\":%s,\"abort_reason\":",
            n, states[q.state < 0 || q.state > 3 ? 0 : q.state], methodName(q.method),
            (unsigned long long)uintptr_t(q.root), q.root && IsWindow(q.root) ? "true" : "false");
    jsonString(f, q.abortReason);
    fprintf(f, ",\"elapsed_ms\":%lu,\"steps_done\":%zu,\"steps_total\":%zu,\"steps\":[", (unsigned long)((q.endedAt ? q.endedAt : GetTickCount()) - q.startedAt), q.next, q.steps.size());
    for (size_t i = 0; i < q.results.size(); ++i) {
        const auto& r = q.results[i];
        wchar_t cls[96]{}; if (r.target && IsWindow(r.target)) GetClassNameW(r.target, cls, 96);
        fprintf(f, "%s{\"kind\":\"%s\",\"done\":%s,\"ok\":%s,\"at_ms\":%lu,\"via\":", i ? "," : "", plugin_editor_input::kindName(q.steps[i].kind),
                r.done ? "true" : "false", r.ok ? "true" : "false", r.atMs);
        jsonString(f, r.via);
        fprintf(f, ",\"target\":\"%llx\",\"target_class\":", (unsigned long long)uintptr_t(r.target)); emitWidePath(f, cls);
        fprintf(f, ",\"target_point\":[%ld,%ld],\"focus_after\":\"%llx\",\"focus_inside\":%s,\"foreground_at\":\"%llx\",\"error\":",
                r.local.x, r.local.y, (unsigned long long)uintptr_t(r.focusAfter), r.focusInside ? "true" : "false", (unsigned long long)uintptr_t(r.foregroundAt));
        jsonString(f, r.error);
        fputc('}', f);
    }
    const auto& d = q.diff;
    fprintf(f, "],\"before_capture\":{\"printed\":%s,\"size\":[%d,%d],\"written\":%s},\"after_capture\":{\"printed\":%s,\"size\":[%d,%d],\"written\":%s},"
               "\"image_diff\":{\"measured\":%s,\"size_changed\":%s,\"changed_pixels\":%zu,\"total_pixels\":%zu,\"changed_fraction\":%.6f,\"changed_bbox_client\":[%ld,%ld,%ld,%ld]},",
            q.before.printed ? "true" : "false", q.before.w, q.before.h, q.beforeWritten ? "true" : "false",
            q.after.printed ? "true" : "false", q.after.w, q.after.h, q.afterWritten ? "true" : "false",
            d.measured ? "true" : "false", d.sizeChanged ? "true" : "false", d.changed, d.total, d.total ? double(d.changed) / double(d.total) : 0.0,
            d.bboxClient.left, d.bboxClient.top, d.bboxClient.right, d.bboxClient.bottom);
    fprintf(f, "\"cursor_restored\":%s,\"cursor_moved_by_someone_else\":%s,\"foreground_changed\":%s,\"foreground_restored\":%s,\"active_window_restored\":%s,",
            q.method == plugin_editor_input::Method::Input ? (q.cursorRestored ? "true" : "false") : "null", q.cursorMovedByUser ? "true" : "false",
            q.foregroundChanged ? "true" : "false", q.foregroundRestored ? "true" : "false", q.activeRestored ? "true" : "false");
    fprintf(f, "\"pacing\":{\"idle_deferrals\":%u,\"atoms_delivered\":%u,\"enter_gap_ms\":400,\"enter_settle_min_ms\":500},", q.idleDeferrals, q.atomsDelivered);
    if (q.method == plugin_editor_input::Method::Virtual) emitVirtualHooks(f);
    if (q.root && IsWindow(q.root)) { emitEditorGeometry(f, q.root); fputc(',', f); }
    fputs("\"error\":null}", f);
}

// Deploy 31: observe_plugin_file_activity:editor_receipt=N:action=start:duration_ms=D:threads=ui|any
//            observe_plugin_file_activity:action=read | action=stop
// READ ONLY probe (plugin-file-activity.hpp): which files the plug-in of the open bridge editor opens / scans while
// you load something in it (by hand, drive_plugin_editor or a preset op). No plug-in code is called by the bridge.
// For state before/after use instrument_preset_state:action=inspect (its hash) around the load.
static unsigned long long& fileActivitySerial() { static unsigned long long n = 0; return n; }
static void emitFileActivity(FILE* f) {
    auto& o = plugin_file_activity::current();
    auto& t = plugin_file_activity::table();
    fprintf(f, "\"observation\":%llu,\"running\":%s,\"elapsed_ms\":%lu,\"remaining_ms\":%ld,\"ended_by\":", o.number, o.running ? "true" : "false",
            (unsigned long)((o.running ? GetTickCount() : o.endedAt) - o.startedAt), o.running ? long(o.deadline - GetTickCount()) : 0L);
    jsonString(f, o.endReason);
    fprintf(f, ",\"threads\":\"%s\",\"modules\":[", t.anyThread ? "any" : "ui");
    for (size_t i = 0; i < o.modules.n; ++i) {
        wchar_t path[MAX_PATH * 2]{}; GetModuleFileNameW(o.modules.m[i], path, MAX_PATH * 2);
        unsigned slots = 0; for (size_t k = 0; k < o.patches.moduleCount; ++k) if (o.patches.modules[k] == o.modules.m[i]) slots = o.patches.perModule[k];
        fprintf(f, "%s{\"path\":", i ? "," : ""); emitWidePath(f, path); fprintf(f, ",\"patched_slots\":%u}", slots);
    }
    fputs("],\"functions\":{", f);
    unsigned per[plugin_file_activity::FCount]{};
    for (size_t i = 0; i < o.patches.count; ++i) ++per[o.patches.slots[i].want];
    for (int k = 0; k < plugin_file_activity::FCount; ++k)
        fprintf(f, "%s\"%s\":{\"slots\":%u,\"calls\":%ld}", k ? "," : "", plugin_file_activity::fnName(k), per[k], t.calls[k].load());
    AcquireSRWLockShared(&t.lock);
    const size_t n = t.count, dropped = t.dropped;
    std::vector<plugin_file_activity::Entry> copy(t.entries, t.entries + n);
    ReleaseSRWLockShared(&t.lock);
    fprintf(f, "},\"entries_total\":%zu,\"entries_dropped_table_full\":%zu,\"entries\":[", n, dropped);
    for (size_t i = 0; i < n; ++i) {
        const auto& e = copy[i];
        const wchar_t* p = e.path;
        if (!wcsncmp(p, L"\\??\\", 4)) p += 4;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        const bool meta = e.ok && p[0] && !wcschr(p, L'*') && !wcschr(p, L'?') && GetFileAttributesExW(p, GetFileExInfoStandard, &a);
        fprintf(f, "%s{\"fn\":\"%s\",\"path\":", i ? "," : "", plugin_file_activity::fnName(e.fn)); emitWidePath(f, e.path);
        fprintf(f, ",\"ok\":%s,\"error\":%lu,\"access\":\"%lx\",\"disposition\":%lu,\"thread\":%lu,\"ui_thread\":%s,\"at_ms\":%ld,", e.ok ? "true" : "false", e.error,
                e.access, e.disposition, e.thread, e.thread == t.uiThread ? "true" : "false", long(e.tick - o.startedAt));
        if (meta && !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) fprintf(f, "\"size\":%llu,\"directory\":false}", (unsigned long long)a.nFileSizeHigh << 32 | a.nFileSizeLow);
        else fprintf(f, "\"size\":null,\"directory\":%s}", meta ? "true" : "null");
    }
    fprintf(f, "],\"restored_slots\":%u,\"slots_left_to_a_later_hooker\":%u,", o.patches.restored, o.patches.leftForeign);
}
static void fileActivity(FILE* f, const char* arg) {
    if (!arg) { refuse(f, "observe_plugin_file_activity_wire"); return; }
    if (!strcmp(arg, "action=read") || !strcmp(arg, "action=stop")) {
        const bool stopping = !strcmp(arg, "action=stop");
        if (stopping) plugin_file_activity::stop("action_stop");
        fprintf(f, "\"ok\":true,\"read_only\":true,\"action\":\"%s\",", stopping ? "stop" : "read");
        emitFileActivity(f);
        fputs("\"state_hash\":\"call instrument_preset_state:action=inspect before and after the load for the plug-in state hash\",\"error\":null}", f);
        return;
    }
    unsigned long long receipt = 0; unsigned duration = 0; char threads[8]{}; int used = 0;
    if (sscanf_s(arg, "editor_receipt=%llu:action=start:duration_ms=%u:threads=%7[a-z]%n", &receipt, &duration, threads, unsigned(sizeof(threads)), &used) != 3 || arg[used]) {
        refuse(f, "observe_plugin_file_activity_wire_editor_receipt_N_action_start_duration_ms_D_threads_ui_or_any__or_action_read__or_action_stop"); return;
    }
    const bool any = !strcmp(threads, "any");
    if (!any && strcmp(threads, "ui")) { refuse(f, "threads_must_be_ui_or_any"); return; }
    auto record = p0_background_plugin_load::editorOwned();
    if (!record || record->number != receipt) { refuse(f, "exact_open_bridge_editor_receipt_required"); return; }
    const HWND root = record->window;
    if (!root || !IsWindow(root)) { refuse(f, "editor_window_not_identified_call_inspect_plugin_editor"); return; }
    if (GetWindowThreadProcessId(root, nullptr) != GetCurrentThreadId()) { refuse(f, "editor_window_not_on_the_host_UI_thread"); return; }
    const char* error = plugin_file_activity::start(root, duration, any, ++fileActivitySerial());
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"action\":\"start\",\"editor_receipt\":%llu,\"duration_ms\":%u,", error ? "false" : "true", receipt, duration);
    emitFileActivity(f);
    fputs("\"removed_at\":\"deadline, action=stop, editor close, bridge stop\",\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

// Bridge stop: forget the gesture (a queued one is then never delivered: the posted message finds state 0).
static void clear() {
    pending() = Pending{};
    ++generation;
    if (messageWindow && IsWindow(messageWindow)) DestroyWindow(messageWindow);
    messageWindow = nullptr;
}

}  // namespace plugin_file_drop_native
