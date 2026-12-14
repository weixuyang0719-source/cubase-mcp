#pragma once
// Build 41 -- MixConsole history Undo / Redo through the HOST's own command handler (UNVERIFIED LIVE).
//
// undo_mixconsole_step:expected_pid=<pid>:expected_root=<hex>
// redo_mixconsole_step:expected_pid=<pid>:expected_root=<hex>
//   The MixConsole keeps its own history (VstHistoryHost, "MixConsole History"), separate from the project History.
//   The host's command handler 0x365dd30 serves category "MixConsole History", commands "Undo MixConsole Step" /
//   "Redo MixConsole Step" (Undo = history host vt+0x28, Redo = 0x36600b0). This op dispatches exactly that command
//   through the command service (slot 7, as transport_native.inc does) -- the same thing as the menu item / key
//   command. Both commands were removed from the dispatch deny-list (owner: Cubase's undo is the safety net); a plug-in
//   replace-in-place is undone this way instead of through our archive.
//   Pre-write refusal: the active project must be the expected one, and the host must report the command ENABLED
//   (command service slot 8, the same enabled check the menu uses) -- a greyed-out Undo is the host's own limit.
//   Read-back: the enabled states of both commands after the step (after an Undo the Redo must be enabled, after a
//   Redo the Undo must be enabled). The state the step restored is read with the family's own inspect op
//   (inspect_plugins / inspect_plugin_parameter_values / inspect_strip_standard_parameters ...).
#include <climits>
#include "bridge-collection-ceiling.hpp"
namespace mixconsole_history {
using Lookup = Result (*)(void*, const unsigned char*, void**);
using Command = Result (*)(void*, const char*, const char*);
static const char kCategory[] = "MixConsole History";
static const char kUndo[] = "Undo MixConsole Step";
static const char kRedo[] = "Redo MixConsole Step";
// R11 (build 42): SEH through bridge_edit::sehFilter -- a host fault is recorded (the writeSnapshot wrapper then taints
// the bridge) and no further host call is made. INT_MIN = fault.
static Result stateRaw(void* service, const char* command) { return slot<Command>(service, 8)(service, kCategory, command); }
static int state(void* service, const char* command) { __try { return (int)stateRaw(service, command); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "mixconsole_command_state")) { return INT_MIN; } }
static Result runRaw(void* service, const char* command) { return slot<Command>(service, 7)(service, kCategory, command); }
static int run(void* service, const char* command) { __try { return (int)runRaw(service, command); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "mixconsole_command_run")) { return INT_MIN; } }
static const char* enabledJson(int r) { return r == 0 ? "true" : r == 1 ? "false" : "null"; }
// R12 (build 42): verification needs an observable before/after change of the host's own command states.
//   Undo: Redo goes disabled -> enabled, or Undo goes enabled -> disabled (the last step was undone).
//   Redo: Undo goes disabled -> enabled, or Redo goes enabled -> disabled.
// Anything else (e.g. Redo was already enabled and still is) is NOT evidence: effect_unverified, ok:false.
static bool observedChange(bool redo, int undoBefore, int redoBefore, int undoAfter, int redoAfter) {
    if (redo) return (undoBefore == 1 && undoAfter == 0) || (redoBefore == 0 && redoAfter == 1);
    return (redoBefore == 1 && redoAfter == 0) || (undoBefore == 0 && undoAfter == 1);
}

// Build 45 (d42 live, second half): the MixConsole Undo DID restore the replaced plug-in, but AFTER the reply (a later
// re-read held kHs Gain again, as a new instance). With the optional slot clause the step now waits for the slot
// itself -- polling (posted messages pumped, input not taken) for at most kVerifyBudgetMs -- and verifies by the slot's
// plug-in class identity read back (the same capture insert_plugin uses), not by command states.
//   ...:track_id=<epoch>-<serial>:slot=<0..15>:expect_cid=<32 hex>
static const DWORD kVerifyBudgetMs = 2000;
struct SlotVerify { bool on = false; p0_background_plugin_load::Request request; NativePluginUID expected{}; };
static bool parseVerify(unsigned pid, unsigned long long root, const char* rest, SlotVerify& v) {
    if (!rest || !*rest) return true;
    char track[64]{}, cid[40]{};
    int slotIndex = -1, used = 0;
    if (sscanf_s(rest, ":track_id=%63[0-9a-fA-F-]:slot=%d:expect_cid=%32[0-9a-fA-F]%n", track, (unsigned)sizeof(track), &slotIndex, cid, (unsigned)sizeof(cid), &used) != 3 ||
        rest[used] || slotIndex < 0 || slotIndex > 15 || strlen(cid) != 32) return false;
    char wire[256];
    snprintf(wire, sizeof wire, "retain_scoped_plugin_load:expected_pid=%u:expected_root=%llx:track_id=%s:section=Inserts:slot=%d:receipt=1", pid, root, track, slotIndex);
    if (!p0_background_plugin_load::parse(wire, v.request) || !parsePluginCID(cid, &v.expected) || pluginUIDZero(v.expected)) return false;
    v.on = true;
    return true;
}
// The MixConsole "Channels" node, found the same way the dispatcher finds it. The mixer service stays referenced while used.
struct ChannelsLease { BridgeUnknown* mixer = nullptr; void* channels = nullptr; ~ChannelsLease() { if (mixer) mixer->release(); } };
static bool channelsLease(ChannelsLease& l) {
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    if (slot<Lookup>(liveBroker, 3)(liveBroker, mixerID, reinterpret_cast<void**>(&l.mixer)) != OK || !l.mixer) return false;
    using Find = void* (*)(void*, const char*, int32_t); using Count = int32_t (*)(void*); using Child = void* (*)(void*, int32_t); using Name = const char* (*)(void*);
    void* root = slot<Find>(l.mixer, 6)(l.mixer, "VST Mixer", 0);
    if (!root) return false;
    const int32_t n = slot<Count>(root, 10)(root);
    for (int32_t i = 0; n >= 0 && (size_t)n <= bridge_ceiling::kMixerChannels && i < n; ++i) {   // L9 (build 46a): was 4096
        void* c = slot<Child>(root, 11)(root, i);
        const char* name = c ? slot<Name>(c, 3)(c) : nullptr;
        if (name && !strcmp(name, "Channels")) { l.channels = c; return true; }
    }
    return false;
}
// ---- Build 46 (R48 remainder, item "MixConsole history read without creating it") -------------------------------
// Static evidence (Cubase 15 exe, read only): the Undo handler 0x365dd30 takes rcx = [image+0x7765200], key =
// [rcx+0xf8] (0x3227eb0), and 0x364aee0(key) looks the key up in a function-static std::map at image+0x7783e88
// (MSVC layout: [map] = head node, [map+8] = size; node: +0 left, +8 parent, +0x10 right, +0x19 isnil, +0x20 key,
// +0x28 value). On a MISS 0x364aee0 CREATES the history host and inserts it -- so a read never calls it. This walk
// reads the tree directly (every read guarded, at most kNestingDepth steps). The value is the history object; the
// Undo handler calls its vt+0x28 (slot 5), the project History's undo slot. Only when its vtable IS the project
// History class (image+0x6649e50) are slots 7/8 (top / redo entry getters, as bridge_edit::top/redo use on the
// project History) called, under SEH. Any other class is reported by vtable rva and nothing is called.
struct Top {
    bool global = false, mapConstructed = false, found = false, historyClassKnown = false, readOk = false;
    uintptr_t mixer = 0, history = 0, historyVtRva = 0, top = 0, redo = 0, topVtRva = 0, redoVtRva = 0;
    size_t mapSize = 0; int steps = 0;
    std::wstring topLabel, redoLabel; bool topLabelRead = false, redoLabelRead = false;
    const char* why = nullptr;
};
static bool entryLabelOf(uintptr_t entry, std::wstring& out) {
    out.clear();
    void* e = (void*)entry; uint32_t flags = 0; void* text = nullptr;
    if (!entry || !supportedHistoryEntry(e) || !readableNative((unsigned char*)e + 0x88, 4)) return false;
    memcpy(&flags, (unsigned char*)e + 0x88, 4);
    const size_t n = flags & 0x3fffffff; const bool wide = (flags & 0x40000000) != 0;
    if (n > 255 || !nativePointerAt(e, 0x80, &text) || (n && (!text || !readableNative(text, n * (wide ? 2 : 1))))) return false;
    for (size_t i = 0; i < n; ++i) out.push_back(wide ? (wchar_t)((const uint16_t*)text)[i] : (wchar_t)((const unsigned char*)text)[i]);
    return true;
}
static void* historySlotRaw(void* h, int index) { return slot<void* (*)(void*)>(h, index)(h); }
static bool historySlot(void* h, int index, void*& out) {
    __try { out = historySlotRaw(h, index); return true; }
    __except (bridge_edit::sehFilter(GetExceptionInformation(), "mixconsole_history_read")) { out = nullptr; return false; }
}
static Top readTop() {
    Top t;
    const uintptr_t image = (uintptr_t)GetModuleHandleW(nullptr);
    void* holder = nullptr; void* key = nullptr;
    if (!nativePointerAt((void*)(image + 0x7765200), 0, &holder)) { t.why = "mixer_global_unreadable"; return t; }
    t.global = holder != nullptr;
    if (holder && !nativePointerAt(holder, 0xf8, &key)) { t.why = "mixer_key_unreadable"; return t; }
    t.mixer = (uintptr_t)key;
    void* head = nullptr; void* sizeWord = nullptr;
    if (!nativePointerAt((void*)(image + 0x7783e88), 0, &head) || !nativePointerAt((void*)(image + 0x7783e88), 8, &sizeWord)) { t.why = "history_map_unreadable"; return t; }
    t.mapConstructed = head != nullptr;
    t.mapSize = (size_t)(uintptr_t)sizeWord;
    if (!head) { t.readOk = true; t.why = "no_MixConsole_history_created_yet_in_this_session"; return t; }
    // lower_bound(key), exactly as 0x364aee0 does, then equality
    void* node = nullptr; void* best = head;
    if (!nativePointerAt(head, 8, &node)) { t.why = "history_map_root_unreadable"; return t; }
    for (;;) {
        if (!node || !readableNative((unsigned char*)node + 0x19, 1)) { t.why = "history_map_node_unreadable"; return t; }
        if (*((unsigned char*)node + 0x19)) break;   // nil
        if (++t.steps > (int)bridge_ceiling::kNestingDepth) { t.why = "history_map_deeper_than_memory_safety_ceiling"; return t; }
        void* nodeKey = nullptr; void* next = nullptr;
        if (!nativePointerAt(node, 0x20, &nodeKey)) { t.why = "history_map_key_unreadable"; return t; }
        if ((uintptr_t)nodeKey >= (uintptr_t)key) { best = node; if (!nativePointerAt(node, 0, &next)) { t.why = "history_map_link_unreadable"; return t; } }
        else if (!nativePointerAt(node, 0x10, &next)) { t.why = "history_map_link_unreadable"; return t; }
        node = next;
    }
    void* bestKey = nullptr;
    if (best == head || !nativePointerAt(best, 0x20, &bestKey) || bestKey != key) { t.readOk = true; t.why = "no_MixConsole_history_for_this_mixer_yet"; return t; }
    void* history = nullptr; void* vt = nullptr;
    if (!nativePointerAt(best, 0x28, &history) || !history || !nativePointerAt(history, 0, &vt)) { t.why = "history_object_unreadable"; return t; }
    t.found = true; t.history = (uintptr_t)history; t.historyVtRva = (uintptr_t)vt - image;
    t.historyClassKnown = (uintptr_t)vt == image + 0x6649e50 && readableNative(vt, 15 * sizeof(void*));
    if (!t.historyClassKnown) { t.readOk = true; t.why = "history_class_is_not_the_project_History_class_entries_not_read"; return t; }
    void* top = nullptr; void* redo = nullptr;
    if (!historySlot(history, 7, top) || !historySlot(history, 8, redo)) { t.why = "host_fault_in_history_read_bridge_tainted_restart_Cubase_before_further_writes"; return t; }   // build 47 (Round 12 note): the SEH filter taints the bridge; say so
    t.top = (uintptr_t)top; t.redo = (uintptr_t)redo;
    void* tv = nullptr; void* rv = nullptr;
    if (top && nativePointerAt(top, 0, &tv)) t.topVtRva = (uintptr_t)tv - image;
    if (redo && nativePointerAt(redo, 0, &rv)) t.redoVtRva = (uintptr_t)rv - image;
    t.topLabelRead = entryLabelOf(t.top, t.topLabel);
    t.redoLabelRead = entryLabelOf(t.redo, t.redoLabel);
    t.readOk = true;
    return t;
}
static void emitWide(FILE* f, const std::wstring& s, bool have) {
    if (!have) { fputs("null", f); return; }
    fputc('"', f);
    for (wchar_t c : s) { const unsigned ch = (unsigned)c; if (ch >= 32 && ch < 127 && ch != '"' && ch != '\\') fputc((int)ch, f); else fprintf(f, "\\u%04x", ch); }
    fputc('"', f);
}
static void emitTop(FILE* f, const Top& t) {
    fprintf(f, "{\"read\":%s,\"map_constructed\":%s,\"map_size\":%zu,\"history_found\":%s,\"history\":", t.readOk ? "true" : "false",
            t.mapConstructed ? "true" : "false", t.mapSize, t.found ? "true" : "false");
    if (t.history) fprintf(f, "\"%llx\",\"history_vtable_rva\":\"%llx\"", (unsigned long long)t.history, (unsigned long long)t.historyVtRva); else fputs("null", f);
    fprintf(f, ",\"history_class_is_project_History_class\":%s,\"top_entry\":", t.historyClassKnown ? "true" : "false");
    if (t.top) fprintf(f, "\"%llx\"", (unsigned long long)t.top); else fputs("null", f);
    fputs(",\"top_entry_label\":", f); emitWide(f, t.topLabel, t.topLabelRead);
    fputs(",\"redo_entry\":", f);
    if (t.redo) fprintf(f, "\"%llx\"", (unsigned long long)t.redo); else fputs("null", f);
    fputs(",\"redo_entry_label\":", f); emitWide(f, t.redoLabel, t.redoLabelRead);
    fputs(",\"note\":", f); jsonString(f, t.why);
    fputc('}', f);
}
// inspect_mixconsole_history:expected_pid=<pid>:expected_root=<hex> -- read only; never creates the history host.
static void inspect(FILE* f, const char* arg) {
    unsigned pid = 0; unsigned long long root = 0; int used = 0;
    if (!arg || sscanf_s(arg, "expected_pid=%u:expected_root=%llx%n", &pid, &root, &used) != 2 || arg[used] || pid != GetCurrentProcessId() || !root) {
        controlError(f, "explicit_current_PID_and_root_required"); return;
    }
    BridgeUnknown* p = liveBroker ? currentProjectOwned() : nullptr;
    const bool same = p && (uintptr_t)p == root;
    if (p) p->release();
    if (!same) { controlError(f, "expected_active_root_mismatch"); return; }
    const Top t = readTop();
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"creates_history_host\":false,\"mixconsole_history\":", t.readOk ? "true" : "false");
    emitTop(f, t);
    fputs(",\"error\":", f);
    if (t.readOk) fputs("null", f); else jsonString(f, t.why);
    fputc('}', f);
}
static void step(FILE* f, const char* arg, bool redo) {
    unsigned pid = 0; unsigned long long root = 0; int used = 0;
    SlotVerify verify;
    if (!arg || sscanf_s(arg, "expected_pid=%u:expected_root=%llx%n", &pid, &root, &used) != 2 || pid != GetCurrentProcessId() || !root ||
        !parseVerify(pid, root, arg + used, verify)) {
        fputs("\"write_attempted\":false,", f); controlError(f, "explicit_current_PID_and_root_required_optional_track_id_slot_expect_cid"); return;
    }
    auto refuse = [&](const char* why) { fputs("\"ok\":false,\"write_attempted\":false,\"verified_live\":false,\"error\":", f); jsonString(f, why); fputc('}', f); };
    // R12: the MixConsole history is separate from the project History a transaction brackets; inside a transaction
    // a top-of-stack MixConsole step could undo a change of the transaction itself or of the user.
    if (bridge_edit::txr().on) { refuse("MixConsole_history_step_refused_inside_transaction_separate_history_send_it_alone"); return; }
    BridgeUnknown* p = liveBroker ? currentProjectOwned() : nullptr;
    const bool same = p && (uintptr_t)p == root;
    if (p) p->release();
    if (!same) { refuse("expected_active_root_mismatch"); return; }
    BridgeUnknown* service = nullptr;
    if (slot<Lookup>(liveBroker, 3)(liveBroker, commandServiceID, (void**)&service) != OK || !service) {
        if (service) service->release();
        refuse("command_service_unavailable"); return;
    }
    const char* command = redo ? kRedo : kUndo;
    ChannelsLease lease;
    project_track_tree::TrackRoute ownerRoute;
    p0_background_plugin_load::Snapshot slotBefore, slotAfter;
    const char* slotError = nullptr;
    if (verify.on && (!channelsLease(lease) || !p0_background_plugin_load::capture(lease.channels, verify.request, slotBefore, slotError, ownerRoute))) {
        service->release(); refuse(slotError ? slotError : "verify_slot_unreadable_no_dispatch"); return;
    }
    // R48 (build 46a): with a slot clause the step is the undo of a REPLACE in that slot, so the slot must hold the
    // replacement now -- a plug-in that is not the expected (original) class. If it already holds the expected class
    // (e.g. swapped back by hand) or is empty, the top MixConsole step is not our replace: nothing is dispatched.
    if (verify.on && !redo && (slotBefore.empty || pluginUIDEqual(slotBefore.cid, verify.expected))) {
        service->release();
        refuse(slotBefore.empty ? "slot_empty_top_MixConsole_step_is_not_this_replace_no_dispatch"
                                : "slot_already_holds_expected_class_top_MixConsole_step_is_not_this_replace_no_dispatch");
        return;
    }
    const Top topBefore = readTop();   // build 46: the MixConsole History read without creating it
    const int undoBefore = state(service, kUndo);
    const int redoBefore = undoBefore == INT_MIN ? INT_MIN : state(service, kRedo);
    if (undoBefore == INT_MIN || redoBefore == INT_MIN) { refuse("host_fault_in_command_state_query_no_dispatch_bridge_tainted"); return; }   // no release after a fault
    const int mine = redo ? redoBefore : undoBefore;
    if (mine != 0) { service->release(); refuse(redo ? "host_reports_no_MixConsole_step_to_redo" : "host_reports_no_MixConsole_step_to_undo"); return; }
    const int result = run(service, command);
    if (result == INT_MIN) {
        fputs("\"ok\":false,\"write_attempted\":true,\"verified_live\":false,\"error\":\"host_fault_in_MixConsole_history_command_state_unknown_bridge_tainted\"}", f);
        return;
    }
    const int undoAfter = state(service, kUndo);
    const int redoAfter = undoAfter == INT_MIN ? INT_MIN : state(service, kRedo);
    if (undoAfter == INT_MIN || redoAfter == INT_MIN) {
        fputs("\"ok\":false,\"write_attempted\":true,\"verified_live\":false,\"error\":\"host_fault_in_command_state_read_back_bridge_tainted\"}", f);
        return;
    }
    service->release();
    // Build 45: wait for the slot to hold the expected class (the effect arrives after the command returns).
    bool slotVerified = false, slotRead = false;
    DWORD waited = 0;
    if (verify.on && result == 0) {
        const DWORD start = GetTickCount();
        for (;;) {
            p0_background_plugin_load::Snapshot now;
            const char* e = nullptr;
            if (p0_background_plugin_load::capture(lease.channels, verify.request, now, e, ownerRoute)) {
                const bool match = !now.empty && pluginUIDEqual(now.cid, verify.expected);
                slotRead = true; slotAfter = std::move(now);
                if (match) { slotVerified = true; break; }
            }
            waited = GetTickCount() - start;
            if (ownerRoute.faulted || waited >= kVerifyBudgetMs || bridge_edit::fault().any) break;
            editPumpFor(50);
        }
        waited = GetTickCount() - start;
    }
    const Top topAfter = readTop();
    BridgeUnknown* q = currentProjectOwned();
    const bool sameAfter = q && (uintptr_t)q == root;
    if (q) q->release();
    const bool accepted = result == 0;
    const bool changed = observedChange(redo, undoBefore, redoBefore, undoAfter, redoAfter);
    const bool verified = accepted && sameAfter && (verify.on ? slotVerified : changed);
    fprintf(f, "\"ok\":%s,\"write_attempted\":true,\"command\":", verified ? "true" : "false");
    jsonString(f, command);
    fprintf(f, ",\"category\":\"MixConsole History\",\"dispatch_result\":%d,\"accepted\":%s,\"same_project\":%s,"
               "\"step_label\":null,\"step_label_unknown_reason\":\"the MixConsole history entry label has no pinned read route in this build\","
               "\"undoes_top_MixConsole_step_whoever_made_it\":true,"
               "\"warning\":\"this %s whatever step is on top of the MixConsole history, including a step the user made by hand\","
               "\"undo_enabled_before\":%s,\"redo_enabled_before\":%s,\"undo_enabled_after\":%s,\"redo_enabled_after\":%s,"
               "\"observed_command_state_change\":%s,\"effect_unverified\":%s,"
               "\"history\":\"MixConsole (separate from the project History)\",\"verify_restored_state_with\":\"inspect_plugins / inspect_plugin_parameter_values\","
               "\"verified_live\":false,\"error\":",
            result, accepted ? "true" : "false", sameAfter ? "true" : "false", redo ? "redoes" : "undoes",
            enabledJson(undoBefore), enabledJson(redoBefore), enabledJson(undoAfter), enabledJson(redoAfter),
            changed ? "true" : "false", accepted && sameAfter && !verified ? "true" : "false");
    jsonString(f, verified ? nullptr : !accepted ? "host_refused_MixConsole_history_command" : !sameAfter ? "active_project_changed"
                             : verify.on ? "slot_did_not_hold_expected_plugin_class_within_2s"
                             : "effect_unverified_no_observable_command_state_change");
    // R48 remainder (build 46): the MixConsole History is read without creating it (readTop). The step the host undid
    // is the entry that was on top before and is the redo entry after (for a redo: the redo entry before is the top
    // after). When the History class is not the known one, or nothing could be read, the 46a "unknown" answer stays.
    const bool topChecked = topBefore.readOk && topAfter.readOk && topBefore.found && topAfter.found && topBefore.historyClassKnown && topAfter.historyClassKnown;
    const uintptr_t steppedEntry = !topChecked ? 0 : redo ? topBefore.redo : topBefore.top;
    const bool steppedMatches = topChecked && steppedEntry && (redo ? topAfter.top == steppedEntry : topAfter.redo == steppedEntry);
    fprintf(f, ",\"top_entry_checked\":%s,\"mixconsole_history_before\":", topChecked ? "true" : "false");
    emitTop(f, topBefore);
    fputs(",\"mixconsole_history_after\":", f);
    emitTop(f, topAfter);
    fputs(",\"stepped_entry_label\":", f);
    if (steppedMatches) emitWide(f, redo ? topBefore.redoLabel : topBefore.topLabel, redo ? topBefore.redoLabelRead : topBefore.topLabelRead); else fputs("null", f);
    fprintf(f, ",\"stepped_entry_identified\":%s", steppedMatches ? "true" : "false");
    if (!topChecked)
        fputs(",\"top_entry_check_note\":\"the MixConsole History could not be read in the known class (see mixconsole_history_before.note); the slot pre-check is the only identity check\"", f);
    if (verify.on && accepted && !verified) {
        fprintf(f, ",\"other_step_undone\":%s,\"redo_route\":\"%s_mixconsole_step:expected_pid=%u:expected_root=%llx\",\"redo_route_note\":\"Cubase MixConsole History > Redo (the same command) puts back whatever step this undid; check the MixConsole History window first\"",
                steppedMatches ? "\"see_stepped_entry_label\"" : "\"unknown\"", redo ? "undo" : "redo", pid, root);
    }
    if (verify.on) {
        fprintf(f, ",\"slot_verify\":{\"requested\":true,\"verified\":%s,\"read\":%s,\"waited_ms\":%lu,\"budget_ms\":%lu,\"before\":",
                slotVerified ? "true" : "false", slotRead ? "true" : "false", (unsigned long)waited, (unsigned long)kVerifyBudgetMs);
        p0_background_plugin_load::stateJson(f, &slotBefore);
        fputs(",\"after\":", f);
        p0_background_plugin_load::stateJson(f, slotRead ? &slotAfter : nullptr);
        fprintf(f, ",\"instance_changed\":%s,\"parameter_state_restored\":null,\"parameter_state_note\":\"not read: whether the restored plug-in carries its previous parameter values is a live check\"}",
                slotRead ? (slotAfter.instance.get() != slotBefore.instance.get() ? "true" : "false") : "null");
    }
    fputc('}', f);
}
}  // namespace mixconsole_history
