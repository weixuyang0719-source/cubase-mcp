// Deploy 27: open / close the plug-in editor of ONE named slot in-process, through the slot's own "edit"
// member -- the state behind the "e" (Edit Instrument / Edit insert) button. Included inside
// namespace p0_background_plugin_load, after capture()/journal()/stateJson().
//
// STATIC EVIDENCE (Cubase 15.0.30, on-disk exe; nothing here was run live):
//   - APluginSlot field table (built at 0x1d4a6d1): rows {tag, member offset, name}:
//       0x1002 +0x348 "on" | 0x1005 +0x3e8 "edit" | 0x1006 +0x398 "bypass" | 0x101d +0x5a8 "effectType".
//   - At 0x1d4aed5 the slot binds its +0x3e8 parameter to the DEVICE's property for tag 0x1005
//     (device vt+0x1d8(0x1005) -> parameter vt+0x230), exactly as it binds "on" (0x1002) at 0x1d4aea6.
//     Writing "on" through edit bracket (slot 15) + normalized setter (slot 29) is live-proven (deploy 12)
//     to reach the device; the same write on "edit" is therefore the same kind of request the "e" button's
//     bound control makes. WHICH device code then creates the window was NOT traced (unverified).
//   - The bridge already reads this member as editor_open (0/1) in every scoped load reply.
//
// What this does NOT do: send input, SetFocus, SetForegroundWindow on the editor, or touch another process's
// windows. If the host activates the new editor itself, the previously active window of THIS process is
// re-activated (SetActiveWindow, UI thread) and the reply says whether the foreground changed and could be
// given back (SetForegroundWindow to the previous foreground window -- only possible while Cubase holds the
// foreground, i.e. only when the open itself took it; Windows refuses it otherwise; reported either way).

struct EditorRecord {
    Request request;
    Snapshot original;
    HWND window = nullptr;
    RECT originalRect{};
    bool parked = false;
    std::vector<HWND> visibleBefore;
    HWND activeBefore = nullptr, foregroundBefore = nullptr;
    unsigned long long number = 0;
    DWORD openedAt = 0;
};
static std::shared_ptr<EditorRecord>& editorOwned() {
    static auto* p = new std::shared_ptr<EditorRecord>();
    return *p;
}

static uintptr_t editParameter(uintptr_t slotOwner) { return slotOwner + 0x3e8 + 0x10; }

// Deploy 28: the host destroys the editor window AFTER the close write, from its own message loop (live, build
// 27: gone 47..385 ms later). This handler runs on that same UI thread, so waiting here (Sleep / polling) would
// only delay the destruction by exactly the wait, and pumping messages here would re-enter the host. Instead
// the edit flag reading closed is the verdict, and a UI-thread timer checks the window every 20 ms for up to
// 1000 ms; the outcome is journaled and readable with inspect_plugin_editor:closed_receipt=N.
struct CloseCheck {
    unsigned long long receipt = 0;
    HWND window = nullptr;
    DWORD startedAt = 0, goneAfterMs = 0;
    int verdict = 0;      // 0 none, 1 pending, 2 gone, 3 still visible after 1000 ms
    UINT_PTR timer = 0;
};
static CloseCheck& closeCheck() { static auto* c = new CloseCheck(); return *c; }
static bool editorWindowGone(HWND w) { return !w || !IsWindow(w) || !IsWindowVisible(w); }
static void CALLBACK closeCheckTick(HWND, UINT, UINT_PTR timer, DWORD) {
    auto& c = closeCheck();
    if (timer != c.timer || c.verdict != 1) { KillTimer(nullptr, timer); return; }
    const DWORD elapsed = GetTickCount() - c.startedAt;
    if (editorWindowGone(c.window)) { c.verdict = 2; c.goneAfterMs = elapsed; }
    else if (elapsed >= 1000) c.verdict = 3;
    else return;
    KillTimer(nullptr, c.timer);
    c.timer = 0;
    wchar_t path[1024]{};
    swprintf_s(path, L"%lsplugin-editor-journal.jsonl", bridgeDir);
    FILE* file = nullptr;
    if (!_wfopen_s(&file, path, L"ab") && file) {
        fprintf(file, "{\"editor_receipt\":%llu,\"phase\":\"%s\",\"tick_ms\":%llu,\"window\":\"%p\",\"after_ms\":%lu}\n", c.receipt,
                c.verdict == 2 ? "close_window_gone" : "close_window_still_visible_after_1000ms", GetTickCount64(), (void*)c.window, elapsed);
        pluginJournalCommit(file, ferror(file) ? -1 : 0);
        fclose(file);
    }
}
static void startCloseCheck(unsigned long long receipt, HWND window) {
    auto& c = closeCheck();
    if (c.timer) KillTimer(nullptr, c.timer);
    c = CloseCheck{};
    c.receipt = receipt; c.window = window; c.startedAt = GetTickCount();
    if (editorWindowGone(window)) { c.verdict = 2; return; }
    c.verdict = 1;
    c.timer = SetTimer(nullptr, 0, 20, closeCheckTick);
    if (!c.timer) c.verdict = 0;
}
// Bridge stop: no timer callback into this module may outlive it.
static void editorStop() {
    plugin_editor_input::stop("bridge_stop");
    plugin_file_activity::stop("bridge_stop");
    auto& c = closeCheck();
    if (c.timer) KillTimer(nullptr, c.timer);
    c = CloseCheck{};
}

// POD-only frame for SEH: bracket(true) -> setter(value) -> bracket(false), the pinned power-write sequence.
static bool writeEditGuarded(uintptr_t parameter, float value) {
    auto* p = reinterpret_cast<void*>(parameter);
    auto bracket = slot<void(*)(void*, bool)>(p, 15);
    auto setter = slot<void(*)(void*, float, bool)>(p, 29);
    __try {
        bracket(p, true);
        setter(p, value, true);
        bracket(p, false);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

// The named host parameter, when the host exposes one, must be the very member written here.
// Inserts: "inserts:slot<N>:edit" (same naming as "inserts:slot<N>:effectType"); Synth: "edit" (as "effectType").
// Unknown name -> null (reported), mismatch -> refusal.
static int namedEditMatches(const Request& request, void* channel, uintptr_t slotOwner) {
    char key[64]{};
    if (request.kind == TargetKind::Insert) sprintf_s(key, "inserts:slot%d:edit", request.scope.index + 1);
    else sprintf_s(key, "edit");
    Ref named(parameter(channel, key));
    if (!named) return -1;
    return uintptr_t(named.get()) == editParameter(slotOwner) ? 1 : 0;
}

static bool editorJournal(const EditorRecord& r, unsigned long long id, const char* phase, const char* detail) {
    wchar_t path[1024]{};
    swprintf_s(path, L"%lsplugin-editor-journal.jsonl", bridgeDir);
    FILE* file = nullptr;
    if (_wfopen_s(&file, path, L"ab") || !file) return false;
    const auto& s = r.request.scope;
    fprintf(file, "{\"request\":%llu,\"editor_receipt\":%llu,\"phase\":\"%s\",\"tick_ms\":%llu,\"root\":\"%llx\",\"track_id\":\"%llx-%u\","
                  "\"section\":\"%s\",\"slot\":%d,\"track_ref\":\"%llx\",\"window\":\"%p\",\"parked\":%s,"
                  "\"original_rect\":[%ld,%ld,%ld,%ld],\"detail\":",
            id, r.number, phase, GetTickCount64(), s.root, s.epoch, s.serial, section(r.request.kind), s.index, r.request.trackRef,
            (void*)r.window, jsonBool(r.parked), r.originalRect.left, r.originalRect.top, r.originalRect.right, r.originalRect.bottom);
    jsonString(file, detail);
    fputs("}\n", file);
    const bool durable = pluginJournalCommit(file, ferror(file) ? -1 : 0);
    return fclose(file) == 0 && durable;
}

// Park the editor where no monitor is, keeping it WS_VISIBLE (OLE-style hit testing and the plug-in's own
// view stay "shown"). No activation, no z-order change. Restored before close so the host never stores an
// off-screen position for the next time the user opens the editor.
static bool parkOffscreen(HWND window, RECT& original) {
    if (!GetWindowRect(window, &original)) return false;
    const int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int width = original.right - original.left;
    return SetWindowPos(window, nullptr, left - width - 4000, top, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOSENDCHANGING) != FALSE;
}
static bool unpark(HWND window, const RECT& original) {
    return SetWindowPos(window, nullptr, original.left, original.top, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
}

static void emitWindow(FILE* file, HWND window) {
    if (!window || !IsWindow(window)) { fputs("null", file); return; }
    wchar_t cls[128]{}, title[256]{};
    GetClassNameW(window, cls, 128);
    GetWindowTextW(window, title, 256);
    RECT wr{}, cr{};
    GetWindowRect(window, &wr);
    GetClientRect(window, &cr);
    POINT origin{0, 0};
    ClientToScreen(window, &origin);
    auto text = [&](const wchar_t* w) {
        fputc('"', file);
        for (int i = 0; w[i] && i < 255; ++i) {
            const unsigned c = (unsigned short)w[i];
            if (c == '"' || c == '\\') { fputc('\\', file); fputc(int(c), file); }
            else if (c < 0x20 || c >= 0x7f) fprintf(file, "\\u%04x", c);
            else fputc(int(c), file);
        }
        fputc('"', file);
    };
    fprintf(file, "{\"handle\":\"%llx\",\"class\":", (unsigned long long)uintptr_t(window));
    text(cls);
    fputs(",\"title\":", file);
    text(title);
    fprintf(file, ",\"visible\":%s,\"enabled\":%s,\"window_rect\":[%ld,%ld,%ld,%ld],\"client_size\":[%ld,%ld],\"client_origin_in_window_capture\":[%ld,%ld]}",
            jsonBool(IsWindowVisible(window) != FALSE), jsonBool(IsWindowEnabled(window) != FALSE),
            wr.left, wr.top, wr.right, wr.bottom, cr.right, cr.bottom, origin.x - wr.left, origin.y - wr.top);
}

// Drop targets of the plug-in binary inside the editor + default drop points (centre of the largest target,
// then a 3x3 grid), each already hit-tested to resolve to that binary. Memory/Win32 reads only.
static void emitDropSupport(FILE* file, HWND window, uintptr_t device) {
    HMODULE code = nullptr;
    // The plug-in binary: the module holding the instance's code. Device -> instance identity is the host's;
    // here the drop targets themselves are grouped by module and the non-host module is reported.
    (void)device;
    std::vector<HMODULE> modules;
    if (window && IsWindow(window)) {
        for (auto& t : plugin_file_drop::targetsUnder(window).list)
            if (t.readable && t.module && t.module != GetModuleHandleW(nullptr)) {
                bool seen = false;
                for (auto m : modules) seen |= m == t.module;
                if (!seen) modules.push_back(t.module);
            }
    }
    if (modules.size() == 1) code = modules[0];
    fprintf(file, "\"drop_support\":{\"plugin_target_modules\":%zu,\"module\":", modules.size());
    if (code) {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(code, path, MAX_PATH);
        fputc('"', file);
        for (int i = 0; path[i]; ++i) {
            const unsigned c = (unsigned short)path[i];
            if (c == '"' || c == '\\') { fputc('\\', file); fputc(int(c), file); }
            else if (c < 0x20 || c >= 0x7f) fprintf(file, "\\u%04x", c);
            else fputc(int(c), file);
        }
        fputc('"', file);
    } else fputs("null", file);
    const auto candidates = code ? plugin_file_drop::candidatePoints(window, code) : plugin_file_drop::Candidates{};
    fprintf(file, ",\"largest_target_rect_in_client\":[%ld,%ld,%ld,%ld],\"candidate_points\":[",
            candidates.rect.left, candidates.rect.top, candidates.rect.right, candidates.rect.bottom);
    for (size_t i = 0; i < candidates.points.size(); ++i)
        fprintf(file, "%s[%ld,%ld]", i ? "," : "", candidates.points[i].x, candidates.points[i].y);
    fputs("]}", file);
}

static void emitEditor(FILE* file, const char* operation, const Request& request, const Snapshot* before, const Snapshot* after,
                       const EditorRecord* record, const char* error, bool ok, bool submitted, bool unknown,
                       int namedMatch, bool activeRestored, bool foregroundChanged, bool foregroundRestored,
                       const char* windowClose = nullptr, unsigned long long closedReceipt = 0) {
    fprintf(file, "\"ok\":%s,\"operation\":\"%s\",\"section\":\"%s\",\"read_only\":%s,\"submitted\":%s,\"result_unknown\":%s,"
                  "\"editor_receipt\":%llu,\"route\":\"slot_member_edit_0x3e8_tag_0x1005_bracket_setter\",\"named_parameter_matches\":%s,"
                  "\"active_window_restored\":%s,\"foreground_changed\":%s,\"foreground_restored\":%s,\"parked_offscreen\":%s,\"before\":",
            jsonBool(ok), operation, section(request.kind), jsonBool(!submitted), jsonBool(submitted), jsonBool(unknown),
            record ? record->number : 0ull, namedMatch < 0 ? "null" : jsonBool(namedMatch == 1),
            jsonBool(activeRestored), jsonBool(foregroundChanged), jsonBool(foregroundRestored), jsonBool(record && record->parked));
    stateJson(file, before);
    fputs(",\"after\":", file);
    stateJson(file, after);
    fputs(",\"window\":", file);
    emitWindow(file, record ? record->window : nullptr);
    fputc(',', file);
    emitDropSupport(file, record ? record->window : nullptr, record ? record->original.device : 0);
    fputs(",\"window_close\":", file);
    jsonString(file, windowClose);
    fprintf(file, ",\"closed_editor_receipt\":%llu,\"error\":", closedReceipt);
    jsonString(file, error);
    fputc('}', file);
}

// Give back what the open took: this process's active window, and -- only if the foreground moved INTO this
// process during the call -- the previous foreground window.
static void giveBackActivation(HWND activeBefore, HWND foregroundBefore, bool& activeRestored, bool& foregroundChanged,
                               bool& foregroundRestored) {
    activeRestored = foregroundRestored = false;
    const HWND foregroundNow = GetForegroundWindow();
    foregroundChanged = foregroundNow != foregroundBefore;
    if (GetActiveWindow() != activeBefore && activeBefore && IsWindow(activeBefore) && IsWindowVisible(activeBefore) &&
        IsWindowEnabled(activeBefore)) {
        SetActiveWindow(activeBefore);
    }
    activeRestored = GetActiveWindow() == activeBefore;
    if (foregroundChanged && foregroundBefore && IsWindow(foregroundBefore)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(foregroundNow, &pid);
        if (pid == GetCurrentProcessId()) SetForegroundWindow(foregroundBefore);
        foregroundRestored = GetForegroundWindow() == foregroundBefore;
    }
}

static void runEditorOpen(FILE* file, void* channels, unsigned long long id, const Request& request) {
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    auto read = [](uintptr_t address, void* output, size_t size) { return nativeWindowContextRead(address, output, size); };
    const char* error = nullptr;
    auto refuse = [&](const char* why, const Snapshot* state = nullptr, int named = -1) {
        emitEditor(file, "open_plugin_editor", request, state, nullptr, nullptr, why, false, false, false, named, false, false, false);
    };
    if (editorOwned()) { refuse("close_the_open_bridge_editor_receipt_first"); return; }
    if (plugin_file_drop::disabledVisibleRoots()) { refuse("host_modal_state_or_disabled_window_present"); return; }
    NativePluginUID expected{};
    if (!parsePluginCID(request.scope.cid, &expected) || pluginUIDZero(expected)) { refuse("nonzero_expected_class_id_required"); return; }
    project_track_tree::TrackRoute ownerRoute;
    Snapshot before;
    if (!capture(channels, request, before, error, ownerRoute)) { refuse(error); return; }
    if (before.empty || !before.device || !before.instance || !pluginUIDEqual(before.cid, expected)) { refuse("slot_does_not_hold_the_expected_plugin_class", &before); return; }
    if (!before.editorKnown) { refuse("slot_editor_member_unreadable", &before); return; }
    if (before.editorOpen) { refuse("editor_already_open_not_opened_by_bridge", &before); return; }
    const uintptr_t edit = editParameter(before.slotOwner);
    if (!p0_insert_slot_profile::binary(image, read) || !p0_insert_slot_profile::member(image, before.slotOwner, edit, 0x3e8, read)) {
        refuse("pinned_slot_edit_member_required", &before); return;
    }
    const int named = namedEditMatches(request, before.channel, before.slotOwner);
    // Inserts: "inserts:slot<N>:edit" must be this member. Synth: the channel-level name is a guess -> report only.
    if (named == 0 && request.kind == TargetKind::Insert) { refuse("named_edit_parameter_is_not_the_slot_member", &before, named); return; }

    auto record = std::make_shared<EditorRecord>();
    record->request = request;
    record->number = id;
    record->visibleBefore = plugin_file_drop::visibleRoots();
    record->activeBefore = GetActiveWindow();
    record->foregroundBefore = GetForegroundWindow();
    if (!editorJournal(*record, id, "before_open", nullptr)) { refuse("durable_editor_write_ahead_required", &before, named); return; }
    Snapshot confirmed;
    if (!capture(channels, request, confirmed, error, ownerRoute) || !before.sameState(confirmed) || plugin_file_drop::disabledVisibleRoots()) {
        refuse("slot_or_modal_state_changed_before_editor_open", &before, named); return;
    }
    record->original = std::move(confirmed);  // the receipt keeps the confirmed pre-write slot identity
    if (!writeEditGuarded(edit, 1.0f)) {
        editorJournal(*record, id, "open_native_exception", nullptr);
        emitEditor(file, "open_plugin_editor", request, &before, nullptr, nullptr, "edit_member_write_access_violation_state_unknown",
                   false, true, true, named, false, false, false);
        return;
    }
    Snapshot after;
    const bool stable = capture(channels, request, after, error, ownerRoute) && before.sameSlot(after) && after.device == before.device;
    const auto fresh = plugin_file_drop::newlyVisible(record->visibleBefore);
    if (fresh.size() == 1) record->window = fresh[0];
    bool activeRestored = false, foregroundChanged = false, foregroundRestored = false;
    giveBackActivation(record->activeBefore, record->foregroundBefore, activeRestored, foregroundChanged, foregroundRestored);
    if (record->window && request.placement == Placement::Offscreen) record->parked = parkOffscreen(record->window, record->originalRect);
    const bool flagOpen = stable && after.editorKnown && after.editorOpen;
    // The receipt exists whenever the write was made: close must always be possible.
    record->openedAt = GetTickCount();
    editorOwned() = record;
    const bool recorded = editorJournal(*record, id, "after_open", fresh.size() > 1 ? "several_new_windows" : nullptr);
    const char* failure = !stable ? "slot_unreadable_after_edit_write" :
                          !flagOpen ? "edit_member_did_not_read_open_after_write" :
                          fresh.size() > 1 ? "several_windows_appeared_editor_window_ambiguous" :
                          !record->window ? "no_new_visible_window_yet_call_inspect_plugin_editor" :
                          request.placement == Placement::Offscreen && !record->parked ? "editor_open_but_offscreen_park_failed" :
                          !recorded ? "after_open_journal_failed" : nullptr;
    emitEditor(file, "open_plugin_editor", request, &before, stable ? &after : nullptr, record.get(), failure,
               failure == nullptr, true, !stable, named, activeRestored, foregroundChanged, foregroundRestored);
}

static void runEditorClose(FILE* file, void* channels, unsigned long long id, const Request& request) {
    const char* error = nullptr;
    auto record = editorOwned();
    auto refuse = [&](const char* why, const Snapshot* state = nullptr) {
        emitEditor(file, "close_plugin_editor", request, state, nullptr, record.get(), why, false, false, false, -1, false, false, false);
    };
    if (!record || record->number != request.scope.receipt || record->request.kind != request.kind ||
        record->request.trackRef != request.trackRef || record->request.scope.index != request.scope.index ||
        record->request.scope.root != request.scope.root || record->request.scope.serial != request.scope.serial ||
        record->request.scope.epoch != request.scope.epoch || strcmp(record->request.scope.cid, request.scope.cid)) {
        refuse("exact_editor_receipt_for_this_slot_required"); return;
    }
    // Deploy 29: never while a file-drop gesture is inside the plug-in (its Drop may be in a modal loop).
    if (plugin_file_drop::gestureDepth() > 0) { refuse("plugin_file_drop_gesture_in_progress_answer_the_plugin_dialog_first"); return; }
    // Deploy 30: never while an input sequence drives this editor (or a plug-in dialog).
    if (plugin_editor_input::running()) { refuse("an_input_sequence_is_still_running_inspect_plugin_editor_input"); return; }
    if (plugin_file_drop::disabledVisibleRoots()) { refuse("host_modal_state_or_disabled_window_present_close_after_answering_it"); return; }
    project_track_tree::TrackRoute ownerRoute;
    Snapshot before;
    if (!capture(channels, request, before, error, ownerRoute) || !record->original.sameSlot(before) || before.device != record->original.device) {
        refuse(error ? error : "slot_changed_since_editor_open", nullptr); return;
    }
    plugin_file_activity::stop("editor_close");   // deploy 31: no import slot of this plug-in stays redirected
    if (record->parked && record->window && IsWindow(record->window)) unpark(record->window, record->originalRect);
    const HWND activeBefore = GetActiveWindow(), foregroundBefore = GetForegroundWindow();
    if (!editorJournal(*record, id, "before_close", nullptr)) { refuse("durable_editor_write_ahead_required", &before); return; }
    if (!before.editorKnown || !before.editorOpen) {
        // Already closed (the user closed it): nothing to write; the receipt is released.
        editorJournal(*record, id, "already_closed", nullptr);
        editorOwned().reset();
        emitEditor(file, "close_plugin_editor", request, &before, &before, nullptr, nullptr, true, false, false, -1, false, false, false);
        return;
    }
    if (!writeEditGuarded(editParameter(before.slotOwner), 0.0f)) {
        editorJournal(*record, id, "close_native_exception", nullptr);
        emitEditor(file, "close_plugin_editor", request, &before, nullptr, record.get(), "edit_member_write_access_violation_state_unknown",
                   false, true, true, -1, false, false, false);
        return;
    }
    Snapshot after;
    const bool stable = capture(channels, request, after, error, ownerRoute) && before.sameSlot(after);
    const bool closed = stable && after.editorKnown && !after.editorOpen;
    const bool windowGone = editorWindowGone(record->window);
    bool activeRestored = false, foregroundChanged = false, foregroundRestored = false;
    giveBackActivation(activeBefore, foregroundBefore, activeRestored, foregroundChanged, foregroundRestored);
    editorJournal(*record, id, "after_close", windowGone ? nullptr : "window_destruction_pending_timer_check");
    // The flag is the verdict; a still-visible window is the host's deferred destruction, checked by the timer.
    const char* failure = !stable ? "slot_unreadable_after_edit_write" : !closed ? "edit_member_did_not_read_closed_after_write" : nullptr;
    if (closed) { startCloseCheck(record->number, record->window); editorOwned().reset(); }
    const auto& check = closeCheck();
    emitEditor(file, "close_plugin_editor", request, &before, stable ? &after : nullptr, closed ? nullptr : record.get(), failure,
               failure == nullptr, true, !stable, -1, activeRestored, foregroundChanged, foregroundRestored,
               closed ? (windowGone ? "gone_at_reply" : check.verdict == 1 ? "pending_host_destroys_it_after_this_reply_timer_checks_up_to_1000ms" : "unverified_timer_unavailable") : nullptr,
               closed ? record->number : 0ull);
}

// inspect_plugin_editor:editor_receipt=N  READ ONLY: re-diff the census (editor windows that appear one tick
// late), report the window and drop support. Never writes the slot.
static void inspectEditor(FILE* file, const char* text) {
    unsigned long long number = 0;
    int used = 0;
    auto record = editorOwned();
    if (text && sscanf_s(text, "closed_receipt=%llu%n", &number, &used) == 1 && !text[used]) {
        const auto& c = closeCheck();
        static const char* const names[] = {"unknown", "pending", "gone", "still_visible_after_1000ms"};
        if (!number || c.receipt != number) { fputs("\"ok\":false,\"read_only\":true,\"error\":\"no_close_check_for_this_receipt\"}", file); return; }
        fprintf(file, "\"ok\":true,\"read_only\":true,\"closed_editor_receipt\":%llu,\"window_close\":\"%s\",\"window_gone_now\":%s,\"gone_after_ms\":%lu,\"error\":null}",
                number, names[c.verdict < 0 || c.verdict > 3 ? 0 : c.verdict], jsonBool(editorWindowGone(c.window)), c.goneAfterMs);
        return;
    }
    if (!text || sscanf_s(text, "editor_receipt=%llu%n", &number, &used) != 1 || text[used] || !record || record->number != number) {
        fputs("\"ok\":false,\"read_only\":true,\"error\":\"exact_open_editor_receipt_required\"}", file);
        return;
    }
    if (!record->window) {
        const auto fresh = plugin_file_drop::newlyVisible(record->visibleBefore);
        if (fresh.size() == 1) {
            record->window = fresh[0];
            if (record->request.placement == Placement::Offscreen) record->parked = parkOffscreen(record->window, record->originalRect);
            editorJournal(*record, 0, "window_found_late", nullptr);
        }
    }
    fprintf(file, "\"ok\":%s,\"read_only\":%s,\"editor_receipt\":%llu,\"parked_offscreen\":%s,\"window\":",
            jsonBool(record->window != nullptr), jsonBool(!record->parked), record->number, jsonBool(record->parked));
    emitWindow(file, record->window);
    fputc(',', file);
    emitDropSupport(file, record->window, record->original.device);
    fputs(",\"error\":", file);
    jsonString(file, record->window ? nullptr : "editor_window_not_identified");
    fputc('}', file);
}
