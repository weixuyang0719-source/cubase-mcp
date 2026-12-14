#pragma once
#include "receipt-owner-recovery-core.hpp"
struct ReceiptOwnerSpecs{ReceiptOwnerSpec rows[64]{};unsigned count=0;bool overflow=false;};
static ReceiptOwnerSpecs collectReceiptOwnerSpecs(){ReceiptOwnerSpecs out;auto p=collectNativeActivationPending();out.overflow=p.overflow;out.count=p.count;
 for(unsigned i=0;i<p.count;++i){auto&s=out.rows[i];s.kind=p.names[i];s.receiptId=p.receiptIds[i];auto is=[&](const char*n){return !strcmp(s.kind,n);};
  auto root=[&](uintptr_t owner,BridgeUnknown*ref){s.ownership=ReceiptOwnerKind::RetainedRoot;s.owner=owner;s.reference=(uintptr_t)ref;};
  auto history=[&](uintptr_t owner,uintptr_t h,uintptr_t entry,const wchar_t*label,int state){s.ownership=ReceiptOwnerKind::HistoryWitness;s.owner=owner;s.history=h;s.entry=entry;s.state=state;wmemcpy(s.label,label,256);};
  auto values=[&](const MidiEventValueReceiptTokens&r){history(r.projectToken,r.historyToken,r.topToken,r.label,1);};
  if(is("Instrument_preset_state_owned_or_unknown")){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)instrument_preset_state_native::ownerCanonical();}
  else if(is("project_track_selection_owned_or_unknown")){auto*owner=trackSelectionOwnerRoot();root((uintptr_t)owner,owner);s.revision=trackSelectionRevision();}
  else if(is("midi_parts_delete_owned_or_unknown")){auto*owner=midiPartDeleteOwnerRoot();root((uintptr_t)owner,owner);s.revision=midiPartDeleteRevision();}
  else if(is("midi_part_create_owned_or_unknown")){auto*owner=midiPartCreateOwnerRoot();root((uintptr_t)owner,owner);s.revision=midiPartCreateRevision();}
  else if(is("track_remove_owned_or_unknown")){auto*owner=trackRemoveOwnerRoot();root((uintptr_t)owner,owner);s.revision=trackRemoveRevision();}
  else if(is("track_folder_owned_or_unknown")){auto*owner=trackFolderOwnerRoot();root((uintptr_t)owner,owner);s.revision=trackFolderRevision();}
  else if(is("midi_family_order_compensation_owned_or_unknown")){auto*owner=family_order_comp::retainedProject();root((uintptr_t)owner,owner);s.revision=family_order_comp::pendingRevision();}
  else if(is("formal_editor_event_selection")){auto&r=*formalEditorSelectionReceipt;root((uintptr_t)r.project,r.project);s.instance=(uintptr_t)formalEditorSelectionReceipt.get();s.revision=1469598103934665603ull;auto mix=[&](uintptr_t v){s.revision^=v;s.revision*=1099511628211ull;};mix(r.request.view);mix(r.binding.store);mix(r.rowCount);mix(r.afterComplete);mix(r.notificationOutstanding);for(unsigned k=0;k<r.rowCount;++k){auto&a=r.all[k];auto&b=r.afterAll[k];mix(a.eventId);mix(a.primary);mix(a.partId);mix(a.selectedKnown);mix(a.selected);mix(b.eventId);mix(b.selectedKnown);mix(b.selected);}}
  else if(is("midi_note_time")){auto&r=midiNoteTimeReceipt;history(r.projectToken,r.historyToken,r.entryToken,r.label,1);}
  else if(is("midi_event_values"))values(midiEventValueReceipt);else if(is("midi_controller"))values(midiControllerReceipt);else if(is("midi_event_channel"))values(midiChannelReceipt);else if(is("midi_note_release"))values(midiNoteReleaseReceipt);else if(is("midi_note_batch"))values(midiNoteBatchReceipt);else if(is("native_planned_note_batch"))values(nativePlannedNoteBatchReceipt);else if(is("cc_envelope"))values(ccEnvelopeReceipt);
  else if(is("midi_family_word")){auto&r=midiFamilyWordReceipt;history(r.projectToken,r.historyToken,r.topToken,r.label,1);}
  else if(is("part_start")){auto&r=partStartReceipt;history(r.project,r.history,r.entry,r.label,1);}
  else if(is("part_length_applied_or_redo")){auto&r=partLengthReceipt;history(r.project,r.history,r.entry,r.label,r.valid&&!r.redoValid?1:r.redoValid&&!r.valid?2:0);s.reference=(uintptr_t)r.entryReference;s.revision=r.valid|(uint64_t(r.redoValid)<<1)|(uint64_t(r.redoEligible)<<2)|(uint64_t(r.afterComplete)<<3);}
  else if(is("Audio_event_geometry_applied_redo_or_unowned")){auto&r=audio_event_geometry::receipt;root(r.root,r.projectPin.get());s.history=r.history;s.entry=r.entry;s.state=r.applied?1:r.redo?2:0;wmemcpy(s.label,r.label,256);s.revision=r.applied|(uint64_t(r.redo)<<1)|(uint64_t(r.unowned)<<2);}
  else if(is("part_geometry_applied_redo_or_unowned")){auto&r=part_geometry::receipt;root(r.project,r.projectRef);s.history=r.history;s.entry=r.entry;s.state=r.applied?1:r.redo?2:0;wmemcpy(s.label,r.label,256);s.revision=r.applied|(uint64_t(r.redo)<<1)|(uint64_t(r.unowned)<<2)|(uint64_t(r.afterComplete)<<3);}
  else if(is("normal_left_applied_redo_or_unowned")){auto&r=normalLeftReceipt;root(r.project,r.projectRef);s.history=r.history;s.entry=r.entry;s.state=r.applied?1:r.redo?2:0;wmemcpy(s.label,r.label,256);s.revision=r.applied|(uint64_t(r.redo)<<1)|(uint64_t(r.unowned)<<2)|(uint64_t(r.afterComplete)<<3);}
  else if(is("time_signature_edit_including_unknown")){
   const auto& meter=p0_time_signature::receipt;
   root(meter.identity.root,meter.project.get());
   s.history=(uintptr_t)meter.history;s.entry=(uintptr_t)meter.entry.get();
   s.state=meter.undoAttempted?0:meter.entry?1:0;
   s.revision=bool(meter.entry)|(uint64_t(meter.verified)<<1)|(uint64_t(meter.undoAttempted)<<2);
   wmemcpy(s.label,meter.label,256);
  }
  else if(is("existing_part_delete_including_partial")){auto&r=existingDeleteReceipt;root(r.project,r.projectRef);s.history=r.history;s.entry=r.entry;wmemcpy(s.label,r.label,256);s.revision=(uint64_t)r.state|(uint64_t(r.afterComplete)<<8)|(uint64_t(r.effectVerified)<<9);}
  else if(is("existing_part_insert_including_unowned")){auto&r=epiReceipt;root(r.project,r.projectReference);s.history=r.history;s.entry=r.entry;s.receiptId=r.serial;wmemcpy(s.label,r.label,256);s.revision=r.valid|(uint64_t(r.unowned)<<1)|(uint64_t(r.afterComplete)<<2)|(uint64_t(r.effectVerified)<<3);}
  else if(is("headless_wav_import_owned_or_unknown")){auto*owner=p0_headless_wav_import::ownerIdentity();root((uintptr_t)owner,owner);}
  else if(is(p0_rip_headless::receiptKind)){auto*owner=p0_rip_headless::ownerIdentity();root((uintptr_t)owner,owner);}
  else if(is("channel_automation_lane_creation")){s.ownership=ReceiptOwnerKind::RetainedRoot;s.owner=s.reference=(uintptr_t)p0_channel_automation_create::ownerIdentity();}
  else if(is("existing_automation_points_including_undone_or_unowned")){auto&r=apxReceipt;root((uintptr_t)r.project,r.project);s.history=(uintptr_t)r.history;s.entry=(uintptr_t)r.entry;s.state=r.unowned?0:r.undone?2:r.valid?1:0;s.receiptId=r.serial;s.instance=(uintptr_t)&r;s.revision=automationPointReceiptRevisionV11();wmemcpy(s.label,r.label,256);}
  else if(is("tempo_curve")){auto&r=tempoCurveReceipt;history(r.identity.root,(uintptr_t)r.history,(uintptr_t)r.entry,r.label,1);}
  else if(is("track_rename_by_ref_including_unknown")){
   const auto& rename=p0_track_rename::receipt;
   root(rename.identity.root,rename.project.get());
   s.history=(uintptr_t)rename.history;s.entry=(uintptr_t)rename.entry.get();s.state=rename.undoAttempted?0:rename.owned?1:0;
   s.revision=rename.owned|(uint64_t(rename.verified)<<1)|(uint64_t(rename.undoAttempted)<<2);
   wmemcpy(s.label,rename.label,256);
  }
  else if(is("project_track_color_including_unknown")){
   const auto& color=p0_track_color::receipt;
   root(color.identity.root,color.project.get());
   s.history=(uintptr_t)color.history;s.entry=(uintptr_t)color.entry.get();
   s.state=color.undoAttempted?0:color.entry?1:0;
   s.revision=bool(color.entry)|(uint64_t(color.verified)<<1)|(uint64_t(color.undoAttempted)<<2);
   wmemcpy(s.label,color.label,256);
  }
  else if(is("strip_same_instance_processing_state")){auto&r=stripSameState;s.owner=s.reference=(uintptr_t)r.held.project;s.receiptId=r.token;s.instance=(uintptr_t)r.componentIdentity;s.revision=(r.token<<2)|uint64_t(r.sealed)|(uint64_t(r.submitted)<<1);s.ownership=s.reference?ReceiptOwnerKind::RetainedCanonical:ReceiptOwnerKind::WeakCanonical;}
  else if(is("strip_standard_parameter")){s.owner=stripStandardReceipt.project;s.reference=(uintptr_t)stripStandardReceipt.ownerLease.get();s.revision=stripStandardReceipt.ownerLease.serial;s.ownership=s.reference&&s.reference==s.owner?ReceiptOwnerKind::RetainedCanonical:ReceiptOwnerKind::WeakCanonical;}
  else if(is("strip_eq_alias")){s.owner=stripEqAliasReceipt.project;s.reference=(uintptr_t)stripEqAliasReceipt.ownerLease.get();s.revision=stripEqAliasReceipt.ownerLease.serial;s.ownership=s.reference&&s.reference==s.owner?ReceiptOwnerKind::RetainedCanonical:ReceiptOwnerKind::WeakCanonical;}
  else if(is("strip_empty_module_load")){s.owner=stripEmptyLoadReceipt.before.project;s.reference=(uintptr_t)stripEmptyLoadReceipt.ownerLease.get();s.revision=stripEmptyLoadReceipt.ownerLease.serial;s.ownership=s.reference&&s.reference==s.owner?ReceiptOwnerKind::RetainedCanonical:ReceiptOwnerKind::WeakCanonical;}
  else if(is("insert_slot_bypass")){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)p0_insert_slots::ownerIdentity();}
  else if(is("insert_slot_power")){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)p0_insert_power::ownerIdentity();}
  else if(is("insert_slot_move")){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)p0_insert_move::ownerIdentity();}
  else if(is("insert_or_strip_preset_state")){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)p0_insert_preset::ownerCanonical();}
  else if(is("scoped_suppress_editor_load")){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)p0_background_plugin_load::ownerCanonical();}
  else if(is("strip_nonempty_module_state")){s.owner=stripNonemptyStateReceipt.before.project;s.reference=(uintptr_t)stripNonemptyStateReceipt.ownerLease.get();s.revision=stripNonemptyStateReceipt.ownerLease.serial;s.ownership=s.reference&&s.reference==s.owner?ReceiptOwnerKind::RetainedCanonical:ReceiptOwnerKind::WeakCanonical;}
  else if(is("ordinary_instrument_clear_unknown")){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)p0InstrumentClearOwner();}
  else if(is("plugin_insert_retained_receipt")){for(auto&r:pluginReceipts)if(r.number==s.receiptId){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)r.project;}}
  else if(is("instrument_load_retained_receipt")){for(auto&r:instrumentLoadReceipts)if(r.live&&r.number==s.receiptId){s.ownership=ReceiptOwnerKind::RetainedCanonical;s.owner=s.reference=(uintptr_t)r.project;}}
 }
 return out;
}
struct NativeReceiptOwnerEvidence{uintptr_t image;
 bool canonicalMatches(uintptr_t rootToken,uintptr_t owner,bool&match){match=false;if(!project_reference_profile::binary(nativeWindowContextRead,image))return false;auto root=nlPinTyped((void*)rootToken,(const unsigned char*)image,project_reference_profile::rootVT,project_reference_profile::rootAdd,project_reference_profile::rootRelease);if(!root)return false;auto identity=pluginStandardIdentity(root);root->release();if(!identity)return false;match=(uintptr_t)identity==owner;identity->release();return true;}
 bool historyMatches(uintptr_t owner,uintptr_t historyToken,uintptr_t entryToken,const wchar_t*label,int state){if(!project_reference_profile::binary(nativeWindowContextRead,image))return false;auto root=nlPinTyped((void*)owner,(const unsigned char*)image,project_reference_profile::rootVT,project_reference_profile::rootAdd,project_reference_profile::rootRelease);if(!root)return false;const char*why=nullptr;void*h=checkedProjectHistory(root,&why);auto history=h&&partLengthHistoryTransitionBinary(h)?nlPinHistory(h,(const unsigned char*)image):nullptr;bool valid=false;if(history&&(uintptr_t)history==historyToken){auto top=slot<void*(*)(void*)>(history,state==1?7:8)(history);valid=top&&(uintptr_t)top==entryToken&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label,state);}if(history)history->release();root->release();return valid;}
};
struct ReceiptOwnerResolver{uintptr_t image;const project_activation_candidate::Snapshot&registry;uintptr_t operator()(const ReceiptOwnerSpec&s,const char*&error){NativeReceiptOwnerEvidence evidence{image};return resolveReceiptOwnerSpec(s,registry,evidence,error);}};
static bool collectBoundReceiptOwners(NativeProjectActivationRuntime&runtime,ReceiptOwnerReport&out,project_activation_candidate::Snapshot&registry){registry=runtime.snapshot();if(!registry.available){out={};out.error=registry.error;return false;}auto specs=collectReceiptOwnerSpecs();bool okay=bindReceiptOwners(specs.rows,specs.count,specs.overflow,ReceiptOwnerResolver{runtime.image,registry},out);auto again=runtime.snapshot();if(!nativeActivationSameRegistry(registry,again)){out.captureStable=false;out.complete=false;out.error="registry_changed_during_receipt_owner_binding";return false;}auto after=collectReceiptOwnerSpecs();if(after.count!=specs.count||after.overflow!=specs.overflow){out.captureStable=false;out.complete=false;out.error="pending_receipt_inventory_changed_during_owner_binding";return false;}for(unsigned i=0;i<specs.count;++i)if(!sameReceiptOwnerSpec(specs.rows[i],after.rows[i])){out.captureStable=false;out.complete=false;out.error="pending_receipt_metadata_changed_during_owner_binding";return false;}return okay;}

struct NativeReceiptOwnerCapture{bool profile(NativeProjectActivationRuntime&r){void*query=nullptr;return r.profile()&&nativePointerAt((void*)(r.image+0x61d9160),0,&query)&&(uintptr_t)query==r.image+0x31cd924;}bool operator()(NativeProjectActivationRuntime&r,ReceiptOwnerReport&out,project_activation_candidate::Snapshot&registry){return collectBoundReceiptOwners(r,out,registry);}};
using NativeReceiptOwnerRecoveryRuntime=ReceiptOwnerRecoveryRuntime<NativeProjectActivationRuntime,NativeReceiptOwnerCapture>;
