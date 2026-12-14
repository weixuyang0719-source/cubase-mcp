namespace p0_insert_slots {static void cleanup();}
namespace p0_insert_power {static void cleanup();}
namespace p0_insert_move {static void cleanup();}
namespace p0_headless_wav_import {static void cleanup();}
namespace p0_insert_preset {static void clear();}
namespace p0_background_plugin_load {static void clear();}
namespace p0_channel_automation_create {static void cleanup();}
namespace p0_marker_edit {static void cleanup();}
namespace p0_track_move {static void cleanup();}
namespace audio_musical {static void clipTempoCleanup();}
#define PROJECT_EDIT_RECEIPTS_CLEAR_VALUE() do{audio_musical::clipTempoCleanup();pianoSelectionActionsCleanup(reason);pianoInspectorTransposeCleanup(reason);pianoInspectorLengthCleanup(reason);pianoTimeCleanup(reason);partStretchBatchCleanup(reason);partStretchContentCleanup(reason);partGlueCleanup(reason);trackRemoveCleanup(reason);trackFolderCleanup(reason);midiPartCreateCleanup(reason);midiPartDeleteCleanup(reason);trackSelectionCleanup(reason);partSplitCleanup(reason);quantizeContentCleanup(reason);tnOnProjectEditCleanup(reason);p0_track_rename::cleanup(reason);p0_track_color::cleanup(reason);part_geometry::cleanup(reason);audio_event_geometry::cleanup(reason);automationPointReceiptOnBridgeShutdown();p0_channel_automation_create::cleanup();clearMidiEventValueReceipt();clearMidiControllerReceipt();clearMidiEventChannelReceipt();clearMidiNoteReleaseReceipt();clearMidiNoteBatchReceipt();clearPartStartReceipt();clearFormalEditorSelectionReceipt();normalLeftReceiptOnBridgeShutdown();clearPartLengthReceipt();clearExistingPartInsertReceipt();clearExistingDeleteReceipt();clearCcEnvelopeReceipt();clearMidiFamilyWordReceipt();clearStripParameterGroupPlan();clearStripSameState();clearStripStandardReceipt();clearStripEqAliasReceipt();clearStripEmptyLoadReceipt();clearStripNonemptyStateReceipt();p0_background_plugin_load::clear();p0_insert_preset::clear();p0_insert_slots::cleanup();p0_insert_power::cleanup();p0_insert_move::cleanup();if(reason&&!strcmp(reason,"bridge_stop"))p0_headless_wav_import::cleanup();clearTempoCurveReceipt();clearNativePlannedNoteBatchReceipt();p0_time_signature::cleanup(reason);p0_marker_edit::cleanup();p0_track_move::cleanup();}while(0)

// Include after midi_note_time_edit.inc and optionally typed event-value editing,

// before host_menu.inc. Calls MUST run on the host UI thread. No undo/project edit.

// To enable typed cleanup define PROJECT_EDIT_RECEIPTS_CLEAR_VALUE() as

// clearMidiEventValueReceipt() before this include; otherwise only timing clears.

static void clearProjectEditReceipts(const char* reason){

    (void)reason;

    clearMidiNoteTimeReceipt();

#ifdef PROJECT_EDIT_RECEIPTS_CLEAR_VALUE

    PROJECT_EDIT_RECEIPTS_CLEAR_VALUE();

#endif

}

#define PROJECT_EDIT_RECEIPTS_MENU_CLEANUP(reason) clearProjectEditReceipts(reason)

