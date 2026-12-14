#pragma once
namespace p0_channel_automation_create {static uint64_t pendingSerial();static BridgeUnknown* ownerIdentity();}
namespace p0_background_plugin_load {static unsigned long long pendingSerial();static BridgeUnknown* ownerCanonical();}
namespace p0_insert_preset {static unsigned long long pendingSerial();static BridgeUnknown* ownerCanonical();}
namespace p0_insert_slots {static unsigned long long pendingSerial();static BridgeUnknown* ownerIdentity();}
namespace p0_insert_power {static unsigned long long pendingSerial();static BridgeUnknown* ownerIdentity();}
namespace midi_part_events {static bool pending();static void clear();}   // build 51 (midi-part-mixed-edit.inc)
namespace p0_insert_move {static unsigned long long pendingSerial();static BridgeUnknown* ownerIdentity();}
namespace p0_headless_wav_import {static unsigned long long pendingSerial();static BridgeUnknown* ownerIdentity();}
namespace p0_rip_headless {
static constexpr char receiptKind[] = "render_in_place_pending";
static unsigned long long pendingSerial();
static BridgeUnknown* ownerIdentity();
}
namespace instrument_preset_state_native {static bool pending();static uint64_t pendingSerial();static BridgeUnknown*ownerCanonical();static void clear();}
namespace instrument_parameter_edit {static bool deferredPending();static unsigned long long deferredSerial();}
namespace p0_marker_edit {static unsigned long long pendingSerial();}
namespace p0_track_move {static unsigned long long pendingSerial();}
namespace audio_musical {static size_t clipTempoPendingCount();static unsigned long long clipTempoPendingSerial(size_t);}   // R36 (build 45)
// Inventory must stay synchronized with production receipt additions. No clear
// function is called here, even when a receipt belongs to another open project.
static NativeActivationPending collectNativeActivationPendingRaw(){NativeActivationPending p;
 p.add(pluginOrdinaryClearPending.request!=0,"ordinary_plugin_clear_unknown",pluginOrdinaryClearPending.request);
 p.add(p0_background_plugin_load::pendingSerial()!=0,"scoped_suppress_editor_load",p0_background_plugin_load::pendingSerial());
 p.add(p0_insert_slots::pendingSerial()!=0,"insert_slot_bypass",p0_insert_slots::pendingSerial());
 p.add(p0_insert_power::pendingSerial()!=0,"insert_slot_power",p0_insert_power::pendingSerial());
 p.add(p0_insert_move::pendingSerial()!=0,"insert_slot_move",p0_insert_move::pendingSerial());
 p.add(p0_headless_wav_import::pendingSerial()!=0,"headless_wav_import_owned_or_unknown",p0_headless_wav_import::pendingSerial());
 const auto renderSerial=p0_rip_headless::pendingSerial();
 p.add(renderSerial!=0,p0_rip_headless::receiptKind,renderSerial);
 p.add(p0InstrumentClearPendingSerial()!=0,"ordinary_instrument_clear_unknown",p0InstrumentClearPendingSerial());
 p.add(instrument_preset_state_native::pending(),"Instrument_preset_state_owned_or_unknown",instrument_preset_state_native::pendingSerial());
 p.add(instrument_parameter_edit::deferredPending(),"Instrument_parameter_deferred_readback_pending",instrument_parameter_edit::deferredSerial());
 p.add(p0_insert_preset::pendingSerial()!=0,"insert_or_strip_preset_state",p0_insert_preset::pendingSerial());
 p.add(note_expression_values::pendingUnknown(),"Note_expression_values_unknown");
 p.add(note_expression_pan_fixture::pendingUnknown(),"note_expression_Pan_fixture_unknown");
 p.add(midiPartDeletePending(),"midi_parts_delete_owned_or_unknown",midiPartDeleteSerial());
 p.add(midiPartCreatePending(),"midi_part_create_owned_or_unknown",midiPartCreateSerial());
 p.add(trackSelectionPending(),"project_track_selection_owned_or_unknown",trackSelectionSerial());
 p.add(trackRemovePending(),"track_remove_owned_or_unknown",trackRemoveSerial());
 p.add(trackFolderPending(),"track_folder_owned_or_unknown",trackFolderSerial());
 p.add(midi_family_fields_edit::pendingOriginal(),"midi_family_fields_owned_or_unknown",midi_family_fields_edit::pendingSerial());
 p.add(family_order_comp::pending(),"midi_family_order_compensation_owned_or_unknown",family_order_comp::pendingSerial());
 p.add(midi_family_batch::pending(),"midi_family_values_batch_owned_or_unknown",midi_family_batch::receipt.serial);
 p.add(pianoInspectorTransposePending(),"Piano_Inspector_Transpose_owned_or_unknown");
 p.add(pianoInspectorLengthPending(),"Piano_Inspector_Length_owned_or_unknown");
 p.add(pianoTimePending(),"Piano_time_applied_redo_or_unknown");
 p.add(partStretchBatchPending(),"Part_Stretch_batch_applied_redo_or_unknown");
 p.add(partStretchContentPending(),"Part_Stretch_content_applied_redo_or_unknown");
 p.add(partGluePending(),"Part_Glue_applied_redo_or_unknown");
 p.add(partSplitPending(),"Part_Split_applied_redo_or_unknown");
 p.add(quantizeContentPending(),"quantize_content_including_unknown");
 p.add(tnReceipt.valid||tnUnownedSubmission,"root_track_name_including_unknown",tnReceipt.serial);
 p.add(p0TrackRenamePending(),"track_rename_by_ref_including_unknown",p0_track_rename::receipt.request);
 p.add(p0_track_color::receipt.pending,"project_track_color_including_unknown",p0_track_color::receipt.request);
 p.add(automationPointReceiptPendingV11(),"existing_automation_points_including_undone_or_unowned",apxReceipt.serial);
 p.add(p0_channel_automation_create::pendingSerial()!=0,"channel_automation_lane_creation",p0_channel_automation_create::pendingSerial());
 p.add(formalEditorSelectionReceipt!=nullptr,"formal_editor_event_selection");
 p.add(midiNoteTimeReceipt.valid,"midi_note_time");p.add(midi_part_events::pending(),"midi_part_events");/*build 51*/p.add(midiEventValueReceipt.valid,"midi_event_values");p.add(midiControllerReceipt.valid,"midi_controller");p.add(midiChannelReceipt.valid,"midi_event_channel");p.add(midiNoteReleaseReceipt.valid,"midi_note_release");p.add(midiNoteBatchReceipt.valid,"midi_note_batch");p.add(nativePlannedNoteBatchReceipt.valid,"native_planned_note_batch");p.add(midiFamilyWordReceipt.valid,"midi_family_word");p.add(ccEnvelopeReceipt.valid,"cc_envelope");
 p.add(audio_event_geometry::receipt.applied||audio_event_geometry::receipt.redo||audio_event_geometry::receipt.unowned,"Audio_event_geometry_applied_redo_or_unowned");
 p.add(part_geometry::receipt.applied||part_geometry::receipt.redo||part_geometry::receipt.unowned||part_geometry::receipt.entryRef||part_geometry::receipt.previousRef,"part_geometry_applied_redo_or_unowned");
 p.add(partStartReceipt.valid,"part_start");p.add(partLengthReceipt.valid||partLengthReceipt.redoValid||partLengthReceipt.redoEligible,"part_length_applied_or_redo");p.add(normalLeftReceipt.applied||normalLeftReceipt.redo||normalLeftReceipt.unowned||normalLeftReceipt.entryRef||normalLeftReceipt.previousRef,"normal_left_applied_redo_or_unowned");p.add(existingDeleteReceipt.valid||existingDeleteReceipt.entryRef,"existing_part_delete_including_partial");
 for(size_t i=0;i<audio_musical::clipTempoPendingCount();++i)p.add(true,"audio_clip_original_tempo",audio_musical::clipTempoPendingSerial(i));   // R36 (build 45)
 p.add(p0_marker_edit::pendingSerial()!=0,"marker_edit",p0_marker_edit::pendingSerial());p.add(p0_track_move::pendingSerial()!=0,"project_track_move",p0_track_move::pendingSerial());
 p.add(p0_time_signature::receipt.pending,"time_signature_edit_including_unknown",p0_time_signature::receipt.request);p.add(epiReceipt.valid||epiReceipt.unowned||epiUnownedSubmission,"existing_part_insert_including_unowned");p.add(tempoCurveReceipt.valid,"tempo_curve",tempoCurveReceipt.request);
 p.add(stripSameState.valid,"strip_same_instance_processing_state",stripSameState.token);p.add(stripStandardReceipt.valid,"strip_standard_parameter");p.add(stripEqAliasReceipt.valid,"strip_eq_alias");p.add(stripEmptyLoadReceipt.valid,"strip_empty_module_load");p.add(stripNonemptyStateReceipt.valid,"strip_nonempty_module_state");p.add(latestChange.valid,"channel_volume_compensating_restore");
 for(auto&r:pluginReceipts)p.add(r.number||r.project||r.channel||r.instance,"plugin_insert_retained_receipt",r.number);for(auto&r:instrumentLoadReceipts)p.add(r.live,"instrument_load_retained_receipt",r.number);p.add(pendingDispatchBusy(),"native_command_dispatch_in_flight");for(auto&s:bridge_edit::parked())p.add(true,s.kind.c_str(),s.serial);/* R20 (build 43): receipts a transaction could not put back stay listed */return p;}
// Deploy 36/37: the raw inventory as a list for bridge_edit (snapshot at transaction start, retirement at its end);
// inside a SHARED transaction bridge_edit::filterPending lets receipts left by EARLIER items of the same transaction
// not block the next item (pure *_unknown receipts, receipts pending before, overflow and a dispatch in flight still
// block). Outside a transaction the inventory is returned unchanged.
static bool bridgeEditPendingList(bridge_edit::PendingList& out){auto raw=collectNativeActivationPendingRaw();out.clear();if(raw.overflow)return false;for(unsigned i=0;i<raw.count;++i)out.emplace_back(raw.names[i]?raw.names[i]:"",raw.receiptIds[i]);return true;}
static NativeActivationPending collectNativeActivationPending(){return bridge_edit::filterPending(collectNativeActivationPendingRaw());}
static const bool bridgeEditPendingHooked=(bridge_edit::pendingHook()=&bridgeEditPendingList,true);

#include "plugin-recovery-disposition.hpp"
// Full activation/ownership inventory above is intentionally unchanged. Completed
// original plugin loads remain visible and keep every strong cleanup reference.
using NativeEditConflictDomain=plugin_recovery_disposition::EditDomain;
struct NativeEditInventory {
 NativeActivationPending blockers,recoveries;
 plugin_recovery_disposition::Context context;
 bool ownerVerified=false;
};
static NativeEditInventory collectNativeEditInventory(NativeEditConflictDomain domain){
 NativeEditInventory out;auto all=collectNativeActivationPending();
 auto root=currentProjectOwned();auto owner=root?pluginStandardIdentity(root):nullptr;
 out.context={controlEpoch,(uintptr_t)root,(uintptr_t)owner};
 out.ownerVerified=root&&owner&&controlEpoch;
 out.blockers.overflow=out.recoveries.overflow=all.overflow;
 for(unsigned i=0;i<all.count;++i){
  plugin_recovery_disposition::Record record;unsigned matches=0;
  if(!strcmp(all.names[i],"plugin_insert_retained_receipt")){
   for(auto&r:pluginReceipts)if(r.number==all.receiptIds[i]){++matches;record={plugin_recovery_disposition::Kind::Insert,r.number,r.epoch,(uintptr_t)r.project,r.channel!=nullptr,r.instance!=nullptr,r.loadVerifiedAndJournalCommitted,r.number!=0};}
  }else if(!strcmp(all.names[i],"instrument_load_retained_receipt")){
   for(auto&r:instrumentLoadReceipts)if(r.live&&r.number==all.receiptIds[i]){++matches;record={plugin_recovery_disposition::Kind::Instrument,r.number,r.epoch,(uintptr_t)r.project,r.channel!=nullptr,false,r.loadVerifiedAndJournalCommitted,r.live};}
  }
  bool advisory=plugin_recovery_disposition::editAdvisory(record,out.context,matches,domain);
  (advisory?out.recoveries:out.blockers).add(true,all.names[i],all.receiptIds[i]);
 }
 if(owner)owner->release();if(root)root->release();return out;
}
// Retaining one original cleanup record only drops that record's references.
// Known completed peer loads cannot conflict with that bookkeeping operation.
// Keep all pending mutations, unknown/uncommitted loads, foreign owners, duplicate
// identities and incomplete inventories blocking; the endpoint still checks the
// exact requested receipt and target before and after releasing its references.
static bool nativePluginCleanupRetainReady(const NativeEditInventory& inventory){
 return inventory.ownerVerified&&!inventory.blockers.any()&&
        !inventory.recoveries.overflow&&inventory.recoveries.count>0;
}
static NativeActivationPending collectNativeEditPending(NativeEditConflictDomain domain){return collectNativeEditInventory(domain).blockers;}
// Preserve the existing ordinary-content API and wire disposition contract.
using NativeOrdinaryEditInventory=NativeEditInventory;
static NativeOrdinaryEditInventory collectNativeOrdinaryEditInventory(){return collectNativeEditInventory(NativeEditConflictDomain::OrdinaryContent);}
static NativeActivationPending collectNativeOrdinaryEditPending(){return collectNativeEditPending(NativeEditConflictDomain::OrdinaryContent);}

static bool noteExpressionFixtureForeignPending(){return collectNativeOrdinaryEditPending().any();}

static bool noteExpressionValuesForeignPending(){return collectNativeOrdinaryEditPending().any();}
