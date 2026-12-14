#pragma once
// Deploy 37 (H3). Retire ONE pending-receipt kind exactly as a bridge stop does (the same clear / cleanup("bridge_stop")
// each family already uses in clearProjectEditReceipts). Used only at the end of a bracketed transaction, only for
// receipts its items created (never for one pending before it): the transaction's single history entry -- or its
// rollback -- replaces them, and they point at shadow entries that no retain_/undo_ op can ever match.
// A kind with no entry here is reported as not retirable (receipts_not_retirable) and keeps blocking, as before.
// Deploy 38 (N1): only kinds whose effect lives in the PROJECT HISTORY are listed. Track selection and editor event
// selection are NOT (no rollback undoes a selection; the receipt is their only restore path), so they stay pending.
// The transaction calls the retirer only for kinds it proved covered (committed one entry / completed rollback).
namespace audio_musical { static void clipTempoRetire(); }   // R36 (build 45)
namespace bridge_receipt_retire {

struct Kind { const char* name; void (*retire)(); };
static const Kind kinds[] = {
    {"midi_parts_delete_owned_or_unknown", [] { midiPartDeleteCleanup("bridge_stop"); }},
    {"midi_part_create_owned_or_unknown", [] { midiPartCreateCleanup("bridge_stop"); }},
    {"track_remove_owned_or_unknown", [] { trackRemoveCleanup("bridge_stop"); }},
    {"track_folder_owned_or_unknown", [] { trackFolderCleanup("bridge_stop"); }},
    {"midi_family_order_compensation_owned_or_unknown", [] { family_order_comp::clear(); }},
    // plain-value receipts (no retained references): cleared exactly as their own retain path does (receipt=Receipt{})
    {"midi_family_fields_owned_or_unknown", [] { midi_family_fields_edit::receipt = midi_family_fields_edit::Receipt{}; }},
    {"midi_family_values_batch_owned_or_unknown", [] { midi_family_batch::receipt = midi_family_batch::Receipt{}; }},
    {"Piano_Inspector_Transpose_owned_or_unknown", [] { pianoInspectorTransposeCleanup("bridge_stop"); }},
    {"Piano_Inspector_Length_owned_or_unknown", [] { pianoInspectorLengthCleanup("bridge_stop"); }},
    {"Piano_time_applied_redo_or_unknown", [] { pianoTimeCleanup("bridge_stop"); }},
    {"Part_Stretch_batch_applied_redo_or_unknown", [] { partStretchBatchCleanup("bridge_stop"); }},
    {"Part_Stretch_content_applied_redo_or_unknown", [] { partStretchContentCleanup("bridge_stop"); }},
    {"Part_Glue_applied_redo_or_unknown", [] { partGlueCleanup("bridge_stop"); }},
    {"Part_Split_applied_redo_or_unknown", [] { partSplitCleanup("bridge_stop"); }},
    {"quantize_content_including_unknown", [] { quantizeContentCleanup("bridge_stop"); }},
    {"root_track_name_including_unknown", [] { tnOnProjectEditCleanup("bridge_stop"); }},
    {"track_rename_by_ref_including_unknown", [] { p0_track_rename::cleanup("bridge_stop"); }},
    {"project_track_color_including_unknown", [] { p0_track_color::cleanup("bridge_stop"); }},
    {"existing_automation_points_including_undone_or_unowned", [] { clearAutomationPointReceipt(); }},
    {"channel_automation_lane_creation", [] { p0_channel_automation_create::cleanup(); }},
    {"midi_note_time", [] { clearMidiNoteTimeReceipt(); }},
    {"midi_event_values", [] { clearMidiEventValueReceipt(); }},
    {"midi_controller", [] { clearMidiControllerReceipt(); }},
    {"midi_event_channel", [] { clearMidiEventChannelReceipt(); }},
    {"midi_note_release", [] { clearMidiNoteReleaseReceipt(); }},
    {"midi_note_batch", [] { clearMidiNoteBatchReceipt(); }},
    {"native_planned_note_batch", [] { clearNativePlannedNoteBatchReceipt(); }},
    {"midi_part_events", [] { midi_part_events::clear(); }},   // build 51
    {"midi_family_word", [] { clearMidiFamilyWordReceipt(); }},
    {"cc_envelope", [] { clearCcEnvelopeReceipt(); }},
    {"Audio_event_geometry_applied_redo_or_unowned", [] { audio_event_geometry::cleanup("bridge_stop"); }},
    {"part_geometry_applied_redo_or_unowned", [] { part_geometry::cleanup("bridge_stop"); }},
    {"part_start", [] { clearPartStartReceipt(); }},
    {"part_length_applied_or_redo", [] { clearPartLengthReceipt(); }},
    {"normal_left_applied_redo_or_unowned", [] { clearNormalLeftReceipt(); }},
    {"existing_part_delete_including_partial", [] { clearExistingDeleteReceipt(); }},
    {"time_signature_edit_including_unknown", [] { p0_time_signature::cleanup("bridge_stop"); }},
    {"existing_part_insert_including_unowned", [] { clearExistingPartInsertReceipt(); }},
    {"tempo_curve", [] { clearTempoCurveReceipt(); }},
    {"headless_wav_import_owned_or_unknown", [] { p0_headless_wav_import::cleanup(); }},
    // Build 41 (live d38 A/B): every family with a retirable receipt. Markers and track moves were missing from the
    // inventory. R66 (build 48): the strip / insert receipts below are classed "none" by undoAfterRetain (their receipt
    // is the only undo; whether the MixConsole History also holds them is NOT confirmed), so retain=1 keeps them.
    {"marker_edit", [] { p0_marker_edit::cleanup(); }},
    {"project_track_move", [] { p0_track_move::cleanup(); }},
    {"strip_standard_parameter", [] { clearStripStandardReceipt(); }},
    {"strip_eq_alias", [] { clearStripEqAliasReceipt(); }},
    {"strip_empty_module_load", [] { clearStripEmptyLoadReceipt(); }},
    {"strip_nonempty_module_state", [] { clearStripNonemptyStateReceipt(); }},
    {"strip_same_instance_processing_state", [] { clearStripSameState(); }},
    {"insert_slot_bypass", [] { p0_insert_slots::cleanup(); }},
    {"insert_slot_power", [] { p0_insert_power::cleanup(); }},
    {"insert_slot_move", [] { p0_insert_move::cleanup(); }},
    // R36 (build 45): the clip original-tempo receipts (outside History; rollback runs their printed undo_operation)
    {"audio_clip_original_tempo", [] { audio_musical::clipTempoRetire(); }},
};

static bool retire(const char* name) {
    if (!name) return false;
    for (const auto& k : kinds)
        if (!strcmp(k.name, name)) { k.retire(); return true; }   // R28 (build 44): parked receipts are not touched
    return false;
}
static const bool hooked = (bridge_edit::retireHook() = &retire, true);

// R56 (build 47): which retirable kinds leave a Cubase undo route once their receipt is gone. The receipt is the ONLY
// undo for these (their change is not a project History entry): the clip original tempo (R44: no entry), every strip
// receipt (tool_compensating_restore, native undo not verified), insert bypass / power / move (their undo is the bridge's
// own wire). Plug-in / instrument load receipts have no retirer at all, so they are never retired by retain=1.
// Every other kind in `kinds` is a project History edit (Edit > Undo).
static const char* undoAfterRetain(const char* name) {
    if (!name) return nullptr;
    static const char* const receiptOnly[] = {
        "audio_clip_original_tempo", "strip_standard_parameter", "strip_eq_alias", "strip_empty_module_load",
        "strip_nonempty_module_state", "strip_same_instance_processing_state", "insert_slot_bypass", "insert_slot_power",
        "insert_slot_move",
        "channel_automation_lane_creation"};   // build 51 (live build 49): lane creation makes NO History entry; the receipt is its only undo
    for (const char* k : receiptOnly) if (!strcmp(k, name)) return "none";
    // R66 (build 48): History-backed by design but NOT confirmed live (no executor check yet): retirable, labelled.
    static const char* const unconfirmed[] = {"headless_wav_import_owned_or_unknown"};
    for (const char* k : unconfirmed) if (!strcmp(k, name)) return "cubase_edit_undo_unconfirmed";
    for (const auto& k : kinds) if (!strcmp(k.name, name)) return "cubase_edit_undo";
    return nullptr;
}
static const bool undoAfterHooked = (bridge_edit::undoAfterRetainHook() = &undoAfterRetain, true);

// R20 (build 43): the outside-History families whose receipt is ONE owned object (std::unique_ptr slot) can lend it to
// the running transaction (bridge_edit::stashHook). Moving the pointer moves every native reference it holds; nothing
// is released or re-acquired. The strip receipt structs are not movable this way and keep their direct gate.
template <class Slot>
static bool moveSlot(Slot& slot, void** handle, int action) {
    using R = typename Slot::element_type;
    if (action == 0) { if (!slot || slot->inFlight) return false; *handle = slot.release(); return true; }
    if (action == 1) { if (slot || !*handle) return false; slot.reset(static_cast<R*>(*handle)); *handle = nullptr; return true; }
    delete static_cast<R*>(*handle); *handle = nullptr; return true;
}
static bool stash(const char* kind, void** handle, int action) {
    if (!kind || !handle) return false;
    if (!strcmp(kind, "insert_slot_bypass")) return moveSlot(p0_insert_slots::owned(), handle, action);
    if (!strcmp(kind, "insert_slot_power")) return moveSlot(p0_insert_power::owned(), handle, action);
    if (!strcmp(kind, "insert_slot_move")) return moveSlot(p0_insert_move::owned(), handle, action);
    return false;
}
static const bool stashHooked = (bridge_edit::stashHook() = &stash, true);

}  // namespace bridge_receipt_retire
