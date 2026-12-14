#pragma once
// Build 55 (Round 22 HIGH, items 1-2): receipts whose project is CLOSED are resolved automatically ("undo scope ended
// with the project"): their state is cleared under a BridgeHostAbandonScope (no host reference of the dead project is
// released -- bridge-host-ref-gate.hpp) and each is reported ONCE in the reply of the request that resolved it. A
// receipt is "closed" when the fresh open-project registry is readable and stable and the receipt's captured owner is in
// no open project (the binder's *_owner_not_in_fresh_open_registry answers). Receipts whose owner was never captured
// (owner unknown / weak) are not guessed: they stay and are reported as unresolvable.
// Included LAST (every receipt holder is visible); called from preserveInactiveNativeReceipts before its decision.
#include <string>
#include <vector>

namespace bridge_receipt_abandon {
struct Resolved { std::string kind; unsigned long long receipt = 0; std::string why; };

// Clears ONE pending receipt of `kind` (receipt id where the kind has several). Caller holds the abandon scope.
static bool clearKind(const char* kind, unsigned long long id) {
    auto is = [&](const char* k) { return kind && !strcmp(kind, k); };
    if (is("ordinary_plugin_clear_unknown")) { releasePluginOrdinaryClearPending(); return true; }
    if (is("scoped_suppress_editor_load")) { p0_background_plugin_load::clear(); return true; }
    if (is("insert_slot_bypass")) { p0_insert_slots::cleanup(); return true; }
    if (is("insert_slot_power")) { p0_insert_power::cleanup(); return true; }
    if (is("insert_slot_move")) { p0_insert_move::cleanup(); return true; }
    if (is("insert_or_strip_preset_state")) { p0_insert_preset::clear(); return true; }
    if (is("headless_wav_import_owned_or_unknown")) { p0_headless_wav_import::cleanup(); return true; }
    if (is(p0_rip_headless::receiptKind)) { p0_rip_headless::receipt = {}; return true; }
    if (is("ordinary_instrument_clear_unknown")) { p0ReleaseInstrumentClearPending(); return true; }
    if (is("Instrument_preset_state_owned_or_unknown")) { instrument_preset_state_native::clear(); return true; }
    if (is("midi_parts_delete_owned_or_unknown")) { midiPartDeleteCleanup("bridge_stop"); return true; }
    if (is("midi_part_create_owned_or_unknown")) { midiPartCreateCleanup("bridge_stop"); return true; }
    if (is("project_track_selection_owned_or_unknown")) { trackSelectionCleanup("bridge_stop"); return true; }
    if (is("track_remove_owned_or_unknown")) { trackRemoveCleanup("bridge_stop"); return true; }
    if (is("track_folder_owned_or_unknown")) { trackFolderCleanup("bridge_stop"); return true; }
    if (is("midi_family_order_compensation_owned_or_unknown")) { family_order_comp::clear(); return true; }
    if (is("Piano_Inspector_Transpose_owned_or_unknown")) { pianoInspectorTransposeCleanup("bridge_stop"); return true; }
    if (is("Piano_Inspector_Length_owned_or_unknown")) { pianoInspectorLengthCleanup("bridge_stop"); return true; }
    if (is("Piano_time_applied_redo_or_unknown")) { pianoTimeCleanup("bridge_stop"); return true; }
    if (is("Part_Stretch_batch_applied_redo_or_unknown")) { partStretchBatchCleanup("bridge_stop"); return true; }
    if (is("Part_Stretch_content_applied_redo_or_unknown")) { partStretchContentCleanup("bridge_stop"); return true; }
    if (is("Part_Glue_applied_redo_or_unknown")) { partGlueCleanup("bridge_stop"); return true; }
    if (is("Part_Split_applied_redo_or_unknown")) { partSplitCleanup("bridge_stop"); return true; }
    if (is("quantize_content_including_unknown")) { quantizeContentCleanup("bridge_stop"); return true; }
    if (is("root_track_name_including_unknown")) { tnOnProjectEditCleanup("bridge_stop"); return true; }
    if (is("track_rename_by_ref_including_unknown")) { p0_track_rename::cleanup("bridge_stop"); return true; }
    if (is("project_track_color_including_unknown")) { p0_track_color::cleanup("bridge_stop"); return true; }
    if (is("existing_automation_points_including_undone_or_unowned")) { automationPointReceiptOnBridgeShutdown(); return true; }
    if (is("channel_automation_lane_creation")) { p0_channel_automation_create::cleanup(); return true; }
    if (is("formal_editor_event_selection")) { clearFormalEditorSelectionReceipt(); return true; }
    if (is("midi_note_time")) { clearMidiNoteTimeReceipt(); return true; }
    if (is("midi_part_events")) { midi_part_events::clear(); return true; }
    if (is("midi_event_values")) { clearMidiEventValueReceipt(); return true; }
    if (is("midi_controller")) { clearMidiControllerReceipt(); return true; }
    if (is("midi_event_channel")) { clearMidiEventChannelReceipt(); return true; }
    if (is("midi_note_release")) { clearMidiNoteReleaseReceipt(); return true; }
    if (is("midi_note_batch")) { clearMidiNoteBatchReceipt(); return true; }
    if (is("native_planned_note_batch")) { clearNativePlannedNoteBatchReceipt(); return true; }
    if (is("midi_family_word")) { clearMidiFamilyWordReceipt(); return true; }
    if (is("cc_envelope")) { clearCcEnvelopeReceipt(); return true; }
    if (is("Audio_event_geometry_applied_redo_or_unowned")) { audio_event_geometry::cleanup("bridge_stop"); return true; }
    if (is("part_geometry_applied_redo_or_unowned")) { part_geometry::cleanup("bridge_stop"); return true; }
    if (is("part_start")) { clearPartStartReceipt(); return true; }
    if (is("part_length_applied_or_redo")) { clearPartLengthReceipt(); return true; }
    if (is("normal_left_applied_redo_or_unowned")) { normalLeftReceiptOnBridgeShutdown(); return true; }
    if (is("existing_part_delete_including_partial")) { clearExistingDeleteReceipt(); return true; }
    if (is("marker_edit")) { p0_marker_edit::cleanup(); return true; }
    if (is("project_track_move")) { p0_track_move::cleanup(); return true; }
    if (is("time_signature_edit_including_unknown")) { p0_time_signature::cleanup("bridge_stop"); return true; }
    if (is("existing_part_insert_including_unowned")) { clearExistingPartInsertReceipt(); return true; }
    if (is("tempo_curve")) { clearTempoCurveReceipt(); return true; }
    if (is("strip_same_instance_processing_state")) { clearStripSameState(); return true; }
    if (is("strip_standard_parameter")) { clearStripStandardReceipt(); return true; }
    if (is("strip_eq_alias")) { clearStripEqAliasReceipt(); return true; }
    if (is("strip_empty_module_load")) { clearStripEmptyLoadReceipt(); return true; }
    if (is("strip_nonempty_module_state")) { clearStripNonemptyStateReceipt(); return true; }
    if (is("midi_family_fields_owned_or_unknown")) { midi_family_fields_edit::receipt = midi_family_fields_edit::Receipt{}; return true; }
    if (is("midi_family_values_batch_owned_or_unknown")) { midi_family_batch::receipt = midi_family_batch::Receipt{}; return true; }
    if (is("audio_clip_original_tempo")) {
        auto& v = audio_musical::clipTempoReceipts();
        for (size_t i = 0; i < v.size(); ++i) if (v[i].number == id) { v.erase(v.begin() + long(i)); return true; }
        return false;
    }
    if (is("plugin_insert_retained_receipt")) { for (auto& r : pluginReceipts) if (r.number == id) { releasePluginReceipt(r); return true; } return false; }
    if (is("instrument_load_retained_receipt")) { for (auto& r : instrumentLoadReceipts) if (r.live && r.number == id) { instrumentLoadReleaseReceipt(r); return true; } return false; }
    if (is("Instrument_parameter_deferred_readback_pending")) { instrument_parameter_edit::deferredReceipt = instrument_parameter_edit::DeferredReceipt{}; return true; }
    if (is("Note_expression_values_unknown")) { note_expression_values::current.reset(); return true; }
    if (is("note_expression_Pan_fixture_unknown")) { note_expression_pan_fixture::current.reset(); return true; }
    if (is("channel_volume_compensating_restore")) { latestChange.valid = false; return true; }
    return false;   // not a project-scoped receipt this resolver knows (native_command_dispatch_in_flight: a request in flight)
}
static bool ownerClosed(const char* error) {
    return error && (!strcmp(error, "retained_receipt_owner_not_in_fresh_open_registry") ||
                     !strcmp(error, "canonical_receipt_owner_not_in_fresh_open_registry") ||
                     !strcmp(error, "raw_receipt_owner_not_in_fresh_open_registry"));
}
static bool (*&pendingHook())(const char*, unsigned long long) { static bool (*h)(const char*, unsigned long long) = nullptr; return h; }
static bool stillPending(const char* kind, unsigned long long id) {
    if (pendingHook()) return pendingHook()(kind, id);
    const auto now = collectReceiptOwnerSpecs();
    for (unsigned i = 0; i < now.count && i < 64; ++i) if (now.rows[i].kind && !strcmp(now.rows[i].kind, kind) && now.rows[i].receiptId == id) return true;
    return now.overflow;
}
// Test seam: an offline test supplies the binding report (the bridge reads the live open-project registry).
static bool (*&reportHook())(ReceiptOwnerReport&, bool&) { static bool (*h)(ReceiptOwnerReport&, bool&) = nullptr; return h; }

// Resolves every receipt whose project is closed. Returns what it resolved (and appends it to `out`).
static std::vector<Resolved> resolveClosed() {
    std::vector<Resolved> done;
    ReceiptOwnerReport report; bool registryOk = false;
    if (reportHook()) { if (!reportHook()(report, registryOk)) return done; }
    else {
        NativeProjectActivationRuntime runtime; project_activation_candidate::Snapshot registry;
        collectBoundReceiptOwners(runtime, report, registry);
        registryOk = registry.available && registry.count >= 0;
    }
    if (!registryOk || !report.captureStable || report.overflow) return done;
    for (unsigned i = 0; i < report.count && i < 64; ++i) {
        const auto& row = report.rows[i];
        if (row.resolvedRoot || !ownerClosed(row.error) || !row.spec.kind) continue;
        if (!stillPending(row.spec.kind, row.spec.receiptId)) continue;   // already gone (resolved earlier): reported once only
        bool cleared = false;
        { BridgeHostAbandonScope abandon("receipt_project_closed"); cleared = clearKind(row.spec.kind, row.spec.receiptId); }
        if (!cleared || stillPending(row.spec.kind, row.spec.receiptId)) continue;   // never reported as resolved unless gone
        done.push_back({row.spec.kind, row.spec.receiptId, row.error});
    }
    return done;
}
static void emit(FILE* f, const std::vector<Resolved>& done) {
    if (done.empty()) return;
    fputs("\"receipts_resolved_project_closed\":[", f);
    for (size_t i = 0; i < done.size(); ++i) {
        if (i) fputc(',', f);
        fputs("{\"kind\":", f); jsonString(f, done[i].kind.c_str());
        fprintf(f, ",\"receipt\":%llu,\"resolution\":\"undo_scope_ended_with_the_project\",\"owner_check\":", done[i].receipt);
        jsonString(f, done[i].why.c_str());
        fputs(",\"host_references\":\"abandoned_not_released\"}", f);
    }
    fputs("],", f);
}
}  // namespace bridge_receipt_abandon

// Ledger path (bridge-receipt-ledger.hpp sweep, before each request): a receipt whose recorded project root is no longer
// open. Abandon scope; reported once in that request's reply (bridgeAppendClosedProjectReport, after the op's reply).
static std::vector<bridge_receipt_abandon::Resolved>& bridgeClosedProjectReport() { static auto* v = new std::vector<bridge_receipt_abandon::Resolved>(); return *v; }
static bool bridgeClosedProjectRetire(const char* kind, unsigned long long id) {
    bool ok = false;
    { BridgeHostAbandonScope abandon("receipt_project_closed_ledger"); ok = bridge_receipt_abandon::clearKind(kind, id); }
    if (ok) { try { bridgeClosedProjectReport().push_back({kind ? kind : "", id, "ledger_root_not_in_open_project_list"}); } catch (...) {} }
    return ok;
}
static void bridgeAppendClosedProjectReport(FILE* f) {
    auto& v = bridgeClosedProjectReport(); if (v.empty() || !f) return;
    std::string m = ",\"receipts_resolved_project_closed_before_request\":[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) m += ',';
        m += "{\"kind\":\""; for (char c : v[i].kind) if (c != '"' && c != '\\') m += c;
        m += "\",\"receipt\":" + std::to_string(v[i].receipt) + ",\"resolution\":\"undo_scope_ended_with_the_project\",\"host_references\":\"abandoned_not_released\"}";
    }
    m += "]"; v.clear();
    bridge_transaction::appendReplyMembers(f, m.c_str());
}
// Forward-declared in receipt-owner-recovery-operation.inc: resolve closed-project receipts and report them (as a
// leading member of the reply object, which the caller has opened).
static bool bridgeResolveClosedProjectReceipts(FILE* f) {
    try { const auto done = bridge_receipt_abandon::resolveClosed(); bridge_receipt_abandon::emit(f, done); return !done.empty(); } catch (...) { return false; }
}
