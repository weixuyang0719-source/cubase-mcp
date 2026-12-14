#pragma once
// Build 39 -- Musical Mode / tempo following for samples (owner request), FIRST STAGE.
//
// inspect_audio_musical_state:<same scope as inspect_audio_event_source_files>   READ ONLY, no setter, no host write
//   For one typed Audio event: the event's effective duration descriptor (kind 10 + 1/rate = plain sample domain;
//   kind 0 = musical/dynamic -- INFERRED from audio-event-native-plan.inc, not yet confirmed live), the source clip,
//   raw byte windows of the PAudioClip (0x300) and the event primary (0x100) for an on/off diff, and for every
//   source file the RIFF `acid` chunk as parsed from disk (file tempo / beats / meter / one-shot / stretch flags).
//   The executor pairs it with inspect_registered_parameters:object=<source_clip> (Musical Mode on vs off) so the
//   clip's musical-mode flag, definition tempo and bars/beats can be pinned.
//
// set_audio_musical_mode: build 41, see below (unverified live).
#include "acid-chunk-reader.hpp"
namespace audio_musical {
static void hexWindow(FILE* f, uintptr_t at, size_t n) {
    std::vector<unsigned char> b(n);
    if (!at || !nativeWindowContextRead(at, b.data(), n)) { fputs("null", f); return; }
    fputc('"', f);
    for (unsigned char c : b) fprintf(f, "%02x", c);
    fputc('"', f);
}
// Build 40 (review R5): this runs on Cubase's UI thread. Only local fixed/RAM-disk drives are read (a network or
// removable source is skipped with a note, never waited on), and at most 64 KiB in total is read per file (chunk
// headers + the fmt/acid bodies only; sample data is never read).
static bool localFixedPath(const std::wstring& path) {
    if (path.size() < 3 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')) return false;   // UNC / device paths: no
    const wchar_t root[4] = {path[0], L':', L'\\', 0};
    const UINT type = GetDriveTypeW(root);
    return type == DRIVE_FIXED || type == DRIVE_RAMDISK;
}
static void acidJson(FILE* f, const std::wstring& path) {
    if (!localFixedPath(path)) { fputs("{\"read\":false,\"skipped\":\"non_local_path_not_read_on_the_UI_thread\"}", f); return; }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { fputs("{\"read\":false,\"error\":\"source_file_open_failed\"}", f); return; }
    LARGE_INTEGER size{};
    size_t budget = 64 * 1024;
    auto read = [&](uint64_t off, void* buf, size_t n) {
        if (n > budget) return false;
        budget -= n;
        LARGE_INTEGER p; p.QuadPart = LONGLONG(off);
        DWORD got = 0;
        return SetFilePointerEx(h, p, nullptr, FILE_BEGIN) && ReadFile(h, buf, DWORD(n), &got, nullptr) && got == n;
    };
    const auto r = acid_chunk::parse(read, GetFileSizeEx(h, &size) ? uint64_t(size.QuadPart) : 0);
    CloseHandle(h);
    fprintf(f, "{\"read\":true,\"riff_wave\":%s,\"sample_rate\":%u,\"channels\":%u,\"bits\":%u,\"seconds\":%.9g,\"chunks_walked\":%llu,\"acid_chunk\":",
            r.riffWave ? "true" : "false", r.sampleRate, r.channels, r.bitsPerSample, r.seconds(), (unsigned long long)r.chunksWalked);
    if (r.acidFound)
        fprintf(f, "{\"flags\":%u,\"one_shot\":%s,\"stretch\":%s,\"root_note\":%u,\"beats\":%u,\"meter\":\"%u/%u\",\"tempo_bpm\":%.9g,\"tempo_implied_by_length_and_beats\":%.9g}",
                r.acidFlags, r.oneShot() ? "true" : "false", r.stretch() ? "true" : "false", r.rootNote, r.beats, r.meterNumerator, r.meterDenominator,
                double(r.tempo), r.impliedTempo());
    else fputs("null", f);
    fputs(",\"error\":", f);
    jsonString(f, r.error);
    fputc('}', f);
}
static void inspect(FILE* f, const char* arg) {
    using namespace audio_event_geometry;
    Request r;
    if (!parse(arg, r, false) || r.scope.pid != GetCurrentProcessId()) { controlError(f, "explicit_current_PID_root_path_Audio_event_identity_required"); return; }
    auto p = currentProjectOwned();
    if (!p || (uintptr_t)p != r.scope.root) { if (p) p->release(); controlError(f, "expected_active_root_mismatch"); return; }
    const char* why = nullptr;
    auto history = checkedProjectHistory(p, &why);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::historyBusy(slot<Flag>(history,14)(history))) { p->release(); controlError(f, "known_idle_history_required"); return; }
    auto top = bridge_edit::top<Entry>(history), redo = bridge_edit::redo<Entry>(history);
    auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    audio_context_probe::Target target;
    Audio before;
    audio_source_file::Native native;
    audio_source_file::Frame files;
    const char* error = nullptr;
    if (!audioSourceFileBinary((uintptr_t)image) || !audioGeometryBinary(image)) error = "source_pinned_audio_source_file_methods_required";
    else if (!audio_context_probe::resolve(p, r.scope, target) || (uintptr_t)target.event != r.event || !audio_context_probe::eventRole(target.event, image))
        error = target.event && (uintptr_t)target.event == r.event ? "Audio_target_is_not_an_Audio_event" : target.event ? "Audio_event_path_points_to_another_event" : "fresh_explicit_typed_Audio_target_required";
    else {
        before = audio(target.event, target.parent, target.own, r.scope.path, image);
        if (!before.complete) error = before.error ? before.error : "complete_target_Audio_frame_required";
        else { files = native.capture(before.payload.sourceClip); if (!files.complete) error = files.error; }
    }
    auto active = currentProjectOwned();
    const bool historyStable = active == p && checkedProjectHistory(p, &why) == history && !bridge_edit::historyBusy(slot<Flag>(history,14)(history)) &&
                               bridge_edit::top<Entry>(history) == top && bridge_edit::redo<Entry>(history) == redo;
    if (active) active->release();
    const bool ok = !error && historyStable;
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"setter_called\":false,\"event_id\":\"%llx\",", ok ? "true" : "false", (unsigned long long)r.event);
    if (before.complete) {
        double scale = 0; memcpy(&scale, &before.durationDescriptor.payload8, 8);
        const bool plain = before.durationDescriptor.kind == 10 && before.sampleRate > 0 && scale == 1.0 / double(before.sampleRate);
        fprintf(f, "\"source_clip\":\"%llx\",\"event_primary\":\"%llx\",\"source_sample_rate\":%.9g,\"duration_descriptor_kind\":%u,\"duration_descriptor_scale\":%.17g,"
                   "\"plain_sample_domain\":%s,\"musical_or_dynamic_domain_inferred\":%s,\"musical_inference_source\":\"descriptor_kind_0_unconfirmed_live\","
                   "\"native_length_raw\":%.17g,\"native_offset_raw\":%.17g,\"project_start_seconds\":%.17g,",
                (unsigned long long)before.payload.sourceClip, (unsigned long long)before.payload.primary, double(before.sampleRate),
                before.durationDescriptor.kind, scale, plain ? "true" : "false", before.durationDescriptor.kind == 0 ? "true" : "false",
                before.payload.rawLength, before.payload.rawOffset, before.context.parentStart);
        fputs("\"raw_PAudioClip_0x300\":", f); hexWindow(f, before.payload.sourceClip, 0x300);
        fputs(",\"raw_event_primary_0x100\":", f); hexWindow(f, before.payload.primary, 0x100);
        fputs(",\"pair_with\":\"inspect_registered_parameters:object=<source_clip> (Musical Mode on vs off)\",", f);
    }
    fputs("\"source_files\":[", f);
    for (size_t i = 0; i < files.rows.size(); ++i) {
        if (i) fputc(',', f);
        fprintf(f, "{\"index\":%zu,\"file_tempo_as_parsed_from_disk\":", i);
        acidJson(f, files.rows[i].full);
        fputc('}', f);
    }
    fprintf(f, "],\"project_history_unchanged\":%s,\"error\":", historyStable ? "true" : "false");
    jsonString(f, error ? error : historyStable ? nullptr : "active_project_or_history_changed");
    fputc('}', f);
    p->release();
}
// Build 41 -- set_audio_musical_mode (UNVERIFIED LIVE; advertised as such until the executor confirms it).
//
// set_audio_musical_mode:expected_pid=<pid>:expected_root=<hex>:event_path=<p>:event_id=<hex>:musical=on|off
//   The host's own Musical Mode switch (Sample Editor toggle 0x1e194f0), minus its UI: new(0x58) -> MMacroCommand ctor
//   0x316c0c0 -> 0x1f31ae0(PAudioClip*, macro, on) fills the macro with the host's own commands (per-event 0x31731f0 /
//   0x1e434c0, clip command 0x1f2e110, final 0x3174780). Instead of the toggle's 0x316ac10 the macro is queued
//   (0x3183740) on a mode-0 edit aggregate and submitted with bridge_edit::submit -- the stretch precedent -- so it
//   makes ONE History entry standalone and JOINS a shared transaction's single entry.
//   Pre-write refusals (nothing allocated or queued): pins, PAudioClip role, the toggle's own precondition
//   ([clip+0x198]->vt[0x30]() > 0, where the host shows a message and refuses), and -- switching ON -- the host's
//   sliced/REX refusal (0x1e36600), checked here first so the host's alert never opens. Already in the requested state:
//   ok, changed:false, nothing written (the toggle skips such clips too).
//   Read-back: the clip's duration descriptor kind (clip->vt[0x100]: kind 0 = Musical Mode on) from a fresh frame,
//   plus the History top (our label) -- the undo route is Cubase's own Undo of that entry. No receipt is kept
//   (owner: Cubase's undo is the safety net).
//   Note (host behaviour, same as the toggle): 0x1f31ae0 creates the clip's GridDef attribute (0x1e36250) when absent,
//   outside History; that attribute is bookkeeping and stays if the switch is later undone.
static bool musicalPins(const unsigned char* h) {
    struct Pin { uintptr_t rva; size_t size; unsigned long long hash; };
    static const Pin pins[] = {
        {0x1f31ae0, 0x677, 0xbae0ee38b6cc1bbbULL}, {0x1e194f0, 0x2eb, 0xb6378de3043ff36fULL}, {0x1e36600, 0xa9, 0x9ebac22dcf7c7d6fULL},
        {0x1e36250, 0x92, 0x7322a04b9f865af0ULL}, {0x1f2e110, 0x67, 0x198b809d78ab161dULL}, {0x1e36820, 0x1b, 0x2ff02da7bddfcd05ULL},
    };
    for (auto& p : pins) {
        if (!readableNative(h + p.rva, p.size)) return false;
        unsigned long long v = 14695981039346656037ULL;
        for (size_t i = 0; i < p.size; ++i) { v ^= h[p.rva + i]; v *= 1099511628211ULL; }
        if (v != p.hash) return false;
    }
    return partStretchContentProfile(h);   // 0x4ccb324 users, 0x316c0c0 ctor, 0x316c2a0 add, 0x3183740 queue (stretch pins)
}
static bool clipRole(uintptr_t clip, const unsigned char* h) {
    uintptr_t vt = 0, isa = 0, get = 0;
    return clip && nativeWindowContextRead(clip, &vt, 8) && vt == (uintptr_t)h + 0x5f97c08 && nativeWindowContextRead(vt + 0x38, &isa, 8) &&
           isa == (uintptr_t)h + 0x1e3d440 && nativeWindowContextRead(vt + 0x100, &get, 8) && get == (uintptr_t)h + 0x1e36820;
}
// SEH-guarded host calls (no C++ objects in these frames). -1 = fault.
static int musicalOnRaw(uintptr_t clip) { using Get = int* (*)(void*); int* d = ((Get)(*(uintptr_t*)(*(uintptr_t*)clip + 0x100)))((void*)clip); return d ? (*d == 0 ? 1 : 0) : -1; }
static int musicalOn(uintptr_t clip) { __try { return musicalOnRaw(clip); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "musical_state_read")) { return -1; } }
static int preconditionRaw(uintptr_t clip, const unsigned char* h, bool on) {
    using IsA = bool (*)(void*, const char*, bool); using Val = double (*)(void*); using Rex = void* (*)(void*);
    uintptr_t vt = *(uintptr_t*)clip;
    if (!((IsA)(*(uintptr_t*)(vt + 0x38)))((void*)clip, (const char*)(h + 0x5f824a0), true)) return 1;   // not PAudioClip
    // d42 live fix (build 44): the toggle 0x1e194f0 does lea rcx,[clip+0x198]; mov rax,[rcx]; call [rax+0x30] -- the
    // precondition object is EMBEDDED in the clip at +0x198 (its vtable is the qword there), not a pointer to it.
    // Build 41-43 dereferenced it once more, so every clip refused with clip_musical_precondition_object_unavailable.
    const uintptr_t inner = clip + 0x198;
    uintptr_t innerVt = 0;
    if (!nativeWindowContextRead(inner, &innerVt, 8) || innerVt != (uintptr_t)h + 0x5f97f60 ||   // R41 (build 45): exact vtable pin
        !midiCensusCallable(midiCensusImage(), (void*)inner, 6, nullptr)) return 2;
    const double v = ((Val)(*(uintptr_t*)(*(uintptr_t*)inner + 0x30)))((void*)inner);
    if (!(v > 0)) return 3;                                                                             // the toggle's own refusal
    uintptr_t events = 0;
    if (!nativeWindowContextRead(clip + 0x30, &events, 8) || !events) return 4;                         // 0x1f31ae0 refuses silently
    if (on && ((Rex)(h + 0x1e36600))((void*)clip)) return 5;                                            // sliced / REX
    return 0;
}
static int precondition(uintptr_t clip, const unsigned char* h, bool on) { __try { return preconditionRaw(clip, h, on); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "musical_precondition")) { return -1; } }
static void* newMacroRaw(const unsigned char* h) {
    using Alloc = void* (*)(size_t); using Ctor = void* (*)(void*);
    void* m = ((Alloc)(h + 0x4ccb324))(0x58);
    return m ? ((Ctor)(h + 0x316c0c0))(m) : nullptr;
}
static void* newMacro(const unsigned char* h) { __try { return newMacroRaw(h); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "musical_macro_ctor")) { return (void*)1; } }
static int fillRaw(uintptr_t clip, void* macro, bool on, const unsigned char* h) { using Fill = bool (*)(void*, void*, bool); return ((Fill)(h + 0x1f31ae0))((void*)clip, macro, on) ? 1 : 0; }
static int fill(uintptr_t clip, void* macro, bool on, const unsigned char* h) { __try { return fillRaw(clip, macro, on, h); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "musical_fill")) { return -1; } }
static bool queueRaw(void* primary, void* macro, const unsigned char* h) { using Queue = void (*)(void*, void*); ((Queue)(h + 0x3183740))(primary, macro); return true; }
static bool queueMacro(void* primary, void* macro, const unsigned char* h) { __try { return queueRaw(primary, macro, h); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "musical_queue")) { return false; } }

// R14 (build 42): Musical Mode is a CLIP property -- every event using the clip changes. The clip's event list is the
// object at clip+0x58 (0x1f31ae0 reads its count through vt+0xd0 the same way). -1 = unreadable, -2 = fault.
// R23 (build 43): no virtual call any more. Cubase 15.0.30 static evidence: the clip base constructor 0x318c5e0 stores
// vtable RVA 0x5ede808 at clip+0x58 (lea rax,[rip+0x2d52188] @0x318c679); that vtable's slot 0xd0 is 0x19b73d0 =
// "mov eax,[rcx+0x10]; ret". Both are pinned, then the count is a plain memory read of [clip+0x58+0x10].
static int clipEventCountRaw(uintptr_t clip, const unsigned char* h) {
    uintptr_t vt = 0, fn = 0;
    int n = 0;
    if (!h || !nativeWindowContextRead(clip + 0x58, &vt, 8) || vt != (uintptr_t)h + 0x5ede808 ||
        !nativeWindowContextRead(vt + 0xd0, &fn, 8) || fn != (uintptr_t)h + 0x19b73d0 ||
        !nativeWindowContextRead(clip + 0x58 + 0x10, &n, sizeof(n)) || n < 0) return -1;
    return n;
}
static int clipEventCount(uintptr_t clip, const unsigned char* h) { __try { return clipEventCountRaw(clip, h); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "musical_event_count")) { return -2; } }
// R11 (build 42): every host call above records a fault through bridge_edit::sehFilter; after one, no further host call:
// inside a transaction the item is aborted (kFaultAbort, the transaction stops and does no rollback host call); alone
// the reply names the fault and the writeSnapshot wrapper taints the bridge (every later write refused).
static bool faulted() { if (!bridge_edit::fault().any) return false; bridge_edit::abortIfFault(); return true; }
static void setMusicalMode(FILE* f, const char* argIn) {
    using namespace audio_event_geometry;
    using Lookup = Result (*)(void*, const unsigned char*, void**); using Mode = Result (*)(void*, int);
    const std::string arg = argIn ? argIn : "";
    const size_t at = arg.rfind(":musical=");
    const std::string mode = at == std::string::npos ? "" : arg.substr(at + 9);
    Request r;
    if ((mode != "on" && mode != "off") || !parse(arg.substr(0, at).c_str(), r, false) || r.scope.pid != GetCurrentProcessId()) {
        fputs("\"write_attempted\":false,", f); controlError(f, "explicit_current_PID_root_path_Audio_event_identity_and_musical_on_or_off_required"); return;
    }
    const bool want = mode == "on";
    auto refuse = [&](const char* why) { fputs("\"ok\":false,\"write_attempted\":false,\"submitted\":false,\"verified_live\":false,\"error\":", f); jsonString(f, why); fputc('}', f); };
    if (collectNativeOrdinaryEditPending().any()) { refuse("pending_receipt_requires_resolution_before_Musical_Mode"); return; }
    const unsigned char* h = (const unsigned char*)GetModuleHandleW(nullptr);
    BridgeUnknown* p = currentProjectOwned();
    struct Rel { BridgeUnknown*& p; ~Rel() { if (p && !bridge_edit::fault().any) p->release(); } } rel{p};   // R11: no host call after a fault
    if (!p || (uintptr_t)p != r.scope.root) { refuse("expected_active_root_mismatch"); return; }
    if (!musicalPins(h) || !audioGeometryBinary(h)) { refuse("source_pinned_Musical_Mode_route_required"); return; }
    const char* why = nullptr;
    void* history = checkedProjectHistory(p, &why);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::historyBusy(slot<Flag>(history,14)(history))) { refuse("known_idle_history_required"); return; }
    void* previous = bridge_edit::top<Entry>(history);
    auto resolveFrame = [&](Audio& out, const char*& err) {
        audio_context_probe::Target t;
        if (!audio_context_probe::resolve(p, r.scope, t) || (uintptr_t)t.event != r.event || !audio_context_probe::eventRole(t.event, h)) { err = t.event && (uintptr_t)t.event == r.event ? "Audio_target_is_not_an_Audio_event" : t.event ? "Audio_event_path_points_to_another_event" : "fresh_explicit_typed_Audio_target_required"; return false; }
        out = audio(t.event, t.parent, t.own, r.scope.path, h);
        if (!out.complete) { err = out.error ? out.error : "complete_target_Audio_frame_required"; return false; }
        return true;
    };
    Audio before;
    const char* err = nullptr;
    if (!resolveFrame(before, err)) { refuse(err); return; }
    const uintptr_t clip = before.payload.sourceClip;
    if (!clipRole(clip, h)) { refuse("PAudioClip_source_role_required"); return; }
    const int was = musicalOn(clip);
    if (faulted()) { refuse("host_fault_in_Musical_Mode_state_read_bridge_tainted"); return; }
    const int sharing = clipEventCount(clip, h);
    if (faulted()) { refuse("host_fault_in_clip_event_count_bridge_tainted"); return; }
    if (was < 0 || (was == 1) != (before.durationDescriptor.kind == 0)) { refuse("clip_musical_state_unreadable_or_inconsistent_with_descriptor"); return; }
    if ((was == 1) == want) {
        fprintf(f, "\"ok\":true,\"write_attempted\":false,\"changed\":false,\"musical_mode\":%s,\"duration_descriptor_kind\":%u,\"note\":\"already_in_requested_state_nothing_written\",\"clip_shared_by_events\":%d,\"verified_live\":false}",
                want ? "true" : "false", before.durationDescriptor.kind, sharing);
        return;
    }
    static const char* const kPre[] = {"", "source_is_not_PAudioClip", "clip_musical_precondition_object_unavailable",
                                        "host_refuses_Musical_Mode_clip_precondition_value_not_positive", "clip_has_no_event_list_host_refuses",
                                        "host_refuses_Musical_Mode_for_sliced_or_REX_clip"};
    const int pc = precondition(clip, h, want);
    if (pc < 0) { faulted(); refuse("host_fault_in_Musical_Mode_precondition_read_no_write_bridge_tainted"); return; }
    if (pc) { refuse(kPre[pc]); return; }
    BridgeUnknown* edit = nullptr;
    struct RelE { BridgeUnknown*& e; ~RelE() { if (e && !bridge_edit::fault().any) e->release(); } } relE{edit};
    if (!liveBroker || slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&edit) != OK || !edit || slot<Mode>(edit, 3)(edit, 0) != OK ||
        !midiNoteTimeEditModeZero(edit, h)) { refuse("formal_mode0_aggregate_required"); return; }
    auto primary = normalLeftPrimary(edit, h);
    if (!primary || (uintptr_t)primary + 0x10 != (uintptr_t)edit) { if (primary) primary->release(); refuse("mode0_primary_role_mismatch"); return; }
    void* macro = newMacro(h);
    if (macro == (void*)1) { faulted(); refuse("host_fault_in_macro_constructor_no_write_bridge_tainted"); return; }   // no release after a fault
    if (!macro || !part_stretch_content::macroRole(macro, h)) { primary->release(); refuse("native_macro_constructor_role_mismatch"); return; }
    const int filled = fill(clip, macro, want, h);
    // R14: from here on the host fill may have created the clip's GridDef attribute (outside History), even if refused below
    auto refuseAfterFill = [&](const char* why) {
        fputs("\"ok\":false,\"write_attempted\":false,\"submitted\":false,\"griddef_attribute_may_have_been_created_outside_History\":true,\"verified_live\":false,\"error\":", f);
        jsonString(f, why); fputc('}', f);
    };
    if (filled < 0) { faulted(); refuseAfterFill("host_fault_in_Musical_Mode_fill_macro_leaked_no_submit_bridge_tainted"); return; }   // no host call after a fault
    if (filled != 1) {
        primary->release();
        ((BridgeUnknown*)macro)->release();                           // the toggle releases an unfilled macro the same way
        refuseAfterFill("host_refused_Musical_Mode_switch_for_this_clip");
        return;
    }
    // pre-commit recheck: nothing has executed yet (mode 0); the project, history top and target are unchanged
    Audio queued;
    auto active = currentProjectOwned();
    const bool stable = active == p && checkedProjectHistory(p, &why) == history && !bridge_edit::historyBusy(slot<Flag>(history,14)(history)) &&
                        bridge_edit::top<Entry>(history) == previous && resolveFrame(queued, err) && queued.payload.sourceClip == clip &&
                        musicalOn(clip) == was;
    if (faulted()) { refuseAfterFill("host_fault_in_pre_queue_recheck_bridge_tainted"); return; }
    if (active) active->release();
    if (!stable) { primary->release(); ((BridgeUnknown*)macro)->release(); refuseAfterFill("project_history_or_target_changed_before_queue_no_write"); return; }
    if (!queueMacro(primary, macro, h)) { faulted(); refuseAfterFill("host_fault_queueing_macro_no_submit_bridge_tainted"); return; }
    primary->release();
    wchar_t label[128];
    static unsigned long long labelSerial = 0;
    swprintf_s(label, L"Codex Musical Mode %s %lu %llu", want ? L"On" : L"Off", GetCurrentProcessId(), ++labelSerial);
    bridge_edit::submit(edit, p, label);
    void* top = bridge_edit::top<Entry>(history);
    const bool owned = top && top != previous && partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, label);
    Audio after;
    const char* afterErr = nullptr;
    const bool read = resolveFrame(after, afterErr);
    const int now = read && !bridge_edit::fault().any ? musicalOn(after.payload.sourceClip) : -1;
    if (faulted()) { fputs("\"ok\":false,\"write_attempted\":true,\"submitted\":true,\"verified_live\":false,\"error\":\"host_fault_in_read_back_state_unknown_bridge_tainted\"}", f); return; }
    const bool verified = owned && read && after.payload.sourceClip == clip && now == (want ? 1 : 0) && (after.durationDescriptor.kind == 0) == want;
    char utf8[160]{};
    WideCharToMultiByte(CP_UTF8, 0, label, -1, utf8, sizeof(utf8), nullptr, nullptr);
    fprintf(f, "\"ok\":%s,\"write_attempted\":true,\"submitted\":true,\"changed\":%s,\"musical_mode\":%s,\"duration_descriptor_kind_before\":%u,\"duration_descriptor_kind_after\":",
            verified ? "true" : "false", now >= 0 && now != was ? "true" : "false", now == 1 ? "true" : now == 0 ? "false" : "null", before.durationDescriptor.kind);
    if (read) fprintf(f, "%u", after.durationDescriptor.kind); else fputs("null", f);
    fprintf(f, ",\"history_entry_owned\":%s,\"history_label\":", owned ? "true" : "false");
    jsonString(f, utf8);
    fprintf(f, ",\"undo_available\":%s,\"undo_route\":\"Cubase Edit > Undo of this History entry (or the transaction's one entry)\",\"receipt_kept\":false,"
               "\"host_route\":\"0x316c0c0+0x1f31ae0 queued via 0x3183740 (toggle 0x1e194f0 minus UI)\",\"verified_live\":false,"
               "\"scope\":\"clip_wide_every_event_using_this_clip_changes\",\"clip_shared_by_events\":%d,"
               "\"griddef_created\":null,\"griddef_note\":\"the host fill creates the clip's GridDef attribute when it is absent, outside History; Undo does not remove it (not measured: no pinned read-only route)\","
               "\"grid_and_swing_written\":false,\"error\":",
            owned ? "true" : "false", sharing);
    jsonString(f, verified ? nullptr : !read ? (afterErr ? afterErr : "after_frame_unreadable") : !owned ? "owned_History_entry_not_verified" : "Musical_Mode_read_back_mismatch");
    fputc('}', f);
}
// Build 44 -- set_audio_clip_original_tempo (Musical Mode and the original tempo determine tempo matching.
// d42 live: an ACID loop imported with ACID flags 0 keeps its own length at 120 BPM, i.e. Cubase did not
// take the file's 150 BPM tag as the clip tempo). UNVERIFIED LIVE.
//
// set_audio_clip_original_tempo:expected_pid=<pid>:expected_root=<hex>:event_path=<p>:event_id=<hex>:bpm=<double>
//   Static evidence (Cubase 15 exe, read only): PAudioClip embeds an interface at clip+0x198 (vtable RVA 0x5f97f60,
//   adjustor thunks 0x1e3d9dc/0x1e3ce34/0x1e3dad4). Its slot 6 (vt+0x30, 0x1e357e0) is getTempo -- the GridDef
//   attribute's tempo (float GridDef+0x94) or 0 when the clip has no GridDef; it is the value the Musical Mode toggle
//   0x1e194f0 requires > 0. Slot 7 (vt+0x38, 0x1e356e0) is setTempo(double): it creates the GridDef when absent
//   (0x1e39b40 + clip flag 0x400000 via 0x318cae0), stores the tempo through 0x1d7ee90 (the host clamps below 1.0 BPM
//   to 1.0, no upper clamp) and notifies (GridDef vt+0x50). It records NO History entry, so: journal line before the
//   call, in-memory receipt (undo_audio_clip_original_tempo:receipt=<n> sets the previous tempo back through the same
//   host setter), independent read-back through slot 6 and the GridDef float. Bridge pre-checks only what Cubase's own
//   setter cannot take: a finite number (owner: no pre-check stricter than Cubase).
//   The setter changes the CLIP (every event using it). With Musical Mode on, Cubase re-derives the events' length
//   from this tempo -- the live check confirms it (LIVE-CHECKS H).
static bool clipTempoPins(const unsigned char* h) {
    struct Pin { uintptr_t rva; size_t size; unsigned long long hash; };
    static const Pin pins[] = {{0x1e356e0, 0xed, 0x5a0d7c7721ada0caULL}, {0x1e357e0, 0x67, 0x6b5b768fc63a88e8ULL},
                               {0x1d7ee90, 0x91, 0x088b7380eae81844ULL}, {0x1d7fa70, 0x52, 0xe5747cf1e7de7e45ULL}};
    for (auto& p : pins) {
        if (!readableNative(h + p.rva, p.size)) return false;
        unsigned long long v = 14695981039346656037ULL;
        for (size_t i = 0; i < p.size; ++i) { v ^= h[p.rva + i]; v *= 1099511628211ULL; }
        if (v != p.hash) return false;
    }
    return true;
}
static bool clipTempoInterface(uintptr_t clip, const unsigned char* h) {
    uintptr_t vt = 0, get = 0, set = 0;
    return nativeWindowContextRead(clip + 0x198, &vt, 8) && vt == (uintptr_t)h + 0x5f97f60 &&
           nativeWindowContextRead(vt + 0x30, &get, 8) && get == (uintptr_t)h + 0x1e357e0 &&
           nativeWindowContextRead(vt + 0x38, &set, 8) && set == (uintptr_t)h + 0x1e356e0;
}
static int clipTempoGetRaw(uintptr_t clip, double* out) {
    using Get = double (*)(void*);
    void* i = (void*)(clip + 0x198);
    *out = ((Get)(*(uintptr_t*)(*(uintptr_t*)i + 0x30)))(i);
    return 1;
}
static int clipTempoGet(uintptr_t clip, double* out) { __try { return clipTempoGetRaw(clip, out); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "clip_tempo_read")) { return -1; } }
static int clipTempoSetRaw(uintptr_t clip, double bpm) {
    using Set = void (*)(void*, double);
    void* i = (void*)(clip + 0x198);
    ((Set)(*(uintptr_t*)(*(uintptr_t*)i + 0x38)))(i, bpm);
    return 1;
}
static int clipTempoSet(uintptr_t clip, double bpm) { __try { return clipTempoSetRaw(clip, bpm); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "clip_tempo_write")) { return -1; } }
// Build 45 (R36/R42/R43): receipts are kept PER CLIP (several clips may hold one each), are a registered pending kind
// "audio_clip_original_tempo" (pending inventory, receipt ledger, bridge-stop cleanup, fold_blocking_receipts,
// transaction rollback through the printed undo_operation), and pin their project (a pinned project cannot be freed,
// so a new project can never reuse the address the undo checks).
struct ClipTempoReceipt {
    unsigned long long number = 0;
    uintptr_t clip = 0, root = 0;
    std::shared_ptr<BridgeUnknown> pin, projectPin;
    double before = 0, after = 0;
    bool hadTempo = false;
    int musicalAtSet = -1, sharing = -1;
    double lengthBefore = NAN, lengthAfter = NAN;
    std::string scope;
};
static std::vector<ClipTempoReceipt>& clipTempoReceipts() { static std::vector<ClipTempoReceipt> r; return r; }
static ClipTempoReceipt* clipTempoByNumber(unsigned long long n) { for (auto& r : clipTempoReceipts()) if (r.number == n) return &r; return nullptr; }
static ClipTempoReceipt* clipTempoByClip(uintptr_t clip) { for (auto& r : clipTempoReceipts()) if (r.clip == clip) return &r; return nullptr; }
static void clipTempoErase(unsigned long long n) {
    auto& v = clipTempoReceipts();
    for (size_t i = v.size(); i-- > 0;) if (v[i].number == n) v.erase(v.begin() + long(i));
}
static constexpr char clipTempoKind[] = "audio_clip_original_tempo";
// Pending inventory (native-project-activation-pending.inc): one row per receipt.
static size_t clipTempoPendingCount() { return clipTempoReceipts().size(); }
static unsigned long long clipTempoPendingSerial(size_t i) { auto& v = clipTempoReceipts(); return i < v.size() ? v[i].number : 0; }
// Bridge stop / project-edit cleanup: release every pin on the bridge thread (not at DLL unload under loader lock).
static void clipTempoCleanup() { clipTempoReceipts().clear(); }
// Retirer (bridge-receipt-retire.inc): a transaction retires only the receipts its items created; a receipt that was
// pending before the transaction stays. Outside a transaction (ledger: its project is closed) every receipt of the
// kind goes -- the ledger releases a kind only when no other receipt of it belongs to an open project.
static void clipTempoRetire() {
    auto& v = clipTempoReceipts();
    for (size_t i = v.size(); i-- > 0;)
        if (!bridge_edit::txr().on || !bridge_edit::wasPending(clipTempoKind, v[i].number)) v.erase(v.begin() + long(i));
}
static bool clipTempoJournal(const char* phase, unsigned long long n, uintptr_t clip, double before, double target) {
    wchar_t path[1024];
    swprintf_s(path, L"%lscontrol-journal.jsonl", bridgeDir);
    FILE* j = nullptr;
    _wfopen_s(&j, path, L"ab");
    if (!j) return false;
    fprintf(j, "{\"op\":\"clip_original_tempo\",\"phase\":\"%s\",\"receipt\":%llu,\"clip\":\"%llx\",\"before_bpm\":%.17g,\"target_bpm\":%.17g}\n",
            phase, n, (unsigned long long)clip, before, target);
    fflush(j);
    _commit(_fileno(j));
    fclose(j);
    return true;
}
// Shared by set and undo: write `bpm` to the clip, read it back. 1 = verified, 0 = read-back mismatch (reply open),
// -1 = the reply was closed here (no write / fault): the caller writes nothing more. `after` gets the read-back.
static int clipTempoWrite(FILE* f, uintptr_t clip, double bpm, double before, unsigned long long n, const char* phase, double& after) {
    if (!clipTempoJournal(phase, n, clip, before, bpm)) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"journal_unavailable_no_write\"}", f); return -1; }
    const int w = clipTempoSet(clip, bpm);
    if (w < 0) { faulted(); fputs("\"ok\":false,\"write_attempted\":true,\"error\":\"host_fault_in_clip_tempo_setter_state_unknown_bridge_tainted\"}", f); return -1; }
    after = 0;
    const int r = clipTempoGet(clip, &after);
    if (r < 0) { faulted(); fputs("\"ok\":false,\"write_attempted\":true,\"error\":\"host_fault_in_clip_tempo_read_back_bridge_tainted\"}", f); return -1; }
    const float expected = bpm < 1.0 ? 1.0f : (float)bpm;    // the host's own clamp (0x1d7ee90), reported, not pre-checked
    const bool verified = std::isfinite(after) && (float)after == expected;
    fprintf(f, "\"ok\":%s,\"write_attempted\":true,\"history_entry\":null,\"undo_in_Cubase_History\":false,\"before_bpm\":%.9g,\"requested_bpm\":%.9g,"
               "\"after_bpm\":%.9g,\"host_clamped_to_minimum_1bpm\":%s,\"verified_by\":\"getTempo_read_back\",\"verified_live\":false,",
            verified ? "true" : "false", before, bpm, after, bpm < 1.0 ? "true" : "false");
    return verified ? 1 : 0;
}
// The target event's length in project seconds (formal end - parent start), read fresh; NAN when unreadable.
static double clipTempoEventLength(BridgeUnknown* p, const std::string& scope, const unsigned char* h) {
    using namespace audio_event_geometry;
    Request r;
    if (!p || !parse(scope.c_str(), r, false) || (uintptr_t)p != r.scope.root) return NAN;
    audio_context_probe::Target t;
    if (!audio_context_probe::resolve(p, r.scope, t) || (uintptr_t)t.event != r.event || !audio_context_probe::eventRole(t.event, h)) return NAN;
    Audio a = audio(t.event, t.parent, t.own, r.scope.path, h);
    return a.complete ? a.formalEnd - a.context.parentStart : NAN;
}
static void jsonNumberOrNull(FILE* f, double v) { if (std::isfinite(v)) fprintf(f, "%.9g", v); else fputs("null", f); }
static bool clipTempoTarget(FILE* f, const std::string& scope, uintptr_t& clip, BridgeUnknown*& p, const unsigned char* h, std::shared_ptr<BridgeUnknown>& pin, bool write) {
    using namespace audio_event_geometry;
    Request r;
    auto refuse = [&](const char* why) { fputs(write ? "\"ok\":false,\"write_attempted\":false,\"error\":" : "\"ok\":false,\"read_only\":true,\"error\":", f); jsonString(f, why); fputc('}', f); };
    if (!parse(scope.c_str(), r, false) || r.scope.pid != GetCurrentProcessId()) { refuse("explicit_current_PID_root_path_Audio_event_identity_required"); return false; }
    if (!p || (uintptr_t)p != r.scope.root) { refuse("expected_active_root_mismatch"); return false; }
    if (!clipTempoPins(h) || !audioGeometryBinary(h)) { refuse("source_pinned_clip_tempo_route_required"); return false; }
    audio_context_probe::Target t;
    if (!audio_context_probe::resolve(p, r.scope, t) || (uintptr_t)t.event != r.event || !audio_context_probe::eventRole(t.event, h)) { refuse(t.event && (uintptr_t)t.event == r.event ? "Audio_target_is_not_an_Audio_event" : t.event ? "Audio_event_path_points_to_another_event" : "fresh_explicit_typed_Audio_target_required"); return false; }
    Audio a = audio(t.event, t.parent, t.own, r.scope.path, h);
    if (!a.complete) { refuse(a.error ? a.error : "complete_target_Audio_frame_required"); return false; }
    clip = a.payload.sourceClip;
    pin = a.sourcePin;
    if (!clipRole(clip, h)) { refuse("PAudioClip_source_role_required"); return false; }
    if (!clipTempoInterface(clip, h)) { refuse("pinned_clip_tempo_interface_at_0x198_required"); return false; }
    return true;
}
// R37 (build 45): read-only. Calls ONLY the getter (slot 6); never the setter, so it can never create a tempo definition.
// getTempo answers the GridDef tempo, or 0 when the clip has no GridDef (the setter clamps every value to >= 1 BPM, so a
// definition the host made through it is always > 0).
static void inspectClipTempo(FILE* f, const char* argIn) {
    const std::string scope = argIn ? argIn : "";
    const unsigned char* h = (const unsigned char*)GetModuleHandleW(nullptr);
    BridgeUnknown* p = currentProjectOwned();
    struct Rel { BridgeUnknown*& p; ~Rel() { if (p && !bridge_edit::fault().any) p->release(); } } rel{p};
    uintptr_t clip = 0;
    std::shared_ptr<BridgeUnknown> pin;
    if (!clipTempoTarget(f, scope, clip, p, h, pin, false)) return;
    double bpm = 0;
    if (clipTempoGet(clip, &bpm) < 0) { faulted(); fputs("\"ok\":false,\"read_only\":true,\"error\":\"host_fault_in_clip_tempo_read_bridge_tainted\"}", f); return; }
    const int musical = musicalOn(clip);
    if (faulted()) { fputs("\"ok\":false,\"read_only\":true,\"error\":\"host_fault_in_Musical_Mode_state_read_bridge_tainted\"}", f); return; }
    const int sharing = clipEventCount(clip, h);
    if (faulted()) { fputs("\"ok\":false,\"read_only\":true,\"error\":\"host_fault_in_clip_event_count_bridge_tainted\"}", f); return; }
    const auto* rc = clipTempoByClip(clip);
    fprintf(f, "\"ok\":true,\"read_only\":true,\"clip\":\"%llx\",\"clip_original_tempo_bpm\":", (unsigned long long)clip);
    if (std::isfinite(bpm) && bpm > 0) fprintf(f, "%.9g", bpm); else fputs("null", f);
    fprintf(f, ",\"getTempo_raw\":%.9g,\"tempo_definition_exists\":%s,\"basis\":\"getTempo (clip+0x198 slot 6) answers 0 without a GridDef\","
               "\"musical_mode\":%s,\"events_sharing_clip\":%d,\"pending_receipt\":",
            std::isfinite(bpm) ? bpm : 0.0, std::isfinite(bpm) && bpm > 0 ? "true" : "false",
            musical < 0 ? "null" : musical == 1 ? "true" : "false", sharing);
    if (rc) fprintf(f, "\"%llu\"", rc->number); else fputs("null", f);
    fputs(",\"setter_called\":false}", f);
}
static void setClipOriginalTempo(FILE* f, const char* argIn) {
    const std::string arg = argIn ? argIn : "";
    const size_t at = arg.rfind(":bpm=");
    char* end = nullptr;
    const double bpm = at == std::string::npos ? NAN : strtod(arg.c_str() + at + 5, &end);
    if (at == std::string::npos || !end || *end || !std::isfinite(bpm)) {
        fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"explicit_scope_and_finite_bpm_required\"}", f); return;
    }
    const unsigned char* h = (const unsigned char*)GetModuleHandleW(nullptr);
    BridgeUnknown* p = currentProjectOwned();
    struct Rel { BridgeUnknown*& p; ~Rel() { if (p && !bridge_edit::fault().any) p->release(); } } rel{p};
    uintptr_t clip = 0;
    std::shared_ptr<BridgeUnknown> pin;
    const std::string scope = arg.substr(0, at);
    if (!clipTempoTarget(f, scope, clip, p, h, pin, true)) return;
    // R43 (build 45): receipts are per clip; only a second set on the SAME clip waits for that clip's receipt.
    if (const auto* other = clipTempoByClip(clip)) {
        fprintf(f, "\"ok\":false,\"write_attempted\":false,\"error\":\"clip_tempo_receipt_for_this_clip_pending_undo_or_retain_it_first\",\"pending_receipt\":\"%llu\"}", other->number);
        return;
    }
    double before = 0;
    if (clipTempoGet(clip, &before) < 0) { faulted(); fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"host_fault_in_clip_tempo_read_no_write_bridge_tainted\"}", f); return; }
    const int musical = musicalOn(clip);
    if (faulted()) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"host_fault_in_Musical_Mode_state_read_bridge_tainted\"}", f); return; }
    const int sharing = clipEventCount(clip, h);
    if (faulted()) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"host_fault_in_clip_event_count_bridge_tainted\"}", f); return; }
    ClipTempoReceipt rc;
    try {
        static unsigned long long serial = 0;
        rc.number = ++serial; rc.clip = clip; rc.root = (uintptr_t)p; rc.pin = pin; rc.projectPin = audio_event_geometry::pin(p);
        rc.before = before; rc.hadTempo = before > 0; rc.musicalAtSet = musical; rc.sharing = sharing; rc.scope = scope;
        rc.lengthBefore = clipTempoEventLength(p, scope, h);
        clipTempoReceipts().reserve(clipTempoReceipts().size() + 1);          // the receipt slot exists before the write
    } catch (...) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"receipt_allocation_failed_no_write\"}", f); return; }
    if (!rc.projectPin) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"project_pin_failed_no_write\"}", f); return; }
    double after = 0;
    const int written = clipTempoWrite(f, clip, bpm, before, rc.number, "before", after);
    if (written < 0 || bridge_edit::fault().any) { return; }
    const bool ok = written == 1;
    rc.after = after;
    const bool changed = after != before;
    if (changed) { rc.lengthAfter = clipTempoEventLength(p, scope, h); clipTempoReceipts().push_back(rc); }   // nothing changed: nothing to undo
    fprintf(f, "\"changed\":%s,\"receipt\":%s%llu%s,\"receipt_kind\":\"%s\",\"undo_operation\":", changed ? "true" : "false", changed ? "\"" : "", changed ? rc.number : 0ULL, changed ? "\"" : "", clipTempoKind);
    if (changed) fprintf(f, "\"undo_audio_clip_original_tempo:receipt=%llu\"", rc.number); else fputs("null", f);
    fprintf(f, ",\"tempo_definition_existed_before\":%s,\"musical_mode\":%s,\"events_sharing_clip\":%d,\"event_length_s_before\":",
            before > 0 ? "true" : "false", musical < 0 ? "null" : musical == 1 ? "true" : "false", sharing);
    jsonNumberOrNull(f, rc.lengthBefore);
    fputs(",\"event_length_s_after\":", f);
    jsonNumberOrNull(f, changed ? rc.lengthAfter : rc.lengthBefore);
    fprintf(f, ",\"undo_note\":%s,\"scope\":\"clip_wide_every_event_using_this_clip_changes\",\"error\":",
            before > 0 ? "\"the undo sets the previous tempo back through the same host setter\"" : "\"the clip had no tempo definition before; the undo removes the definition through the host's own setGridDef(clip, nullptr) (Musical Mode must be off)\"");
    jsonString(f, ok ? nullptr : "clip_tempo_read_back_mismatch");
    fputc('}', f);
}
// Build 45 (item 4): undo when the clip had NO tempo definition before the set. Static evidence (Cubase 15 exe, read
// only): 0x1e361b0 is the clip's setGridDef(clip, GridDef*). With nullptr it detaches the current GridDef (clears its
// owner word +0xd8), removes the "GridDef" attribute from the clip's attribute list (0x1a34230 index, list vt+0xf8)
// and raises the same clip flag 0x400000 (0x318cae0) the creation path 0x1e39b40 raises. Cubase's own undoable
// command for a clip GridDef change (do 0x1e8ece0 / undo 0x1e8ed30) calls exactly this function with the previous
// GridDef -- nullptr when there was none -- so this is the host's own path back to "no definition". Pinned by hash.
// R49 (build 46a) OWNERSHIP, from the disassembly (Cubase 15 exe, read only):
//   - 0x1e361b0(clip, nullptr): 0x1e36250(clip, 0) looks the current GridDef up WITHOUT creating it, clears its owner
//     word [GridDef+0xd8]; 0x1a34230(clip+0x10, "GridDef") finds the attribute index; [clip+0x10]->vt+0xf8 removes it.
//   - The attribute list (vtable rva 0x6595ce0, built by 0x4554a60 with ownership mode [list+0x14] = 1) removes an
//     element through 0x4555330 -> 0x4581fe0: mode 1/2 -> element->vt+0x10 (release). The element is the attribute
//     node whose value variant was stored by 0x1a35ec0 with r9 = 1 -> variant flag 0x20 (owned); the variant clear
//     0x456f7f0 releases (vt+0x10) a value flagged 0x10|0x30. So the HOST releases the old definition itself: the
//     clip's reference goes with the attribute; the bridge never holds a GridDef pointer, so it releases nothing and
//     cannot leak or double-release it.
//   - The host then raises clip flag 0x400000 (0x318cae0), the same change notification its own undo command
//     (0x1e8ed30) raises, so open editors are told exactly as after Cubase's own Undo. Whether a view keeps an
//     unreferenced raw pointer to a GridDef is NOT established statically: live check H.4 (Sample Editor reopen,
//     Musical Mode toggle, save/reload, quit) is the gate for that.
//   - The definition is CLIP-wide: every event using the clip (count at clip+0x58+0x10) loses it; the reply names the
//     count and how many OTHER events are affected.
static bool gridDefRemovePins(const unsigned char* h) {
    static const struct { uintptr_t rva; size_t size; unsigned long long hash; } pin = {0x1e361b0, 0x8e, 0xdeda02d50e281377ULL};
    if (!readableNative(h + pin.rva, pin.size)) return false;
    unsigned long long v = 14695981039346656037ULL;
    for (size_t i = 0; i < pin.size; ++i) { v ^= h[pin.rva + i]; v *= 1099511628211ULL; }
    return v == pin.hash;
}
static int gridDefRemoveRaw(uintptr_t clip, const unsigned char* h) {
    using SetGridDef = void (*)(void*, void*);
    ((SetGridDef)(h + 0x1e361b0))((void*)clip, nullptr);
    return 1;
}
static int gridDefRemove(uintptr_t clip, const unsigned char* h) { __try { return gridDefRemoveRaw(clip, h); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "clip_griddef_remove")) { return -1; } }
static void undoClipOriginalTempo(FILE* f, const char* arg) {
    unsigned long long n = 0;
    int used = 0;
    ClipTempoReceipt* rc = (arg && sscanf(arg, "receipt=%llu%n", &n, &used) == 1 && !arg[used] && n) ? clipTempoByNumber(n) : nullptr;
    if (!rc) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"no_matching_clip_tempo_receipt\"}", f); return; }
    const unsigned char* h = (const unsigned char*)GetModuleHandleW(nullptr);
    BridgeUnknown* p = currentProjectOwned();
    struct Rel { BridgeUnknown*& p; ~Rel() { if (p && !bridge_edit::fault().any) p->release(); } } rel{p};
    // R36: the receipt holds a reference on its project, so that object is alive and its address cannot belong to a
    // new project; the active project must be that same object.
    if (!p || !rc->projectPin || rc->projectPin.get() != p || (uintptr_t)p != rc->root) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"receipt_project_not_active\"}", f); return; }
    if (!clipTempoPins(h) || !clipRole(rc->clip, h) || !clipTempoInterface(rc->clip, h)) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"pinned_clip_tempo_route_or_clip_identity_changed\"}", f); return; }
    double now = 0;
    if (clipTempoGet(rc->clip, &now) < 0) { faulted(); fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"host_fault_in_clip_tempo_read_no_write_bridge_tainted\"}", f); return; }
    if (now != rc->after) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"clip_tempo_changed_since_bridge_write_receipt_kept\"}", f); return; }
    const int musicalNow = musicalOn(rc->clip);
    if (faulted()) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"host_fault_in_Musical_Mode_state_read_bridge_tainted\"}", f); return; }
    const double lengthBeforeUndo = clipTempoEventLength(p, rc->scope, h);
    const ClipTempoReceipt copy = *rc;
    double after = 0;
    int written = 0;
    if (!copy.hadTempo) {
        // build 45: back to "no tempo definition" through the host's own setGridDef(clip, nullptr).
        // Musical Mode needs a tempo > 0 (the toggle refuses without one); removing the definition under Musical
        // Mode would leave the clip in a state Cubase itself never makes, so it is refused while Musical Mode is on.
        if (musicalNow != 0) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"musical_mode_on_or_unreadable_turn_it_off_first_then_undo\",\"tempo_definition_existed_before\":false}", f); return; }
        if (!gridDefRemovePins(h) || !musicalPins(h)) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"pinned_clip_griddef_remove_route_required\"}", f); return; }
        if (!clipTempoJournal("undo_remove_definition", n, copy.clip, now, 0)) { fputs("\"ok\":false,\"write_attempted\":false,\"error\":\"journal_unavailable_no_write\"}", f); return; }
        if (gridDefRemove(copy.clip, h) < 0) { faulted(); fputs("\"ok\":false,\"write_attempted\":true,\"error\":\"host_fault_in_clip_griddef_remove_state_unknown_bridge_tainted\"}", f); return; }
        if (clipTempoGet(copy.clip, &after) < 0) { faulted(); fputs("\"ok\":false,\"write_attempted\":true,\"error\":\"host_fault_in_clip_tempo_read_back_bridge_tainted\"}", f); return; }
        written = after == 0 ? 1 : 0;   // getTempo answers 0 exactly when the clip has no GridDef
        fprintf(f, "\"ok\":%s,\"write_attempted\":true,\"history_entry\":null,\"undo_in_Cubase_History\":false,\"before_bpm\":%.9g,\"requested_bpm\":null,"
                   "\"after_bpm\":%.9g,\"tempo_definition_removed\":%s,\"route\":\"host_setGridDef_clip_nullptr_0x1e361b0\",\"verified_by\":\"getTempo_read_back_zero_means_no_definition\",\"verified_live\":false,",
                written == 1 ? "true" : "false", now, after, written == 1 ? "true" : "false");
        // R49 (build 46a): ownership and scope of the removal (see the static evidence above gridDefRemovePins).
        {
            const int sharingNow = clipEventCount(copy.clip, h);
            if (faulted()) return;
            fprintf(f, "\"griddef_ownership\":\"host_releases_old_definition_via_attribute_removal_bridge_holds_no_reference\",\"griddef_ownership_evidence\":\"0x1e361b0 -> list vt+0xf8 0x4555330 -> 0x4581fe0 release; variant 0x20 owned, clear 0x456f7f0 releases\",\"events_sharing_clip_now\":%d,\"other_events_losing_definition\":%d,\"shared_clip_note\":\"the tempo definition is clip-wide: every event using this clip loses it, not only the event the set named\",", sharingNow, sharingNow > 0 ? sharingNow - 1 : 0);
        }
    } else {
        written = clipTempoWrite(f, copy.clip, copy.before, now, n, "undo", after);
    }
    if (written < 0 || bridge_edit::fault().any) return;
    const bool ok = written == 1;
    if (ok) clipTempoErase(n);
    const double lengthAfterUndo = clipTempoEventLength(p, copy.scope, h);
    // R42 (build 45): the tempo undo restores the tempo value only. Event lengths also depend on Musical Mode; if it
    // changed since the set, the lengths need that change undone too (Cubase Undo for the Musical Mode toggle).
    const bool modeChanged = copy.musicalAtSet >= 0 && musicalNow >= 0 && musicalNow != copy.musicalAtSet;
    fprintf(f, "\"undone\":%s,\"receipt_kept\":%s,\"musical_mode_at_set\":%s,\"musical_mode_now\":%s,\"musical_mode_changed_since_set\":%s,",
            ok ? "true" : "false", ok ? "false" : "true",
            copy.musicalAtSet < 0 ? "null" : copy.musicalAtSet == 1 ? "true" : "false", musicalNow < 0 ? "null" : musicalNow == 1 ? "true" : "false",
            modeChanged ? "true" : "false");
    if (modeChanged) fputs("\"warning\":\"Musical Mode changed after the tempo set: event lengths will not return to their pre-set values until that Musical Mode change is undone too\",", f);
    fprintf(f, "\"events_sharing_clip\":%d,\"event_length_s_before_set\":", copy.sharing);
    jsonNumberOrNull(f, copy.lengthBefore);
    fputs(",\"event_length_s_after_set\":", f); jsonNumberOrNull(f, copy.lengthAfter);
    fputs(",\"event_length_s_before_undo\":", f); jsonNumberOrNull(f, lengthBeforeUndo);
    fputs(",\"event_length_s_after_undo\":", f); jsonNumberOrNull(f, lengthAfterUndo);
    const bool lengthRestored = std::isfinite(copy.lengthBefore) && std::isfinite(lengthAfterUndo) && std::fabs(copy.lengthBefore - lengthAfterUndo) <= 1e-9;
    fprintf(f, ",\"event_length_restored\":%s,\"error\":", lengthRestored ? "true" : std::isfinite(lengthAfterUndo) ? "false" : "null");
    jsonString(f, ok ? nullptr : "clip_tempo_undo_read_back_mismatch");
    fputc('}', f);
}
static void retainClipOriginalTempo(FILE* f, const char* arg) {
    unsigned long long n = 0;
    int used = 0;
    if (!arg || sscanf(arg, "receipt=%llu%n", &n, &used) != 1 || arg[used] || !n || !clipTempoByNumber(n)) { fputs("\"ok\":false,\"error\":\"no_matching_clip_tempo_receipt\"}", f); return; }
    clipTempoErase(n);
    fputs("\"ok\":true,\"retained\":true,\"error\":null}", f);
}
}  // namespace audio_musical
