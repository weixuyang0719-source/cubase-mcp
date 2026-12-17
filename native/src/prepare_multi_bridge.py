"""Stage one combined native feature release; never deploy or touch clients."""
import hashlib
import json
import math
import re
from pathlib import Path
from build_inputs import input_paths, input_hashes

# ══ THIS MODULE GENERATES AND STAGES AS A SIDE EFFECT OF BEING IMPORTED ══════════════════════════
#
# MEASURED COST, and it is why this guard exists rather than a comment asking nicely. A sibling lane
# imported this file in order to run a checker over it. The import rewrote `multi_bridge.inc`,
# `multi_bridge.cpp`, `multi_bridge.build*.cmd` and `multi_bridge.manifest.json` -- the shared generated
# artifacts -- and the ONLY notice was a print at the very end of a file the importer never reads. The
# tree's manifest then described a generation the staged DLL did not contain, so a staged candidate and
# the tree disagreed about which build they were. Nothing raised, nothing returned a value: the importer
# could not have known, because `import` is not supposed to mean "write the tree".
#
# That is the same shape as a probe that changes what it measures, and the fix for that shape is not
# documentation -- it is to make the mutation impossible to trigger by accident and LOUD when it is
# triggered. So an import now fails immediately, before a single byte is written, and the message says
# what to do instead. Parsing this file as TEXT is unaffected (several checkers do exactly that, on
# purpose, for this reason).
if __name__ != '__main__':
    raise RuntimeError(
        'prepare_multi_bridge.py GENERATES AND STAGES THE SHARED TREE AS A SIDE EFFECT OF IMPORT, so it '
        'must not be imported. Parse it as text instead (`ast.parse`, `re` over the source, or the '
        'helpers in check_generated_fresh.py / check_dispatch_reachability.py). Command-line use is '
        "unchanged: `python prepare_multi_bridge.py` still works, because then __name__ == '__main__'.")

root = Path(__file__).resolve().parent
# Build 46a (R46): refuse to generate while any raw byte clear/copy names a container-holding struct.
import subprocess as _subprocess, sys as _sys
_gate = _subprocess.run([_sys.executable, str(root / 'check_raw_memory_gate.py')], capture_output=True, text=True)
print(_gate.stdout.strip())
if _gate.returncode != 0:
    raise SystemExit('raw-memory gate failed; refusing to generate')
# Only native implementations actually present in this combined source tree are exposed.
# A withheld/hard-blocked route is intentionally not advertised as a passing stub.
_batch_a_files = (
    ('p1_channel_meter_native.inc', 'inspect_mixer_channel_meters', 'p1_channel_meter::run'),
    ('p1_channel_meter_native.inc', 'inspect_mixer_channel_meter', 'p1_channel_meter::run'),  # legacy gate spelling, same exact read contract
    ('p1_master_loudness_native.inc', 'inspect_master_loudness', 'p1_master_loudness::run'),
)
_batch_a_meters = [(name, reader, fname) for fname,name,reader in _batch_a_files if (root / fname).is_file()]
_batch_a_wav_enabled = (root / 'p0_headless_wav_import_native.inc').is_file()
_batch_a_wav_ops = [
    ('import_wav_to_track_headless','Import'), ('retain_wav_import','Retain'),
    ('undo_wav_import','Undo'), ('reconcile_wav_import','Reconcile'),
] if _batch_a_wav_enabled else []
# Per-user log and mailbox paths are resolved by desktop-mailbox.hpp.
components = [
    # Object byte reading (section classifier, qword classifier, hex/ASCII window, known-value
    # search). FIRST, because it is used at both ends of this list: `insert_midi_cc`'s post-submit
    # readback (early) and `dump_object_bytes` (late). It depends on nothing but <winnt.h>, so it can
    # go first without any ordering argument.
    'object_bytes.inc',
    # A TYPE, NOT A FEATURE, AND IT IS FIRST FOR THE SAME REASON `object_bytes.inc` IS.
    #
    # `TempoWalkStage` is defined in one place and READ -- field by field -- by `tempo_native.inc`, which
    # the index places at position 15. Reading members needs the type COMPLETE, so wherever the
    # definition sits must be before that. It used to sit in `transport_object_probe.inc` (position 30),
    # and the resulting build failure presented as four different errors across eighteen lines
    # (C2065 undeclared identifier, C2660 "does not take 7 arguments" for a declaration the compiler had
    # to drop, C2027 use of undefined type, C2039 not a member) -- one fault wearing four masks.
    #
    # It depends on nothing at all, so it can go anywhere; it goes early because that is the only place
    # that satisfies every user, and a definition whose position is argued rather than forced is the kind
    # that moves again. Both users also include it under `CODEX_BRIDGE_WHOLE` so each still compiles
    # standalone.
    'tempo_walk_stage.inc',
    'clip_factory_probe.inc', 'midi_content_detached.inc', 'midi_raw_content.inc',
    'midi_raw_events_probe.inc', 'transport_native.inc',
    'plugins-v2/plugin_insert_probe.inc',
    'plugin_slot_operations.inc',
    # Read-only time-coordinate reader; needs clip_factory_probe's name helper and
    # the project/context IDs from expanded_operations and project_objects, which
    # this anchor sits after.
    'part_time_probe.inc',
    # Three independent time descriptors, so the wall-clock transport measurement
    # can be cross-checked against what the object model stores.
    'time_descriptor_probe.inc',
    # Arbitrary command query/dispatch with a modal-risk refusal list. Needs
    # commandServiceID from expanded_operations and controlError from the base.
    'command_dispatch.inc',
    # General note insertion with caller pitch/velocity/raw-time and its own undo.
    'midi_note_insert.inc',
    # The OTHER END of that undo: `insert_midi_notes:KEEP|...` leaves the edit in the project, so the
    # label the insert returned has to be usable to pop exactly that history entry. It MUST follow
    # midi_note_insert.inc for `parseRawDouble`/`pluginWireUInt` (its own label-shape test is
    # deliberately separate) and command_dispatch.inc for `percentDecodeInPlace`, which is why it also
    # follows that file's own slot in this list. It is a separate file rather than a branch inside
    # midi_note_insert.inc because that file's header documents the WIRE FORMS of the insert, and a
    # second operation living there would make that header describe two operations.
    'midi_note_undo.inc',
    # Domain 5: insert a MIDI CC event. Same proven chain as the note insert (edit aggregate add +
    # submit + native undo), but the event class is addressed by its 16-byte INTERFACE UID instead of
    # the note's private broker id -- so the other five event classes need one array changed and no new
    # constant. Reuses parseRawDouble (midi_note_insert.inc) and pluginWireUInt.
    'midi_cc_insert.inc',
    # Generic channel-parameter write with verification and rollback. LAST: it uses
    # parseRawDouble defined in midi_note_insert.inc and pluginWireUInt defined in
    # plugin_slot_operations.inc, so it must follow both.
    'channel_parameter_write.inc',
    # Tempo reading. Domain 15 had no reader at all, which is why a tempo edit could be
    # dispatched and never confirmed. Read-only, and every hop is gated.
    'tempo_native.inc',
    # ONE predicate call on the project object from currentProjectOwned (addRef-ed) -- no
    # object walk, which is what crashed the two earlier tempo probes. See the file header
    # for why the owned-object pattern is the safe one and walking is not.
    'tempo_self.inc',
    # Next step of the same investigation: identify the tempo object by its FULL vtable layout and
    # dump its vtable slot by slot with the code at each slot, so the write entry point can be
    # chosen off-line from the disassembly instead of by calling slots live. Read-only, zero
    # virtual calls -- it exists because `inspect_tempo_self` answered yes for all nine tempo class
    # names, which made the object the root of the tempo chain and made the next question "which
    # slot writes a value", a question that must not be answered by trial.
    'tempo_self_slots.inc',
    # Find the INSTRUMENT SLOT parameter STRUCTURALLY, because its key name does not exist: 18 candidate spellings all failed live and the static search found no instrument-prefixed key in the image. Cubase itself finds the slot by class instead (0x219f4a3, predicate on "VstEffectTypeValue"), and a parameter of that class has vtable base+0x6096cf8 -- the same identity test effectTypeParameterSupported already runs live for insert slots. This walks the channel parameter tree with the three proven node slots and compares vtable RVAs, which cannot be fooled the way a class predicate was earlier in this session. Read-only; loads nothing. Needs the `channels` object, so it routes in the channel-dependent chain. Wire: inspect_instrument_slot[:<depth>].
    'instrument_slot_locator.inc',
    # Create a track through the ROOT FACTORY (project slot 17) by type string, which is the route that BYPASSES the 添加轨道 dialog. That dialog is why AddTrack|Instrument answers queued and creates nothing: it is not a track creation, it is a dialog, and dialog_controls_helper.py measured that the dialog has no addressable controls. The whole chain -- QI, rename, add, submit, and the project OWN undo gated on a history entry this run labelled -- is copied from track_create_probe.inc which proves it live for "folder". Requires project_rename_probe.inc and project_history.inc for copiedEventName / checkedProjectHistory / supportedHistoryEntry / ownedHistoryLabel. Wire: create_track_factory:<type>[:keep].
    'track_factory_create.inc',
    # Undo a track this bridge created, through the project's OWN history and attributed
    # by the label the create returned. Needs checkedProjectHistory from
    # project_history.inc, ownedHistoryLabel from project_rename_probe.inc, and
    # percentDecodeInPlace from command_dispatch.inc -- so it must follow all three.
    'track_factory_undo.inc',
    # Enumerate the host windows FROM INSIDE THE HOST, at the host integrity level, so neither the Cubase-drawn-control problem nor UIPI is in the way. This is what decides whether the tempo EDITOR route exists: the editor contains a single child of class SteinbergChildWindowNoMouseH as seen from outside, and the two remaining absolute-tempo routes both need a control to exist. Read-only: it sends NO message to any control.
    'tempo_windows.inc',
    # Memory reads ONLY, no call of any kind: reads the vtable of [project+0x388] and compares it with 0x6200518, the PTempoTrackImage table that the host own tempo routine 0x382d480 belongs to (0x382d480 has exactly one absolute reference in the image, from 0x6200600). This is the corrective for inspect_tempo_value v1, which froze the host by calling a LOCKING lookup at 0x315d4e0; there is no branch into host code here, so there is nothing to block on.
    # The tempo EDITOR from inside the host: enumerate its whole descendant tree and WM_GETTEXT every control via SendMessageTimeoutW with SMTO_BLOCK, so the delivery flag means something. The editor must already be OPEN -- the Python side opens it with Project|Open Tempo Track, because dispatching from inside this callback would deadlock the mailbox that has to deliver the reply. Wire shape inspect_tempo_editor[:<bpm>]; the colon form writes only to a control whose current text already parses as a plausible BPM.
    'tempo_editor.inc',
    'tempo_image.inc',
    # THE TEMPO VALUE ITSELF, reached by the host own read routine 0x382d560 followed step by step (project+0x388 -> 0x315d4e0 -> [collection+0x10] slot 4 with "mouseTempo"), which also proves the class predicate is real and was simply being called on the wrong object. Read-only unless a BPM is passed after a colon, in which case it calls the host own setter 0x44cd4a0 and reads back through two independent sources.
    'tempo_value.inc',
    # ABI resolution for the predicate slot. The control experiment above declared the slot as bool-returning and got true for an impossible name; but the slot body was separately measured to return in XMM0 and never write AL, so the control shared the suspected defect with the thing it tested. This calls the slot through BOTH declarations, with a repeat, so a real return value can be told apart from uninitialised register garbage. Read-only.
    'tempo_predicate_abi.inc',
    # THE CONTROL for the class predicate. Nine of nine tempo names matched one object, which a single-inheritance chain cannot produce with includeDerived=false, and this object carries the vtable of the MIDI edit aggregate. So the predicate is suspected of answering true for ANY name, and this feeds it names that cannot be right. Read-only.
    'tempo_self_verify.inc',
    # Read-only scope tree of every channel, plus whichever candidate parameter names the
    # caller offers. The mapped table can only ever report its own 131 rows, so "is the
    # channel strip / EQ / quick-controls family reachable" had no way of being answered by
    # measurement; this asks the host's objects instead. Needs parameter/emitUtf8/channelName
    # from channel_parameters.inc and handleFor from control_operations.inc.
    'mixer_scope_tree.inc',
    'mixer_section_parameter_read.inc',
    'mixer_section_parameter_dispatch.inc',
    # Domain 11/12 plugin surface. Must follow plugins-v2/plugin_insert_probe.inc (NativePluginUID,
    # parsePluginCID, effectTypeParameterSupported -> the 0x6096cf8 vtable pin) and
    # plugin_slot_operations.inc (pluginCurrentProjectIdentity/pluginSameProject/pluginResolveChannel),
    # and it needs channelHandles/handleFor from control_operations.inc. Read-only operations plus one
    # parameter-write operation that is gated on the IComponentHandler acquisition.
    'vst2-parameter-write.inc',
    'plugin_surface.inc',
    'strip_standard_target.inc',
    'strip_standard_engine.inc',
    'strip_standard_read_request.inc',
    'strip_standard_write_wrapper.inc',
    'strip_eq_alias_provider.inc',
    'strip_eq_alias_write_wrapper.inc',
    'strip_module_selection_read.inc',
    'strip_plain_conversion.inc',
    'strip_menu_executable_profile.inc',
    'strip_menu_typed_cid.inc',
    'strip_module_options_query_candidate.inc',
    'strip_module_options_operation_candidate.inc',
    'strip_menu_identity_diagnostic.inc',
    'strip_empty_module_load.inc',
    'strip_empty_module_operation.inc',
    'strip_verify_retain.inc',
    'strip_state_qi_probe.inc',
    'strip_state_probe_operation.inc',
    'strip_state_stream.inc',
    'strip_acquired_controller_state.inc',
    'strip_state_module_identity_candidate.inc',
    'strip_processing_owner_identity_candidate.inc',
    'strip_processing_component_state_candidate.inc',
    'strip-eq-owner-read.inc',
    'mixer_automation_binding_core_candidate.inc',
    'mixer_automation_binding_operation_candidate.inc',
    'mixer-parameter-plain-values-operation.inc',
    'mixer-parameter-display-values-operation.inc',
    'plugin-parameter-values-operation.inc',
    'mixer-parameter-options-operation.inc',
    'note-expression-sdk-catalog-core.hpp',
    'ne-native-sdk-mapping-profile.hpp',
    'instrument-parameter-identity-binding.hpp',
    'note-expression-sdk-catalog-operation.inc',
    'note-expression-sdk-values-core.hpp',
    'note-expression-sdk-values-operation.inc',
    'mixer-parameter-normalized-samples-operation.inc',
    'strip_native_state_apply_candidate.inc',
    'strip_nonempty_state_receipt_candidate.inc',
    'strip_nonempty_state_operation_candidate.inc',
    'strip_same_instance_state.inc',
    'strip_parameter_group.inc',
    'window_context.hpp',
    'window_context_operation.inc',
    'plugin-context-menu-preview-operation.inc',
    'semantic-binding-native.inc',
    'semantic-window-interface.inc',
    'semantic-options-reader.inc',
    'semantic-binding-class-lookup.inc',
    'repeat-action-native.inc',
    'repeat-recipient-scope.inc',
    'repeat-receiver-identity.inc',
    'project-activation-diagnostic.inc',
    # Domain 5 (midi_controllers), first step. Reads a MIDI part's child events and reports
    # each child's CONCRETE CLASS IDENTITY -- the vtable pointer at offset 0 -- grouped by
    # distinct vtable, plus a caller-supplied broker UID probe. Both are read-only: no add,
    # no submit, no save. Placed after midi_note_insert.inc because it reuses the same
    # iterator/time-slot conventions and after command_dispatch.inc for percentDecodeInPlace.
    'midi_cc_census.inc',
    # Asks a NON-CHANNEL object for parameters BY NAME, and identifies the tempo-track node by a
    # zero-call vtable comparison. Must follow transport_native.inc (checkedNativeTransport, which
    # re-validates the transport vtables before returning), channel_parameters.inc (parameter,
    # parameterKeyLooksSafe) and mixer_scope_tree.inc (emitScopeName). Placed last because it depends
    # on all three and nothing depends on it.
    #
    # Why it is worth a component slot: every by-name parameter lookup in this repository has been
    # aimed at a CHANNEL, and tempo is measured NOT to be a channel parameter. The lookup itself is
    # node-agnostic, so the untried question is what a project or transport object answers to the
    # host's own tempo attribute names ("BPM", "TempoSPB"), which the host uses at 0x31916cb and
    # 0x3191798. Read-only: slot 8, 3, 10, 11, 17, 28 only.
    'transport_object_probe.inc',
    # The absolute tempo write, as its own operation. Must follow transport_object_probe.inc, which
    # owns `objectProbeFindTempoInterface` -- the read-only finder this mutation reuses to resolve its
    # target and to verify it afterwards. Placed after that file and before nothing depends on it.
    # It is deliberately NOT a branch inside `transport_object_probe.inc`: that file declares itself
    # read-only in four places, and a mutation inside it would make all four false.
    # Absolute tempo write through the HOST'S OWN value box, which makes it a native project edit and
    # therefore undoable -- the one thing the direct store cannot be. Placed BEFORE tempo_write.inc
    # because `setTempo` now PREFERS this route when a box is open, so the box helpers must be declared
    # first. Include order is a real dependency here, not tidiness.
    'tempo_value_box.inc',
    # The absolute tempo write. Prefers the value box when one is open (native + undoable) and falls
    # back to the field at object+0x48 when none is, because that route needs no precondition at all.
    # Must follow transport_object_probe.inc (objectProbeFindTempoInterface).

    # The host's OWN tempo command, built and applied the host's way, plus the read-only preflight that
    # refuses when the aux slot is `_purecall`. Must follow transport_object_probe.inc
    # (objectProbeFindTempoInterface) and expanded_operations.inc (liveBroker, editAggregateID). It
    # depends on neither of the two tempo-write files, so its position relative to them is free -- it is
    # only kept after them so the three write routes read in dependency order.
    'tempo_native_command.inc',
    # EVERY value box the host owns, as one capability instead of one operation per feature: a read-only
    # census of this process's windows and their standard controls, plus a writer that types into one
    # named control and commits it. It generalises what `tempo_value_box.inc` proved -- the host's own
    # control is a native project edit while the field behind it is not -- to any feature that takes a
    # number, because the shape is the same everywhere: a localised top-level window with a standard
    # Win32 `Edit` child. Must follow control_operations.inc (controlError, jsonString) and
    # crud_bridge.inc (bridgeDir, _commit). Placed last: nothing depends on it.
    'host_controls.inc',
    # The modal risk, bounded instead of refused: a dialog-opening command dispatched under a LEASE with a
    # watchdog that dismisses it on a clock, so a caller that dies cannot leave a dialog on the user's
    # screen or occupy the dispatch slot forever. Must follow command_dispatch.inc (commandIsDenied,
    # commandIsModalAllowed, armPendingDispatch, parseCommandPayload) and host_controls.inc (the census it
    # reuses and the BM_CLICK press it dismisses with). Its tick is called from crud_bridge.inc.
    'host_dialog.inc',
    # The domain work, one file per domain, added here UP FRONT and deliberately as a batch: this list is
    # a single choke point that several agents would otherwise have to edit concurrently, and a shared
    # list edited by four people is how a component silently drops out of the build. Each file starts as a
    # header-only placeholder, which compiles, so the list never contains a name whose file is missing.
    'selection_commands.inc',    # domain 26 edit_selection
    # Domain 26's MOVEMENT half, and it is here because it was an ORPHAN UNTIL NOW. `nudge_commands.inc`
    # existed, compiled standalone in `_nudge_build/nudge_test.dll`, and was NOT in this list -- so it was
    # in no shipped image. Measured cause, kept verbatim because the shape recurs: at 11:21:26 a lane added
    # the routes (generated file 54,121 -> 55,617 B); at 11:22:18 the drift gate reported four problems,
    # all of them nudge, all of the form "advertised but no tool reaches it"; at 11:22:57 the author
    # ROLLED THE ROUTES BACK (back to 54,121 B); at 11:23:18 the gate went green; at 11:23:46 the image
    # that was installed was built from the ROLLED-BACK tree. So that green gate measured a tree that no
    # longer contained the work, and the fix for a gate complaint became the loss of the feature.
    #
    # It goes AFTER `selection_commands.inc` because every symbol it borrows resolves from there.
    'nudge_commands.inc',        # domain 26 edit_selection, the movement half
    'marker_commands.inc',       # domain 16 markers_arranger
    'logical_presets.inc',       # domain 19 logical_editing
    # Domain 19 (logical_editing), the QUANTISE half. One read-only note reader and the transaction
    # that uses it, both APPENDED here rather than woven into `logical_presets.inc`: that file's
    # header declares which operations exist and what each one proves, and adding quantise legs
    # inside it would make its own wire table wrong. Must follow `midi_cc_census.inc`
    # (midiCensusImage / midiCensusCallable / emitMidiCensusVtable / findMidiCensusEvent),
    # `midi_note_insert.inc` (dialMidiNotes), `midi_raw_content.inc` (MidiRawContent),
    # `command_dispatch.inc` (armPendingDispatch, percentDecodeInPlace) and
    # `track_create_probe.inc` (trackProbeCount) -- all of which are declared above this point.
    'midi_notes_read.inc',       # domain 19 quantise, the observable
    'midi_event_time_context_route.inc', # concrete part edit-context preflight
    'midi_legacy_unified_decl.inc', # five old wrappers use complete mixed payload sidecars
    'midi_note_time_edit.inc',
    'native-time-canonicalization-route-candidate.inc',
    'native-coordinate-query.inc', # existing-note start/length transaction and owned undo
    'midi_event_value_edit.inc', # typed existing Note/CC value transaction
    'midi_controller_edit.inc', # existing CC point time/number/value transaction
    'midi_event_channel_edit.inc', # stored Note/CC channel and release sidecar
    'midi_note_release_edit.inc', # existing note native release transaction
    'midi_family_inspect.inc', # concrete MIDI families; semantics awaiting live fixture calibration
    'midi_unified_snapshot.inc', # complete mixed MIDI snapshot, shared by native transactions
    'cc_curve_scoped_diagnostic.inc',
    'cc_curve_shape_scoped.inc',
    'midi_legacy_unified_impl.inc', # implementation after Note/CC core helpers and family reader
    'midi_note_batch_stage.inc', # 1..64 existing Notes, one formal aggregate
    'midi_note_batch_request.inc', # compact ASCII protocol and strict all-item validation
    'midi_note_batch_edit.inc', # one Submit, independent full snapshot and owned Undo
    'midi_family_typed_stage_draft.inc', # concrete PC/Pressure word formal commands
    'midi_pitch_bend_command_stage_candidate.inc', # exact normalized double formal command, preserving LSB
    'midi_pressure_normalized_stage_candidate.inc', # verified D0 kind4 normalized command
    'midi_family_edit_pressure_corrected_candidate.inc', # PC word, Pressure kind4, PB kind5
    'midi-family-values-batch.inc', # explicit mixed family one-Submit transaction and read census
    'midi-family-context-stage.inc', # strict family channel/start original interfaces and pending declarations
    'part-time-formal-stage-candidate.inc',
    'part-start-operation-candidate.inc',
    'cc_curve_command_stage.inc',
    'cc_envelope_transaction.inc',
    'cc_curve_retain.inc',
    'part-start-retain-candidate.inc',
    'native-duration-planner-route-candidate.inc',
    'tempo-owner-context-route-candidate.inc',
    'tempo-context-provider-candidate.hpp',
    # THE TEMPO MAP, read-only and grid-first: the diagnostic that says what the project EVENT walk
    # actually saw, and the map itself in MUSICAL (PPQ) units. It is placed HERE, not next to
    # `tempo_native.inc`, because it reads `TempoOwnerContextBinding` / `TempoNativeFrame` /
    # `TempoNativeNode` / `NativeTimeQueryCalls` FIELD BY FIELD and those types must be COMPLETE at its
    # position. The first version of `TempoWalkStage` had exactly this problem and produced four
    # different-looking errors across eighteen lines (tempo_walk_stage.inc:2-26); a type-using component
    # goes after its type, not after the file that shares its subject. Neither operation moves the
    # playhead, dispatches a command, or submits a history entry.
    'tempo_map.inc',
    # P3-a: THE MUSICAL GRID. `inspect_time_grid` reports the tick grid a MIDI writer should be
    # expressed in -- ppq, the grid unit sizes, and (when asked) quarters -> native -> derived seconds.
    # It sits immediately after `tempo_map.inc` because it REUSES that file's owner path
    # (`tempoMapFindOwner`), node frame (`captureTempoNativeFrame`), and the three evidence emitters
    # (`emitTempoPinTable` / `emitTempoIdentitySlots` / `emitTempoOwnerPath`). A component that uses
    # another component's statics goes after it, which is the ordering lesson `tempo_walk_stage.inc`
    # already paid for. Neither operation moves the playhead, dispatches a command or writes anything.
    'time_grid.inc',
    # The quantize GRID read through the project/model layer instead of the Quantize panel.
    # Included after `object_bytes.inc` (image/section helpers) and `time_grid.inc`.
    'quantize_grid_project_probe.inc',
    'nativeplanned-note-batch-operation-candidate.inc',
    'part-length-planner-candidate.inc',
    'part-length-operation-candidate.inc',
    'p0_tempo_operations.inc',
    'editor_fresh_part_association.inc',
    'editor_fresh_part_role_diagnostic.inc',
    'selection_registry_operation.inc',
    'editor-selection-sources.inc',
    'editor-owned-selection-views.inc',
    'project-part-selection.inc',
    'project-selection-set-reader.inc',
    'event-primary-selection.inc',
    'automation-lane-reader-candidate.inc',
    'automation-owner-gate-interfaces.inc',
    'automation-native-owner-existing-v3.inc',
    'automation-formal-gain-converter-v5.inc',
    'automation-gain-conversion-operation.inc',
    'channel-owned-automation-operation.inc',
    'channel_automation_keys_readonly_v8.inc',
    'normal-left-native-stage.inc',
    'normal-left-plan-operation.inc',
    'normal-left-frame.inc',
    'normal-left-operation.inc',
    'history-command-tree-probe.inc',
    'note-expression-census.inc',
    'note-expression-pan-fixture-operation.inc',
    'note-expression-values-operation.inc',
    'note-expression-time-qualification-operation.inc',
    'note-expression-edit-transaction.hpp',
    'note-expression-point-fields-operation.inc',
    'note-expression-collection-operation.inc',
    'note-expression-storage-initialize-operation.inc',
    'part-geometry-core.inc',
    'existing_part_insert.inc',
    'automation_lane_display.inc',
    'automation_exact_point_writer.inc',
    'plugin-lane-points-reader.hpp',
    'automation_point_channel_dispatch.inc',
    'automation_point_batch_read.inc',
    'automation_point_receipt_inventory.inc',
    'existing-part-delete.inc',
    'formal-selection-operation.inc',
    'piano-selection-actions-operation.inc',
    'editor-active-context-operation.inc',
    'track-name-operation.inc',
    'project-track-tree.inc',
    'p0_track_rename_operations.inc',
    'p0_track_move_operation.inc',
    'p0_marker_inspect_operation.inc',
    'p0_marker_edit_operation.inc',
    'p0_time_signature_operations.inc',
    'p0_track_color_operations.inc',
    'p0_tempo_track_operations.inc',
    'midi-track-routing-read.inc',
    'project-track-row-selection.inc',
    'overview-track-pages.inc',
    'piano-time-declarations.hpp',
    'piano-inspector-length-declarations.hpp',
    'piano-inspector-transpose-declarations.hpp',
    'piano-selection-actions-declarations.hpp',
    'audio-event-geometry-declarations.hpp',
    'quantize-content-declarations.hpp',
    'stretch-declarations.hpp',
    'stretch-batch-declarations.hpp',
    'part-glue-declarations.hpp',
    'track-folder-declarations.hpp',
    'part-split-declarations.hpp',
    'event_receipts_lifecycle.inc',
    'project_edit_receipts_lifecycle.inc', # serialized receipt cleanup, including retained history references
    'logical_quantize.inc',      # domain 19 quantise, the transaction
    'instrument_load.inc',       # domain 12 instruments
    'instrument-load-retain.inc', # explicit Instrument receipt namespace
    'native-project-activation-operation.inc',
    'p0_transport_operations.inc',
    'project-path-native.inc',
    'project-read-batch-operation.inc',
    'project-native-coordinate-query.inc',
    'position-wire-native.inc',   # build 51: one position convention (ticks / bars.beats / seconds) for every op
    'project-native-coordinate-core.hpp',
    'plugin-lane-no-menu-operation.inc',
    'channel-volume-lane-operation.inc',
    'plugin-lane-existing-ensure-operation.inc',
    'plugin-manager-scan-operation.inc',
    'plugin-engine-scan-operation.inc',
    'mixer-channel-state.inc',
    'import-options-cancel-operation.inc',
    'native-import-accept-operation.inc',
    'mixdown-formal-values-native.inc',
    'mixdown-projected-native.inc',
    'typed-window-close-native.inc',
    'piano-embedded-operation.inc',
    'piano-named-operation.inc',
    'piano-length-quantize-operation.inc',
    'piano-tool-operation.inc',
    'piano-tool-direct-operation.inc',
    'quantize-group-operation.inc',
    'quantize-settings-operation.inc',
    'quantize-performance-operation.inc',
    'quantize-ordinary-operation.inc',
    'quantize-content-operation.inc',
    'quantize-command-probe.inc',
    'piano-time-operation.inc',
    'piano-inspector-operation.inc',
    'inspector-transpose-config-pins.hpp',
    'inspector-transpose-config-core.hpp',
    'piano-inspector-transpose-config-extra.inc',
    'piano-inspector-length-operation.inc',
    'piano-inspector-transpose-operation.inc',
    'piano-grid-operation.inc',
    'semantic-repeat-cancel-operation.inc',
    'receipt-owner-recovery-operation.inc',
    'project-arrange-probe.inc',
    'explicit-project-route-core.hpp',
    'project-part-repeat.inc',
    'midi-output-routing.inc',
    'vst-instrument-routing.inc',
    'midi-track-io.inc',
    'instrument-state-return-operation.inc',
    'instrument-preset-state-operation.inc',
    'instrument-parameter-shared-target.inc',
    'vst-routing-pending-core.hpp',
    'project-repeat-qualified-history.inc',
    'part-context-endpoint-batch.inc',
    'part-length-preview-operation.inc',
    'midi-edit-context-snapshot.inc',
    'midi-family-context-snapshot.inc',
    'musical-target-observation.inc',
    'linked-part-cohort.inc',
    'linked-part-cohort-core.hpp', # independent family-complete context, V1 unchanged
    'midi-family-existing-insert.inc', # thin original existing-Part family factory adapter
    'midi-family-fields-operation.inc', # original typed channel/start one aggregate
    'midi-family-order-compensation.inc', # explicit CURRENT->DESIRED native restage/new owned receipt
    'audio-context-probe.inc',
    'automation-seconds-context.inc',
    'plugin-point-write-operation.inc',
    'p0_channel_automation_native.inc',
    'p0_channel_automation_points_native.inc',
    'p0_channel_automation_curve_native.inc',
    'plugin-point-curve-operation.inc',
    # Deploy 18: read-only lane inventory for Insert/Instrument plugins (after the ensure/curve helpers it reuses).
    'plugin-automation-inventory-operation.inc',
    'p0_channel_automation_create_native.inc',
    'midi-note-release-batch-core.hpp',
    'midi-content-operation.inc',
    'linked-note-mute.inc',
    'linked-note-cc-values.inc',
    'linked-family-fields.inc',
    'linked-time-geometry.inc',
    'linked-time-geometry-core.hpp',
    'linked-time-duration-forward-pins.inc',
    'linked-family-fields-core.hpp',
    'linked-note-cc-values-core.hpp',
    'linked-note-mute-core.hpp',
    'piano-note-trim-operation.inc',
    'part-geometry-operation.inc',
    'part-geometry-batch-operation.inc',
    'project-part-selection-write.inc',
    'project-part-selection-execute.hpp',
    'audio-event-geometry-operation.inc',
    'p0_audio_event_operations.inc',
    'p0_audio_event_properties_operations.inc',
    'p0_audio_event_fades_operations.inc',
    'p0_audio_event_crossfade_operations.inc',
    'p0_audio_event_duplicate_operations.inc',
    'p0_audio_event_split_operations.inc',
    'audio-source-file-reader.hpp',
    'p0_wav_import_detached.hpp', 'p0_wav_preflight_operation.inc',
    'part-split-operation.inc',
    'p0_smf_export_operation.inc',
    'p0_smf_import_operation.inc',
    'midi-part-mixed-edit.inc',   # build 51: read_midi_parts (one walk, ticks) + edit_midi_part_events (mixed rows, one edit)
    'mixer-routing-provider.inc',
    'piano-nudge-operation.inc',
    'piano-snap-type-operation.inc',
    'mixer-routing-assignment-operation.inc',
    'plugin-sidechain-endpoints.inc',
    'plugin-sidechain-activation.inc',
    'plugin-ordinary-clear-operation.inc',
    'p0_insert_slots_native.inc',
    'p0_insert_preset_native.inc',
    'p0_background_plugin_load_native.inc',
    'instrument-parameter-edit.inc',
    'plugin-parameters-batch-set.inc',   # build 55 (Round 22 item 4b): set_plugin_parameters (inserts and the instrument)
    'p0_insert_power_native.inc',
    'p0_insert_move_native.inc',
    *(['p1_meter_scope.hpp'] if _batch_a_meters else []),
    *dict.fromkeys(fname for name,reader,fname in _batch_a_meters),
    *(['p0_headless_wav_import_native.inc'] if _batch_a_wav_enabled else []),
    # Ticket 5 (RE-P0-09.2/.3): headless Save / Save Copy / Open on the pinned stock document chain.
    'p0_project_lifecycle_native.inc',
    # Ticket 4 (RE-P0-02): headless Audio Mixdown (stock IAudioExport) and Render in Place (EmbeddedRenderService).
    'p0_mixdown_headless_native.inc',
    'p0_rip_headless_native.inc',
    'p0-slot-operations.inc',
    'part-glue-operation.inc',
    'track-folder-operation.inc',
    'midi-part-create-core.hpp', 'midi-part-create-operation.inc',
    'midi-part-delete-core.hpp', 'midi-part-delete-operation.inc',
    'midi-part-lock-observation.inc',
    'p0_split_policy_operation.inc',
    'track-selection-operation.inc',
    'track-view-visibility.inc',
    'track-remove-operation.inc',
    'track-remove-core.hpp',
    # Deploy 16: any-kind removal through the stock GAction with a class-agnostic proof.
    'track-remove-any-core.hpp',
    'track-remove-any-operation.inc',
    'stretch-native-stage.inc',
    'stretch-frame.inc',
    'stretch-operation.inc',
    'audio-musical-state-operation.inc',   # build 41: after the stretch pins/macro role it reuses
    'mixconsole-history-operation.inc',    # build 41: MixConsole History undo/redo via the host command
    'stretch-batch-operation.inc',
    # The host's OWN object model, reached through the in-host MIDI Remote driver over loopMIDI. Must
    # follow control_operations.inc (controlError, jsonString) and crud_bridge.inc (bridgeDir); it links
    # winmm, which build_agent.cmd adds. Its shutdown hook is called from the generated stopBridge.
    'host_objects.inc',
    # The host's own MENU, read and invoked from inside the host. The menu survey measured that the main
    # window carries a real HMENU (1099 nodes, 875 command items with unique slot ids) and that UIPI blocks
    # sending WM_COMMAND from outside -- so the only place the id can be tested is in here.
    'host_menu.inc',
    'unified-track-create-operation.inc',
    'targeted-instrument-mixer.inc',
    'audio-track-mixer-identity.inc',
    # The host's own CLASS REGISTRY, read in-process. Layer 2 located `0x3969930(registry, name)` --
    # "build an object from a class name" -- with 1516 static registrations including the MMidi* family,
    # which is the generic route for domains 5 and 6. This component checks the live pointers against the
    # vtables the static scan expects and refuses to call anything if they disagree, because a stale RVA
    # called through would be arbitrary code execution inside the host. Must follow control_operations.inc
    # (jsonString) only.
    'class_registry.inc',
    # b64/b65's read-only pin for the MediaBay previewer class name. It was HAND-ADDED to the
    # compiled file in round 11 and measured absent from the generator's output in round 24, so a
    # clean regeneration would have silently dropped the operation's implementation while the
    # advertised name (added to the operation list in the same round) stayed behind.
    'previewer-class-pin.inc',
    'media-browser-selected-path-operation.inc',
    'media-browser-results-operation.inc',
    'media-browser-search-operation.inc',
    'media-browser-interaction-operation.inc',
    'media-resource-preset-operation.inc',
    # The INPUT side, read instead of simulated: the host's own hit test (`WindowFromPoint` +
    # `ChildWindowFromPointEx`) evaluated at the live cursor position, reported in the SAME `w`/`c`/`b`
    # index spaces `host_controls.inc` defines. It replaces the coordinate-clicking route the third layer
    # was stuck on, because a `c` learned here is a `c` that `set_host_control` accepts -- no coordinate
    # has to be trusted and nothing is subclassed or hooked. Must follow host_controls.inc (the census and
    # `hostControlEachWindow`) and host_dialog.inc (route placement, not a call dependency).
    'host_input.inc',
    # CONTROL ROOM (domain 24), as its own component and NOT as a `host_object_send` payload. It must
    # follow host_objects.inc (hostObjectSend), command_dispatch.inc (percentDecodeInPlace),
    # control_operations.inc (controlError) and crud_bridge.inc (jsonString) -- so it is placed LAST,
    # which is also where a component that nothing depends on belongs. It carries the host's own
    # per-class member table, the write policy (only continuous levels; switches, routing selects,
    # presets and the talkback bus are refused BY NAME with a reason) and the builder for the driver's
    # value-binding route. Control Room is not a direct-access root -- measured: `mControlRoom` reports
    # base object id 97 and the title "VST Mixer", the same object as `mTrackSelection` -- so a browse
    # request is the wrong shape and there is nowhere else to put this policy: a deny list the client
    # owns is not a policy, and the client deliberately keeps no second copy of it.
    'control_room.inc',
    # Domains 21/22/23/29 (render_export, video, surround, extensions). ONE read-only operation that
    # answers a whole domain's command list in a single request, plus the bridge's OWN enforcement
    # verdict per row (which rule fired: exact / prefix+category / none) instead of the boolean that
    # `query_command_state` returns per command. The four domains hold ~250 commands between them, and
    # reading them one mailbox round trip at a time is both ~250 requests on a host several agents
    # share and unanswerable as a set. It dispatches NOTHING -- one host entry point, the same
    # read-only state query `command_states.inc` already calls -- and it must follow
    # command_dispatch.inc, whose deny tables are the whole point of the verdict it emits. Channel-free.
    'domain_scan.inc',
    # Domains 7/8 (audio_editing, audio_time_pitch). The READ half of two domains that had no
    # event-level reader at all: `inspect_part_time` and `inspect_time_descriptors` both read the
    # generic-interface time pair but both are hard-wired to one literal part name a probe created,
    # and `inspect_nested_project` walks any project but reports no numbers. This walks the project
    # and reports every `genericEventID` node with its depth, path, name, vtable RVA and -- at depth
    # >= 2, the depth content actually lives at -- the raw start/duration pair through the
    # round-trip-verified parent-context convention. It classifies nothing: the audio/MIDI split is
    # the mixer channel kind, which is a different object graph, so the client joins
    # `inspect_mixer` against it. Must follow project_objects.inc (genericEventID, emitEventName)
    # and project_history.inc (readableNative, nativePointerAt); it depends on nothing that follows.
    'audio_domain.inc',
    # Domains 17/18/20/28 (chords, score, pool_mediahay, app_settings -- the brief's 16/17/19/27).
    # ONE read-only operation for four domains, because the first honest step is the same for all
    # four: none of them has any reader today, and the cheapest read available to each is "what does
    # the running host have REGISTERED for this subject, and which of its windows are open". It makes
    # ZERO virtual calls on anything it finds -- a pointer walk of the class registry's own by-name
    # map plus Win32 window/path APIs -- because `MChordEvent`, `PPoolController` and the
    # `Steinberg::Scores::NG` attribute family are all proven to exist as SYMBOLS and none of them has
    # a proven access path; calling an unproven slot is the failure this repository has already paid
    # for twice. It dispatches nothing, opens nothing, saves nothing. Must follow class_registry.inc
    # (ClassRegistryPointer/classRegistryResolve, whose vtable self-check this reuses and re-verifies)
    # and host_controls.inc (hostControlEmitText); it depends on nothing that follows, so it is last.
    'domain_readers.inc',
    # P2 (thirteenth build): in-process UI layer + a second UI mailbox lane served while the main lane is
    # busy inside a handler whose modal dialog is pumping. Win32 only; needs command_dispatch.inc
    # (parseCommandPayload, pendingDispatchBusy), expanded_operations.inc (commandServiceID) and the
    # template globals (bridgeBusy, bridgeThread, lastRequest). Last: nothing depends on it.
    'p2_ui_layer_native.inc',
    'plugin-file-drop-operation.inc',
    'bridge-runtime-d30.inc',
    'track-preset-native.inc',
    'phrase_transport.inc',
    'transport_quick.inc',
    'strip-eq-reactivate.inc',   # build 51: strip EQ write re-activates the module (owner decision, item b)
    'bridge-receipt-abandon.inc',   # build 55 (Round 22 HIGH): closed-project receipts resolved without host release
]
for name in components:
    if not (root / name).is_file():
        raise SystemExit(f'Component not ready: {name}; no source generated')

source = (root / 'crud_bridge.cpp').read_text(encoding='utf-8')
source = source.replace('"crud_bridge.inc"', '"multi_bridge.inc"')
source = source.replace('service-crud-bridge.jsonl', 'service-multi-bridge.jsonl')
# Build 55 (Round 22 HIGH, build-53 quit crash): every bridge `->release()` on a host reference goes through the host
# reference gate (bridge-host-ref-gate.hpp): BridgeUnknown::release is a non-virtual front for vtable slot 2 (releaseRaw).
_bu_old='struct BridgeUnknown {virtual Result query(const unsigned char*,void**)=0;virtual uint32_t addRef()=0;virtual uint32_t release()=0;};'
assert source.count(_bu_old)==1, 'BridgeUnknown declaration not found'
source = source.replace(_bu_old, 'struct BridgeUnknown {virtual Result query(const unsigned char*,void**)=0;virtual uint32_t addRef()=0;virtual uint32_t releaseRaw()=0;uint32_t release();};\n#include "bridge-host-ref-gate.hpp"')
assert source.count('uint32_t release()override {auto n=--refs;if(!n)delete this;return n;}')==1 and source.count('uint32_t release()override{auto n=--refs;if(!n)delete this;return n;}')==1
source = source.replace('uint32_t release()override {auto n=--refs;if(!n)delete this;return n;}', 'uint32_t releaseRaw()override {auto n=--refs;if(!n)delete this;return n;}')
source = source.replace('uint32_t release()override{auto n=--refs;if(!n)delete this;return n;}', 'uint32_t releaseRaw()override{auto n=--refs;if(!n)delete this;return n;}')
assert source.count('startBridge(broker);')==1
source = source.replace('startBridge(broker);', 'bridgeHostRefPolicy().reset();startBridge(broker);')
if source.count('desktop_mailbox::root()') < 2:
    raise SystemExit('Local mailbox initialization missing.')
body = (root / 'crud_bridge.inc').read_text(encoding='utf-8')
_batch_marker='static void writeSnapshot(FILE* f,unsigned long long id,const char* op){'
assert body.count(_batch_marker)==1
body=body.replace(_batch_marker,_batch_marker+'\n    if(!strncmp(op,"inspect_project_read_batch:",27)){fprintf(f,"{\\"id\\":%llu,\\"pid\\":%lu,\\"thread\\":%lu,\\"protocol\\":1,",id,GetCurrentProcessId(),GetCurrentThreadId());inspectProjectReadBatch(f,id,op+27);return;}')
# Deploy 38 (review N6): after a recorded host fault EVERY write op is refused until Cubase restarts (reads stay).
_taint_gate='\n    if(bridge_transaction::taintRefuses(op)){fprintf(f,"{\\"id\\":%llu,\\"pid\\":%lu,\\"thread\\":%lu,\\"protocol\\":1,",id,GetCurrentProcessId(),GetCurrentThreadId());bridge_transaction::taintReply(f);return;}'
body=body.replace(_batch_marker,_batch_marker+_taint_gate,1)
# Build 40 (owner decision): recording is never a refusal; every non-read reply reports "recording":true while the
# transport records. Inserted right after the generic reply header inside writeSnapshot.
_hdr='\n    fprintf(f,"{\\"id\\":%llu,\\"pid\\":%lu,\\"thread\\":%lu,\\"protocol\\":1,",id,GetCurrentProcessId(),GetCurrentThreadId());\n'
_ws_at=body.find(_batch_marker)
_hdr_at=body.find(_hdr,_ws_at)
assert _ws_at>=0 and _hdr_at>_ws_at and _hdr_at-_ws_at<4000, 'writeSnapshot generic header not found'
# build 42 (d40 live): the wrapper sets bridge_edit::recordingWrite() once per write while the take records
_rec=('    if(positionWireState().error){controlError(f,positionWireState().error);return;}\n'
      '    if(positionWireState().rewritten)fputs("\\"position_ticks_normalized\\":true,",f);\n'
      # build 52 (R87): a fade_out/crossfade tick length converted at the preceding position (no end position given)
      '    if(positionWireState().rewritten&&positionWireState().endLengthAtStart)fputs("\\"tick_length_anchor\\":\\"preceding_position_no_end_position_for_fade_out_or_crossfade\\",",f);\n'
      '    if(bridge_edit::recordingWrite())fputs("\\"recording\\":true,",f);\n'
      # build 46a (live d44 item 3): a read during a take is answered, and says the take's History group was not a gate
      '    if(bridge_edit::readDuringTake())fputs("\\"recording\\":true,\\"read_during_take\\":true,\\"history_group_of_take_not_a_read_gate\\":true,",f);\n')
body=body[:_hdr_at+len(_hdr)]+_rec+body[_hdr_at+len(_hdr):]
# report-only read, SEH-guarded (a host-less test process or a missing transport reads as "not recording")
# build 42 (d40 live): readNativeTransport writes *error unconditionally; the build-40 nullptr faulted inside the __try,
# so every read said 'not recording' and the recording flag was never emitted. A real error slot is passed now.
_rec_fn='static bool bridgeRecordingNow(){__try{NativeTransportState s{};const char* e=nullptr;return readNativeTransport(s,&e)&&s.recording;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}\n'
body=body.replace(_batch_marker,_rec_fn+_batch_marker,1)
# Build 41 (live d38 A): writeSnapshot wrapper -- closed-project receipt release before every op (bookkeeping only,
# never while tainted or inside a transaction), and the ledger records which project each new receipt belongs to.
_inner='static void writeSnapshotInner(FILE* f,unsigned long long id,const char* op){'
_wrap=('static void writeSnapshotInner(FILE* f,unsigned long long id,const char* op);\n'
       'static void writeSnapshot(FILE* f,unsigned long long id,const char* op){\n'
       # D91: job polling during a nested progress dialog must not enter the transport, project or receipt ledger.
       '    if(!strncmp(op,"inspect_track_preset_job:",25)){fprintf(f,"{\\"id\\":%llu,\\"pid\\":%lu,\\"thread\\":%lu,\\"protocol\\":1,",id,GetCurrentProcessId(),GetCurrentThreadId());track_preset_native::query(f,op+25);return;}\n'
       '    if(track_preset_native::busyReply(f,id))return;\n'
       # build 49 (R70): a top-level request never starts inside a read stretch left open by a fault
       # build 57 (R100): an off-thread or between-request guarded release fault taints BEFORE any write runs
       '    const unsigned long long releaseFaultEpochBefore=bridgeHostRefPolicy().faultEpoch.load();\n'
       '    if(releaseFaultEpochBefore>bridgeHostRefPolicy().lastReportedFaultEpoch.load())bridge_transaction::tainted()=true;\n'
       '    const bool readCacheReset=!bridge_edit::txr().on&&bridge_edit::itemDepth()==0&&nativeReadCacheForceReset();\n'
       # build 46 (d44 item 8): a standalone write may end in ":retain=1" -- stripped here, new receipts retired after
       '    std::string retainOp;bool retainForce=false;const bool retainAsked=!bridge_edit::txr().on&&bridge_transaction::retainSuffix(op,retainOp,&retainForce);\n'
       '    if(retainAsked)op=retainOp.c_str();\n'
       # build 51: one position convention -- tick / bars.beats values of position and length keys become canonical seconds
       '    std::string positionOp;positionWireNormalizeOp(op,positionOp);if(positionWireState().rewritten)op=positionOp.c_str();\n'
       '    bridge_edit::PendingList retainBefore;const bool retainHave=retainAsked&&bridge_edit::pendingHook()&&bridge_edit::pendingHook()(retainBefore);\n'
       '    const bool ledgerOn=!bridge_transaction::taintRefuses(op)&&!bridge_edit::txr().on&&!bridge_edit::fault().any;\n'
       '    const bool ledgerWrite=ledgerOn&&!bridge_transaction::readOnlyOp(op);\n'
       '    bridge_edit::PendingList ledgerBefore;bool ledgerHave=false;\n'
       '    if(ledgerOn)bridgeLedgerSweep();\n'
       '    uintptr_t ledgerRootBefore=0;\n'
       '    if(ledgerWrite){ledgerHave=bridgeLedgerPending(&ledgerBefore);ledgerRootBefore=bridgeLedgerCurrentRoot();}\n'
       # build 42 (d40 live, owner: recording never blocks): one transport read per write; saved/restored for items
       '    const bool recordingBefore=bridge_edit::recordingWrite();\n'
       '    bridge_edit::recordingWrite()=!bridge_transaction::readOnlyOp(op)&&bridgeRecordingNow();\n'
       '    const bool readTakeBefore=bridge_edit::readDuringTake();\n'
       '    bridge_edit::readDuringTake()=bridge_transaction::registryReadOnlyOp(op)&&bridgeRecordingNow();\n'
       # build 45 (d42 live item 4): a standalone write that pushes ONE History entry registers it for fold
       '    const bool foldStandalone=ledgerWrite&&bridge_transaction::standaloneFoldCandidate(op);\n'
       '    bridge_transaction::StandaloneTop foldTop;if(foldStandalone)foldTop=bridge_transaction::standaloneTopBefore();\n'
       '    const unsigned long long windowFaultsBefore=nativeWindowLastFault.count,windowHostFaultsBefore=nativeWindowLastFault.hostCount;\n'
       '    writeSnapshotInner(f,id,op);\n'
       # build 57: mark provably zero-host-effect pre-submit refusals explicitly
       '    if(!bridge_edit::fault().any)bridge_transaction::appendProvenZeroEffect(f);\n'
       # build 55 (Round 22 HIGH): receipts the ledger resolved because their project closed, reported once
       '    bridgeAppendClosedProjectReport(f);\n'
       # build 56 (R93): a guarded host-reference release fault is reported in this reply and taints the bridge
       '    {const std::string releaseFault=bridgeHostRefFaultMember(releaseFaultEpochBefore);if(!releaseFault.empty()){bridge_transaction::appendReplyMembers(f,releaseFault.c_str());bridge_transaction::tainted()=true;}}\n'
       '    if(strcmp(op,"status")==0)bridge_transaction::appendReplyMembers(f,bridgeHostRefStatusMember().c_str());\n'
       # build 54 (item 3): tick read-back of project-seconds positions in the reply of a parts/audio/marker/transport/export op
       '    if(!bridge_edit::fault().any)positionReplyTickReadback(f,op);\n'
       # build 54.1 (Round 21 MEDIUM): a cached-read-window fault is reported with its code and address; one inside host
       # code (not this DLL) blocks further writes until Cubase restarts, as transactions do after an unknown-state fault
       '    {const std::string windowFault=nativeWindowFaultMember(windowFaultsBefore,windowHostFaultsBefore);if(!windowFault.empty()){bridge_transaction::appendReplyMembers(f,windowFault.c_str());if(nativeWindowLastFault.hostCount!=windowHostFaultsBefore&&!bridge_edit::txr().on)bridge_transaction::tainted()=true;}}\n'
       '    if(readCacheReset)bridge_transaction::appendReplyMembers(f,",\\"read_cache_reset_after_fault\\":true");\n'
       '    if(foldStandalone&&!bridge_edit::fault().any)bridge_transaction::standaloneRegister(f,foldTop);\n'
       '    if(retainAsked)bridge_transaction::retainNewReceipts(f,retainBefore,retainHave,retainForce);\n'
       '    bridge_edit::recordingWrite()=recordingBefore;\n'
       '    bridge_edit::readDuringTake()=readTakeBefore;\n'
       # build 42 (R11): a host fault recorded by ANY standalone write (sehFilter) taints the bridge, as a transaction does
       '    if(bridge_edit::fault().any&&!bridge_edit::txr().on)bridge_transaction::tainted()=true;\n'
       # build 42 (R10): new receipts belong to the project active BEFORE the op, recorded only if the op did not switch
       # projects (root before == root after); otherwise they are not recorded and never auto-released
       '    if(ledgerHave&&!bridge_receipt_ledger::state().disabled&&!bridge_edit::fault().any){bridge_edit::PendingList ledgerAfter;if(bridgeLedgerPending(&ledgerAfter)){const uintptr_t ledgerRootAfter=bridgeLedgerCurrentRoot();bridge_receipt_ledger::observe(ledgerBefore,ledgerAfter,ledgerRootBefore==ledgerRootAfter?ledgerRootBefore:0);}}\n'
       '}\n')
assert body.count(_batch_marker)==1
body=body.replace(_batch_marker,_wrap+_inner,1)

if 'bridgeDir=desktop_mailbox::root();' not in body:
    raise SystemExit('Private mailbox missing.')
body = body.replace('crud_candidate_v1', 'multi_candidate_v1')
anchor = '#include "plugins-v2/inspect_insert_parameters.inc"'
assert anchor in body
body = body.replace(anchor, anchor + '\n'
                    # The whole-bridge build defines this BEFORE pulling in any component, so a
                    # component that includes another one in order to compile standalone can skip that
                    # include here. `domain_scan.inc` does exactly that on purpose (its offline test
                    # compiles it alone), and without this signal the file it re-includes --
                    # `crud_bridge.inc` -- is pulled in twice and the whole build dies on
                    # `bridgeDir`/`liveBroker`/`bridgeTimer`/`bridgeThread` being redefined. That broke
                    # every lane at once, so the signal lives here rather than in a comment asking
                    # people to remember the ordering.
                    + '#define CODEX_BRIDGE_WHOLE 1\n'
                    + '#define MIXER_SCENE_BUILD_ID "__BRIDGE_BUILD_ID__"\n'
                    + '\n'.join(f'#include "{name}"' for name in components))
_tick_anchor = '        hostDialogLeaseTick();\n    }\n    if(bridgeBusy){'
assert body.count(_tick_anchor) == 1, 'bridgeTick lease block not found; the UI lane hook cannot be placed'
# The UI lane is served on EVERY tick, before the busy early-return: that is the whole point of it.
body = body.replace(_tick_anchor, '        hostDialogLeaseTick();\n    }\n    p2_ui::laneTick();\n    if(bridgeBusy){', 1)
body = body.replace('#include "transport_native.inc"',
    '#ifdef CUBASE_BRIDGE_TEST\nstatic void* transportTestObject=nullptr;\n#endif\n#include "transport_native.inc"')
_ticket2r_ops = [('move_insert_slot_to_empty', 'Empty'), ('reorder_insert_slot', 'Reorder'), ('retain_insert_slot_move', 'Retain'), ('undo_insert_slot_move', 'Undo'), ('reconcile_insert_slot_move', 'Reconcile')]
operations = ['instrument_preset_state', 'insert_plugin_suppress_editor_window', 'load_instrument_suppress_editor_window', 'retain_scoped_plugin_load', 'undo_scoped_plugin_load', 'clear_scoped_plugin_slot', 'open_plugin_editor', 'close_plugin_editor', 'inspect_plugin_editor', 'inspect_plugin_drop_targets', 'drop_file_on_plugin_editor', 'observe_plugin_file_drop', 'inspect_plugin_windows', 'dismiss_plugin_dialog', 'drive_plugin_editor', 'inspect_plugin_editor_input', 'observe_plugin_file_activity', 'transaction', 'apply_to_set', 'inspect_registered_parameters', 'inspect_plugin_parameter_values', 'inspect_plugin_program_lists', 'insert_plugin_preset_state', 'retain_insert_plugin_preset_state', 'undo_insert_plugin_preset_state', 'transport_status', 'transport_play', 'transport_stop',
               'insert_plugin', 'remove_tool_plugin', 'retain_tool_plugin', 'clear_insert_plugin', 'inspect_insert_slot_controls', 'set_insert_slot_bypass', 'retain_insert_slot_bypass', 'undo_insert_slot_bypass', 'inspect_insert_slot_power', 'set_insert_slot_power', 'retain_insert_slot_power', 'undo_insert_slot_power',
               'inspect_strip_slot_controls', 'set_strip_slot_bypass', 'retain_strip_slot_bypass', 'undo_strip_slot_bypass',
               'inspect_strip_slot_power', 'set_strip_slot_power', 'retain_strip_slot_power', 'undo_strip_slot_power',
              'transport_phrase_begin', 'inspect_transport_playback', 'set_transport_playback', 'transport_return_to_zero', 'test_plugin_insert_restore',
              'inspect_native_transport_positions', 'set_transport_position', 'set_transport_locators',
              'test_midi_raw_events_undo', 'demo_rename_keep', 'demo_folder_keep', 'demo_midi_keep',
              'inspect_part_time', 'inspect_time_descriptors', 'insert_midi_notes', 'insert_midi_cc',
              # The keep form's other end. Advertised as its own operation because it IS one: the
              # `KEEP|` flag lives inside `insert_midi_notes`'s existing payload (so the insert needs
              # no new advertisement), while popping the retained entry is a separate request against
              # the project history and needs its own name on the wire. An operation that is routed but
              # not advertised is this repository's most-repeated self-inflicted defect: the client
              # refuses it with a message that reads exactly like a host refusal.
              'insert_midi_notes_undo',
              'query_command_state', 'dispatch_command', 'set_channel_parameter', 'inspect_tempo',
              # The GRID-FIRST tempo map. Advertised because an operation that is routed but not
              # advertised is this repository's most-repeated self-inflicted defect: the client
              # refuses it with a message that reads exactly like a host refusal.
              'inspect_tempo_walk', 'inspect_tempo_map', 'inspect_tempo_owner_walk',
              # P3-a: the MUSICAL GRID, the first read-only operation whose answer is in tick units
              # rather than seconds. Advertised because an operation that is routed but not advertised
              # is this repository's most-repeated self-inflicted defect -- and because the client
              # validates the name against its OWN table before the host ever sees it.
              'inspect_time_grid', 'add_time_signature_event', 'edit_time_signature_event', 'delete_time_signature_event', 'retain_time_signature_edit', 'undo_time_signature_edit', 'acknowledge_unverified_time_signature_edit',
              # The quantize grid via the project/model layer (no Quantize panel needed).
              'inspect_quantize_grid_project',
              'inspect_tempo_controller', 'inspect_tempo_self', 'inspect_tempo_self_slots', 'inspect_instrument_slot', 'inspect_track_creation_palette', 'inspect_project_track_color', 'track_view_visibility', 'set_project_track_color', 'retain_track_color_edit', 'undo_track_color_edit', 'acknowledge_unverified_track_color_edit', 'inspect_track_creation_configurations', 'inspect_project_track_channel_settings', 'inspect_project_track_channel_settings_batch', 'set_project_track_channel_settings', 'inspect_project_track_mixer_identity', 'create_tracks', 'undo_created_tracks', 'create_track_factory', 'undo_bridge_track', 'inspect_tempo_editor', 'inspect_tempo_windows', 'inspect_tempo_image', 'inspect_tempo_value', 'inspect_tempo_predicate_abi', 'inspect_tempo_self_verify', 'inspect_mixer_scopes', 'inspect_mixer_section_parameters', 'plan_strip_parameter_group', 'apply_strip_parameter_group', 'discard_owned_empty_strip_group', 'plan_strip_group_baseline_rollback', 'plan_strip_parameter_group_keep', 'apply_strip_group_baseline_rollback', 'apply_strip_parameter_group_keep', 'inspect_strip_processing_state_difference', 'capture_strip_processing_state', 'seal_strip_processing_state', 'restore_strip_processing_state', 'release_strip_processing_state', 'replace_nonempty_strip_module', 'restore_nonempty_strip_module', 'retain_nonempty_strip_module', 'clear_strip_module', 'retain_strip_module_clear', 'undo_strip_module_clear', 'clear_instrument_slot', 'reconcile_instrument_slot_clear', 'load_empty_strip_module', 'restore_empty_strip_module', 'inspect_strip_module_menu_identity', 'inspect_strip_module_options', 'inspect_project_native_coordinates', 'inspect_midi_native_coordinate', 'inspect_midi_native_coordinates', 'inspect_midi_time_canonicalization', 'inspect_strip_plain_conversion', 'inspect_mixer_parameter_plain_values', 'inspect_mixer_parameter_display_values', 'inspect_mixer_parameter_options', 'inspect_instrument_note_expression_types', 'inspect_instrument_note_expression_values', 'inspect_mixer_parameter_normalized_samples', 'ensure_plugin_parameter_automation_lane', 'inspect_strip_module_selection', 'set_strip_eq_alias_parameter', 'restore_strip_eq_alias_parameter_edit', 'inspect_strip_eq_owner', 'inspect_strip_standard_parameters', 'inspect_strip_parameter_options', 'set_strip_parameter', 'restore_strip_parameter_edit',
              'inspect_midi_part_events', 'inspect_broker_uid', 'probe_event_value',
              # The DOUBLE-valued sibling of `probe_event_value`. Advertised because an operation
              # that is routed but not advertised is this repository's most-repeated self-inflicted
              # defect -- and because `PARAMETER-POSITIONS-CC.md` records the CC value WRITE entry as
              # `[候选]` precisely because it had never been exercised live: this is the operation
              # that exercises it, so a caller must be able to reach it.
              'probe_event_value_double',
              # The read leg's primitive: [view+off, view+off+len) as classified bytes. Advertised
              # because an operation that is routed but not advertised is this repository's
              # most-repeated self-inflicted defect -- and because the whole point of this one is
              # that a caller can ask for bytes at an offset no existing accessor covers.
              'dump_object_bytes',
              'inspect_plugin_handler_qi', 'inspect_plugin_parameters', 'set_plugin_parameter', 'set_plugin_parameters', 'set_instrument_parameter', 'settle_instrument_parameter',
              'inspect_object_parameters', 'set_tempo', 'set_fixed_tempo', 'edit_tempo_node', 'add_tempo_node', 'delete_tempo_node', 'retain_tempo_edit', 'undo_tempo_edit', 'retain_tempo_change', 'undo_tempo_change', 'retain_midi_tempo_curve_type', 'acknowledge_unverified_tempo_edit',
              'test_tempo_native',
              'inspect_host_dialogs', 'inspect_host_children', 'set_host_control', 'press_host_control', 'set_host_control_handle', 'press_host_control_handle',
              # Domain 16 (markers_arranger).
              'inspect_markers', 'marker_locate', 'marker_create', 'marker_rename',
              # Domain 16, the CYCLE and ARRANGER half. `marker_locate:sweep=1` reports cycle-marker
              # contents as NOT COVERED; `cycle_marker_locate` covers them with two independent
              # readers, `cycle_marker_create` verifies an insert with a cursor-only sweep, and
              # `arranger_census` answers the whole Arranger surface in one request because the
              # command bus is shared by six agents and 27 separate queries is not a measurement
              # anyone can afford. `inspect_cycle_markers` is the read-only member.
              'inspect_cycle_markers', 'cycle_marker_locate', 'cycle_marker_create',
              'arranger_census',
              # Domain 19 (logical_editing), the preset half. The editor half is measured unreachable
              # through the UI: every visible Cubase window exposes zero pressable or writable
              # descendants, and a panel-class window answers total_descendants:0 while the main window
              # answers 1 -- so that zero has discriminating power and is not a census miss.
              'logical_preset_census', 'process_logical_preset', 'logical_preset_confirm',
              # Domain 19 (logical_editing), the QUANTISE half. Advertised because an operation that
              # is routable but not advertised is this repository's most-repeated self-inflicted
              # defect: the client refuses it with a message that reads exactly like a host refusal.
              'preview_remove_project_tracks', 'remove_project_tracks', 'inspect_track_remove_receipt', 'reconcile_track_removal', 'undo_track_removal', 'retain_track_removal', 'preview_remove_tracks_any', 'remove_tracks_any', 'inspect_project_history_tops', 'edit_midi_tempo_curve_type', 'undo_midi_tempo_curve_type', 'inspect_strip_state_module_identity', 'inspect_strip_acquired_controller_state', 'inspect_midi_tempo_owner_provider', 'retain_cc_curve_result', 'retain_midi_part_start', 'inspect_plugin_parameter_context_menu', 'inspect_mixer_automation_parameter_bindings', 'inspect_project_read_batch', 'create_owned_plugin_automation_lane', 'ensure_channel_volume_automation_lane', 'inspect_channel_automation_lane', 'ensure_channel_automation_lane', 'retain_channel_automation_lane', 'undo_channel_automation_lane', 'reconcile_channel_automation_lane', 'inspect_channel_automation_lane_receipt', 'preview_channel_automation_points', 'edit_channel_automation_points', 'undo_channel_automation_points', 'redo_channel_automation_points', 'retain_channel_automation_points', 'reconcile_channel_automation_points', 'edit_channel_automation_curve', 'retain_channel_automation_curve', 'undo_channel_automation_curve', 'reconcile_channel_automation_curve', 'preview_plugin_automation_points', 'edit_plugin_automation_points', 'edit_plugin_automation_curve', 'inspect_plugin_automation_lanes', 'inspect_editor_fresh_part_role_diagnostic', 'inspect_editor_fresh_part_association', 'inspect_native_project_activation_gate', 'inspect_native_project_path', 'activate_native_project', 'inspect_native_project_receipt_owners', 'recover_native_project_receipt_owner', 'inspect_native_project_activation', 'inspect_native_window_controllers', 'inspect_detached_repeat_action', 'inspect_native_repeat_recipient_scope', 'inspect_project_part_selection', 'inspect_project_selected_objects', 'inspect_plugin_engine_scan_state', 'rescan_plugin_engine', 'inspect_plugin_manager_scan_state', 'rescan_plugin_manager', 'inspect_semantic_binding_descriptors', 'inspect_semantic_window_interfaces', 'inspect_project_arrange_owned_views', 'repeat_selected_project_part', 'inspect_project_repeat_parts', 'undo_observed_project_part_history', 'cancel_semantic_repeat_dialog', 'cancel_semantic_audio_import_options_dialog', 'set_semantic_audio_import_options_values', 'preview_semantic_mixdown_native_range', 'apply_semantic_mixdown_native_range', 'set_semantic_mixdown_filename_range', 'trigger_semantic_mixdown_audio_export', 'accept_semantic_audio_import_options_dialog', 'close_semantic_parameter_window', 'retain_audio_event_geometry_owned', 'inspect_audio_event_source_files', 'inspect_audio_musical_state', 'inspect_receipt_ledger', 'fold_history_entries', 'read_batch', 'inspect_audio_events_all', 'restore_parked_receipt', 'inspect_audio_clip_tempo', 'set_audio_clip_original_tempo', 'undo_audio_clip_original_tempo', 'retain_audio_clip_original_tempo', 'set_audio_musical_mode', 'inspect_mixconsole_history', 'undo_mixconsole_step', 'redo_mixconsole_step', 'inspect_audio_event_geometry', 'delete_audio_events', 'inspect_audio_event_properties', 'edit_audio_event_properties', 'inspect_audio_event_fades', 'edit_audio_event_fades', 'create_crossfade', 'inspect_crossfade_receipt', 'retain_crossfade', 'undo_crossfade', 'acknowledge_unverified_crossfade', 'inspect_audio_event_fades_receipt', 'retain_audio_event_fades', 'undo_audio_event_fades', 'acknowledge_unverified_audio_event_fades', 'inspect_audio_event_properties_receipt', 'retain_audio_event_properties', 'undo_audio_event_properties', 'acknowledge_unverified_audio_event_properties', 'duplicate_audio_event', 'split_audio_event', 'inspect_split_audio_event_receipt', 'retain_split_audio_event', 'undo_split_audio_event', 'acknowledge_unverified_audio_event_split', 'inspect_duplicate_audio_event_receipt', 'retain_duplicate_audio_event', 'undo_duplicate_audio_event', 'acknowledge_unverified_audio_event_duplicate', 'inspect_deleted_audio_events_receipt', 'retain_deleted_audio_events', 'undo_deleted_audio_events', 'acknowledge_unverified_audio_event_delete', 'edit_audio_event_geometry', 'undo_audio_event_geometry', 'redo_audio_event_geometry', 'retain_audio_event_geometry', 'inspect_audio_event_geometry_receipt', 'inspect_audio_event_context_comparison', 'inspect_midi_edit_context_snapshot', 'inspect_midi_part_endpoint_frames', 'inspect_midi_part_length_plan', 'inspect_selected_piano_note_overlap_commands', 'remove_selected_piano_note_overlaps', 'inspect_selected_piano_note_functions', 'apply_selected_piano_note_function', 'undo_selected_piano_note_function', 'redo_selected_piano_note_function', 'retain_selected_piano_note_function', 'inspect_selected_piano_note_function_receipt', 'inspect_piano_note_time_commands', 'edit_selected_piano_note_time', 'undo_selected_piano_note_time', 'redo_selected_piano_note_time', 'retain_selected_piano_note_time', 'inspect_selected_piano_note_time_receipt', 'quantize_selected_midi_notes', 'undo_quantize_selected_midi_notes', 'redo_quantize_selected_midi_notes', 'retain_quantize_selected_midi_notes', 'inspect_quantize_selected_midi_notes_receipt', 'stretch_midi_parts_content', 'inspect_midi_parts_stretch_receipt', 'undo_midi_parts_stretch', 'redo_midi_parts_stretch', 'retain_midi_parts_stretch', 'stretch_midi_part_content', 'undo_midi_part_stretch_content', 'redo_midi_part_stretch_content', 'retain_midi_part_stretch_content', 'inspect_midi_part_stretch_content_receipt', 'glue_midi_parts', 'undo_midi_parts_glue', 'redo_midi_parts_glue', 'retain_midi_parts_glue', 'inspect_midi_parts_glue_receipt', 'split_midi_part', 'export_midi_file_headless', 'import_midi_file_headless', 'retain_midi_file_import', 'undo_midi_file_import', 'reconcile_midi_file_import', 'acknowledge_midi_file_import', 'inspect_midi_part_split_preferences', 'undo_midi_part_split', 'redo_midi_part_split', 'retain_midi_part_split', 'inspect_midi_part_split_receipt', 'reconcile_midi_part_split', 'slip_midi_parts_by_delta', 'retain_midi_part_slip_delta', 'undo_midi_part_slip_delta', 'acknowledge_unverified_midi_part_slip_delta', 'move_midi_parts_by_delta', 'set_midi_parts_layer', 'query_midi_requests_unbounded', 'read_midi_parts', 'edit_midi_part_events', 'undo_midi_part_events', 'retain_midi_part_events', 'query_position_convention', 'inspect_midi_display_resolution', 'query_positions_bars_beats', 'resolve_plugin_parameter_display', 'set_project_midi_part_selection', 'size_midi_parts_moves_contents', 'edit_midi_part_geometry', 'undo_midi_part_geometry', 'redo_midi_part_geometry', 'retain_midi_part_geometry', 'inspect_midi_part_geometry_receipt', 'edit_midi_part_content', 'retain_midi_notes_batch_native_planned', 'inspect_midi_track_routing', 'inspect_midi_track_io', 'set_midi_track_io', 'midi_output_routing', 'vst_instrument_output_routing', 'inspect_instrument_track_state_returns', 'inspect_project_track_tree', 'inspect_project_track_row_selection', 'inspect_overview_track_rows', 'inspect_overview_track_page', 'inspect_overview_mixer_state', 'inspect_project_track_selection_receipt', 'restore_project_track_selection', 'retain_project_track_selection', 'preview_project_track_selection', 'set_project_track_selection', 'select_project_tracks_current', 'inspect_current_audio_import_selection', 'inspect_wav_file_preflight', 'preview_selected_tracks_new_folder', 'create_selected_tracks_new_folder', 'inspect_midi_part_lock_state', 'preview_delete_midi_parts','delete_midi_parts','inspect_deleted_midi_parts_receipt','control_deleted_midi_parts','preview_create_midi_part', 'create_midi_part', 'inspect_created_midi_part_receipt', 'control_created_midi_part', 'inspect_track_folder_receipt', 'undo_track_folder_creation', 'retain_track_folder_creation', 'inspect_root_track_names', 'rename_root_track', 'rename_track_by_ref', 'move_tracks_to_folder', 'reorder_project_tracks', 'retain_project_track_move', 'undo_project_track_move', 'acknowledge_unverified_project_track_move', 'inspect_marker_tracks', 'create_marker', 'edit_marker', 'delete_marker', 'retain_marker_edit', 'undo_marker_edit', 'acknowledge_unverified_marker_edit', 'retain_track_rename_by_ref', 'undo_track_rename_by_ref', 'acknowledge_unverified_track_rename_by_ref', 'undo_root_track_rename', 'retain_root_track_rename', 'reconcile_root_track_rename', 'inspect_piano_snap_type', 'set_piano_snap_type', 'inspect_piano_nudge_settings', 'prepare_piano_nudge_settings', 'choose_piano_nudge_option', 'set_piano_nudge_mode', 'restore_piano_nudge_settings', 'inspect_piano_grid_type', 'set_piano_grid_type', 'inspect_piano_length_quantize', 'set_piano_length_quantize', 'preview_piano_inspector_transpose', 'apply_piano_inspector_transpose', 'control_piano_inspector_transpose', 'preview_piano_length_modifiers', 'edit_piano_length_modifiers', 'control_piano_length_modifier', 'list_piano_length_modifier_receipts', 'inspect_piano_inspector_transpose_options', 'set_piano_inspector_transpose_configuration', 'inspect_piano_inspector_configuration', 'set_piano_inspector_configuration', 'inspect_piano_editor_values', 'set_piano_editor_values', 'inspect_piano_embedded_parameters', 'set_piano_tool', 'set_piano_tool_direct', 'set_quantize_gridtype', 'inspect_quantize_settings', 'configure_quantize_settings', 'configure_quantize_performance', 'set_quantize_includecontroller', 'inspect_semantic_binding_options', 'inspect_semantic_binding_class_lookup', 'test_semantic_repeat_binding_roundtrip', 'set_semantic_repeat_binding_value', 'inspect_existing_automation_points_batch', 'inspect_native_repeat_receiver_identity', 'inspect_existing_automation_points', 'edit_existing_automation_points', 'undo_existing_automation_points', 'redo_existing_automation_points', 'retain_existing_automation_points', 'reconcile_existing_automation_points', 'inspect_selection_context_registry', 'inspect_editor_selection_sources', 'inspect_mixer_automation_lane_candidates', 'inspect_midi_duration_staging', 'inspect_midi_tempo_owner_context', 'verify_and_retain_strip_module', 'inspect_strip_state_interfaces', 'edit_cc_envelope', 'undo_cc_envelope', 'edit_midi_part_start', 'undo_midi_part_start', 'edit_midi_part_length', 'undo_midi_part_length', 'redo_midi_part_length', 'retain_midi_part_length', 'insert_into_existing_midi_part', 'undo_existing_midi_part_insert', 'retain_existing_midi_part_insert', 'reconcile_existing_midi_part_insert', 'delete_existing_part_events', 'undo_existing_part_event_delete', 'retain_existing_part_event_delete', 'inspect_existing_part_delete_recovery', 'release_existing_part_delete_partial', 'inspect_midi_part_normal_left_plan', 'inspect_editor_active_part_context', 'inspect_editor_event_selection', 'set_editor_event_selection', 'preview_piano_selection_action', 'apply_piano_selection_action', 'restore_editor_event_selection', 'release_editor_event_selection', 'undo_midi_part_normal_left', 'redo_midi_part_normal_left', 'retain_midi_part_normal_left', 'inspect_automation_owner_gate_interfaces', 'inspect_automation_gain_conversion_reference', 'convert_automation_volume_values', 'inspect_channel_owned_automation', 'inspect_channel_automation_keys', 'edit_midi_part_normal_left', 'inspect_editor_owned_selection_views', 'inspect_part_event_selection', 'inspect_cc_curve_shape', 'inspect_cc_curve_diagnostic', 'inspect_midi_notes', 'inspect_midi_time_context', 'edit_midi_note_time', 'undo_midi_note_time_edit', 'edit_midi_event_values', 'undo_midi_event_values_edit', 'edit_midi_controller_event', 'undo_midi_controller_edit', 'inspect_midi_event_channels', 'edit_midi_event_channel', 'undo_midi_event_channel_edit', 'edit_midi_note_release', 'undo_midi_note_release_edit', 'edit_midi_notes_batch_native_planned', 'undo_midi_notes_batch_native_planned', 'edit_midi_notes_batch', 'undo_midi_notes_batch_edit', 'edit_linked_midi_event_times','edit_linked_midi_event_fields', 'edit_exclusive_midi_event_channels', 'retain_exclusive_midi_event_channels', 'undo_exclusive_midi_event_channels','edit_linked_note_cc_values', 'edit_linked_note_mute', 'inspect_midi_part_linked_cohort', 'inspect_musical_insert_target','inspect_midi_family_context_snapshot','insert_midi_family_into_existing_part', 'edit_piano_note_trim','restore_midi_family_fields_undo_order','control_midi_family_order_compensation', 'edit_midi_family_fields','control_midi_family_fields', 'edit_midi_family_values_batch','inspect_midi_family_values_batch','control_midi_family_values_batch', 'edit_midi_family_word', 'undo_midi_family_word_edit', 'inspect_midi_event_families', 'quantize_probe_insert', 'quantize_dispatch',
              'quantize_confirm', 'quantize_probe_cleanup',
              # Domain 12 (instruments).
              'inspect_instrument_load', 'load_instrument', 'unload_instrument', 'inspect_quantize_command_recipients', 'prepare_plugin_sidechain_sender', 'restore_plugin_sidechain_send_destination', 'inspect_plugin_sidechain_activation', 'set_plugin_sidechain_activation', 'inspect_plugin_sidechain_endpoints', 'assign_plugin_sidechain_send', 'release_plugin_sidechain_snapshot', 'assign_mixer_routing_destination', 'prepare_mixer_routing_destinations', 'inspect_mixer_routing_destinations', 'inspect_mixer_channel_state', 'inspect_mixer_controls_state', 'set_mixer_volume_db', 'set_mixer_field_raw', 'inspect_mixer_field_raw', 'set_mixer_solo_transition',
              # Domain 26 (edit_selection). One read-only state read plus the mutations it can and cannot
              # confirm; the unconfirmable ones are separate operations so a caller cannot mistake them
              # for verified edits.
              'inspect_edit_state', 'select_all_objects', 'invert_object_selection', 'zoom_view',
              'set_snap', 'set_snap_type', 'set_grid_type', 'select_tool',
              # Domain 26, the RANGE half. A boolean selection gate cannot say WHERE a selection
              # starts or ends, which is why "range selection" was listed in the domain's gap text
              # while the object half was implemented. `inspect_selection_range` reports the pair as
              # two seconds values and `select_range` is the command family that changes it.
              'inspect_selection_range', 'select_range',
              # Domain 26, the MOVEMENT half. `nudge_census` is the READ-ONLY half (it reports the grid
              # context and the step alternatives a nudge would use) and `nudge` is the carrier that
              # makes the grid observable at all. Both are advertised here, routed above the allow-list,
              # and named IN the allow-list; the assertion after the generated file is written checks
              # all three against that file rather than against this list's intent.
              #
              # `nudge`, NOT `nudge:`. THE COLON CAUSED A 112-vs-111 DISAGREEMENT and the fault is
              # worth recording because no single reader could see it. Three readers answer "what does
              # the host advertise" with different character classes: the generator's own emitted array
              # is read with `[^"]*` (a colon is accepted), while `capability_manifest.advertised()`
              # matches `[a-z0-9_]+` (a colon can never match). So this ONE entry was counted by two
              # readers and silently dropped by the third, and the totals differed by exactly one --
              # which is the shape that made the nudge incident possible. The colon is a ROUTE detail:
              # `nudge:` stays a prefix match in the dispatch chain AND in the allow-list, where it is
              # what makes `nudge:cursor_right` reachable. The ADVERTISED name is the bare operation,
              # like `insert_midi_cc` and `insert_plugin` beside it.
              'nudge_census', 'nudge',
              # The vendor door: the host's own object model, read and written through the in-host
              # MIDI Remote driver.
              'host_object_send', 'inspect_host_root', 'host_object_drain', 'host_object_status',
              # The host's own menu: read it, and invoke one slot from inside the host.
              'invoke_host_menu_path', 'open_project_save_as', 'inspect_host_menu_owners', 'inspect_host_menu', 'invoke_menu_slot', 'inspect_menu_slots', 'inspect_class_registry',
              # b64/b65: one bounded read-only pin read for the MediaBay previewer class name
              # (see research/bridge-relocated/previewer-class-pin.inc and
              # _dsh/TASK-LEDGER.md). Listed here so the ADVERTISED array carries it too -
              # an operation that only exists in the dispatcher is invisible to every client
              # that gates on `diagnostic_operations`.
              'inspect_previewer_class_pin',
              'inspect_media_browser_selected_path',
              'track_preset_native', 'inspect_track_preset_job',
              'inspect_selected_media_preset_resource',
              'inspect_media_browser_results',
              'inspect_media_browser_search', 'set_media_browser_search',
              'inspect_media_browser_interaction', 'set_media_browser_result_selection', 'set_media_browser_audio_preview',
              'open_host_dialog', 'renew_host_dialog_lease', 'inspect_host_dialog_lease',
              # The input side, READ ONLY: what the host's own hit test finds under the pointer. It is
              # advertised because the whole point is that a caller can ask "what did I just press"
              # while looking at the host -- and because an operation that exists but is not advertised
              # is this repository's most-repeated self-inflicted defect.
              'inspect_host_input',
              # Domain 24 (control_room). Three operations, and the split is not cosmetic: `paths` is a
              # static in-process table with no driver traffic, `read` validates and queues exactly one
              # read-only bind, and `write` is the only one that can change a value. A single
              # `control_room` operation carrying an optional write would make the read-only tool and
              # the mutating tool the same wire, and the MCP surface has to be able to say which is
              # which.
              'control_room_paths', 'control_room_read', 'control_room_write',
              # Domains 21/22/23/29 (render_export, video, surround, extensions). A read-only,
              # channel-free census: one request answers one domain's whole command list plus the
              # bridge's own enforcement verdict per row. Advertised because an operation that is
              # routed but not advertised is this repository's most-repeated self-inflicted defect --
              # the client refuses it with a message that reads exactly like a host refusal.
              'inspect_domain_commands',
              # Domains 7/8 (audio_editing, audio_time_pitch). READ ONLY, channel-free: it needs the
              # project object and the generic event interface, and nothing from the mixer tree. The
              # colon form carries `depth=`, which is why it is advertised with its payload form and
              # why its dispatch route below uses the `op[N]==':'?op+N+1` shape -- the form the
              # earlier `inspect_instrument_slot` route got wrong by comparing one character short,
              # which silently dropped the argument on every call.
              'inspect_event_times',
              # Domains 17/18/20/28 (chords, score, pool_mediahay, app_settings). READ ONLY,
              # channel-free, zero virtual calls: a pointer walk of the class registry's own by-name
              # map plus a window census, so a caller can see which of the classes these four domains
              # name are actually REGISTERED in the running build. The colon form carries
              # `domain=`/`needles=`, which is why it is advertised with its payload form and why its
              # route uses the `op[N]==':'?op+N+1` shape.
              'inspect_registration_state',
              # ---------------------------------------------------------------------------------
              # THE THIRTEEN OPERATIONS THAT USED TO BE ADVERTISED BY THE TEMPLATE INSTEAD OF HERE.
              #
              # `body` is `crud_bridge.inc` (line 246), and that file carries its OWN
              # `diagnostic_operations` array at its line 57. The injection below replaced the FIRST
              # occurrence -- the template's -- so the emitted advertisement was
              # `13 from the template` + `95 from this list` = 108. The two halves were never
              # reconciled, which meant THIS LIST WAS A PARTIAL SOURCE OF TRUTH: anyone reading it to
              # answer "what does the bridge advertise" was short by thirteen, and anyone adding an
              # operation by editing only this list would have been right by accident.
              #
              # It was invisible because the total looked correct. It was found by reconciling the
              # generated `.inc` against this list (`_inv/advertised.py`), which only became possible
              # after that reader was repaired: it had been matching a hard-coded line number and
              # silently returning an empty list, so the comparison read `nothing vs nothing`.
              #
              # MOVING THEM HERE IS NOT A RENAME. The template must still DISPATCH them -- its route
              # arms are untouched -- but only this list may DECIDE what is advertised, so that one
              # place answers the question and a mismatch becomes a build error instead of a silent
              # difference. The assertion below enforces exactly that.
              'inspect_insert_parameters', 'test_track_create_undo', 'inspect_nested_project',
              'test_project_rename_undo', 'inspect_project_history', 'inspect_native_note_expression_census', 'inspect_native_note_expression_time_qualification', 'edit_native_note_expression_point_collection', 'initialize_native_note_expression_storage', 'initialize_native_note_expression_storage_multi', 'add_native_note_expression_parameter_to_existing_stream', 'edit_native_note_expression_point_fields', 'edit_native_note_expression_values', 'inspect_native_note_expression_values_receipt', 'undo_native_note_expression_values', 'retain_native_note_expression_values', 'reconcile_native_note_expression_values', 'create_native_note_expression_pan_one_shot', 'inspect_native_note_expression_pan_receipt', 'undo_native_note_expression_pan_one_shot', 'reconcile_native_note_expression_pan_receipt', 'inspect_project_history_command_tree', 'inspect_command_states',
              'inspect_mapped_parameters', 'inspect_project', 'inspect_project_objects',
              'list_native_commands', 'probe_note_factory', 'inspect_mixer', 'inspect_plugins']
# THE ARRAY IS REPLACED, NOT PREPENDED TO. The template (`crud_bridge.inc:57`) carries its own
# thirteen operations, and the old `body.replace(marker, marker + list, 1)` left them in place ahead of
# the injected ones -- so the emitted array was the concatenation of two lists and both facts held at
# once: the total looked right, and `operations` was incomplete. Folding those thirteen into the list
# above makes this replacement the ONLY thing that decides what is advertised; the slice below removes
# whatever the template said, so the list and the emission cannot disagree.
operations.extend(name for name,_ in _ticket2r_ops)
operations.extend(name for name,_,_ in _batch_a_meters)
operations.extend(name for name,_ in _batch_a_wav_ops)
_ticket5_ops = ['save_native_project', 'save_project_copy', 'open_native_project']
operations.extend(_ticket5_ops)
_ticket4_ops = ['start_headless_audio_export', 'poll_headless_audio_export', 'cancel_headless_audio_export', 'inspect_headless_audio_export_signal_path', 'start_render_in_place', 'retain_render_in_place', 'undo_render_in_place', 'reconcile_render_in_place']
operations.extend(_ticket4_ops)
_p2_ui_ops = ['ui_status', 'ui_windows', 'ui_press', 'ui_set_text', 'ui_close', 'ui_capture', 'ui_input', 'ui_command', 'ui_activate', 'ui_active_window']
operations.extend(_p2_ui_ops)
_MARKER = '\\"diagnostic_operations\\":['
_adv_start = body.index(_MARKER) + len(_MARKER)
_adv_end = body.index(']', _adv_start)
_template_ops = [tok for tok in re.findall(r'\\"([^\\"]*)\\"', body[_adv_start:_adv_end]) if tok]
# COMMAS BETWEEN ITEMS, NOT AFTER EACH ONE. The previous form was
# `''.join(f'\\"{op}\\",' for op in operations)`, which puts a comma after the LAST item too, so the
# emitted array ended `..."inspect_plugins",]` -- an illegal trailing comma, and because it is the
# `status` reply's own advertisement array, EVERY client's first call came back as
# `reply_not_json (Illegal trailing comma before end of array: line 1 column 2484, char 2483)`.
# The guard below did not catch it: it compares the PARSED TOKENS, and `re.findall` of quoted strings
# is blind to a stray separator. A check on items cannot see a fault in the punctuation between them.
body = (body[:_adv_start]
        + ','.join(f'\\"{op}\\"' for op in operations)
        + body[_adv_end:])

# THE EMITTED ADVERTISEMENT MUST BE EXACTLY THIS LIST, AND THAT IS NOW CHECKED RATHER THAN ASSUMED.
# Before this assertion the emitted array was two lists nobody compared, so "add the operation to
# `operations`" was a rule that worked for the wrong reason. This check is what keeps ONE place
# answering the question: a future operation advertised only by a template, or a template array that
# reappears, fails the build with both sides named instead of silently changing what the host tells
# its clients it can do.
_emitted = [tok for tok in re.findall(r'\\"([^\\"]*)\\"', body[_adv_start:body.index(']', _adv_start)])
            if tok]
# AND THE TEXT MUST BE LEGAL JSON, which is a different question from "are the items the same list".
# Both are asserted because the trailing-comma defect passed the item comparison above while making
# the `status` reply unparseable for every client (measured: char 2483 on build BAC240597304873C).
_adv_text = body[_adv_start:body.index(']', _adv_start)]
try:
    json.loads('[' + _adv_text.replace('\\"', '"') + ']')
except ValueError as _exc:
    raise SystemExit(
        'the emitted `diagnostic_operations` array is NOT valid JSON: ' + str(_exc) + '\n'
        '  emitted text ends with: ' + repr(_adv_text[-80:]) + '\n'
        '  a trailing comma here makes the `status` reply unparseable for every client')
if _emitted != list(operations):
    raise SystemExit(
        'the emitted `diagnostic_operations` array does not equal the `operations` list.\n'
        f'  emitted {len(_emitted)}, listed {len(operations)}\n'
        f'  emitted but not listed: {sorted(set(_emitted) - set(operations))}\n'
        f'  listed but not emitted: {sorted(set(operations) - set(_emitted))}\n'
        f'  (the template carried {len(_template_ops)} operations before the replacement: '
        f'{sorted(_template_ops)})\n'
        'Resolve it rather than shipping a host whose advertisement disagrees with the list that is '
        'supposed to define it.')
# Build 41: ops added statically and not yet confirmed by the live executor are ALSO listed here, in the status reply,
# so a client can tell them apart (each reply of theirs also carries "verified_live":false).
unverified_live_operations = ['set_plugin_parameters', 'read_midi_parts', 'edit_midi_part_events', 'undo_midi_part_events', 'retain_midi_part_events', 'query_position_convention', 'inspect_midi_display_resolution', 'query_positions_bars_beats', 'resolve_plugin_parameter_display', 'set_midi_parts_layer', 'inspect_strip_eq_owner', 'inspect_mixconsole_history', 'set_audio_musical_mode', 'undo_mixconsole_step', 'redo_mixconsole_step', 'inspect_receipt_ledger', 'fold_history_entries', 'read_batch', 'inspect_audio_events_all', 'restore_parked_receipt', 'inspect_audio_clip_tempo', 'set_audio_clip_original_tempo', 'undo_audio_clip_original_tempo', 'retain_audio_clip_original_tempo']
unverified_live_operations.extend(['track_preset_native', 'inspect_track_preset_job'])
assert all(o in operations for o in unverified_live_operations)
_adv_close = body.index(']', _adv_start)
body = body[:_adv_close + 1] + ',\\"unverified_live_operations\\":[' + ','.join(f'\\"{o}\\"' for o in unverified_live_operations) + ']' + body[_adv_close + 1:]
# Build 56 (owner: no standing red for loopMIDI): the virtual-MIDI-port ("vendor door") ops need the "Codex Cubase" /
# "Codex Feedback" loopback ports (loopMIDI or codex_midi_ports.exe). No public tool of the Python client reaches them
# (only a developer audit script), so they are NOT OFFERED: still routed (without the ports each answers a clean
# "virtual MIDI port not available" refusal), listed here so a client never plans with them. Source is kept.
not_offered_operations = ['host_object_send', 'inspect_host_root', 'host_object_drain', 'host_object_status']
assert all(o in operations for o in not_offered_operations)
body = body[:_adv_close + 1] + ',\\"not_offered_operations\\":[' + ','.join(f'\\"{o}\\"' for o in not_offered_operations) + '],\\"not_offered_reason\\":\\"virtual_midi_ports_codex_cubase_codex_feedback_not_part_of_the_offered_surface\\"' + body[_adv_close + 1:]
anchor = '    if(!strcmp(op,"test_track_create_undo"))'
assert anchor in body

# ══ BUILD IDENTITY, INJECTED AT GENERATION TIME AND SELF-REPORTED BY THE HOST ════════════════════
#
# WHY. All day, every `LIVE` grade hung on a sha that lanes obtained by READING A FILE, and twice two
# lanes read that file inside the same minute and got different answers because a deploy was replacing
# it underneath them. A version claim that can only be made by reading a mutable artifact is a claim
# with a race in it. The host itself cannot race itself, so the host now says which build it is.
#
# WHAT IS INJECTED, AND WHAT IT IS HONESTLY A HASH OF. Two different questions, two fields:
#
#   `build_id`         = sha256(GENERATED `multi_bridge.inc`)[:16]. This is the artifact actually
#                        compiled, so it is checkable OFFLINE, BEFORE any host call: hash the generated
#                        file and compare. It is NOT asserted to equal the installed DLL's sha256 --
#                        the linker output is a function of the compiler as well, and forcing the two
#                        to be equal would only invite someone to fudge one of them.
#   `source_fingerprint` = sha256 over (this generator's own bytes + every component's bytes)[:16].
#                        Reproducible from the tree alone, and identical for two generations of the
#                        same inputs. This is what catches the case a DLL hash cannot: a tree that was
#                        edited but not regenerated.
#
# The acceptance test the coordinator asked for is therefore available in a STRONGER form than
# "build_id == installed sha16": after a deploy, `status` must report the `build_id` recorded in
# `multi_bridge.manifest.json` for the staged candidate, and `multi_bridge.manifest.json` must be
# reproducible by re-hashing `multi_bridge.inc` on disk. A reply can then testify to its own build
# without anyone reading a file that another lane may be overwriting.
# THE MARKER IS THE FIELD AND ITS TRAILING COMMA. The template's reply already ends
# `…\"bridge_variant\":\"multi_candidate_v1\",\"diagnostic_operations\":[…]` -- the separator AFTER the
# variant field belongs to the template, so a marker that excluded it and an injection that added its
# own produced `…v1\",,\"build_id\"…`, i.e. a double comma in the one reply every client calls first.
# Quoting the separator into the marker means the injection cannot add a second one.
_build_id_marker = '\\"bridge_variant\\":\\"multi_candidate_v1\\",'
if body.count(_build_id_marker) != 1:
    raise SystemExit(
        f'the status reply marker occurs {body.count(_build_id_marker)} times, expected exactly 1; '
        'refusing to inject a build identity that could land in the wrong reply')
# ONE PLACEHOLDER TOKEN, INJECTED ONCE AND SUBSTITUTED TWICE. The first attempt injected two
# fully-fledged JSON fields whose closing quote was NOT backslash-escaped the way the surrounding C
# string literal is, so the substitution pattern -- which necessarily matches the escaped form -- never
# matched them, both passes left the placeholder in place, and the refusal below is what surfaced it.
# A token that cannot be confused with the JSON it sits inside removes the whole class.
_build_id_placeholder = '\\"build_id\\":\\"__BRIDGE_BUILD_ID__\\",' \
                        '\\"source_fingerprint\\":\\"__BRIDGE_SOURCE_FINGERPRINT__\\",'
# D92: protocol feature, not another advertised operation. Older clients still send chunks of 16.
_build_id_placeholder += '\\"audio_duplicate_batch_v2\\":true,\\"audio_large_geometry\\":true,\\"audio_geometry_page_v1\\":true,\\"empty_insert_load_v1\\":true,\\"audio_geometry_detail_v1\\":true,\\"track_row_views_v1\\":true,\\"mixer_serial_groups_v1\\":true,\\"audio_import_track_ref\\":true,'
# D151: protocol feature (plugin-target-guard.hpp). set_plugin_parameter(s) on Inserts, resolve_plugin_parameter_display,
# inspect_plugin_parameter_values and ensure_plugin_parameter_automation_lane accept an optional expected
# root/node/controller guard, checked where the native target is acquired. Unguarded requests are unchanged.
_build_id_placeholder += '\\"plugin_target_identity_v1\\":true,'
body = body.replace(_build_id_marker, _build_id_marker + _build_id_placeholder, 1)


def _c_string(value):
    """Escape for a C string literal. Built from ordinals so no hand-counted backslash run appears."""
    out = []
    for ch in value:
        if ch == '\\':
            out.append(ch * 2)
        elif ch == '"':
            out.append('\\"')
        elif 0x20 <= ord(ch) < 0x7F:
            out.append(ch)
        else:
            out.append('\\x%02x' % ord(ch))
    return ''.join(out)


def _write_generated(build_id, source_fingerprint):
    """Write the generated `.inc` and return its exact text.

    ONLY the `.inc` is written here. It is written exactly once, at the END of this generator (see the
    note there), because the `build_id` is the hash of this file and a version of this function that
    wrote it early hashed a file that the remaining substitutions then changed. The `.cpp` is a
    separate write at the end for the same reason.
    """
    global body
    # THE COMMA STAYS AND THE TOKEN GOES. The first version replaced only the value and left the
    # separator that followed the placeholder in place, so the status reply came out
    # `…","source_fingerprint":"9c471ca8fc3f1c57",,"diagnostic_operations":[…]` -- a DOUBLE COMMA, i.e.
    # the reply would have been unparseable for every client, produced by the very code that exists to
    # make replies more trustworthy. The guard below now fails on that shape by name.
    body = body.replace('__BRIDGE_BUILD_ID__', _c_string(build_id))
    body = body.replace('__BRIDGE_SOURCE_FINGERPRINT__', _c_string(source_fingerprint))
    if '__BRIDGE_BUILD_ID__' in body or '__BRIDGE_SOURCE_FINGERPRINT__' in body:
        raise SystemExit(
            'a build-identity placeholder survived injection; refusing to stage a bridge that '
            'cannot name itself')
    # The status reply is the ONE reply every client calls first, so a structural fault here makes the
    # whole bridge look dead. Checked at generation time as well as in the host's own self-check.
    status_start = body.find('if(!strcmp(op,"status"))')
    if status_start < 0:
        raise SystemExit('the `status` route is not in the generated body; refusing to stage')
    fputs_at = body.find('fputs("', status_start)
    reply_end = body.find('",f)', fputs_at)
    # The advertised list exceeds 20K once WAV settlement names are included.
    # Retain a bounded one-line literal and the structural check below.
    if fputs_at < 0 or reply_end < 0 or reply_end - fputs_at > 40000 or '\n' in body[fputs_at:reply_end]:
        raise SystemExit('could not isolate the `status` reply literal; refusing to stage')
    status_text = body[fputs_at + len('fputs("'):reply_end].replace('\\"', '"')
    if ',,' in status_text or '"build_id"' not in status_text:
        raise SystemExit(
            'the generated `status` reply is structurally wrong (double comma or missing build_id); '
            'refusing to stage it')
    emitted = body + '\n'
    _write_bytes(root / 'multi_bridge.inc', emitted)
    # build 44 (R31): every dispatched op with a read-looking prefix must be classified in the exact registry
    # bridge-read-only-ops.inc (read_batch admits only those names). A new op must be listed explicitly.
    import re as _re
    _dispatched = set(_re.findall(r'(?:strncmp|strcmp)\(\s*op\s*,\s*"([a-z_0-9]+):?"', emitted))
    _registry_text = (root / 'bridge-read-only-ops.inc').read_text(encoding='utf-8')
    _listed = _registry_text.split('kReadOnlyOps')[1].split('};')[0].split('"')[1::2]
    _excluded = _registry_text.split('kNotBatchReadable')[1].split('};')[0].split('"')[1::2]
    if _listed != sorted(_listed):
        raise SystemExit('bridge-read-only-ops.inc: kReadOnlyOps is not sorted (read_batch uses binary search)')
    _unclassified = sorted(n for n in _dispatched
                           if n.startswith(('inspect_', 'preview_', 'query_', 'list_', 'poll_'))
                           and n not in _listed and n not in _excluded)
    if _unclassified:
        raise SystemExit('read-looking ops missing from bridge-read-only-ops.inc (classify each one): ' + ', '.join(_unclassified))
    return emitted


def _sha256_text(text):
    """Hash of the bytes `_write_bytes` would put on disk for this text.

    NOT `text.encode('utf-8')` on its own: `Path.write_text` translates `\\n` to `\\r\\n` on Windows, so
    hashing the in-memory string and hashing the file DISAGREED by the number of newlines -- the
    generator's own "the file on disk is not the text just written" guard fired on a file that was
    byte-for-byte correct. Both sides now go through this function and `_write_bytes`, so there is one
    definition of "the bytes" rather than two.
    """
    return _sha256_bytes(text.encode('utf-8'))


def _sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()[:16]


def _write_bytes(path, text):
    """The ONLY way this generator writes a text file, so `_sha256_text` and the disk always agree."""
    data = text.encode('utf-8')
    path.write_bytes(data)
    return data


def _sha256_file(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()[:16]


# ONE FINGERPRINT, COMPUTED FROM THE INPUTS, SUBSTITUTED ONCE.
#
# The first design made `build_id` the hash of the generated `multi_bridge.inc`, which forced a
# two-pass generation (a file cannot contain the hash of itself) and cost three runs to a token-drift
# fault -- pass 1 wrote one placeholder while pass 2 matched another, and nothing noticed until the
# reply guard fired. The two-pass machinery was solving a problem that only existed because of the
# choice of what to hash.
#
# So the identity is the hash of WHAT WENT IN, not of what came out:
#
#     build_id = sha256( generator bytes + every component's bytes, name-sorted )[:16]
#
# It is reproducible from the tree alone, it needs no second pass, and it answers the question the
# coordinator actually needs answered -- "which build answered me" -- because a tree whose contents
# hash to X is the tree that produced the running binary. The pair of checks is then:
#
#   offline, before any deploy : `check_generated_fresh.py` re-hashes the components and compares them
#                                to `multi_bridge.manifest.json`, so a tree edited after generation is
#                                caught even though its mtimes look fine;
#   live, after a deploy       : `status` reports `build_id`, which must equal the manifest's
#                                `build_id`, so a reply testifies to its own build without anyone
#                                reading a file that a concurrent deploy may be replacing.
_build_inputs = input_paths(root, components)
_fingerprint = hashlib.sha256()
for _path in _build_inputs:
    _fingerprint.update(_path.relative_to(root).as_posix().encode('utf-8'))
    _fingerprint.update(b'\0')
    _fingerprint.update(_path.read_bytes())
    _fingerprint.update(b'\0')
_build_id = _fingerprint.hexdigest()[:16]
_emitted = _write_generated(_build_id, _build_id)
_inc_hash = _sha256_text(_emitted)
_manifest = {
    'artifact': 'multi_bridge.manifest',
    'why': 'the freshness guard compares CONTENT, because mtime order is a MARK and a component whose '
           'content changed but whose mtime is older passes an mtime guard while the generated bridge '
           'silently omits the change',
    'build_id': _build_id,
    'build_id_definition': 'sha256 over complete local source input closure (relative path + bytes), sorted '
                           'order)[:16]. Reproducible from the tree with no host call; the HOST '
                           'REPORTS THIS SAME STRING in its `status` reply, so a reply can be '
                           'attributed to a build without reading any file.',
    'source_fingerprint': _build_id,
    'source_fingerprint_definition': 'same value as build_id; the two names are kept so a reader who '
                                     'looks for either one finds it defined',
    'generator': {'name': Path(__file__).name, 'sha256_16': _sha256_file(Path(__file__).resolve())},
    'components': {name: _sha256_file(root / name) for name in components},
    'inputs': input_hashes(root, components),
    'generated': {
        'multi_bridge.inc': _inc_hash,
        'multi_bridge.cpp': _sha256_text(source),
    },
}
(root / 'multi_bridge.manifest.json').write_text(
    json.dumps(_manifest, indent=1, ensure_ascii=False, sort_keys=True), encoding='utf-8')
print(f'build identity: build_id={_build_id} (the host will report this same string in `status`)')

dispatch = '''    if(!strncmp(op,"ui_",3)){p2_ui::mainLane(f,id,op);return;}
    if(bridgeModalGuard(f,op))return;
    if(!strncmp(op,"track_preset_native:",20)){track_preset_native::begin(f,id,op+20);return;}
    if(!strncmp(op,"inspect_quantize_command_recipients:",36)){inspectQuantizeCommandRecipients(f,op+36);return;}
    if(!strcmp(op,"inspect_native_project_activation_gate")){inspectNativeProjectActivationGate(f);return;}
    constexpr char projectPathPrefix[] = "inspect_native_project_path:";
    if(!strncmp(op,projectPathPrefix,sizeof(projectPathPrefix)-1)){
        project_path_native::inspect(f,op+sizeof(projectPathPrefix)-1);return;
    }
    if(!strncmp(op,"activate_native_project:",24)){activateNativeProject(f,op+24);return;}
    if(!strcmp(op,"save_native_project")||!strcmp(op,"save_project_copy")||!strcmp(op,"open_native_project")){controlError(f,"project_lifecycle_exact_scope_required");return;}
    if(!strncmp(op,"save_native_project:",sizeof("save_native_project:")-1)){p0_project_lifecycle::saveProject(f,op+sizeof("save_native_project:")-1);return;}
    if(!strncmp(op,"save_project_copy:",sizeof("save_project_copy:")-1)){p0_project_lifecycle::saveCopy(f,op+sizeof("save_project_copy:")-1);return;}
    if(!strncmp(op,"open_native_project:",sizeof("open_native_project:")-1)){p0_project_lifecycle::openProject(f,op+sizeof("open_native_project:")-1);return;}
    if(!strcmp(op,"poll_headless_audio_export")||!strcmp(op,"cancel_headless_audio_export")||!strcmp(op,"start_render_in_place")||!strcmp(op,"retain_render_in_place")||!strcmp(op,"undo_render_in_place")||!strcmp(op,"reconcile_render_in_place")){controlError(f,"ticket4_exact_scope_required");return;}
    if(!strncmp(op,"poll_headless_audio_export:",sizeof("poll_headless_audio_export:")-1)){p0_mixdown_headless::poll(f,op+sizeof("poll_headless_audio_export:")-1);return;}
    if(!strcmp(op,"inspect_headless_audio_export_signal_path")){p0_mixdown_headless::inspectSignalPath(f);return;}
    if(!strncmp(op,"cancel_headless_audio_export:",sizeof("cancel_headless_audio_export:")-1)){p0_mixdown_headless::cancel(f,op+sizeof("cancel_headless_audio_export:")-1);return;}
    if(!strncmp(op,"start_render_in_place:",sizeof("start_render_in_place:")-1)){p0_rip_headless::start(f,op+sizeof("start_render_in_place:")-1);return;}
    if(!strncmp(op,"retain_render_in_place:",sizeof("retain_render_in_place:")-1)){p0_rip_headless::control(f,p0_rip_headless_wire::Action::Retain,op+sizeof("retain_render_in_place:")-1);return;}
    if(!strncmp(op,"undo_render_in_place:",sizeof("undo_render_in_place:")-1)){p0_rip_headless::control(f,p0_rip_headless_wire::Action::Undo,op+sizeof("undo_render_in_place:")-1);return;}
    if(!strncmp(op,"reconcile_render_in_place:",sizeof("reconcile_render_in_place:")-1)){p0_rip_headless::control(f,p0_rip_headless_wire::Action::Reconcile,op+sizeof("reconcile_render_in_place:")-1);return;}
    if(!strcmp(op,"inspect_native_project_receipt_owners")){inspectNativeProjectReceiptOwners(f);return;}
    if(!strncmp(op,"recover_native_project_receipt_owner:",37)){recoverNativeProjectReceiptOwner(f,op+37);return;}
    if(!strncmp(op,"cancel_semantic_repeat_dialog:",30)){cancelSemanticRepeatDialog(f,op+30);return;}
    if(!strcmp(op,"inspect_semantic_window_interfaces")){inspectSemanticWindowInterfaces(f,nullptr);return;}
    if(!strncmp(op,"repeat_selected_project_part:",29)){dispatchProjectPartRepeat(f,op+29);return;}
    if(!strncmp(op,"inspect_project_repeat_parts:",29)){inspectProjectRepeatParts(f,op+29);return;}
    if(!strncmp(op,"inspect_project_arrange_owned_views:",36)){inspectProjectArrangeOwnedViews(f,op+36);return;}
    if(!strncmp(op,"undo_observed_project_part_history:",35)){undoObservedProjectPartHistory(f,op+35);return;}
    if(!strncmp(op,"cancel_semantic_audio_import_options_dialog:",44)){cancelSemanticAudioImportOptionsDialog(f,op+44);return;}
    if(!strncmp(op,"set_semantic_audio_import_options_values:",41)){setSemanticAudioImportOptionsValues(f,op+41);return;}
    if(!strncmp(op,"set_semantic_mixdown_filename_range:",36)){setSemanticMixdownFileNameAndRange(f,op+36);return;}
    if(!strncmp(op,"preview_semantic_mixdown_native_range:",38)){previewSemanticMixdownNativeRange(f,op+38);return;}
    if(!strncmp(op,"apply_semantic_mixdown_native_range:",36)){applySemanticMixdownNativeRange(f,op+36);return;}
    if(!strncmp(op,"trigger_semantic_mixdown_audio_export:",38)){triggerSemanticMixdownAudioExport(f,op+38);return;}
    if(!strncmp(op,"accept_semantic_audio_import_options_dialog:",44)){acceptSemanticAudioImportOptionsDialog(f,op+44);return;}
    if(!strncmp(op,"close_semantic_parameter_window:",32)){closeSemanticParameterWindow(f,op+32);return;}
    if(!strncmp(op,"inspect_audio_event_source_files:",33)){audio_source_file::operation(f,op+33);return;}
    if(!strcmp(op,"inspect_receipt_ledger")){inspectReceiptLedger(f);return;}
    if(!strncmp(op,"inspect_mixconsole_history:",27)){mixconsole_history::inspect(f,op+27);return;}
    if(!strncmp(op,"undo_mixconsole_step:",21)){mixconsole_history::step(f,op+21,false);return;}
    if(!strncmp(op,"redo_mixconsole_step:",21)){mixconsole_history::step(f,op+21,true);return;}
    if(!strncmp(op,"inspect_audio_musical_state:",28)){audio_musical::inspect(f,op+28);return;}
    if(!strncmp(op,"set_audio_musical_mode:",23)){audio_musical::setMusicalMode(f,op+23);return;}
    if(!strncmp(op,"inspect_audio_clip_tempo:",25)){audio_musical::inspectClipTempo(f,op+25);return;}
    if(!strncmp(op,"set_audio_clip_original_tempo:",30)){audio_musical::setClipOriginalTempo(f,op+30);return;}
    if(!strncmp(op,"undo_audio_clip_original_tempo:",31)){audio_musical::undoClipOriginalTempo(f,op+31);return;}
    if(!strncmp(op,"retain_audio_clip_original_tempo:",33)){audio_musical::retainClipOriginalTempo(f,op+33);return;}
    if(!strncmp(op,"inspect_audio_event_geometry:",29)){audio_event_geometry::inspect(f,op+29);return;}
    if(!strncmp(op,"edit_audio_event_geometry:",26)){audio_event_geometry::edit(f,id,op+26);return;}
    if(!strncmp(op,"delete_audio_events:",20)){p0_audio_event::erase(f,id,op+20);return;}
    if(!strncmp(op,"inspect_audio_event_properties:",31)){p0_audio_event_properties::inspect(f,op+31);return;}
    if(!strncmp(op,"edit_audio_event_properties:",28)){p0_audio_event_properties::editProperties(f,id,op+28);return;}
    if(!strncmp(op,"inspect_audio_events_all:",25)){p0_audio_event_fades::inspectAll(f,op+25);return;}
    if(!strncmp(op,"inspect_audio_event_fades:",26)){p0_audio_event_fades::inspect(f,op+26);return;}
    if(!strncmp(op,"edit_audio_event_fades:",23)){p0_audio_event_fades::editFades(f,id,op+23);return;}
    if(!strncmp(op,"create_crossfade:",17)){p0_audio_event_crossfade::create(f,id,op+17);return;}
    if(!strncmp(op,"inspect_crossfade_receipt:",26)){p0_audio_event_crossfade::control(f,op+26,"inspect");return;}
    if(!strncmp(op,"retain_crossfade:",17)){p0_audio_event_crossfade::control(f,op+17,"retain");return;}
    if(!strncmp(op,"undo_crossfade:",15)){p0_audio_event_crossfade::control(f,op+15,"undo");return;}
    if(!strncmp(op,"acknowledge_unverified_crossfade:",33)){p0_audio_event_crossfade::acknowledge(f,op+33);return;}
    if(!strncmp(op,"inspect_audio_event_fades_receipt:",34)){p0_audio_event_fades::control(f,op+34,"inspect");return;}
    if(!strncmp(op,"retain_audio_event_fades:",25)){p0_audio_event_fades::control(f,op+25,"retain");return;}
    if(!strncmp(op,"undo_audio_event_fades:",23)){p0_audio_event_fades::control(f,op+23,"undo");return;}
    if(!strncmp(op,"acknowledge_unverified_audio_event_fades:",41)){p0_audio_event_fades::acknowledge(f,op+41);return;}
    if(!strncmp(op,"inspect_audio_event_properties_receipt:",39)){p0_audio_event_properties::control(f,op+39,"inspect");return;}
    if(!strncmp(op,"retain_audio_event_properties:",30)){p0_audio_event_properties::control(f,op+30,"retain");return;}
    if(!strncmp(op,"undo_audio_event_properties:",28)){p0_audio_event_properties::control(f,op+28,"undo");return;}
    if(!strncmp(op,"acknowledge_unverified_audio_event_properties:",46)){p0_audio_event_properties::acknowledge(f,op+46);return;}
    if(!strncmp(op,"duplicate_audio_event:",22)){p0_audio_event_duplicate::duplicate(f,id,op+22);return;}
    if(!strncmp(op,"split_audio_event:",18)){p0_audio_event_split::split(f,id,op+18);return;}
    if(!strncmp(op,"inspect_split_audio_event_receipt:",34)){p0_audio_event_split::control(f,op+34,"inspect");return;}
    if(!strncmp(op,"retain_split_audio_event:",25)){p0_audio_event_split::control(f,op+25,"retain");return;}
    if(!strncmp(op,"undo_split_audio_event:",23)){p0_audio_event_split::control(f,op+23,"undo");return;}
    if(!strncmp(op,"acknowledge_unverified_audio_event_split:",41)){p0_audio_event_split::acknowledge(f,op+41);return;}
    if(!strncmp(op,"inspect_duplicate_audio_event_receipt:",38)){p0_audio_event_duplicate::control(f,op+38,"inspect");return;}
    if(!strncmp(op,"retain_duplicate_audio_event:",29)){p0_audio_event_duplicate::control(f,op+29,"retain");return;}
    if(!strncmp(op,"undo_duplicate_audio_event:",27)){p0_audio_event_duplicate::control(f,op+27,"undo");return;}
    if(!strncmp(op,"acknowledge_unverified_audio_event_duplicate:",45)){p0_audio_event_duplicate::acknowledge(f,op+45);return;}
    if(!strncmp(op,"inspect_deleted_audio_events_receipt:",37)){p0_audio_event::control(f,op+37,"inspect");return;}
    if(!strncmp(op,"retain_deleted_audio_events:",28)){p0_audio_event::control(f,op+28,"retain");return;}
    if(!strncmp(op,"undo_deleted_audio_events:",26)){p0_audio_event::control(f,op+26,"undo");return;}
    if(!strncmp(op,"acknowledge_unverified_audio_event_delete:",42)){p0_audio_event::acknowledge(f,op+42);return;}
    if(!strcmp(op,"undo_audio_event_geometry")){audio_event_geometry::control(f,"undo");return;}
    if(!strcmp(op,"redo_audio_event_geometry")){audio_event_geometry::control(f,"redo");return;}
    if(!strncmp(op,"retain_audio_event_geometry_owned:",34)){audio_event_geometry::retainOwned(f,op+34);return;}
    if(!strcmp(op,"retain_audio_event_geometry")){audio_event_geometry::control(f,"retain");return;}
    if(!strncmp(op,"inspect_project_track_mixer_identity:",37)){audio_track_mixer_identity::inspect(f,op+37);return;}
    if(!strcmp(op,"inspect_audio_event_geometry_receipt")){audio_event_geometry::control(f,"inspect");return;}
    if(!strncmp(op,"inspect_audio_event_context_comparison:",39)){inspectAudioEventContextComparison(f,op+39);return;}
    if(!strncmp(op,"inspect_midi_edit_context_snapshot:",35)){inspectMidiEditContextSnapshot(f,id,op+35);return;}
    if(!strncmp(op,"inspect_midi_part_endpoint_frames:",34)){inspectPartContextEndpointBatch(f,op+34);return;}
    if(!strncmp(op,"inspect_midi_part_length_plan:",30)){inspectMidiPartLengthPlan(f,op+30);return;}
    if(!strncmp(op,"set_project_midi_part_selection:",32)){project_part_selection_write::operation(f,op+32);return;}
    if(!strncmp(op,"slip_midi_parts_by_delta:",25)){slipMidiPartsByDelta(f,id,op+25);return;}
    if(!strncmp(op,"move_midi_parts_by_delta:",25)){moveMidiPartsByDelta(f,id,op+25);return;}
    if(!strncmp(op,"set_midi_parts_layer:",21)){setMidiPartsLayer(f,id,op+21);return;}   // build 50: MIDI Part Move to Front/Back
    if(!strncmp(op,"read_midi_parts:",16)){inspectReadMidiParts(f,op+16);return;}   // build 51: one walk per Part, ticks
    if(!strcmp(op,"inspect_midi_display_resolution")){inspectMidiDisplayResolution(f);return;}   // build 54 item 2
    if(!strncmp(op,"query_positions_bars_beats:",27)){formatPositionsBarsBeats(f,op+27);return;}   // build 54 item 2
    if(!strncmp(op,"edit_midi_part_events:",22)){editMidiPartEvents(f,id,op+22);return;}   // build 51: mixed rows, one edit
    if(!strcmp(op,"undo_midi_part_events")){undoMidiPartEvents(f);return;}
    if(!strcmp(op,"retain_midi_part_events")){retainMidiPartEvents(f);return;}
    if(!strcmp(op,"query_position_convention")){fputs("\\"ok\\":true,\\"read_only\\":true,\\"ppq\\":480,\\"ppq_source\\":\\"host idiv constant 0x780 = 4*480 (time_grid.inc)\\",\\"inputs\\":[\\"t:<int>\\",\\"<int>t\\",\\"b:<bar>.<beat>[.<tick>]\\",\\"s:<seconds>\\",\\"<seconds>\\"],\\"native_tick_ops\\":[\\"read_midi_parts\\",\\"edit_midi_part_events\\"],\\"bridge_wide_tick_input\\":\\"position/length keys of every other op are rewritten to canonical seconds before parsing\\",\\"sub_tick\\":\\"stored doubles reported exactly with sub_tick:true; tick input is integral\\",\\"project_touched\\":false}",f);return;}
    if(!strcmp(op,"query_midi_requests_unbounded")){fputs("\\"ok\\":true,\\"read_only\\":true,\\"midi_requests_unbounded\\":true,\\"build\\":50,\\"lifted\\":[{\\"op\\":\\"insert_into_existing_midi_part\\",\\"was\\":\\"32 inserted events verified per request\\",\\"now\\":\\"any count, one host edit, one History entry\\"},{\\"op\\":\\"edit_linked_midi_event_times\\",\\"was\\":\\"one CC row per request in policy=refuse_shared_contents; 7,800-byte wire\\",\\"now\\":\\"any number of CC rows (each with its own expected/target project ticks), dynamic wire\\"},{\\"op\\":\\"edit_midi_notes_batch_native_planned\\",\\"was\\":\\"canonical_endpoints_required when requested seconds do not round-trip\\",\\"now\\":\\"snapped to the host canonical seconds within 1e-6 s, reported per item\\"}],\\"per_request_item_ceiling\\":1048576,\\"wire_bytes_ceiling\\":67108864,\\"note\\":\\"the ceilings are the bridge memory-safety bounds (bridge-collection-ceiling.hpp), not Cubase limits\\"}",f);return;}
    if(!strncmp(op,"size_midi_parts_moves_contents:",31)){sizeMidiPartsMovesContents(f,id,op+31);return;}
    if(!strncmp(op,"edit_midi_part_geometry:",24)){editMidiPartGeometry(f,id,op+24);return;}
    if(!strcmp(op,"undo_midi_part_geometry")){if(part_geometry::receipt.slipRequest)controlError(f,"use_scoped_slip_receipt_control");else part_geometry::pgUndo(f);return;}
    if(!strcmp(op,"redo_midi_part_geometry")){if(part_geometry::receipt.slipRequest)controlError(f,"use_scoped_slip_receipt_control");else part_geometry::pgRedo(f);return;}
    if(!strcmp(op,"retain_midi_part_geometry")){if(part_geometry::receipt.slipRequest)controlError(f,"use_scoped_slip_receipt_control");else part_geometry::pgRetain(f);return;}
    if(!strncmp(op,"retain_midi_part_slip_delta:",sizeof("retain_midi_part_slip_delta:")-1)){part_geometry::controlSlip(f,op+sizeof("retain_midi_part_slip_delta:")-1,part_geometry::SlipControl::Retain);return;}
    if(!strncmp(op,"undo_midi_part_slip_delta:",sizeof("undo_midi_part_slip_delta:")-1)){part_geometry::controlSlip(f,op+sizeof("undo_midi_part_slip_delta:")-1,part_geometry::SlipControl::Undo);return;}
    if(!strncmp(op,"acknowledge_unverified_midi_part_slip_delta:",sizeof("acknowledge_unverified_midi_part_slip_delta:")-1)){part_geometry::controlSlip(f,op+sizeof("acknowledge_unverified_midi_part_slip_delta:")-1,part_geometry::SlipControl::Acknowledge);return;}
    if(!strcmp(op,"inspect_midi_part_geometry_receipt")){inspectMidiPartGeometryReceipt(f);return;}
    if(!strncmp(op,"edit_midi_part_content:",23)){editMidiPartContent(f,id,op+23);return;}
    if(!strcmp(op,"retain_midi_notes_batch_native_planned")){retainNoteBatchLegacyRoute(f);return;}   // build 52: routed receipt aware
    if(!strncmp(op,"inspect_midi_track_routing:",27)){midi_track_routing_read::operation(f,op+27);return;}
    if(!strncmp(op,"inspect_midi_track_io:",22)){midi_track_io::operation(f,op+22,false);return;}
    if(!strncmp(op,"set_midi_track_io:",18)){midi_track_io::operation(f,op+18,true);return;}
    if(!strncmp(op,"midi_output_routing:",20)){midi_output_routing::operation(f,op+20);return;}
    if(!strncmp(op,"vst_instrument_output_routing:",30)){vst_instrument_routing::operation(f,op+30);return;}
    if(!strncmp(op,"instrument_preset_state:",24)){instrument_preset_state_native::operation(f,op+24);return;}
    if(!strncmp(op,"inspect_plugin_editor:",22)){p0_background_plugin_load::inspectEditor(f,op+22);return;}
    if(!strcmp(op,"inspect_plugin_drop_targets")){plugin_file_drop_native::inspect(f,nullptr);return;}
    if(!strncmp(op,"inspect_plugin_drop_targets:",28)){plugin_file_drop_native::inspect(f,op+28);return;}
    if(!strncmp(op,"drop_file_on_plugin_editor:",27)){plugin_file_drop_native::drop(f,id,op+27);return;}
    if(!strncmp(op,"observe_plugin_file_drop:",25)){plugin_file_drop_native::observe(f,op+25);return;}
    if(!strcmp(op,"inspect_plugin_windows")){plugin_file_drop_native::inspectWindows(f,nullptr);return;}
    if(!strncmp(op,"inspect_plugin_windows:",23)){plugin_file_drop_native::inspectWindows(f,op+23);return;}
    if(!strncmp(op,"dismiss_plugin_dialog:",22)){plugin_file_drop_native::dismissDialog(f,op+22);return;}
    if(!strncmp(op,"drive_plugin_editor:",20)){plugin_file_drop_native::driveEditor(f,id,op+20);return;}
    if(!strncmp(op,"inspect_plugin_editor_input:",28)){plugin_file_drop_native::inspectInput(f,op+28);return;}
    if(!strncmp(op,"observe_plugin_file_activity:",29)){plugin_file_drop_native::fileActivity(f,op+29);return;}
    if(!strncmp(op,"transaction:",12)){bridge_transaction::transaction(f,id,op+12);return;}
    if(!strncmp(op,"apply_to_set:",13)){bridge_transaction::applyToSet(f,id,op+13);return;}
    if(!strncmp(op,"fold_history_entries:",21)){bridge_transaction::foldHistoryEntries(f,id,op+21);return;}
    if(!strncmp(op,"read_batch:",11)){bridge_transaction::readBatch(f,id,op+11);return;}
    if(!strncmp(op,"restore_parked_receipt:",23)){bridge_transaction::restoreParkedReceipt(f,id,op+23);return;}
    if(!strncmp(op,"inspect_registered_parameters:",30)){bridge_transaction::registeredParameters(f,op+30);return;}
    if(!strncmp(op,"inspect_instrument_track_state_returns:",39)){instrument_state_return_operation::operation(f,op+39);return;}
    if(!strncmp(op,"inspect_project_track_tree:",27)){project_track_tree::operation(f,op+27);return;}
    if(!strncmp(op,"inspect_overview_track_page:",28)){overview_track_pages::run(f,id,op+28);return;}
    if(!strncmp(op,"inspect_overview_track_rows:",28)){project_track_row_selection::operation(f,op+28,true);return;}
    if(!strncmp(op,"inspect_project_track_row_selection:",36)){project_track_row_selection::operation(f,op+36);return;}
    if(!strcmp(op,"inspect_project_track_selection_receipt")){inspectTrackSelectionReceipt(f);return;}
    if(!strncmp(op,"restore_project_track_selection:",32)){restoreOrRetainTrackSelection(f,op+32,true);return;}
    if(!strncmp(op,"retain_project_track_selection:",31)){restoreOrRetainTrackSelection(f,op+31,false);return;}
    if(!strncmp(op,"preview_project_track_selection:",32)){inspectOrSetProjectTrackSelection(f,id,op+32,TrackSelectionMode::Preview);return;}
    if(!strncmp(op,"set_project_track_selection:",28)){inspectOrSetProjectTrackSelection(f,id,op+28,TrackSelectionMode::ApplyPreview);return;}
    if(!strncmp(op,"select_project_tracks_current:",30)){inspectOrSetProjectTrackSelection(f,id,op+30,TrackSelectionMode::ResolveAndApply);return;}
    if(!strcmp(op,"split_midi_part")){controlError(f,"explicit_split_scope_and_payload_required");return;}
    if(!strcmp(op,"ensure_channel_automation_lane")){controlError(f,"channel_lane_scope_required");return;}
    if(!strcmp(op,"inspect_wav_file_preflight")){controlError(f,"literal_profile_WAV_source_required");return;}
    if(!strncmp(op,"inspect_wav_file_preflight:",sizeof("inspect_wav_file_preflight:")-1)){
        p0_ticket0_wav::inspect(f,op+sizeof("inspect_wav_file_preflight:")-1);return;}
    if(!strncmp(op,"inspect_current_audio_import_selection:",39)){inspectOrSetProjectTrackSelection(f,id,op+39,TrackSelectionMode::InspectCurrentAudio);return;}
    if(!strncmp(op,"preview_selected_tracks_new_folder:",35)){inspectOrCreateTrackFolder(f,id,op+35,false);return;}
    if(!strncmp(op,"create_selected_tracks_new_folder:",34)){inspectOrCreateTrackFolder(f,id,op+34,true);return;}
    if(!strncmp(op,"preview_delete_midi_parts:",26)){previewDeleteMidiParts(f,id,op+26);return;}
    if(!strncmp(op,"delete_midi_parts:",18)){deleteMidiParts(f,id,op+18);return;}
    if(!strncmp(op,"inspect_deleted_midi_parts_receipt:",35)){controlDeletedMidiParts(f,op+35,true);return;}
    if(!strncmp(op,"control_deleted_midi_parts:",27)){controlDeletedMidiParts(f,op+27,false);return;}
    if(!strncmp(op,"preview_create_midi_part:",25)){previewCreateMidiPart(f,id,op+25);return;}
    if(!strncmp(op,"create_midi_part:",17)){createMidiPart(f,id,op+17);return;}
    if(!strncmp(op,"inspect_created_midi_part_receipt:",34)){controlCreatedMidiPart(f,op+34,true);return;}
    if(!strncmp(op,"control_created_midi_part:",26)){controlCreatedMidiPart(f,op+26,false);return;}
    if(!strncmp(op,"preview_remove_project_tracks:",30)){previewOrRemoveTracks(f,id,op+30,false);return;}
    if(!strncmp(op,"remove_project_tracks:",22)){previewOrRemoveTracks(f,id,op+22,true);return;}
    if(!strncmp(op,"preview_remove_tracks_any:",26)){previewOrRemoveTracksAny(f,id,op+26,false);return;}
    if(!strncmp(op,"remove_tracks_any:",18)){previewOrRemoveTracksAny(f,id,op+18,true);return;}
    if(!strcmp(op,"inspect_project_history_tops")){inspectProjectHistoryTops(f);return;}
    if(!strncmp(op,"undo_track_removal:",19)){controlTrackRemoval(f,op+19,true);return;}
    if(!strncmp(op,"reconcile_track_removal:",sizeof("reconcile_track_removal:")-1)){reconcileTrackRemoval(f,op+sizeof("reconcile_track_removal:")-1);return;}
    if(!strncmp(op,"retain_track_removal:",21)){controlTrackRemoval(f,op+21,false);return;}
    if(!strcmp(op,"inspect_track_remove_receipt")){inspectTrackRemovalReceipt(f);return;}
    if(!strcmp(op,"inspect_track_folder_receipt")){inspectTrackFolderReceipt(f);return;}
    if(!strncmp(op,"undo_track_folder_creation:",27)){undoOrRetainTrackFolder(f,op+27,true);return;}
    if(!strncmp(op,"retain_track_folder_creation:",29)){undoOrRetainTrackFolder(f,op+29,false);return;}
    if(!strcmp(op,"inspect_root_track_names")){inspectRootTrackNames(f,nullptr);return;}
    if(!strncmp(op,"rename_root_track:",18)){renameRootTrack(f,id,op+18);return;}
    if(!strncmp(op,"rename_track_by_ref:",20)){p0_track_rename::rename(f,id,op+20);return;}
    if(!strncmp(op,"move_tracks_to_folder:",22)){p0_track_move::run(f,id,op+22,true);return;}
    if(!strncmp(op,"reorder_project_tracks:",23)){p0_track_move::run(f,id,op+23,false);return;}
    if(!strncmp(op,"retain_project_track_move:",26)){p0_track_move::finish(f,op+26,p0_track_move::Finish::Retain);return;}
    if(!strncmp(op,"undo_project_track_move:",24)){p0_track_move::finish(f,op+24,p0_track_move::Finish::Undo);return;}
    if(!strncmp(op,"acknowledge_unverified_project_track_move:",42)){p0_track_move::finish(f,op+42,p0_track_move::Finish::Acknowledge);return;}
    if(!strncmp(op,"inspect_marker_tracks:",22)){p0_marker_inspect::inspect(f,op+22);return;}
    if(!strncmp(op,"create_marker:",14)){p0_marker_edit::run(f,id,op+14,p0_marker_edit::Action::Create);return;}
    if(!strncmp(op,"edit_marker:",12)){p0_marker_edit::run(f,id,op+12,p0_marker_edit::Action::Edit);return;}
    if(!strncmp(op,"delete_marker:",14)){p0_marker_edit::run(f,id,op+14,p0_marker_edit::Action::Delete);return;}
    if(!strncmp(op,"retain_marker_edit:",19)){p0_marker_edit::finish(f,op+19,p0_marker_edit::Control::Keep);return;}
    if(!strncmp(op,"undo_marker_edit:",17)){p0_marker_edit::finish(f,op+17,p0_marker_edit::Control::Undo);return;}
    if(!strncmp(op,"acknowledge_unverified_marker_edit:",35)){p0_marker_edit::finish(f,op+35,p0_marker_edit::Control::Acknowledge);return;}
    if(!strncmp(op,"retain_track_rename_by_ref:",27)){p0_track_rename::control(f,op+27,p0_track_rename::Control::Retain);return;}
    if(!strncmp(op,"undo_track_rename_by_ref:",25)){p0_track_rename::control(f,op+25,p0_track_rename::Control::Undo);return;}
    if(!strncmp(op,"acknowledge_unverified_track_rename_by_ref:",43)){p0_track_rename::control(f,op+43,p0_track_rename::Control::Acknowledge);return;}
    if(!strcmp(op,"undo_root_track_rename")){controlRootTrackRename(f,"undo");return;}
    if(!strcmp(op,"retain_root_track_rename")){controlRootTrackRename(f,"retain");return;}
    if(!strcmp(op,"reconcile_root_track_rename")){controlRootTrackRename(f,"reconcile");return;}
    if(!strncmp(op,"inspect_piano_snap_type:",24)){piano_snap_type::operation(f,id,op+24,false);return;}
    if(!strncmp(op,"set_piano_snap_type:",20)){piano_snap_type::operation(f,id,op+20,true);return;}
    if(!strncmp(op,"inspect_piano_nudge_settings:",29)){piano_nudge::operation(f,id,op+29,0);return;}
    if(!strncmp(op,"prepare_piano_nudge_settings:",29)){piano_nudge::operation(f,id,op+29,1);return;}
    if(!strncmp(op,"choose_piano_nudge_option:",26)){piano_nudge::operation(f,id,op+26,2);return;}
    if(!strncmp(op,"set_piano_nudge_mode:",21)){piano_nudge::operation(f,id,op+21,3);return;}
    if(!strncmp(op,"restore_piano_nudge_settings:",29)){piano_nudge::operation(f,id,op+29,4);return;}
    if(!strncmp(op,"inspect_piano_grid_type:",24)){piano_grid::operation(f,id,op+24,false);return;}
    if(!strncmp(op,"set_piano_grid_type:",20)){piano_grid::operation(f,id,op+20,true);return;}
    if(!strncmp(op,"inspect_piano_length_quantize:",30)){piano_length_quantize::operation(f,id,op+30,false);return;}
    if(!strncmp(op,"set_piano_length_quantize:",26)){piano_length_quantize::operation(f,id,op+26,true);return;}
    if(!strncmp(op,"preview_piano_inspector_transpose:",34)){piano_inspector_transpose::operation(f,id,op+34,true);return;}
    if(!strncmp(op,"apply_piano_inspector_transpose:",32)){piano_inspector_transpose::operation(f,id,op+32,false);return;}
    if(!strncmp(op,"control_piano_inspector_transpose:",34)){piano_inspector_transpose::control(f,id,op+34);return;}
    if(!strncmp(op,"preview_piano_length_modifiers:",31)){piano_inspector_length::operation(f,id,op+31,true);return;}
    if(!strncmp(op,"edit_piano_length_modifiers:",28)){piano_inspector_length::operation(f,id,op+28,false);return;}
    if(!strncmp(op,"control_piano_length_modifier:",30)){piano_inspector_length::control(f,id,op+30);return;}
    if(!strncmp(op,"list_piano_length_modifier_receipts:",36)){piano_inspector_length::inventory(f,op+36);return;}
    if(!strncmp(op,"inspect_piano_inspector_transpose_options:",42)){piano_inspector_native::inspectTransposeOptions(f,op+42);return;}
    if(!strncmp(op,"set_piano_inspector_transpose_configuration:",44)){piano_inspector_native::setTransposeConfiguration(f,id,op+44);return;}
    if(!strncmp(op,"inspect_piano_inspector_configuration:",38)){piano_inspector_native::inspect(f,op+38);return;}
    if(!strncmp(op,"set_piano_inspector_configuration:",34)){piano_inspector_native::setConfiguration(f,id,op+34);return;}
    if(!strncmp(op,"inspect_piano_editor_values:",28)){pianoNamedParameterOperation(f,id,op+28,false);return;}
    if(!strncmp(op,"set_piano_editor_values:",24)){pianoNamedParameterOperation(f,id,op+24,true);return;}
    if(!strncmp(op,"inspect_piano_embedded_parameters:",34)){inspectPianoEmbeddedParameters(f,op+34);return;}
    if(!strncmp(op,"set_piano_tool:",15)){setPianoToolContext(f,id,op+15);return;}
    if(!strncmp(op,"set_quantize_includecontroller:",31)){setQuantizeIncludeController(f,op+31);return;}
    if(!strncmp(op,"inspect_quantize_settings:",26)){operateQuantizeSettings(f,op+26,false);return;}
    if(!strncmp(op,"configure_quantize_performance:",31)){operateQuantizePerformance(f,op+31);return;}
    if(!strncmp(op,"configure_quantize_settings:",28)){operateQuantizeSettings(f,op+28,true);return;}
    if(!strncmp(op,"set_quantize_gridtype:",22)){setQuantizeGridType(f,op+22);return;}
    if(!strncmp(op,"set_piano_tool_direct:",22)){setPianoToolDirect(f,id,op+22);return;}
    auto receiptDispatchDecision=preserveInactiveNativeReceipts(f,op);
    if(receiptDispatchDecision==ReceiptDispatchDecision::Refuse)return;
    if(receiptDispatchDecision==ReceiptDispatchDecision::RunLegacySync)synchronizeExistingEventReceiptProject();
    if(!strncmp(op,"undo_existing_automation_points:",32)){automationPointReceiptWire(f,1,op+32);return;}
    if(!strncmp(op,"redo_existing_automation_points:",32)){automationPointReceiptWire(f,4,op+32);return;}
    if(!strncmp(op,"retain_existing_automation_points:",34)){automationPointReceiptWire(f,2,op+34);return;}
    if(!strncmp(op,"reconcile_existing_automation_points:",37)){automationPointReceiptWire(f,3,op+37);return;}
    if(!strcmp(op,"transport_status")){inspectNativeTransport(f);return;}
    // ── DOMAIN 26, THE MOVEMENT HALF. Two routes, and they are HERE because here is ABOVE the
    // allow-list conjunction at `crud_bridge.inc`'s unsupported-operation filter.
    //
    // WHAT THE FILTER ACTUALLY IS, since "put the route in the right place" is the wrong model of it:
    // that line is NOT an unknown-operation rejection. It is an ALLOW-LIST -- one long conjunction of
    // `strncmp(op,...)&&strcmp(op,...)` -- so ANY operation not named in it is refused as
    // `unsupported_operation` NO MATTER WHERE ITS ROUTE SITS. Position above the filter is necessary
    // and not sufficient, which is exactly the shape of the `insert_midi_notes_undo` defect: the host
    // advertised the operation, the insert reply printed that wire as its own undo receipt, and the
    // filter then refused the very form the host had handed out.
    //
    // So BOTH routes below are also named in that conjunction, and the generator's drift gate reports
    // any advertised operation no tool can reach -- the repair for which is a read-only tool entry or a
    // named declaration, never an exemption list.
    //
    // The literal for the payload form is 6 characters INCLUDING its colon, and the handler receives
    // the bytes after it. Neither literal is a prefix of the other (`nudge_census` has `_` where
    // `nudge:` has `:`), and `test_dispatch_offsets.py` fails on a literal whose length and offset
    // disagree -- the recorded `set_tempo` / `set_tempo_via_box` shadowing defect.
    if(!strcmp(op,"nudge_census")){nudgeCensus(f);return;}
    if(!strncmp(op,"nudge:",6)){nudgeRun(f,id,op+6);return;}
    // Domains 21/22/23/29. READ ONLY and channel-free: it needs the command service and the deny
    // tables from command_dispatch.inc, and nothing from the mixer tree. The payload is the whole
    // argument (a comma-separated domain list), so it is passed through undivided. EVERY prefix here
    // carries its own delimiter -- the recorded `set_tempo` / `set_tempo_via_box` defect is what a
    // prefix without one costs, and `test_dispatch_offsets.py` fails on a literal whose length and
    // offset disagree.
    if(!strncmp(op,"inspect_domain_commands:",24)){
        const char* argument=op+24;
        inspectDomainCommands(f,argument);return;
    }
    if(!strcmp(op,"inspect_domain_commands")){inspectDomainCommands(f,nullptr);return;}
    if(!strcmp(op,"inspect_part_time")){inspectPartTime(f);return;}
    if(!strcmp(op,"inspect_time_descriptors")){inspectTimeDescriptors(f);return;}
    // Tempo reading. Read-only; it needs the project object but not the channel tree.
    //
    // BARE FORM BY EXACT MATCH, PAYLOAD FORM BY THE LITERAL THAT INCLUDES ITS COLON. The form that
    // used to be here compared the bare name's thirteen characters, and this route comes FIRST, so it
    // also swallowed `inspect_tempo_controller`, `inspect_tempo_self`, `inspect_tempo_self_slots`,
    // `inspect_tempo_self_verify`, `inspect_tempo_predicate_abi`, `inspect_tempo_image`,
    // `inspect_tempo_windows`, `inspect_tempo_editor` and `inspect_tempo_value`: nine operations were
    // answered by `inspectTempo` and their own handlers were unreachable.
    //
    // MEASURED 2026-10-20: `inspect_tempo_windows` returned `inspect_tempo`'s reply field for field
    // (same `readers`, `box_text_before`, `project_walk_stages`, same `host_value_box_not_open`), and
    // every one of those rows in the L2 sweep was an alias rather than a measurement of its own
    // operation. The comment that used to sit here claimed the length check made the route correct --
    // it did not, and `test_dispatch_offsets.test_no_route_literal_is_a_prefix_of_another` was already
    // red on this exact pair ("inspect_tempo" is a prefix of "inspect_tempo_controller").
    //
    // Including the colon in the compared literal is what fixes it: "inspect_tempo:" is not a prefix
    // of "inspect_tempo_controller", so the guard passes because the code is right rather than because
    // it was exempted, and the length argument still equals both the literal's length and the handler
    // offset, which is the property test_dispatch_offsets exists to check.
    if(!strcmp(op,"inspect_tempo")){inspectTempo(f,nullptr);return;}
    if(!strncmp(op,"inspect_tempo:",14)){inspectTempo(f,op+14);return;}
    // Locates MTempoTrackController by VTABLE IDENTITY (RVA 0x61ffc50) rather than by
    // guessing an offset, so its registered parameters -- tempoTrackActive id 100,
    // currentTempo id 102 -- can be read with the same slots already proven live on mixer
    // channels. Registered here because a function that exists in the .inc but has no route
    // is unreachable: `inspectTempoController` was written and BUILT without ever being
    // dispatched, which is why a candidate binary could look like progress while the
    // operation could not be called at all. The reachability gate now covers it.
    if(!strncmp(op,"inspect_tempo_controller",24)){
        const char* argument=op+24;
        if(*argument==':')++argument;else argument=nullptr;
        inspectTempoController(f,argument);return;
    }
    // Ask the live project object what it is. One predicate call on a reference-counted
    // object --
    // NOT a graph walk. Walking is what produced the dumps at 23:16:49 and 23:31:50: the
    // hazard is OBTAINING a child object (iterator-returned pointers are borrowed and can
    // already be dead), not calling a virtual method on an object you legitimately own.
    // The tempo MAP. Two operations, both READ ONLY, both before the unsupported-operation filter so
    // neither can be refused by it. Every literal carries its own length AND its colon, because
    // `test_dispatch_offsets.py` fails a route whose length argument is not its literal's length and
    // fails any literal that is a prefix of another.
    if(!strcmp(op,"inspect_tempo_walk")){inspectTempoWalk(f,nullptr);return;}
    // The OWNER CENSUS: reads every slot of the project object, of the class object it is embedded in and
    // of the project-data member, and calls NOTHING. It is the operation that re-establishes the pointer
    // path on a host that differs from the analysed image, so it is routed even when the map read refuses.
    if(!strcmp(op,"inspect_tempo_owner_walk")){inspectTempoOwnerWalk(f,nullptr);return;}
    if(!strncmp(op,"inspect_tempo_map:",18)){inspectTempoMap(f,op+18);return;}
    if(!strcmp(op,"inspect_tempo_map")){inspectTempoMap(f,nullptr);return;}
    // P3-a: THE MUSICAL GRID. Routed ABOVE the unsupported-operation filter, like its tempo-map
    // siblings, because that line is an ALLOW-LIST rather than an unknown-operation rejection: an
    // operation named nowhere in it is refused as `unsupported_operation` no matter where its route
    // sits. The payload literal carries its own colon (18 characters, which is also the handler's
    // offset), so `inspect_time_grid:` cannot shadow and cannot be shadowed -- `inspect_time_descriptors`
    // and `inspect_part_time` are reached by `strcmp` and share no prefix with it.
    if(!strncmp(op,"add_time_signature_event:",25)){p0_time_signature::edit(f,id,op+25,p0_time_signature::Action::Add);return;}
    if(!strncmp(op,"edit_time_signature_event:",26)){p0_time_signature::edit(f,id,op+26,p0_time_signature::Action::Edit);return;}
    if(!strncmp(op,"delete_time_signature_event:",28)){p0_time_signature::edit(f,id,op+28,p0_time_signature::Action::Delete);return;}
    if(!strncmp(op,"retain_time_signature_edit:",27)){p0_time_signature::control(f,op+27,p0_time_signature::Control::Retain);return;}
    if(!strncmp(op,"undo_time_signature_edit:",25)){p0_time_signature::control(f,op+25,p0_time_signature::Control::Undo);return;}
    if(!strncmp(op,"acknowledge_unverified_time_signature_edit:",43)){p0_time_signature::control(f,op+43,p0_time_signature::Control::Acknowledge);return;}
    if(!strncmp(op,"inspect_time_grid:",18)){inspectTimeGrid(f,op+18);return;}
    if(!strcmp(op,"inspect_time_grid")){inspectTimeGrid(f,nullptr);return;}
    // The quantize GRID from the project/model layer. Routed here, above the allow-list, for the
    // same reason as its time_grid sibling, and bare (no payload) so it needs no fourth site in
    // the client grammar: the project is the implicit target and the scan width is a constant.
    if(!strcmp(op,"inspect_quantize_grid_project")){inspectQuantizeGridProject(f);return;}
    if(!strcmp(op,"inspect_tempo_self")){inspectTempoSelf(f);return;}
    // Same object, next question: WHICH SLOT WRITES A VALUE. Dumps the vtable with the code at
    // each slot so the write entry point is chosen from the disassembly rather than by calling
    // slots until one of them works -- the two crashes in this area both came from using an
    // object the probe had no right to, and "call it and see" is the same mistake with a
    // smaller blast radius.
    if(!strcmp(op,"inspect_tempo_self_slots")){inspectTempoSelfSlots(f);return;}
    // REMOVED from this chain on purpose: inspect_instrument_slot needs the `channels` object, which
    // does not exist here. `wire_components.py` placed it here automatically because it inserts a new
    // route after `inspect_tempo_self_slots`, and the compiler's error named `channels` -- so the
    // route below is the correct one and lives in the channel-dependent chain.
    // nullptr, not `argument`: this bare form takes no payload, and `argument` is declared inside the
    // payload block BELOW. Reaching for it here is the same "scoped to the block that declares it"
    // mistake that has now failed three separate routes in this file.
    if(!strcmp(op,"create_track_factory")){createTrackFactory(f,id,nullptr);return;}
    if(!strncmp(op,"undo_bridge_track:",18)){
        // Percent-encoded, because the label contains spaces and the mailbox reads ONE
        // whitespace-delimited token.
        const char* argument=op+18;
        undoBridgeTrack(f,argument);return;
    }
    if(!strncmp(op,"inspect_project_track_channel_settings:",39)){unifiedInspectTrackChannelSettings(f,op);return;}
    if(!strncmp(op,"inspect_project_track_channel_settings_batch:",45)){unifiedInspectTrackChannelSettingsBatch(f,op);return;}
    if(!strncmp(op,"set_project_track_channel_settings:",35)){unifiedSetTrackChannelSettings(f,id,op);return;}
    if(!strncmp(op,"inspect_track_creation_configurations:",38)){unifiedInspectCreationConfigurations(f,op);return;}
    if(!strncmp(op,"track_view_visibility:",22)){track_view_visibility::run(f,op+22);return;}\n    if(!strncmp(op,"inspect_project_track_color:",28)){unifiedInspectTrackColor(f,op);return;}\n    if(!strncmp(op,"set_project_track_color:",24)){p0_track_color::setColor(f,id,op+24);return;}\n    if(!strncmp(op,"retain_track_color_edit:",24)){p0_track_color::finish(f,op+24,p0_track_color::Control::Retain);return;}\n    if(!strncmp(op,"undo_track_color_edit:",22)){p0_track_color::finish(f,op+22,p0_track_color::Control::Undo);return;}\n    if(!strncmp(op,"acknowledge_unverified_track_color_edit:",40)){p0_track_color::finish(f,op+40,p0_track_color::Control::Acknowledge);return;}\n    if(!strncmp(op,"inspect_track_creation_palette:",31)){unifiedInspectCreationPalette(f,op);return;}\n    if(!strncmp(op,"create_tracks:",14)){unifiedCreateTracks(f,id,op);return;}\n    if(!strncmp(op,"undo_created_tracks:",20)){unifiedUndoCreatedTracks(f,op);return;}\n    if(!strncmp(op,"create_track_factory:",21)){
        // Declared HERE, not reused: `argument` is scoped to the block that declares it.
        const char* argument=op+21;
        createTrackFactory(f,id,argument);return;
    }
    if(!strcmp(op,"inspect_tempo_editor")){
        // Declared here, not reused: `argument` is scoped to the block that declares it,
        // and two earlier routes failed the build with "undeclared identifier".
        const char* argument=op+strlen("inspect_tempo_editor");
        if(*argument==':')++argument;else argument=nullptr;
        inspectTempoEditor(f,argument);return;
    }
    // Takes no payload: nullptr, not `argument`. `argument` is declared INSIDE the tempo-controller
    // block above and does not exist here. This same mistake failed the build on two different
    // routes, so it is called out rather than silently fixed.
    if(!strcmp(op,"inspect_tempo_windows")){inspectTempoWindows(f,nullptr);return;}
    if(!strcmp(op,"inspect_tempo_image")){inspectTempoImage(f);return;}
    if(!strcmp(op,"inspect_tempo_value")){
        // `argument` is declared INSIDE the tempo-controller block above, so it does not exist
        // here -- the first build of this route failed with "undeclared identifier" for exactly
        // that reason. Each route that takes a payload parses its own.
        const char* argument=op+strlen("inspect_tempo_value");
        if(*argument==':')++argument;else argument=nullptr;
        inspectTempoValue(f,argument);return;
    }
    if(!strcmp(op,"inspect_tempo_predicate_abi")){inspectTempoPredicateAbi(f);return;}
    if(!strcmp(op,"inspect_tempo_self_verify")){inspectTempoSelfVerify(f);return;}
    // Ask a NON-CHANNEL object for parameters by name. `transport_object_probe.inc` owns the parse:
    // it needs the whole operation string because it reads three sections (`target=`, `names=`,
    // `depth=`) and each may be absent, so the pointer is passed rather than a pre-split argument.
    // This route takes no `channels`, so it is placed with the other channel-free routes.
    if(!strncmp(op,"inspect_object_parameters",25)){inspectObjectParameters(f,op);return;}
    // Absolute tempo write. MUTATING, so it is routed with its payload in one piece and carries the
    // journal/verify/compensate chain (tempo_write.inc). It needs the project object but not the
    // channel tree, so it belongs with the other channel-free routes.
    // Absolute tempo write through the host's own value box: a NATIVE project edit, and therefore
    // undoable, which the direct store is not (measured). The box must already be open.
    //
    // EVERY TEMPO PREFIX CARRIES ITS DELIMITER, and that is not tidiness. The `set_tempo` route below
    // was written as `strncmp(op,"set_tempo",9)`, so it ALSO matched `set_tempo_via_box:137.5` -- the
    // shorter prefix swallowed the longer operation, the argument became `op+10` on a string whose
    // character 9 is `_` rather than `:`, and the reply was `missing_bpm`. Measured live: the client
    // accepted the wire form (it only checks the grammar) and the operation refused as though the
    // caller had sent nothing. A prefix that includes its `:` cannot shadow another operation's name.
    if(!strncmp(op,"set_tempo_via_box:",18)){p0_tempo::rejectDialog(f);return;}
    if(!strncmp(op,"set_tempo:",10)){p0_tempo::edit(f,id,op+10,p0_tempo::Action::Set);return;}
    if(!strncmp(op,"set_fixed_tempo:",16)){p0_tempo::edit(f,id,op+16,p0_tempo::Action::Fixed);return;}
    if(!strncmp(op,"edit_tempo_node:",16)){p0_tempo::edit(f,id,op+16,p0_tempo::Action::Node);return;}
    if(!strncmp(op,"add_tempo_node:",15)){p0_tempo::editMembership(f,id,op+15,p0_tempo::Action::AddNode);return;}
    if(!strncmp(op,"delete_tempo_node:",18)){p0_tempo::editMembership(f,id,op+18,p0_tempo::Action::DeleteNode);return;}
    if(!strncmp(op,"retain_tempo_edit:",18)){p0_tempo::control(f,op+18,true);return;}
    if(!strncmp(op,"undo_tempo_edit:",16)){p0_tempo::control(f,op+16,false);return;}
    if(!strncmp(op,"retain_tempo_change:",20)){p0_tempo::control(f,op+20,true);return;}
    if(!strncmp(op,"undo_tempo_change:",18)){p0_tempo::control(f,op+18,false);return;}
    constexpr char tempoAcknowledgmentPrefix[] = "acknowledge_unverified_tempo_edit:";
    if(!strncmp(op,tempoAcknowledgmentPrefix,sizeof(tempoAcknowledgmentPrefix)-1)){
        p0_tempo::acknowledge(f,op+sizeof(tempoAcknowledgmentPrefix)-1);return;
    }
    if(!strcmp(op,"undo_tempo_change")){controlError(f,"explicit_PID_root_and_tempo_mutation_request_required");return;}
    // EVERY other feature's value box, through the host's own control -- the generalisation of the
    // tempo route above. The census is read-only and is what makes the writer's target addressable:
    // `w` and `c` are indices from a census of THIS process's windows, never a title match, because
    // the titles are localised. The writer refuses a stale index by name rather than clamping it,
    // since clamping would type a value into an unrelated dialog.
    // Every descendant of ONE window, with NO class filter. The measurement that decides whether a
    // Steinberg-drawn panel owns custom-class children that are pressable, or is a single painted
    // surface -- the census alone cannot tell those apart, because it counts only standard classes.
    if(!strncmp(op,"inspect_host_children:",22)){inspectHostChildren(f,op+22);return;}
    if(!strncmp(op,"inspect_host_dialogs",20)){
        const char* argument=op[20]==':'?op+21:nullptr;
        plugin_file_drop_native::inspectHostDialogsWithPlugins(f,argument);return;
    }
    if(!strncmp(op,"set_host_control_handle:",24)){setHostControlHandle(f,id,op+24);return;}
    if(!strncmp(op,"press_host_control_handle:",26)){pressHostControlHandle(f,id,op+26);return;}
    if(!strncmp(op,"set_host_control:",17)){setHostControl(f,id,op+17);return;}
    // The button half of the same capability. Without it a dialog can be filled but not dismissed, and
    // several of these dialogs commit on OK rather than on Return.
    if(!strncmp(op,"press_host_control:",19)){pressHostControl(f,id,op+19);return;}
    // The modal risk, bounded. A dialog-opening command the plain dispatch refuses may be opened here
    // under a LEASE: the watchdog in hostDialogLeaseTick dismisses the dialog on a clock, so a caller
    // that dies cannot leave a dialog open or hold the dispatch slot forever. Commands refused for
    // DESTRUCTIVE or UNVERIFIED reasons are still refused, and by name -- a lease bounds a dialog, it
    // does not undo a file that was written.
    if(!strncmp(op,"open_host_dialog:",17)){openHostDialog(f,id,op+17);return;}
    if(!strcmp(op,"renew_host_dialog_lease")){controlError(f,"missing_lease_seconds");return;}
    if(!strncmp(op,"renew_host_dialog_lease:",24)){renewHostDialogLease(f,op+24);return;}
    if(!strcmp(op,"inspect_host_dialog_lease")){inspectHostDialogLease(f);return;}
    // The host's own tempo command. The bare form is a READ-ONLY preflight and makes no unmeasured
    // call; `:apply=1:bpm=<v>` is the mutation. One payload in one piece, parsed by the handler.
    if(!strncmp(op,"test_tempo_native",17)){
        const char* argument=op[17]==':'?op+18:nullptr;
        inspectTempoNative(f,argument);return;
    }
    // Domain 5 (midi_controllers). Read a MIDI part's child events and report each child's
    // CONCRETE CLASS IDENTITY -- the vtable pointer the C++ runtime itself uses -- grouped
    // by distinct vtable. This is the measurement that decides how many event classes a part
    // holds and which of them is the note class, and it needs no class NAME: the controller
    // class names are in .rdata, but the runtime class predicate is live-falsified for the
    // only `this` transform the bridge has (track-creation-chain-findings.md section 3), so a
    // name is a lead and not an access path. Pure read: no add, no submit, no save, and no
    // slot is called that the same generic event interface has not already been called on.
    if(!strncmp(op,"inspect_midi_part_events:",25)){inspectMidiPartEvents(f,op+25);return;}
    // Caller-supplied UID lookup through the PROVEN broker slot 3 -- the same call the
    // deployed bridge already makes with the project-context, part, note and mixer IIDs. This
    // is how a controller-event factory gets found without inventing an ABI: same signature,
    // different 16-byte key. The returned object is observed and released, never inserted.
    if(!strncmp(op,"inspect_broker_uid:",19)){inspectBrokerUID(f,op+19);return;}
    // 18, and the literal really is 18 characters including its colon: the payload begins right after
    // it. Getting this count from the wrong side of the colon hands the handler the tail of the name
    // itself -- the defect this repository has already paid for twice (inspect_host_children,
    // inspect_instrument_slot), so the number is stated with its reason rather than left to counting.
    if(!strncmp(op,"probe_event_value:",18)){probeEventValue(f,op+18);return;}
    // THE DOUBLE-VALUED SIBLING, and it is a separate route rather than a flag on the line above
    // because the two have different ABIs and therefore different safety arguments: the pair form
    // declares its getter and setter as `(void*,void*)` / `(void*,void*,int,void*)`, while the
    // measured CC value writer takes its argument in xmm (`mov qword ptr [rcx+0x20],rax`). Routing
    // them through one handler would mean one function whose call signature depends on its payload --
    // which is how a probe ends up passing an integer where a double belongs. 25 is the literal's
    // length INCLUDING its colon, and `test_dispatch_offsets.py` fails if that number and the literal
    // ever disagree.
    if(!strncmp(op,"probe_event_value_double:",25)){probeEventValueDouble(f,op+25);return;}
    // 18, and the literal really is 18 characters including its colon ("dump_object_bytes:" is
    // d-u-m-p(4)+_(5)+o-b-j-e-c-t(11)+_(12)+b-y-t-e-s(17)+:(18)): the payload begins right after
    // it. The FIRST version of this line said 19 and `test_dispatch_offsets.py` failed on it --
    // `multi_bridge.inc:272 compares 19 characters of "dump_object_bytes:" (18 characters)` -- which
    // is exactly the defect this repository has already paid for twice (`inspect_host_children:`,
    // `inspect_instrument_slot`): one number doing two jobs, and being wrong about both.
    //
    // READ ONLY and it calls NO slot of the object it reads: the broker lookup and `release` are the
    // only two calls, so it cannot wedge the host the way a pair write can. Routed HERE, above the
    // allow-list filter, so the two hand-maintained literals cannot disagree about whether it exists.
    if(!strncmp(op,"dump_object_bytes:",18)){dumpObjectBytes(f,op+18);return;}
    // Domain 11/12 plugin surface. All three need the channel tree, so they are routed in the
    // channel-dependent chain below; only the operation allow-list filter is escaped here.
    // Command query and dispatch: both take the operation payload directly and do
    // not need the channel tree, so they belong here rather than in the
    // channel-dependent chain. set_channel_parameter DOES need the tree and is
    // dispatched there instead.
    if(!strncmp(op,"inspect_native_note_expression_census:",38)){inspectNativeNoteExpressionCensus(f,op+38);return;}
    if(!strncmp(op,"inspect_native_note_expression_time_qualification:",50)){note_expression_time_native::inspect(f,op+50);return;}
    if(!strncmp(op,"edit_native_note_expression_point_fields:",41)){note_expression_fields::run(f,id,op+41);return;}
    if(!strncmp(op,"edit_native_note_expression_point_collection:",45)){ne_collection::edit(f,id,op+45);return;}
    if(!strncmp(op,"initialize_native_note_expression_storage:",42)){ne_storage_initialize::run(f,id,op+42);return;}
    if(!strncmp(op,"initialize_native_note_expression_storage_multi:",48)){ne_storage_initialize::runMulti(f,id,op+48);return;}
    if(!strncmp(op,"add_native_note_expression_parameter_to_existing_stream:",56)){ne_collection::addMissing(f,id,op+56);return;}
    if(!strncmp(op,"edit_native_note_expression_values:",35)){note_expression_values::edit(f,id,op+35);return;}
    if(!strncmp(op,"inspect_native_note_expression_values_receipt:",46)){note_expression_values::control(f,op+46,0);return;}
    if(!strncmp(op,"undo_native_note_expression_values:",35)){note_expression_values::control(f,op+35,1);return;}
    if(!strncmp(op,"retain_native_note_expression_values:",37)){note_expression_values::control(f,op+37,2);return;}
    if(!strncmp(op,"reconcile_native_note_expression_values:",40)){note_expression_values::control(f,op+40,3);return;}
    if(!strncmp(op,"create_native_note_expression_pan_one_shot:",43)){note_expression_pan_fixture::create(f,id,op+43);return;}
    if(!strncmp(op,"inspect_native_note_expression_pan_receipt:",43)){note_expression_pan_fixture::control(f,op+43,0);return;}
    if(!strncmp(op,"undo_native_note_expression_pan_one_shot:",41)){note_expression_pan_fixture::control(f,op+41,1);return;}
    if(!strncmp(op,"reconcile_native_note_expression_pan_receipt:",45)){note_expression_pan_fixture::control(f,op+45,2);return;}
    if(!strncmp(op,"inspect_project_history_command_tree:",37)){inspectProjectHistoryCommandTree(f,op+37);return;}
    if(!strncmp(op,"query_command_state:",20)){queryCommandState(f,op+20);return;}
    // Domain 16 (markers_arranger). Four routes, and every one of them carries its delimiter in the
    // comparison -- `inspect_markers` is 15 characters and `marker_locate` is 13, so the two share the
    // prefix `marker_`; a route that compared only that prefix would swallow all four. That is the
    // recorded `set_tempo` / `set_tempo_via_box` defect, and test_dispatch_offsets.py now fails on it.
    if(!strncmp(op,"inspect_markers",15)){
        const char* argument=op[15]==':'?op+16:nullptr;
        markerEmitSurface(f,argument);return;
    }
    if(!strncmp(op,"marker_locate",13)){
        const char* argument=op[13]==':'?op+14:nullptr;
        markerLocate(f,argument);return;
    }
    if(!strncmp(op,"marker_create:",14)){markerCreate(f,id,op+14);return;}
    if(!strncmp(op,"marker_rename:",14)){markerRename(f,id,op+14);return;}
    // Domain 16 (markers_arranger), the CYCLE half. `marker_locate:sweep=1` reports cycle-marker
    // contents as NOT COVERED; these four routes are what covers them. Every prefix carries its own
    // delimiter and the longest is tested first, so `cycle_marker_locate` (19 chars) cannot be
    // swallowed by a shorter neighbour -- the `set_tempo` / `set_tempo_via_box` defect.
    if(!strcmp(op,"inspect_cycle_markers")){inspectCycleMarkers(f);return;}
    if(!strncmp(op,"cycle_marker_locate:",20)){cycleMarkerLocate(f,op+20);return;}
    if(!strncmp(op,"cycle_marker_create:",20)){cycleMarkerCreate(f,op+20);return;}
    // `strcmp`, not `strncmp`: this one is a BARE name with no payload, and
    // `check_bridge_reachability.py` accepts exactly two spellings -- a dynamic prefix for an
    // operation that carries a payload, and an exact `strcmp` for one that does not. MEASURED: with
    // `strncmp(op,"arranger_census",15)` the operation was advertised, reachable by nothing, and the
    // gate said "advertised but no route emitted". A capability that exists and cannot be called is
    // this repository's most expensive recurring shape, and this is its cheapest possible instance.
    if(!strcmp(op,"arranger_census")){arrangerCensus(f);return;}
    if(!strncmp(op,"dispatch_command:",17)){dispatchCommand(f,id,op+17);return;}
    if(!strncmp(op,"transport_phrase_begin:",23)){phrase_transport::begin(f,id,op+23);return;}
    if(!strncmp(op,"inspect_transport_playback:",27)){inspectTransportPlayback(f,op+27);return;}
    if(!strncmp(op,"set_transport_playback:",23)){setTransportPlayback(f,op+23);return;}
    if(!strcmp(op,"transport_play")||!strcmp(op,"transport_stop")||!strcmp(op,"transport_return_to_zero")){controlNativeTransport(f,op);return;}
    if(!strncmp(op,"inspect_native_transport_positions:",35)){
        p0_transport::run(f,op+35,p0_transport::Action::Inspect);return;
    }
    if(!strncmp(op,"set_transport_position:",23)){
        p0_transport::run(f,op+23,p0_transport::Action::Position);return;
    }
    if(!strncmp(op,"set_transport_locators:",23)){
        p0_transport::run(f,op+23,p0_transport::Action::Locators);return;
    }
    if(!strcmp(op,"test_midi_raw_events_undo")){testMidiRawEventsUndo(f,id);return;}
    if(!strcmp(op,"demo_rename_keep")){testProjectRenameUndo(f,id,true);return;}
    if(!strcmp(op,"demo_folder_keep")){testTrackCreateUndo(f,id,true);return;}
    if(!strcmp(op,"demo_midi_keep")){testMidiRawEventsUndo(f,id,true);return;}
    // Domain 19 (logical_editing), the PRESET half: 243 factory presets, each its own command, none of
    // which opens a window. The census reads the names out of the host catalogue AT CALL TIME -- this
    // bridge carries no preset name, so a name cannot drift from the catalogue.
    if(!strcmp(op,"logical_preset_census")){inspectLogicalPresetCensus(f,nullptr);return;}
    if(!strncmp(op,"logical_preset_census:",22)){inspectLogicalPresetCensus(f,op+22);return;}
    // MUTATING: resolve (exactly one match) -> deny list -> STATE CHECK -> pre-dispatch witness -> arm.
    // Confirmed by a SEPARATE read-only call, because this handler runs on the host's UI thread and
    // waiting here would freeze the very thread the command may need.
    if(!strncmp(op,"process_logical_preset:",23)){processLogicalPreset(f,id,op+23);return;}
    if(!strcmp(op,"logical_preset_confirm")){inspectLogicalPresetConfirm(f);return;}
    // Domain 19 (logical_editing), the QUANTISE half. Channel-FREE: the note reader takes the project
    // object and the generic event interface, so a route in the channel-dependent chain would compile,
    // be advertised, be reachable, and then refuse at runtime because `channels` is not in scope.
    //
    // `inspect_midi_notes` and `quantize_confirm` have an OPTIONAL payload, so their bare form is
    // matched first with `strcmp` and the colon form with the `op[N]==0x3a?op+N+1:nullptr` shape --
    // the form `test_dispatch_offsets.py` checks mechanically. `quantize_dispatch:` carries its `:` in
    // the literal so it cannot be shadowed by a shorter name, and the two bare-only operations use
    // `strcmp`, so `quantize_probe_insert:now` is not silently treated as the bare form.
    if(!strncmp(op,"edit_midi_note_time:",20)){editMidiNoteTime(f,id,op+20);return;}
    if(!strcmp(op,"undo_midi_note_time_edit")){undoMidiNoteTime(f);return;}
    if(!strncmp(op,"edit_midi_event_values:",23)){editMidiEventValues(f,id,op+23);return;}
    if(!strcmp(op,"undo_midi_event_values_edit")){undoMidiEventValues(f);return;}
    if(!strncmp(op,"edit_midi_controller_event:",27)){editMidiControllerEvent(f,id,op+27);return;}
    if(!strcmp(op,"undo_midi_controller_edit")){undoMidiControllerEdit(f);return;}
    if(!strncmp(op,"edit_midi_event_channel:",24)){editMidiEventChannel(f,id,op+24);return;}
    if(!strcmp(op,"undo_midi_event_channel_edit")){undoMidiEventChannelEdit(f);return;}
    if(!strncmp(op,"edit_midi_note_release:",23)){editMidiNoteRelease(f,id,op+23);return;}
    if(!strcmp(op,"undo_midi_note_release_edit")){undoMidiNoteReleaseEdit(f);return;}
    if(!strncmp(op,"edit_midi_notes_batch:",22)){editMidiNotesBatch(f,id,op+22);return;}
    if(!strcmp(op,"undo_midi_notes_batch_edit")){undoMidiNotesBatchEdit(f);return;}
    if(!strncmp(op,"edit_linked_midi_event_fields:",30)){linked_family_fields::run(f,id,op+30);return;}
    constexpr char exclusiveChannelEdit[] = "edit_exclusive_midi_event_channels:";
    constexpr char exclusiveChannelRetain[] = "retain_exclusive_midi_event_channels:";
    constexpr char exclusiveChannelUndo[] = "undo_exclusive_midi_event_channels:";
    if(!strncmp(op,exclusiveChannelEdit,sizeof(exclusiveChannelEdit)-1)){
        linked_family_fields::run(f,id,op+sizeof(exclusiveChannelEdit)-1,true);return;
    }
    if(!strncmp(op,exclusiveChannelRetain,sizeof(exclusiveChannelRetain)-1)){
        linked_family_fields::controlExclusive(f,op+sizeof(exclusiveChannelRetain)-1,true);return;
    }
    if(!strncmp(op,exclusiveChannelUndo,sizeof(exclusiveChannelUndo)-1)){
        linked_family_fields::controlExclusive(f,op+sizeof(exclusiveChannelUndo)-1,false);return;
    }
    if(!strncmp(op,"edit_linked_midi_event_times:",29)){linked_time_geometry::run(f,id,op+29);return;}
    if(!strncmp(op,"edit_linked_note_cc_values:",27)){linked_note_cc_values::run(f,id,op+27);return;}
    if(!strncmp(op,"edit_linked_note_mute:",22)){linked_note_mute::run(f,id,op+22);return;}
    if(!strncmp(op,"inspect_midi_part_linked_cohort:",32)){linked_part_cohort::inspect(f,id,op+32);return;}
    if(!strncmp(op,"inspect_musical_insert_target:",30)){inspectMusicalInsertTarget(f,op+30);return;}
    if(!strncmp(op,"inspect_midi_family_context_snapshot:",37)){midi_family_context::inspect(f,id,op+37);return;}
    if(!strncmp(op,"edit_midi_family_fields:",24)){midi_family_fields_edit::edit(f,id,op+24);return;}
    if(!strncmp(op,"control_midi_family_fields:",27)){midi_family_fields_edit::control(f,op+27);return;}
    if(!strncmp(op,"edit_midi_family_values_batch:",30)){midi_family_batch::operation(f,id,op+30,true);return;}
    if(!strncmp(op,"inspect_midi_family_values_batch:",33)){midi_family_batch::operation(f,id,op+33,false);return;}
    if(!strncmp(op,"control_midi_family_values_batch:",33)){midi_family_batch::control(f,op+33);return;}
    if(!strncmp(op,"edit_midi_family_word:",22)){editMidiFamilyWord(f,id,op+22);return;}
    if(!strcmp(op,"undo_midi_family_word_edit")){undoMidiFamilyWord(f);return;}
    if(!strncmp(op,"edit_midi_part_start:",21)){editMidiPartStart(f,id,op+21);return;}
    if(!strcmp(op,"undo_midi_part_start")){undoMidiPartStart(f);return;}
    if(!strncmp(op,"edit_piano_note_trim:",21)){piano_note_trim::run(f,id,op+21);return;}
    if(!strncmp(op,"restore_midi_family_fields_undo_order:",38)){family_order_comp::restore(f,id,op+38);return;}
    if(!strncmp(op,"control_midi_family_order_compensation:",39)){family_order_comp::control(f,op+39);return;}
    if(!strncmp(op,"insert_midi_family_into_existing_part:",38)){family_existing_insert::insert(f,id,op+38);return;}
    if(!strncmp(op,"insert_into_existing_midi_part:",31)){insertIntoExistingMidiPart(f,id,op+31);return;}
    if(!strncmp(op,"undo_existing_midi_part_insert:",31)){undoExistingMidiPartInsertWire(f,op+31);return;}
    if(!strncmp(op,"retain_existing_midi_part_insert:",33)){retainExistingMidiPartInsertWire(f,op+33);return;}
    if(!strncmp(op,"reconcile_existing_midi_part_insert:",36)){reconcileExistingMidiPartInsertWire(f,op+36);return;}
    if(!strncmp(op,"delete_existing_part_events:",28)){deleteExistingPartEvents(f,id,op+28);return;}
    if(!strcmp(op,"undo_existing_part_event_delete")){undoExistingPartEventDelete(f);return;}
    if(!strcmp(op,"retain_existing_part_event_delete")){retainExistingPartEventDelete(f);return;}
    if(!strncmp(op,"convert_automation_volume_values:",33)){convertAutomationVolumeValues(f,op+33);return;}
    if(!strcmp(op,"inspect_automation_gain_conversion_reference")){inspectAutomationGainConverterV5(f,liveBroker);return;}
    if(!strncmp(op,"inspect_editor_event_selection:",31)){inspectFormalEditorEventSelection(f,op+31);return;}
    if(!strncmp(op,"set_editor_event_selection:",27)){setFormalEditorEventSelection(f,op+27);return;}
    if(!strncmp(op,"preview_piano_selection_action:",31)){piano_selection_actions::operation(f,op+31,false);return;}
    if(!strncmp(op,"apply_piano_selection_action:",29)){piano_selection_actions::operation(f,op+29,true);return;}
    if(!strcmp(op,"restore_editor_event_selection")){restoreFormalEditorEventSelection(f);return;}
    if(!strcmp(op,"release_editor_event_selection")){releaseFormalEditorEventSelection(f);return;}
    if(!strncmp(op,"inspect_editor_active_part_context:",35)){inspectFormalEditorActivePartContext(f,op+35);return;}
    if(!strcmp(op,"inspect_existing_part_delete_recovery")){inspectExistingPartDeleteRecovery(f);return;}
    if(!strncmp(op,"release_existing_part_delete_partial:",37)){releaseExistingPartDeletePartial(f,op+37);return;}
    if(!strncmp(op,"edit_midi_part_normal_left:",27)){editMidiPartNormalLeft(f,id,op+27);return;}
    if(!strncmp(op,"inspect_editor_owned_selection_views:",37)){inspectEditorOwnedSelectionViews(f,op+37);return;}
    if(!strncmp(op,"inspect_part_event_selection:",29)){inspectPartEventSelection(f,op+29);return;}
    if(!strcmp(op,"undo_midi_part_normal_left")){undoMidiPartNormalLeft(f);return;}
    if(!strcmp(op,"redo_midi_part_normal_left")){redoMidiPartNormalLeft(f);return;}
    if(!strcmp(op,"retain_midi_part_normal_left")){retainMidiPartNormalLeft(f);return;}
    if(!strncmp(op,"inspect_midi_part_normal_left_plan:",35)){inspectMidiPartNormalLeftPlan(f,op+35);return;}
    if(!strncmp(op,"edit_midi_part_length:",22)){editMidiPartLength(f,id,op+22);return;}
    if(!strcmp(op,"undo_midi_part_length")){undoMidiPartLength(f);return;}
    if(!strcmp(op,"redo_midi_part_length")){redoMidiPartLength(f);return;}
    if(!strcmp(op,"retain_midi_part_length")){retainMidiPartLength(f);return;}
    if(!strncmp(op,"edit_cc_envelope:",17)){editCcEnvelope(f,id,op+17);return;}
    if(!strcmp(op,"undo_cc_envelope")){undoCcEnvelope(f);return;}
    if(!strcmp(op,"retain_cc_curve_result")){retainCcEnvelopeResult(f);return;}
    if(!strncmp(op,"retain_midi_tempo_curve_type:",29)){p0_tempo::control(f,op+29,true);return;}
    if(!strncmp(op,"undo_midi_tempo_curve_type:",27)){p0_tempo::control(f,op+27,false);return;}
    if(!strcmp(op,"undo_midi_tempo_curve_type")){controlError(f,"explicit_PID_root_and_tempo_mutation_request_required");return;}
    if(!strncmp(op,"edit_midi_tempo_curve_type:",27)){p0_tempo::edit(f,id,op+27,p0_tempo::Action::Curve);return;}
    if(!strncmp(op,"edit_midi_notes_batch_native_planned:",37)){editNoteBatchLegacyRoute(f,id,op+37);return;}   // build 52 (d50 item 3): moves on the tick engine
    if(!strcmp(op,"undo_midi_notes_batch_native_planned")){undoNoteBatchLegacyRoute(f);return;}
    if(!strcmp(op,"retain_midi_part_start")){retainMidiPartStart(f);return;}
    if(!strncmp(op,"inspect_editor_fresh_part_role_diagnostic:",42)){inspectEditorFreshPartAssociationRoleDiagnostic(f,op+42);return;}
    if(!strncmp(op,"inspect_editor_selection_sources:",33)){inspectEditorSelectionSources(f,op+33);return;}
    if(!strcmp(op,"inspect_mixer_automation_lane_candidates")){inspectMixerAutomationLaneCandidates(f);return;}
    if(!strncmp(op,"inspect_editor_fresh_part_association:",38)){inspectEditorFreshPartAssociation(f,op+38);return;}
    if(!strcmp(op,"inspect_native_project_activation")){inspectNativeProjectActivation(f);return;}
    if(!strcmp(op,"inspect_native_window_controllers")){inspectNativeWindowControllers(f);return;}
    if(!strcmp(op,"inspect_detached_repeat_action")){inspectDetachedRepeatAction(f);return;}
    if(!strcmp(op,"inspect_native_repeat_recipient_scope")){inspectNativeRepeatRecipientScope(f);return;}
    if(!strncmp(op,"inspect_project_part_selection:",31)){inspectProjectPartSelection(f,op+31);return;}
    if(!strncmp(op,"inspect_project_selected_objects:",33)){inspectProjectSelectedObjects(f,op+33);return;}
    if(!strncmp(op,"inspect_plugin_engine_scan_state:",33)){pluginEngineScanOperation(f,op+33,false);return;}
    if(!strncmp(op,"rescan_plugin_engine:",21)){pluginEngineScanOperation(f,op+21,true);return;}
    if(!strncmp(op,"inspect_plugin_manager_scan_state:",34)){pluginManagerScanOperation(f,op+34,false);return;}
    if(!strncmp(op,"rescan_plugin_manager:",22)){pluginManagerScanOperation(f,op+22,true);return;}
    if(!strcmp(op,"inspect_semantic_binding_descriptors")){inspectSemanticBindingDescriptors(f,nullptr);return;}
    if(!strncmp(op,"inspect_semantic_binding_options:",33)){inspectSemanticBindingOptions(f,op+33);return;}
    if(!strcmp(op,"inspect_semantic_binding_class_lookup")){inspectSemanticBindingClassLookup(f,nullptr);return;}
    if(!strncmp(op,"inspect_semantic_binding_descriptors:",37)){inspectSemanticBindingDescriptors(f,op+37);return;}
    if(!strncmp(op,"test_semantic_repeat_binding_roundtrip:",39)){testSemanticRepeatBindingRoundtrip(f,op+39);return;}
    if(!strncmp(op,"set_semantic_repeat_binding_value:",34)){setSemanticRepeatBindingValue(f,op+34);return;}
    if(!strcmp(op,"inspect_native_repeat_receiver_identity")){inspectNativeRepeatReceiverIdentity(f);return;}
    if(!strcmp(op,"inspect_selection_context_registry")){inspectSelectionContextRegistry(f);return;}
    if(!strncmp(op,"inspect_midi_tempo_owner_provider:",34)){inspectMidiTempoOwnerProvider(f,op+34);return;}
    if(!strncmp(op,"inspect_midi_duration_staging:",30)){inspectMidiDurationStaging(f,op+30);return;}
    if(!strncmp(op,"inspect_midi_tempo_owner_context:",33)){inspectMidiTempoOwnerContext(f,op+33);return;}
    if(!strncmp(op,"inspect_midi_event_families:",28)){inspectMidiEventFamilies(f,op+28);return;}
    if(!strncmp(op,"inspect_midi_event_channels:",28)){inspectMidiEventChannels(f,op+28);return;}
    if(!strncmp(op,"inspect_cc_curve_shape:",23)){inspectCcCurveShapeDiagnostic(f,op+23);return;}
    if(!strncmp(op,"inspect_cc_curve_diagnostic:",28)){inspectCcCurveDiagnostic(f,op+28);return;}
    if(!strncmp(op,"inspect_midi_time_context:",26)){inspectMidiTimeContext(f,op+26);return;}
    if(!strncmp(op,"inspect_midi_native_coordinate:",31)){inspectMidiNativeCoordinate(f,op);return;}
    if(!strncmp(op,"inspect_project_native_coordinates:",35)){inspectProjectNativeCoordinates(f,op+35);return;}
    if(!strncmp(op,"inspect_midi_native_coordinates:",32)){inspectMidiNativeCoordinates(f,op);return;}
    if(!strncmp(op,"inspect_midi_time_canonicalization:",35)){inspectMidiTimeCanonicalization(f,op);return;}
    if(!strcmp(op,"inspect_midi_notes")){inspectMidiNotes(f,nullptr);return;}
    if(!strncmp(op,"inspect_midi_notes:",19)){inspectMidiNotes(f,op+19);return;}
    if(!strncmp(op,"inspect_selected_piano_note_overlap_commands:",45)){pianoTimeOperation(f,id,op+45,true);return;}
    if(!strncmp(op,"remove_selected_piano_note_overlaps:",36)){pianoTimeOperation(f,id,op+36,false);return;}
    if(!strncmp(op,"inspect_selected_piano_note_functions:",38)){pianoTimeOperation(f,id,op+38,true,true);return;}
    if(!strncmp(op,"apply_selected_piano_note_function:",35)){pianoTimeOperation(f,id,op+35,false,true);return;}
    if(!strcmp(op,"undo_selected_piano_note_function")){controlPianoFunction(f,"undo");return;}
    if(!strcmp(op,"redo_selected_piano_note_function")){controlPianoFunction(f,"redo");return;}
    if(!strcmp(op,"retain_selected_piano_note_function")){controlPianoFunction(f,"retain");return;}
    if(!strcmp(op,"inspect_selected_piano_note_function_receipt")){controlPianoFunction(f,"inspect");return;}
    if(!strncmp(op,"inspect_piano_note_time_commands:",33)){pianoTimeOperation(f,id,op+33,true);return;}
    if(!strncmp(op,"edit_selected_piano_note_time:",30)){pianoTimeOperation(f,id,op+30,false);return;}
    if(!strcmp(op,"undo_selected_piano_note_time")){controlPianoTime(f,"undo");return;}
    if(!strcmp(op,"redo_selected_piano_note_time")){controlPianoTime(f,"redo");return;}
    if(!strcmp(op,"retain_selected_piano_note_time")){controlPianoTime(f,"retain");return;}
    if(!strcmp(op,"inspect_selected_piano_note_time_receipt")){controlPianoTime(f,"inspect");return;}
    if(!strncmp(op,"quantize_selected_midi_notes:",29)){editQuantizeContent(f,id,op+29);return;}
    if(!strcmp(op,"undo_quantize_selected_midi_notes")){controlQuantizeContent(f,"undo");return;}
    if(!strcmp(op,"redo_quantize_selected_midi_notes")){controlQuantizeContent(f,"redo");return;}
    if(!strcmp(op,"retain_quantize_selected_midi_notes")){controlQuantizeContent(f,"retain");return;}
    if(!strcmp(op,"inspect_quantize_selected_midi_notes_receipt")){controlQuantizeContent(f,"inspect");return;}
    if(!strncmp(op,"stretch_midi_parts_content:",27)){stretchMidiPartsBatch(f,id,op+27);return;}
    if(!strcmp(op,"inspect_midi_parts_stretch_receipt")){controlPartStretchBatch(f,"inspect");return;}
    if(!strcmp(op,"undo_midi_parts_stretch")){controlPartStretchBatch(f,"undo");return;}
    if(!strcmp(op,"redo_midi_parts_stretch")){controlPartStretchBatch(f,"redo");return;}
    if(!strcmp(op,"retain_midi_parts_stretch")){controlPartStretchBatch(f,"retain");return;}
    if(!strncmp(op,"stretch_midi_part_content:",26)){stretchConcreteMidiPart(f,id,op+26);return;}
    if(!strcmp(op,"undo_midi_part_stretch_content")){part_stretch_content::pscUndo(f);part_stretch_content::releaseScratch();return;}
    if(!strcmp(op,"redo_midi_part_stretch_content")){part_stretch_content::pscRedo(f);part_stretch_content::releaseScratch();return;}
    if(!strcmp(op,"retain_midi_part_stretch_content")){part_stretch_content::pscRetain(f);part_stretch_content::releaseScratch();return;}
    if(!strcmp(op,"inspect_midi_part_stretch_content_receipt")){inspectPartStretchContentReceipt(f);return;}
    if(!strncmp(op,"glue_midi_parts:",16)){glueConcreteMidiParts(f,id,op+sizeof("glue_midi_parts:")-1);return;}
    if(!strcmp(op,"undo_midi_parts_glue")){part_glue::pgUndo(f);part_glue::releaseScratch();return;}
    if(!strcmp(op,"redo_midi_parts_glue")){part_glue::pgRedo(f);part_glue::releaseScratch();return;}
    if(!strcmp(op,"retain_midi_parts_glue")){part_glue::pgRetain(f);part_glue::releaseScratch();return;}
    if(!strcmp(op,"inspect_midi_parts_glue_receipt")){inspectPartGlueReceipt(f);return;}
    if(!strncmp(op,"split_midi_part:",16)){splitConcreteMidiPart(f,id,op+16);return;}
    if(!strncmp(op,"export_midi_file_headless:",26)){p0_smf_export::run(f,id,op+26);return;}
    if(!strncmp(op,"import_midi_file_headless:",26)){p0_smf_import::run(f,id,op+26);return;}
    if(!strncmp(op,"retain_midi_file_import:",24)){p0_smf_import::control(f,op+24,p0_smf_import::Control::Retain);return;}
    if(!strncmp(op,"undo_midi_file_import:",22)){p0_smf_import::control(f,op+22,p0_smf_import::Control::Undo);return;}
    if(!strncmp(op,"reconcile_midi_file_import:",27)){p0_smf_import::control(f,op+27,p0_smf_import::Control::Reconcile);return;}
    if(!strncmp(op,"acknowledge_midi_file_import:",29)){p0_smf_import::control(f,op+29,p0_smf_import::Control::Acknowledge);return;}
    if(!strncmp(op,"inspect_midi_part_split_preferences:",36)){inspectPartSplitPreferences(f,op+36);return;}
    if(!strcmp(op,"undo_midi_part_split")){if(part_split::receipt.policyScoped){controlError(f,"explicit_split_receipt_scope_required");return;}part_split::pgUndo(f);part_split::releaseScratch();return;}
    if(!strncmp(op,"undo_midi_part_split:",21)){p0_split::control(f,op+21,p0_split::Control::Undo);return;}
    if(!strcmp(op,"redo_midi_part_split")){if(part_split::receipt.policyScoped){controlError(f,"explicit_split_receipt_scope_required");return;}part_split::pgRedo(f);part_split::releaseScratch();return;}
    if(!strncmp(op,"redo_midi_part_split:",21)){p0_split::control(f,op+21,p0_split::Control::Redo);return;}
    if(!strcmp(op,"retain_midi_part_split")){if(part_split::receipt.policyScoped){controlError(f,"explicit_split_receipt_scope_required");return;}part_split::pgRetain(f);part_split::releaseScratch();return;}
    if(!strncmp(op,"retain_midi_part_split:",23)){p0_split::control(f,op+23,p0_split::Control::Retain);return;}
    if(!strcmp(op,"inspect_midi_part_split_receipt")){if(part_split::receipt.policyScoped){controlError(f,"explicit_split_receipt_scope_required");return;}inspectPartSplitReceipt(f);part_split::releaseScratch();return;}
    if(!strncmp(op,"inspect_midi_part_split_receipt:",32)){p0_split::control(f,op+32,p0_split::Control::Inspect);return;}
    if(!strncmp(op,"reconcile_midi_part_split:",26)){p0_split::control(f,op+26,p0_split::Control::Reconcile);return;}
    if(!strcmp(op,"quantize_probe_insert")){quantizeProbeInsert(f,id,nullptr);return;}
    if(!strncmp(op,"quantize_dispatch:",18)){quantizeDispatch(f,id,op+18);return;}
    if(!strcmp(op,"quantize_confirm")){quantizeConfirm(f,id,nullptr);return;}
    if(!strncmp(op,"quantize_confirm:",17)){quantizeConfirm(f,id,op+17);return;}
    if(!strcmp(op,"quantize_probe_cleanup")){quantizeProbeCleanup(f,id,nullptr);return;}
    // Domain 26 (edit_selection). Every payload prefix carries its own ':' so no shorter prefix can
    // swallow a longer operation name -- the defect that made `set_tempo` swallow `set_tempo_via_box` --
    // and the longest prefix is tested first for the same reason.
    if(!strncmp(op,"inspect_edit_state:",19)){inspectEditState(f,op+19);return;}
    if(!strcmp(op,"inspect_edit_state")){inspectEditState(f,nullptr);return;}
    if(!strcmp(op,"select_all_objects")){selectAllObjects(f,id);return;}
    if(!strcmp(op,"invert_object_selection")){invertObjectSelection(f,id);return;}
    if(!strncmp(op,"set_snap_type:",14)){setSnapType(f,id,op+14);return;}
    if(!strncmp(op,"set_grid_type:",14)){setGridType(f,id,op+14);return;}
    if(!strncmp(op,"select_tool:",12)){selectTool(f,id,op+12);return;}
    if(!strncmp(op,"zoom_view:",10)){zoomView(f,id,op+10);return;}
    if(!strncmp(op,"set_snap:",9)){setSnap(f,id,op+9);return;}
    // Domain 26, the RANGE half. `select_all_objects` and `invert_object_selection` answer a
    // BOOLEAN (is anything selected) and a boolean cannot say WHERE a selection starts or ends, so
    // "range selection" had no reader at all while the object half was implemented. These two routes
    // close that: `inspect_selection_range` dispatches `Transport|Locate Selection` and
    // `Transport|Locate Selection End` and reports the pair as two seconds values, and `select_range`
    // is the Edit| command family that changes it, confirmed by that same reader. Both prefixes carry
    // their delimiter and neither is a prefix of the other.
    if(!strcmp(op,"inspect_selection_range")){inspectSelectionRange(f,id);return;}
    if(!strncmp(op,"select_range:",13)){selectRange(f,id,op+13);return;}
    // The host's own object model through the in-host MIDI Remote driver. SEND AND DRAIN ARE SEPARATE
    // CALLS on purpose: this bridge answers on the host's UI thread, and the driver's reply leaves through
    // the host's idle handling -- waiting here would block the loop that produces the answer.
    if(!strcmp(op,"host_object_drain")){hostObjectDrain(f,nullptr);return;}
    // THE LEASE-NAMED DRAIN, as an OPTIONAL PAYLOAD on the operation that already exists rather than as
    // a second operation name. The reason is the wire, not tidiness: a drain has exactly one behaviour
    // and two ways of asking for it, and the operation the host advertises is `host_object_drain`. The
    // literal below carries NO colon and tests `op[17]` before stepping over it -- the
    // `op[N]==':'?op+N+1:nullptr` shape `test_dispatch_offsets.py` checks mechanically -- so the bare
    // form still falls through to its own `strcmp` route above and `host_object_drainanything` is not
    // silently treated as the bare form.
    //
    // WHY THE DRAIN NEEDED A LEASE AT ALL: it EMPTIES the frame ring, so a second consumer is invisible
    // to every one-sender counter this workspace had (`dropped`, `malformed`, `sent`). The accounting in
    // `host_object_drain` and `host_object_status` is what makes such a consumer visible by name; this
    // form is what lets the owner show that it is the owner, and a claim that does not match
    // `host-token.lock` is refused rather than counted.
    if(!strncmp(op,"host_object_drain",17)){
        const char* argument=op[17]==0x3a?op+18:nullptr;
        hostObjectDrain(f,argument);return;
    }
    if(!strcmp(op,"host_object_status")){inspectHostObjectStatus(f);return;}
    if(!strncmp(op,"host_object_send:",17)){hostObjectSend(f,id,op+17);return;}
    if(!strncmp(op,"inspect_host_root:",18)){inspectHostRoot(f,id,op+18);return;}
    // The host's own menu. The menu survey measured 875 command items with unique slot ids and established
    // that UIPI blocks WM_COMMAND from outside the host (host is High, our clients are Medium), so this is
    // the only place the id can be tried at all.
    if(!strncmp(op,"invoke_host_menu_path:",22)){invokeHostMenuPath(f,id,op+22);return;}
    if(!strcmp(op,"open_project_save_as")){openProjectSaveAs(f,id);return;}
    if(!strcmp(op,"inspect_host_menu_owners")){inspectHostMenuOwners(f);return;}
    if(!strcmp(op,"inspect_host_menu")){inspectHostMenu(f,nullptr);return;}
    if(!strncmp(op,"inspect_host_menu:",18)){inspectHostMenu(f,op+18);return;}
    // 23, not 22: a short count makes op[22] the literal's own 'y', so `:find=` arrives glued to it and
    // the class name is parsed out of the operation name. Same defect class as the earlier
    // inspect_host_children and inspect_instrument_slot offsets.
    if(!strcmp(op,"inspect_class_registry")){inspectClassRegistry(f,nullptr);return;}
    if(!strncmp(op,"inspect_class_registry:",23)){inspectClassRegistry(f,op+23);return;}
    // Read-only, bounded, and it never calls: reads image+name_rva, compares the class
    // name, and reports. See previewer-class-pin.inc for the two RVAs and their evidence.
    if(!strncmp(op,"inspect_media_browser_interaction:",34)){mediaBrowserInteractionOperation(f,op+34,0);return;}
    if(!strncmp(op,"set_media_browser_result_selection:",35)){mediaBrowserInteractionOperation(f,op+35,1);return;}
    if(!strncmp(op,"set_media_browser_audio_preview:",32)){mediaBrowserInteractionOperation(f,op+32,2);return;}
    if(!strncmp(op,"inspect_media_browser_search:",29)){mediaBrowserSearchOperation(f,op+29,false);return;}
    if(!strncmp(op,"set_media_browser_search:",25)){mediaBrowserSearchOperation(f,op+25,true);return;}
    if(!strncmp(op,"inspect_media_browser_results:",30)){inspectNativeMediaBrowserResults(f,op+30);return;}
    if(!strncmp(op,"inspect_media_browser_selected_path:",36)){inspectNativeMediaBrowserSelectedPath(f,op+36);return;}
    if(!strncmp(op,"inspect_selected_media_preset_resource:",39)){inspectSelectedMediaPresetResource(f,op+39);return;}
    if(!strcmp(op,"inspect_previewer_class_pin")){inspectPreviewerClassPin(f,nullptr);return;}
    // 28, not 27: a short count leaves the ':' glued to the argument ("rva=..." would arrive
    // as ":rva=..."). Same off-by-one defect class as inspect_class_registry above.
    if(!strncmp(op,"inspect_previewer_class_pin:",28)){inspectPreviewerClassPin(f,op+28);return;}
    // 每个菜单槽上挂着一条 0x80 字节宿主记录（`dwItemData`，1099/1099 非空）。指针外部读得到，
    // 记录本身读不到（宿主 High / 客户端 Medium，OpenProcess(PROCESS_VM_READ) 被拒 err 5），
    // 而桥在宿主内部 —— 这是给那 375 条未定名菜单项找名字的唯一入口。
    if(!strcmp(op,"inspect_menu_slots")){inspectMenuSlots(f,nullptr);return;}
    if(!strncmp(op,"inspect_menu_slots:",19)){inspectMenuSlots(f,op+19);return;}
    if(!strncmp(op,"invoke_menu_slot:",17)){invokeMenuSlot(f,id,op+17);return;}
    // The input side, read-only: the host's OWN hit test at the live cursor position, answered in the
    // same `w`/`c`/`b` index spaces `inspect_host_dialogs` uses. Placed in the channel-FREE chain on
    // purpose: it needs no mixer tree, and a route in the channel-dependent chain compiles, is
    // reachable, and refuses at runtime because `channels` is not in scope there.
    // The input side, read-only: the host's OWN hit test, answered in the same `w`/`c`/`b` index
    // spaces `inspect_host_dialogs` uses. Placed in the channel-FREE chain on purpose: it needs no
    // mixer tree, and a route in the channel-dependent chain compiles, is reachable, and refuses at
    // runtime because `channels` is not in scope there.
    //
    // TWO FORMS, and the length is checked against the literal (18) because that length IS the offset
    // handed to the handler: the bare form samples the live cursor, the colon form names a screen
    // point. `test_dispatch_offsets.py` fails if the number and the literal ever disagree -- the defect
    // that once made `inspect_instrument_slot`'s depth argument address the name's own `o`.
    // TWO routes, not one prefix match, because the reachability gate recognises exactly two
    // shapes -- `strcmp(op,"NAME")` for a bare operation and `strncmp(op,"NAME:",N)` for one that
    // carries a payload. The single `strncmp(op,"inspect_host_input",18)` this replaced was
    // correct at runtime but invisible to the gate, so `check_bridge_reachability.py` reported the
    // operation UNREACHABLE and the only way to silence that would have been to weaken the gate.
    // The split also rejects `inspect_host_input<anything>` without a colon, which the prefix
    // match accepted and then handed to the handler as the BARE form.
    if(!strcmp(op,"inspect_host_input")){inspectHostInput(f,nullptr);return;}
    if(!strncmp(op,"inspect_host_input:",19)){inspectHostInput(f,op+19);return;}
    // Domain 24 (control_room). All three routes are channel-FREE, so they go in this chain and not
    // the mixer-dependent one: a route down there compiles, is advertised, is reachable, and refuses
    // at runtime because `channels` is not in scope. They also sit BEFORE the allow-list filter, so
    // the two hand-maintained literals cannot disagree about whether this operation exists.
    //
    // EVERY PREFIX CARRIES ITS `:` AND ITS OWN LENGTH, which is the recorded `set_tempo` /
    // `set_tempo_via_box` shadowing defect: a prefix without its delimiter also matches a longer
    // operation's name, and the offset handed to the handler then lands inside the name itself.
    // `control_room_read:` is 18 characters and `control_room_write:` is 19; they differ at the
    // first character after `control_room_`, so neither can swallow the other.
    if(!strcmp(op,"control_room_paths")){controlRoomEmitPaths(f);return;}
    if(!strncmp(op,"control_room_read:",18)){controlRoomQueue(f,id,op+18,false);return;}
    if(!strncmp(op,"control_room_write:",19)){controlRoomQueue(f,id,op+19,true);return;}
    // Domains 7/8 (audio_editing, audio_time_pitch). READ ONLY and channel-free: it takes the
    // project object and the generic event interface, and nothing from the mixer tree, so a route in
    // the channel-dependent chain would compile, be advertised, be reachable and then refuse at
    // runtime with `channels` not in scope. It sits BEFORE the allow-list filter, so the two
    // hand-maintained literals cannot disagree about whether this operation exists.
    //
    // The literal carries NO colon and the guard tests `op[19]` before stepping over it, which is
    // the `op[N]==':'?op+N+1:nullptr` shape. `test_dispatch_offsets.py` decides all three properties
    // mechanically: the length argument must equal the literal's length (19 -- it is ALSO the
    // offset the handler is handed), a guarded colon must forward one past the character it tested,
    // and no route literal may be a prefix of another. The bare form passes nullptr, which the
    // handler reads as "use the default depth".
    if(!strncmp(op,"inspect_event_times",19)){
        const char* argument=op[19]==0x3a?op+20:nullptr;
        inspectEventTimes(f,argument);return;
    }
    // Domains 17/18/20/28 (chords, score, pool_mediahay, app_settings). READ ONLY and channel-free:
    // it needs the class registry's own by-name map and Win32's window/path APIs, and nothing from
    // the mixer tree -- a route in the channel-dependent chain would compile, be advertised, be
    // reachable, and then refuse at runtime with `channels` not in scope. It sits BEFORE the
    // allow-list filter, so the two hand-maintained literals cannot disagree about whether this
    // operation exists.
    //
    // The literal is 26 characters and the guard tests `op[26]` before stepping over it, which is
    // the `op[N]==':'?op+N+1:nullptr` shape `test_dispatch_offsets.py` checks mechanically. The bare
    // form passes nullptr and the handler then uses its built-in per-domain needle list.
    if(!strncmp(op,"inspect_registration_state",26)){
        const char* argument=op[26]==0x3a?op+27:nullptr;
        inspectDomainState(f,argument);return;
    }
'''
body = body.replace(anchor, dispatch + anchor, 1)
body = body.replace('if(strcmp(op,"inspect_insert_parameters")',
    # THE ALLOW-LIST FILTER, and the names at the END are the fix for a real defect.
    #
    # Everything not listed here is refused by the HOST with `unsupported_operation`, and the
    # filter runs BEFORE the routes further down the chain -- so a payload form that is routed
    # later but not named HERE is dead: it is rejected before its route is ever reached.
    #
    # `inspect_tempo_editor:` and `create_track_factory:` were in exactly that state. Their BARE
    # forms still worked, which is why the defect stayed invisible for so long: the bare route is
    # `strcmp(op,"create_track_factory")`, which matches, so only the colon forms died -- and that
    # reads like the host rejecting an ARGUMENT rather than never receiving one.
    #
    # Both are added as PREFIXES of the name plus ':' (14..21 chars, matching each name's length
    # plus one) so the bare form still falls through to its own `strcmp` route while the colon
    # forms pass this filter on the way to theirs.
    #
    # `insert_midi_notes_undo:` IS THE ELEVENTH RECURRENCE OF "ROUTED BUT NOT LET THROUGH", and it is
    # recorded here rather than quietly fixed because it cost a live run to find. The `KEEP` half needed
    # no entry (the flag lives inside `insert_midi_notes`'s own payload) but its UNDO half is a separate
    # operation name whose route sits in `crud_bridge.inc` BELOW this filter -- so `insert_midi_notes`
    # advertised, routed, and then answered `unsupported_operation` for the receipt it had just handed
    # out. That reply is the most misleading possible one: the wire form was printed BY THE HOST in the
    # insert reply, and the host then refused it. `check_bridge_reachability.py` did not catch it because
    # it only inspects operations this client declares as DYNAMIC, and the whole point of the run was to
    # exercise forms the client's tables did not yet know about.
    # `nudge_census` AND `nudge:` ARE THE TWELFTH RECURRENCE, and they are added here in the SAME edit
    # that adds their routes for a reason: the two lists are the pair that must agree, and adding the
    # route without this name is a no-op that still compiles, still advertises, and answers
    # `unsupported_operation` -- which reads like a host refusal rather than a wiring mistake.
    #
    # `nudge_census` is a BARE form, so `strcmp`; `nudge:` is a PREFIX, so `strncmp` at the literal's
    # length INCLUDING the colon. The generator asserts both afterwards by READING THEM BACK OUT of the
    # generated file, because "I put the route in the right place" is not evidence that the operation is
    # reachable -- the allow-list is what decides that, not the position.
    'if(strncmp(op,"insert_plugin:",14)&&strncmp(op,"inspect_plugin_parameter_context_menu:",38)&&strncmp(op,"remove_tool_plugin:",19)&&strncmp(op,"set_channel_parameter:",22)&&strncmp(op,"set_plugin_parameter:",21)&&strncmp(op,"inspect_plugin_handler_qi:",26)&&strncmp(op,"inspect_plugin_parameters:",26)&&strcmp(op,"test_plugin_insert_restore")&&strcmp(op,"inspect_insert_parameters")&&strncmp(op,"inspect_mixer_scopes",20)&&strncmp(op,"inspect_mixer_section_parameters:",33)&&strncmp(op,"inspect_strip_state_module_identity:",36)&&strncmp(op,"inspect_strip_acquired_controller_state:",40)&&strncmp(op,"inspect_mixer_automation_parameter_bindings:",44)&&strncmp(op,"inspect_mixer_parameter_plain_values:",37)&&strncmp(op,"inspect_mixer_parameter_display_values:",39)&&strncmp(op,"inspect_mixer_parameter_options:",32)&&strncmp(op,"inspect_instrument_note_expression_types:",41)&&strncmp(op,"inspect_instrument_note_expression_values:",42)&&strncmp(op,"inspect_mixer_parameter_normalized_samples:",43)&&strncmp(op,"create_owned_plugin_automation_lane:",36)&&strncmp(op,"preview_plugin_automation_points:",33)&&strncmp(op,"edit_plugin_automation_points:",30)&&strncmp(op,plugin_point_curve::operation,sizeof(plugin_point_curve::operation)-1)&&strncmp(op,"verify_and_retain_strip_module:",31)&&strncmp(op,"inspect_strip_state_interfaces:",31)&&strncmp(op,"inspect_strip_processing_state_difference:",42)&&strncmp(op,"plan_strip_parameter_group:",27)&&strncmp(op,"apply_strip_parameter_group:",28)&&strncmp(op,"discard_owned_empty_strip_group:",32)&&strncmp(op,"apply_strip_group_baseline_rollback:",36)&&strncmp(op,"apply_strip_parameter_group_keep:",33)&&strncmp(op,"plan_strip_group_baseline_rollback:",35)&&strncmp(op,"plan_strip_parameter_group_keep:",32)&&strncmp(op,"capture_strip_processing_state:",31)&&strncmp(op,"seal_strip_processing_state:",28)&&strncmp(op,"restore_strip_processing_state:",31)&&strncmp(op,"release_strip_processing_state:",31)&&strncmp(op,"replace_nonempty_strip_module:",30)&&strncmp(op,"restore_nonempty_strip_module:",30)&&strncmp(op,"retain_nonempty_strip_module:",sizeof("retain_nonempty_strip_module:")-1)&&strncmp(op,"clear_strip_module:",sizeof("clear_strip_module:")-1)&&strncmp(op,"retain_strip_module_clear:",sizeof("retain_strip_module_clear:")-1)&&strncmp(op,"undo_strip_module_clear:",sizeof("undo_strip_module_clear:")-1)&&strncmp(op,"clear_instrument_slot:",sizeof("clear_instrument_slot:")-1)&&strncmp(op,"reconcile_instrument_slot_clear:",sizeof("reconcile_instrument_slot_clear:")-1)&&strncmp(op,"load_empty_strip_module:",24)&&strncmp(op,"restore_empty_strip_module:",27)&&strncmp(op,"inspect_strip_module_menu_identity:",35)&&strncmp(op,"inspect_strip_module_options:",29)&&strncmp(op,"inspect_strip_plain_conversion:",31)&&strncmp(op,"inspect_strip_module_selection:",31)&&strncmp(op,"set_strip_eq_alias_parameter:",29)&&strncmp(op,"inspect_strip_eq_owner:",23)&&strncmp(op,"restore_strip_eq_alias_parameter_edit:",38)&&strncmp(op,"inspect_strip_standard_parameters:",34)&&strncmp(op,"inspect_strip_parameter_options:",32)&&strncmp(op,"set_strip_parameter:",20)&&strncmp(op,"restore_strip_parameter_edit:",29)&&strncmp(op,"assign_mixer_routing_destination:",33)&&strncmp(op,"prepare_mixer_routing_destinations:",35)&&strncmp(op,"inspect_mixer_routing_destinations:",35)&&strcmp(op,"inspect_mixer_channel_state")&&strcmp(op,"inspect_mixer_controls_state")&&strcmp(op,"inspect_overview_mixer_state")&&strncmp(op,"set_mixer_volume_db:",20)&&strncmp(op,"set_mixer_field_raw:",20)&&strncmp(op,"inspect_mixer_field_raw:",sizeof("inspect_mixer_field_raw:")-1)&&strncmp(op,"set_mixer_solo_transition:",26)&&strncmp(op,"inspect_instrument_slot",23)&&strncmp(op,"insert_plugin_suppress_editor_window:",sizeof("insert_plugin_suppress_editor_window:")-1)&&strncmp(op,"load_instrument_suppress_editor_window:",sizeof("load_instrument_suppress_editor_window:")-1)&&strncmp(op,"retain_scoped_plugin_load:",sizeof("retain_scoped_plugin_load:")-1)&&strncmp(op,"undo_scoped_plugin_load:",sizeof("undo_scoped_plugin_load:")-1)&&strncmp(op,"clear_scoped_plugin_slot:",sizeof("clear_scoped_plugin_slot:")-1)&&strncmp(op,"open_plugin_editor:",sizeof("open_plugin_editor:")-1)&&strncmp(op,"close_plugin_editor:",sizeof("close_plugin_editor:")-1)&&strncmp(op,"insert_plugin_preset_state:",sizeof("insert_plugin_preset_state:")-1)&&strncmp(op,"retain_insert_plugin_preset_state:",sizeof("retain_insert_plugin_preset_state:")-1)&&strncmp(op,"undo_insert_plugin_preset_state:",sizeof("undo_insert_plugin_preset_state:")-1)&&strncmp(op,"inspect_insert_slot_controls:",sizeof("inspect_insert_slot_controls:")-1)&&strncmp(op,"set_insert_slot_bypass:",sizeof("set_insert_slot_bypass:")-1)&&strncmp(op,"retain_insert_slot_bypass:",sizeof("retain_insert_slot_bypass:")-1)&&strncmp(op,"undo_insert_slot_bypass:",sizeof("undo_insert_slot_bypass:")-1)&&strncmp(op,"inspect_insert_slot_power:",sizeof("inspect_insert_slot_power:")-1)&&strncmp(op,"set_insert_slot_power:",sizeof("set_insert_slot_power:")-1)&&strncmp(op,"retain_insert_slot_power:",sizeof("retain_insert_slot_power:")-1)&&strncmp(op,"undo_insert_slot_power:",sizeof("undo_insert_slot_power:")-1)&&strncmp(op,"inspect_instrument_load",23)&&strncmp(op,"load_instrument:",16)&&strncmp(op,"unload_instrument:",18)&&strncmp(op,"undo_bridge_track:",18)&&strncmp(op,"inspect_tempo_editor:",21)&&strncmp(op,"create_track_factory:",21)&&strncmp(op,"insert_midi_notes_undo:",23)&&strncmp(op,"inspect_channel_owned_automation:",33)&&strncmp(op,"inspect_existing_automation_points_batch:",41)&&strncmp(op,"inspect_existing_automation_points:",35)&&strncmp(op,"edit_existing_automation_points:",32)&&strncmp(op,"inspect_channel_automation_keys:",32)&&strcmp(op,"inspect_automation_owner_gate_interfaces")&&strcmp(op,"nudge_census")&&strncmp(op,"nudge:",6)', 1)
# Channel-dependent operations must pass the global rejection predicate before dispatch.
# Match the complete literal including its colon; handler presence alone is insufficient.
sidechain_prefixes = ['inspect_plugin_sidechain_endpoints:', 'prepare_plugin_sidechain_sender:', 'assign_plugin_sidechain_send:', 'restore_plugin_sidechain_send_destination:', 'release_plugin_sidechain_snapshot:', 'inspect_plugin_sidechain_activation:', 'set_plugin_sidechain_activation:']
sidechain_allow_anchor = '&&strncmp(op,"assign_mixer_routing_destination:",33)'
assert body.count(sidechain_allow_anchor) == 1, 'sidechain_allowlist_anchor_not_unique'
body = body.replace(sidechain_allow_anchor,
    ''.join('&&strncmp(op,"%s",%d)' % (p, len(p)) for p in sidechain_prefixes)
    + sidechain_allow_anchor, 1)
anchor = '    if(channels&&!strcmp(op,"inspect_insert_parameters"))'
# Domain 12 (instruments). These take the `channels` object, so they route in the CHANNEL-DEPENDENT
# chain rather than the channel-free one above. `inspect_instrument_load` is 23 characters and the
# offset is that plus its colon, in the `op[N]==':'?op+N+1` form -- the form the earlier
# `inspect_instrument_slot` route got wrong by comparing 21 of 23 characters, which silently dropped
# its depth argument on every call.
body = body.replace(anchor, '''    if(channels&&!strncmp(op,"prepare_plugin_sidechain_sender:",32)){plugin_sidechain::prepare(f,channels,op,id);mixer->release();return;}
    if(channels&&!strncmp(op,"restore_plugin_sidechain_send_destination:",42)){plugin_sidechain::assign(f,channels,op,id);mixer->release();return;}
    if(channels&&!strncmp(op,"inspect_plugin_sidechain_activation:",36)){plugin_sidechain_activation::inspect(f,channels,op);mixer->release();return;}
    if(channels&&!strncmp(op,"set_plugin_sidechain_activation:",32)){plugin_sidechain_activation::set(f,channels,op,id);mixer->release();return;}
    if(channels&&!strncmp(op,"inspect_plugin_sidechain_endpoints:",35)){plugin_sidechain::inspect(f,channels,op,id);mixer->release();return;}
    if(channels&&!strncmp(op,"assign_plugin_sidechain_send:",29)){plugin_sidechain::assign(f,channels,op,id);mixer->release();return;}
    if(channels&&!strncmp(op,"release_plugin_sidechain_snapshot:",34)){plugin_sidechain::release(f,op);mixer->release();return;}
    if(channels&&!strncmp(op,"assign_mixer_routing_destination:",33)){assignMixerRoutingDestination(f,channels,op,id);mixer->release();return;}
    if(channels&&(!strncmp(op,"prepare_mixer_routing_destinations:",35)||!strncmp(op,"inspect_mixer_routing_destinations:",35))){inspectMixerRoutingDestinations(f,channels,op,id);mixer->release();return;}
    if(channels&&!strcmp(op,"inspect_overview_mixer_state")){inspectMixerChannelState(f,channels,true);mixer->release();return;}
    if(channels&&!strcmp(op,"inspect_mixer_controls_state")){inspectMixerChannelState(f,channels,false,true);mixer->release();return;}
    if(channels&&!strcmp(op,"inspect_mixer_channel_state")){inspectMixerChannelState(f,channels);mixer->release();return;}
    if(channels&&!strncmp(op,"set_mixer_solo_transition:",26)){setMixerSoloTransition(f,channels,id,op);mixer->release();return;}
    if(channels&&(!strncmp(op,"set_mixer_field_raw:",20)||!strncmp(op,"inspect_mixer_field_raw:",sizeof("inspect_mixer_field_raw:")-1))){setMixerFieldRaw(f,channels,id,op);mixer->release();return;}
    if(channels&&!strncmp(op,"set_mixer_volume_db:",20)){setMixerVolumeDb(f,channels,id,op);mixer->release();return;}
    if(channels&&!strncmp(op,"inspect_instrument_load",23)){const char* argument=op[23]==0x3a?op+24:nullptr;instrumentLoadPreflight(f,channels,argument);mixer->release();return;}
    if(channels&&(!strncmp(op,"insert_plugin_suppress_editor_window:",sizeof("insert_plugin_suppress_editor_window:")-1)||!strncmp(op,"load_instrument_suppress_editor_window:",sizeof("load_instrument_suppress_editor_window:")-1)||!strncmp(op,"retain_scoped_plugin_load:",sizeof("retain_scoped_plugin_load:")-1)||!strncmp(op,"undo_scoped_plugin_load:",sizeof("undo_scoped_plugin_load:")-1)||!strncmp(op,"clear_scoped_plugin_slot:",sizeof("clear_scoped_plugin_slot:")-1)||!strncmp(op,"open_plugin_editor:",sizeof("open_plugin_editor:")-1)||!strncmp(op,"close_plugin_editor:",sizeof("close_plugin_editor:")-1)||!strncmp(op,"insert_plugin:expected_pid=",sizeof("insert_plugin:expected_pid=")-1)||!strncmp(op,"load_instrument:expected_pid=",sizeof("load_instrument:expected_pid=")-1))){p0_background_plugin_load::run(f,channels,id,op);mixer->release();return;}
    if(channels&&!strncmp(op,"load_instrument:",16)){instrumentLoadRun(f,channels,id,op);mixer->release();return;}
    if(channels&&!strncmp(op,"unload_instrument:",18)){instrumentUnloadRun(f,channels,id,op);mixer->release();return;}
''' + anchor, 1)
assert anchor in body
body = body.replace(anchor,
    '    if(channels&&(!strncmp(op,"insert_plugin:",14)||!strncmp(op,"remove_tool_plugin:",19))){pluginSlotRequest(f,channels,id,op);mixer->release();return;}\n'
    # Placed BEFORE the operation allow-list filter, not after it. The filter is a
    # hand-maintained literal that must name every routable operation, and a route
    # added after it is rejected before the mixer tree is even fetched -- which is
    # exactly what happened when this line sat below. Routing first makes the filter
    # entry unnecessary, so the two hand-maintained lists can no longer disagree
    # about whether this operation exists.
    '    if(channels&&!strncmp(op,"set_channel_parameter:",22)){setChannelParameter(f,channels,id,op);mixer->release();return;}\n'
    '    if(channels&&!strcmp(op,"test_plugin_insert_restore")){testPluginInsertRestore(f,channels,id);mixer->release();return;}\n'
    # Read-only scope tree. It sits in the channel-dependent chain because its whole subject
    # is the channel node's children; it is NOT placed after the allow-list filter, so the
    # filter names it explicitly (the reachability gate checks exactly that pairing).
    '    if(channels&&(stripParameterGroupApplying||stripBaselineRollbackApplying)){controlError(f,"strip_group_reentrant_busy");mixer->release();return;}\n    if(channels&&(!strncmp(op,"plan_strip_parameter_group:",27)||!strncmp(op,"apply_strip_parameter_group:",28))){HWND owner=hostMenuOwner();stripParameterGroupOperation(f,channels,id,op,stripMenuExecutableProfile(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&(!strncmp(op,"inspect_strip_processing_state_difference:",42)||!strncmp(op,"apply_strip_group_baseline_rollback:",36)||!strncmp(op,"apply_strip_parameter_group_keep:",33)||!strncmp(op,"plan_strip_group_baseline_rollback:",35)||!strncmp(op,"plan_strip_parameter_group_keep:",32)||!strncmp(op,"capture_strip_processing_state:",31)||!strncmp(op,"seal_strip_processing_state:",28)||!strncmp(op,"restore_strip_processing_state:",31)||!strncmp(op,"discard_owned_empty_strip_group:",32)||!strncmp(op,"release_strip_processing_state:",31))){HWND owner=hostMenuOwner();stripSameStateOperation(f,channels,id,op,stripMenuExecutableProfile(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_mixer_scopes",20)){inspectMixerScopes(f,channels,op);mixer->release();return;}\n    if(channels&&(!strncmp(op,"replace_nonempty_strip_module:",30)||!strncmp(op,"restore_nonempty_strip_module:",30))){HWND owner=hostMenuOwner();stripNonemptyStateOperation(f,channels,id,op,stripMenuExecutableProfile(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_strip_module_selection:",31)){stripModuleSelectionOperation(f,channels,op);mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_strip_plain_conversion:",31)){inspectStripPlainConversion(f,channels,op);mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_strip_module_options:",29)){HWND owner=hostMenuOwner();stripModuleOptionsOperation(f,channels,op,stripMenuExecutableProfile(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_strip_module_menu_identity:",35)){HWND owner=hostMenuOwner();stripMenuIdentityOperation(f,channels,op,stripMenuExecutableProfile(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&(!strncmp(op,"load_empty_strip_module:",24)||!strncmp(op,"restore_empty_strip_module:",27))){HWND owner=hostMenuOwner();stripEmptyModuleOperation(f,channels,id,op,stripMenuExecutableProfile(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"verify_and_retain_strip_module:",31)){HWND owner=hostMenuOwner();stripVerifyRetainOperation(f,channels,op,stripMenuExecutableProfile(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_strip_state_interfaces:",31)){HWND owner=hostMenuOwner();stripStateProbeOperation(f,channels,op);mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_strip_state_module_identity:",36)){stripStateModuleIdentityOperation(f,channels,op);mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_plugin_parameter_context_menu:",38)){HWND owner=hostMenuOwner();inspectPluginParameterContextMenuWire(f,channels,op,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,plugin_point_curve::operation,sizeof(plugin_point_curve::operation)-1)){HWND owner=hostMenuOwner();plugin_point_curve::run(f,channels,id,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&(!strncmp(op,"preview_plugin_automation_points:",33)||!strncmp(op,"edit_plugin_automation_points:",30))){HWND owner=hostMenuOwner();pluginPointWriteOperation(f,channels,id,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"create_owned_plugin_automation_lane:",36)){HWND owner=hostMenuOwner();createOwnedPluginAutomationLaneWire(f,channels,id,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_mixer_parameter_normalized_samples:",43)){HWND owner=hostMenuOwner();mixerNormalizedSamplesOperation(f,channels,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_mixer_parameter_options:",32)){HWND owner=hostMenuOwner();mixerParameterOptionsOperation(f,channels,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_instrument_note_expression_types:",41)){HWND owner=hostMenuOwner();instrumentNoteExpressionTypesOperation(f,channels,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_instrument_note_expression_values:",42)){HWND owner=hostMenuOwner();note_expression_sdk_values::run(f,channels,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_mixer_parameter_display_values:",39)){HWND owner=hostMenuOwner();mixerDisplayValuesOperation(f,channels,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_mixer_parameter_plain_values:",37)){HWND owner=hostMenuOwner();mixerPlainValuesOperation(f,channels,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_mixer_automation_parameter_bindings:",44)){HWND owner=hostMenuOwner();mixerAutomationBindingOperation(f,channels,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_strip_acquired_controller_state:",40)){HWND owner=hostMenuOwner();stripAcquiredControllerStateOperation(f,channels,op,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_mixer_section_parameters:",33)){inspectMixerSectionParameters(f,channels,op);mixer->release();return;}\n    if(channels&&(!strncmp(op,"set_strip_eq_alias_parameter:",29)||!strncmp(op,"restore_strip_eq_alias_parameter_edit:",38))){stripEqAliasOperation(f,channels,id,op);mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_strip_eq_owner:",23)){inspectStripEqOwner(f,channels,op);mixer->release();return;}\n    if(channels&&(!strncmp(op,"inspect_strip_standard_parameters:",34)||!strncmp(op,"inspect_strip_parameter_options:",32)||!strncmp(op,"set_strip_parameter:",20)||!strncmp(op,"restore_strip_parameter_edit:",29))){stripStandardOperation(f,channels,id,op);mixer->release();return;}\n'
    # NO TRAILING COMMA here, deliberately, and that is the opposite of what the first fix assumed.
    # Every clause in this block is an implicitly-concatenated string literal, and the concatenation
    # is only terminated once, by `+ anchor, 1)` on the last clause. A comma at the end of a clause in
    # the MIDDLE therefore ends the expression early, and `replace()` receives 4 positional arguments:
    # `TypeError: replace() takes at most 3 arguments (4 given)`.
    #
    # That failure is an import-time TypeError, not a syntax error, and it leaves the PREVIOUS
    # `multi_bridge.inc` in place -- so the compiler then reports a missing identifier at a route that
    # is not actually in the generated file, and the build "succeeds" against stale source. Six
    # attempts were lost to that chain. The AST is what finally located it: the call had a `Name`,
    # a `Constant`, a `BinOp` and a second `Constant`, i.e. one argument more than the source reads
    # like.
    # `inspect_instrument_slot` IS 23 CHARACTERS and this route compared 21 of them, so `op[21]` was the
    # name's own `o` for BOTH the bare form and `inspect_instrument_slot:3`. The depth was therefore
    # dropped on every call and the documented `[:<depth>]` form silently behaved as the default: a wire
    # form that is accepted, answers ok:true, and ignores its payload. Found by test_dispatch_offsets.py,
    # which checks every route's length argument against its own literal.
    '    if(channels&&!strncmp(op,"inspect_channel_automation_keys:",32)){inspectChannelAutomationKeysV8(f,channels,op+32);mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,"inspect_channel_owned_automation:",33)){inspectChannelOwnedAutomation(f,channels,op+33);mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,"inspect_existing_automation_points_batch:",41)){inspectExistingAutomationPointsBatchV12(f,channels,op+41);mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,"inspect_existing_automation_points:",35)){automationPointChannelOperation(f,id,channels,op+35,false);mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,"edit_existing_automation_points:",32)){automationPointChannelOperation(f,id,channels,op+32,true);mixer->release();return;}\n'
    '    if(channels&&!strcmp(op,"inspect_automation_owner_gate_interfaces")){inspectAutomationOwnerGateInterfaces(f,channels);mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,"inspect_instrument_slot",23)){const char* argument=op[23]==0x3a?op+24:nullptr;inspectInstrumentSlot(f,channels,argument);mixer->release();return;}\n'
    # Needs the channel tree, so it belongs in THIS chain and not the early one: a route in the
    # early chain compiles, is reachable, and cannot work because `channels` is not in scope
    # there. That is what the first build of this operation reported.
    # Domain 11/12. Routed BEFORE the operation allow-list filter, so the filter entry is
    # redundant by construction and the two hand-maintained lists cannot disagree about whether
    # these exist. Every one of them re-derives the slot it acts on inside its own request.
    '    if(channels&&!strncmp(op,"inspect_plugin_handler_qi:",26)){inspectPluginHandlerQI(f,channels,id,op+26);mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,"inspect_plugin_parameters:",26)){inspectPluginParameters(f,channels,id,op+26);mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,instrument_parameter_edit::operationPrefix,sizeof(instrument_parameter_edit::operationPrefix)-1)){HWND owner=hostMenuOwner();instrument_parameter_edit::run(f,channels,id,op,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,instrument_parameter_edit::settlePrefix,sizeof(instrument_parameter_edit::settlePrefix)-1)){HWND owner=hostMenuOwner();instrument_parameter_edit::settle(f,channels,id,op,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n'
    '    if(channels&&!strncmp(op,"set_plugin_parameters:",22)){HWND owner=hostMenuOwner();setPluginParametersBatch(f,channels,id,op,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n'   # build 55 (item 4b; the instrument form needs the GUI lease as set_instrument_parameter does)
    '    if(channels&&!strncmp(op,"set_plugin_parameter:",21)){setPluginParameter(f,channels,id,op);mixer->release();return;}\n' + anchor, 1)
body = body.replace('&&strncmp(op,"set_plugin_parameter:",21)',
                    '&&strncmp(op,"set_plugin_parameter:",21)&&strncmp(op,"set_plugin_parameters:",22)&&strncmp(op,"set_instrument_parameter:",25)&&strncmp(op,"settle_instrument_parameter:",28)', 1)
body = body.replace('// BRIDGE_STOP_COMPONENT_CLEANUP',
                    'bridgeHostRefPolicy().stopped=true;bridgeHostRefPolicy().lastReason="bridge_stop";p0_background_plugin_load::editorStop();plugin_file_drop_native::clear();instrument_preset_state_native::clear();plugin_sidechain::clear();clearProjectEditReceipts("bridge_stop");clearPluginReceipts();clearInstrumentLoadReceipts();clearHostObjectChannel();')
body = body.replace('audio_track_volume_and_test_project_native_transactions',
                    'native_transport_and_test_project_plugins_tracks_parts_notes')
# Formal Audio Volume data-lane ensure, independent of plugin fixtures.
body = body.replace('&&strncmp(op,"create_owned_plugin_automation_lane:",36)', '&&strncmp(op,"create_owned_plugin_automation_lane:",36)&&strncmp(op,"ensure_channel_volume_automation_lane:",38)')
body = body.replace('    if(channels&&!strncmp(op,"create_owned_plugin_automation_lane:",36)){HWND owner=hostMenuOwner();createOwnedPluginAutomationLaneWire(f,channels,id,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}', '    if(channels&&!strncmp(op,"create_owned_plugin_automation_lane:",36)){HWND owner=hostMenuOwner();createOwnedPluginAutomationLaneWire(f,channels,id,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"ensure_channel_volume_automation_lane:",38)){HWND owner=hostMenuOwner();ensureChannelVolumeLaneWire(f,channels,id,op,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}')
# Ordinary existing Insert continuous data-lane ensure; same qualified constructor.
body = body.replace('&&strncmp(op,"ensure_channel_volume_automation_lane:",38)', '&&strncmp(op,"ensure_channel_volume_automation_lane:",38)&&strncmp(op,"ensure_plugin_parameter_automation_lane:",40)')
_anchor_existing_lane = '    if(channels&&!strncmp(op,"ensure_channel_volume_automation_lane:",38))'
_at_existing_lane = body.find(_anchor_existing_lane)
if _at_existing_lane < 0: raise RuntimeError('missing existing Volume lane dispatch anchor')
_end_existing_lane = body.index(chr(10), _at_existing_lane)
body = body[:_end_existing_lane] + chr(10) + '    if(channels&&!strncmp(op,"ensure_plugin_parameter_automation_lane:",40)){HWND owner=hostMenuOwner();ensureExistingPluginParameterLaneWire(f,channels,id,op,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}' + body[_end_existing_lane:]
# Deploy 18: read-only automation-lane inventory of one Insert or Instrument plugin (same GUI-lease profile as
# the lane ensure above; create=false lookups only). Named in the filter AND routed, never one without the other.
_inventory_gate = '&&strncmp(op,"ensure_plugin_parameter_automation_lane:",40)'
assert body.count(_inventory_gate) == 1, 'plugin_automation_inventory_gate'
body = body.replace(_inventory_gate, _inventory_gate + '&&strncmp(op,"inspect_plugin_automation_lanes:",32)', 1)
_inventory_anchor = '    if(channels&&!strncmp(op,"ensure_plugin_parameter_automation_lane:",40))'
assert body.count(_inventory_anchor) == 1, 'plugin_automation_inventory_anchor'
_inventory_end = body.index(chr(10), body.find(_inventory_anchor))
body = (body[:_inventory_end] + chr(10) + '    if(channels&&!strncmp(op,"inspect_plugin_automation_lanes:",32)){HWND owner=hostMenuOwner();inspectPluginAutomationLanes(f,channels,op+32,automationLaneProfileVerified(),owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}'
        + body[_inventory_end:])
# Receipt-only insert keep; guard dependent receipts before dropping load ownership.
_retain_gate='&&strncmp(op,"remove_tool_plugin:",19)'
assert body.count(_retain_gate)==1,'plugin_retain_gate_anchor'
body=body.replace(_retain_gate,_retain_gate+'&&strncmp(op,"retain_tool_plugin:",19)&&strncmp(op,"clear_insert_plugin:",20)',1)
_retain_dispatch='    if(channels&&(!strncmp(op,"insert_plugin:",14)||!strncmp(op,"remove_tool_plugin:",19)))'
assert body.count(_retain_dispatch)==1,'plugin_retain_dispatch_anchor'
body=body.replace(_retain_dispatch,'    if(channels&&!strncmp(op,"retain_tool_plugin:",19)){auto inventory=collectNativeEditInventory(NativeEditConflictDomain::OrdinaryContent);bool instrument=strstr(op,":location=instrument")!=nullptr;bool retainReady=nativePluginCleanupRetainReady(inventory);if(instrument)retainInstrumentLoadReceiptRequest(f,channels,id,op,retainReady);else retainPluginReceiptRequest(f,channels,id,op,retainReady);mixer->release();return;}\n'+_retain_dispatch,1)
# Ordinary None selection: classified blockers remain blocking, known completed
# cleanup peers may coexist. The endpoint binds current CID/instance in this call.
assert body.count(_retain_dispatch)==1,'plugin_clear_dispatch_anchor'
body=body.replace(_retain_dispatch,'    if(channels&&!strncmp(op,"clear_insert_plugin:",20)){auto inventory=collectNativeEditInventory(NativeEditConflictDomain::OrdinaryContent);bool ready=inventory.ownerVerified&&!inventory.blockers.any()&&!inventory.recoveries.overflow;ordinaryPluginClearRequest(f,channels,id,op,ready);mixer->release();return;}\n'+_retain_dispatch,1)
# Scoped slot operations reuse the ordinary Mixer dispatch path.
assert body.count(_retain_dispatch)==1,'scoped_slot_dispatch_anchor'
body=body.replace(_retain_dispatch,'    if(channels&&!strncmp(op,"retain_nonempty_strip_module:",sizeof("retain_nonempty_strip_module:")-1)){\n        p0_slots::Scope scope;\n        if(!p0_slots::parse(op,"retain_nonempty_strip_module",true,false,scope)||!id)\n            p0_slots::refuse(f,"invalid_scoped_slot_request");\n        else if(!p0_slots::active(scope)) p0_slots::refuse(f,"stale_slot_pid_root_or_track");\n        else if(p0_slots::uiThread()&&stripMenuExecutableProfile()&&!stripParameterGroupApplying&&!stripBaselineRollbackApplying) p0_slots::retainStrip(f,channels,id,scope,false);\n        else p0_slots::refuse(f,"qualified_slot_owner_thread_required");\n        mixer->release();return;\n    }\n    if(channels&&!strncmp(op,"clear_strip_module:",sizeof("clear_strip_module:")-1)){\n        p0_slots::Scope scope;\n        if(!p0_slots::parse(op,"clear_strip_module",true,true,scope)||!id)\n            p0_slots::refuse(f,"invalid_scoped_slot_request");\n        else if(!p0_slots::active(scope)) p0_slots::refuse(f,"stale_slot_pid_root_or_track");\n        else if(p0_slots::uiThread()&&stripMenuExecutableProfile()&&!stripParameterGroupApplying&&!stripBaselineRollbackApplying) p0_slots::clearStrip(f,channels,id,scope);\n        else p0_slots::refuse(f,"qualified_slot_owner_thread_required");\n        mixer->release();return;\n    }\n    if(channels&&!strncmp(op,"retain_strip_module_clear:",sizeof("retain_strip_module_clear:")-1)){\n        p0_slots::Scope scope;\n        if(!p0_slots::parse(op,"retain_strip_module_clear",true,false,scope)||!id)\n            p0_slots::refuse(f,"invalid_scoped_slot_request");\n        else if(!p0_slots::active(scope)) p0_slots::refuse(f,"stale_slot_pid_root_or_track");\n        else if(p0_slots::uiThread()&&stripMenuExecutableProfile()&&!stripParameterGroupApplying&&!stripBaselineRollbackApplying) p0_slots::retainStrip(f,channels,id,scope,true);\n        else p0_slots::refuse(f,"qualified_slot_owner_thread_required");\n        mixer->release();return;\n    }\n    if(channels&&!strncmp(op,"undo_strip_module_clear:",sizeof("undo_strip_module_clear:")-1)){\n        p0_slots::Scope scope;\n        if(!p0_slots::parse(op,"undo_strip_module_clear",true,true,scope)||!id)\n            p0_slots::refuse(f,"invalid_scoped_slot_request");\n        else if(!p0_slots::active(scope)) p0_slots::refuse(f,"stale_slot_pid_root_or_track");\n        else if(p0_slots::uiThread()&&stripMenuExecutableProfile()&&!stripParameterGroupApplying&&!stripBaselineRollbackApplying) p0_slots::undoStripClear(f,channels,id,scope);\n        else p0_slots::refuse(f,"qualified_slot_owner_thread_required");\n        mixer->release();return;\n    }\n    if(channels&&!strncmp(op,"clear_instrument_slot:",sizeof("clear_instrument_slot:")-1)){\n        p0_slots::Scope scope;\n        if(!p0_slots::parse(op,"clear_instrument_slot",false,true,scope)||!id)\n            p0_slots::refuse(f,"invalid_scoped_slot_request");\n        else if(!p0_slots::active(scope)) p0_slots::refuse(f,"stale_slot_pid_root_or_track");\n        else if(p0_slots::uiThread()) p0_slots::clearInstrument(f,channels,id,scope,false);\n        else p0_slots::refuse(f,"qualified_slot_owner_thread_required");\n        mixer->release();return;\n    }\n    if(channels&&!strncmp(op,"reconcile_instrument_slot_clear:",sizeof("reconcile_instrument_slot_clear:")-1)){\n        p0_slots::Scope scope;\n        if(!p0_slots::parse(op,"reconcile_instrument_slot_clear",false,false,scope)||!id)\n            p0_slots::refuse(f,"invalid_scoped_slot_request");\n        else if(!p0_slots::active(scope)) p0_slots::refuse(f,"stale_slot_pid_root_or_track");\n        else if(p0_slots::uiThread()) p0_slots::clearInstrument(f,channels,id,scope,true);\n        else p0_slots::refuse(f,"qualified_slot_owner_thread_required");\n        mixer->release();return;\n    }\n'+_retain_dispatch,1)
# Insert slot controls use the existing Mixer-channel execution path.
assert body.count(_retain_dispatch)==1,'insert_slot_controls_dispatch_anchor'
body=body.replace(_retain_dispatch,'    if(channels&&!strncmp(op,"inspect_insert_slot_controls:",sizeof("inspect_insert_slot_controls:")-1)){p0_insert_slots::run(f,channels,id,op,"inspect_insert_slot_controls",p0_insert_slots::Action::Inspect);mixer->release();return;}\n    if(channels&&!strncmp(op,"set_insert_slot_bypass:",sizeof("set_insert_slot_bypass:")-1)){p0_insert_slots::run(f,channels,id,op,"set_insert_slot_bypass",p0_insert_slots::Action::Bypass);mixer->release();return;}\n    if(channels&&!strncmp(op,"retain_insert_slot_bypass:",sizeof("retain_insert_slot_bypass:")-1)){p0_insert_slots::run(f,channels,id,op,"retain_insert_slot_bypass",p0_insert_slots::Action::Retain);mixer->release();return;}\n    if(channels&&!strncmp(op,"undo_insert_slot_bypass:",sizeof("undo_insert_slot_bypass:")-1)){p0_insert_slots::run(f,channels,id,op,"undo_insert_slot_bypass",p0_insert_slots::Action::Undo);mixer->release();return;}\n'+_retain_dispatch,1)
strip_slot_control_actions = {
    'inspect_strip_slot_controls': 'Inspect',
    'set_strip_slot_bypass': 'Bypass',
    'retain_strip_slot_bypass': 'Retain',
    'undo_strip_slot_bypass': 'Undo',
}
strip_slot_gate_anchor = '&&strncmp(op,"inspect_insert_slot_controls:",sizeof("inspect_insert_slot_controls:")-1)'
assert body.count(strip_slot_gate_anchor) == 1, 'strip_slot_control_gate_anchor_not_unique'
body = body.replace(strip_slot_gate_anchor, strip_slot_gate_anchor + ''.join(
    f'&&strncmp(op,"{name}:",sizeof("{name}:")-1)' for name in strip_slot_control_actions
), 1)
assert body.count(_retain_dispatch) == 1, 'strip_slot_control_dispatch_anchor_not_unique'
body = body.replace(_retain_dispatch, ''.join(
    f'    if(channels&&!strncmp(op,"{name}:",sizeof("{name}:")-1)){{'
    f'p0_insert_slots::run(f,channels,id,op,"{name}",p0_insert_slots::Action::{action},p0_insert_slots::Section::Strips);'
    'mixer->release();return;}\n'
    for name, action in strip_slot_control_actions.items()
) + _retain_dispatch, 1)
assert body.count(_retain_dispatch)==1,'insert_slot_power_dispatch_anchor'
body=body.replace(_retain_dispatch,'    if(channels&&!strncmp(op,"inspect_insert_slot_power:",sizeof("inspect_insert_slot_power:")-1)){p0_insert_power::run(f,channels,id,op,"inspect_insert_slot_power",p0_insert_power::Action::Inspect);mixer->release();return;}\n    if(channels&&!strncmp(op,"set_insert_slot_power:",sizeof("set_insert_slot_power:")-1)){p0_insert_power::run(f,channels,id,op,"set_insert_slot_power",p0_insert_power::Action::Set);mixer->release();return;}\n    if(channels&&!strncmp(op,"retain_insert_slot_power:",sizeof("retain_insert_slot_power:")-1)){p0_insert_power::run(f,channels,id,op,"retain_insert_slot_power",p0_insert_power::Action::Retain);mixer->release();return;}\n    if(channels&&!strncmp(op,"undo_insert_slot_power:",sizeof("undo_insert_slot_power:")-1)){p0_insert_power::run(f,channels,id,op,"undo_insert_slot_power",p0_insert_power::Action::Undo);mixer->release();return;}\n'+_retain_dispatch,1)
strip_slot_power_actions = {
    'inspect_strip_slot_power': 'Inspect',
    'set_strip_slot_power': 'Set',
    'retain_strip_slot_power': 'Retain',
    'undo_strip_slot_power': 'Undo',
}
strip_slot_power_gate_anchor = '&&strncmp(op,"inspect_insert_slot_power:",sizeof("inspect_insert_slot_power:")-1)'
assert body.count(strip_slot_power_gate_anchor) == 1, 'strip_slot_power_gate_anchor_not_unique'
body = body.replace(strip_slot_power_gate_anchor, strip_slot_power_gate_anchor + ''.join(
    f'&&strncmp(op,"{name}:",sizeof("{name}:")-1)' for name in strip_slot_power_actions
), 1)
assert body.count(_retain_dispatch) == 1, 'strip_slot_power_dispatch_anchor_not_unique'
body = body.replace(_retain_dispatch, ''.join(
    f'    if(channels&&!strncmp(op,"{name}:",sizeof("{name}:")-1)){{'
    f'p0_insert_power::run(f,channels,id,op,"{name}",p0_insert_power::Action::{action},p0_insert_slots::Section::Strips);'
    'mixer->release();return;}\n'
    for name, action in strip_slot_power_actions.items()
) + _retain_dispatch, 1)
assert body.count(_retain_dispatch)==1,'effect_preset_dispatch_anchor'
body=body.replace(_retain_dispatch,'    if(channels&&(!strncmp(op,"insert_plugin_preset_state:",sizeof("insert_plugin_preset_state:")-1)||!strncmp(op,"retain_insert_plugin_preset_state:",sizeof("retain_insert_plugin_preset_state:")-1)||!strncmp(op,"undo_insert_plugin_preset_state:",sizeof("undo_insert_plugin_preset_state:")-1))){p0_insert_preset::run(f,channels,id,op);mixer->release();return;}\n'+_retain_dispatch,1)
assert body.count('&&strncmp(op,"ensure_plugin_parameter_automation_lane:",40)')==1,'channel_automation_lane_gate'
body=body.replace('&&strncmp(op,"ensure_plugin_parameter_automation_lane:",40)','&&strncmp(op,"ensure_plugin_parameter_automation_lane:",40)&&strncmp(op,"inspect_channel_automation_lane:",sizeof("inspect_channel_automation_lane:")-1)',1)
assert body.count(_retain_dispatch)==1,'channel_automation_lane_dispatch'
body=body.replace(_retain_dispatch,'    if(channels&&!strncmp(op,"inspect_channel_automation_lane:",sizeof("inspect_channel_automation_lane:")-1)){HWND owner=hostMenuOwner();p0_channel_automation::inspect(f,channels,op+sizeof("inspect_channel_automation_lane:")-1,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n'+_retain_dispatch,1)
assert body.count('&&strncmp(op,"inspect_channel_automation_lane:",sizeof("inspect_channel_automation_lane:")-1)')==1,'channel_automation_point_gate'
body=body.replace('&&strncmp(op,"inspect_channel_automation_lane:",sizeof("inspect_channel_automation_lane:")-1)','&&strncmp(op,"inspect_channel_automation_lane:",sizeof("inspect_channel_automation_lane:")-1)&&strncmp(op,"preview_channel_automation_points:",sizeof("preview_channel_automation_points:")-1)&&strncmp(op,"edit_channel_automation_points:",sizeof("edit_channel_automation_points:")-1)&&strncmp(op,"undo_channel_automation_points:",sizeof("undo_channel_automation_points:")-1)&&strncmp(op,"redo_channel_automation_points:",sizeof("redo_channel_automation_points:")-1)&&strncmp(op,"retain_channel_automation_points:",sizeof("retain_channel_automation_points:")-1)&&strncmp(op,"reconcile_channel_automation_points:",sizeof("reconcile_channel_automation_points:")-1)',1)
assert body.count(_retain_dispatch)==1,'channel_automation_point_dispatch'
body=body.replace(_retain_dispatch,'    if(channels&&!strncmp(op,"preview_channel_automation_points:",sizeof("preview_channel_automation_points:")-1)){HWND owner=hostMenuOwner();p0_channel_automation::pointOperation(f,channels,id,op+sizeof("preview_channel_automation_points:")-1,p0_channel_automation::PointAction::Preview,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"edit_channel_automation_points:",sizeof("edit_channel_automation_points:")-1)){HWND owner=hostMenuOwner();p0_channel_automation::pointOperation(f,channels,id,op+sizeof("edit_channel_automation_points:")-1,p0_channel_automation::PointAction::Edit,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"undo_channel_automation_points:",sizeof("undo_channel_automation_points:")-1)){HWND owner=hostMenuOwner();p0_channel_automation::pointOperation(f,channels,id,op+sizeof("undo_channel_automation_points:")-1,p0_channel_automation::PointAction::Undo,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"redo_channel_automation_points:",sizeof("redo_channel_automation_points:")-1)){HWND owner=hostMenuOwner();p0_channel_automation::pointOperation(f,channels,id,op+sizeof("redo_channel_automation_points:")-1,p0_channel_automation::PointAction::Redo,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"retain_channel_automation_points:",sizeof("retain_channel_automation_points:")-1)){HWND owner=hostMenuOwner();p0_channel_automation::pointOperation(f,channels,id,op+sizeof("retain_channel_automation_points:")-1,p0_channel_automation::PointAction::Retain,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"reconcile_channel_automation_points:",sizeof("reconcile_channel_automation_points:")-1)){HWND owner=hostMenuOwner();p0_channel_automation::pointOperation(f,channels,id,op+sizeof("reconcile_channel_automation_points:")-1,p0_channel_automation::PointAction::Reconcile,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n'+_retain_dispatch,1)
assert body.count('&&strncmp(op,"inspect_channel_automation_lane:",sizeof("inspect_channel_automation_lane:")-1)')==1,'channel_lane_creation_scope_gate'
body=body.replace('&&strncmp(op,"inspect_channel_automation_lane:",sizeof("inspect_channel_automation_lane:")-1)','&&strncmp(op,"inspect_channel_automation_lane:",sizeof("inspect_channel_automation_lane:")-1)&&strncmp(op,"ensure_channel_automation_lane:",sizeof("ensure_channel_automation_lane:")-1)&&strncmp(op,"retain_channel_automation_lane:",sizeof("retain_channel_automation_lane:")-1)&&strncmp(op,"undo_channel_automation_lane:",sizeof("undo_channel_automation_lane:")-1)&&strncmp(op,"reconcile_channel_automation_lane:",sizeof("reconcile_channel_automation_lane:")-1)&&strncmp(op,"inspect_channel_automation_lane_receipt:",sizeof("inspect_channel_automation_lane_receipt:")-1)',1)
assert body.count(_retain_dispatch)==1,'channel_lane_creation_dispatch'
body=body.replace(_retain_dispatch,'    if(channels&&!strncmp(op,"ensure_channel_automation_lane:",sizeof("ensure_channel_automation_lane:")-1)){HWND owner=hostMenuOwner();p0_channel_automation_create::run(f,channels,id,op+sizeof("ensure_channel_automation_lane:")-1,p0_channel_automation_create::Action::Ensure,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"retain_channel_automation_lane:",sizeof("retain_channel_automation_lane:")-1)){HWND owner=hostMenuOwner();p0_channel_automation_create::run(f,channels,id,op+sizeof("retain_channel_automation_lane:")-1,p0_channel_automation_create::Action::Retain,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"undo_channel_automation_lane:",sizeof("undo_channel_automation_lane:")-1)){HWND owner=hostMenuOwner();p0_channel_automation_create::run(f,channels,id,op+sizeof("undo_channel_automation_lane:")-1,p0_channel_automation_create::Action::Undo,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"reconcile_channel_automation_lane:",sizeof("reconcile_channel_automation_lane:")-1)){HWND owner=hostMenuOwner();p0_channel_automation_create::run(f,channels,id,op+sizeof("reconcile_channel_automation_lane:")-1,p0_channel_automation_create::Action::Reconcile,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n    if(channels&&!strncmp(op,"inspect_channel_automation_lane_receipt:",sizeof("inspect_channel_automation_lane_receipt:")-1)){HWND owner=hostMenuOwner();p0_channel_automation_create::run(f,channels,id,op+sizeof("inspect_channel_automation_lane_receipt:")-1,p0_channel_automation_create::Action::Inspect,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}\n'+_retain_dispatch,1)
_curve_actions = [('edit_channel_automation_curve','Edit'), ('retain_channel_automation_curve','Retain'),
                  ('undo_channel_automation_curve','Undo'), ('reconcile_channel_automation_curve','Reconcile')]
_curve_allow_anchor = '&&strncmp(op,"reconcile_channel_automation_points:",sizeof("reconcile_channel_automation_points:")-1)'
assert body.count(_curve_allow_anchor)==1, 'channel_automation_curve_scope_gate'
body = body.replace(_curve_allow_anchor, _curve_allow_anchor + ''.join(
    '&&strncmp(op,"%s:",sizeof("%s:")-1)&&strcmp(op,"%s")' % (name,name,name) for name,_ in _curve_actions),1)
assert body.count(_retain_dispatch)==1, 'channel_automation_curve_route_gate'
_curve_route = ''
for name, action in _curve_actions:
    _curve_route += ('    if(!strcmp(op,"%s")){controlError(f,"channel_automation_curve_exact_scope_required");mixer->release();return;}\n' % name)
    _curve_route += ('''    if(channels&&!strncmp(op,"{n}:",sizeof("{n}:")-1)){{HWND owner=hostMenuOwner();p0_channel_automation_curve::run(f,channels,id,op+sizeof("{n}:")-1,p0_channel_automation_curve::Action::{a},owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}}
'''.format(n=name,a=action))
body=body.replace(_retain_dispatch,_curve_route+_retain_dispatch,1)
_insert_move_allow_anchor = '&&strncmp(op,"ensure_plugin_parameter_automation_lane:",40)'
assert body.count(_insert_move_allow_anchor)==1,'insert_move_scope_gate'
body=body.replace(_insert_move_allow_anchor,_insert_move_allow_anchor+''.join(
    '&&strncmp(op,"%s:",sizeof("%s:")-1)&&strcmp(op,"%s")' % (name,name,name)
    for name,_ in _ticket2r_ops),1)
assert body.count(_retain_dispatch)==1,'insert_move_dispatch_anchor'
_insert_move_routes = ''
for name,action in _ticket2r_ops:
    _insert_move_routes+='    if(!strcmp(op,"%s")){controlError(f,"insert_move_exact_scope_required");mixer->release();return;}\n' % name
    _insert_move_routes+='    if(channels&&!strncmp(op,"%s:",sizeof("%s:")-1)){p0_insert_move::run(f,channels,id,op+sizeof("%s:")-1,p0_insert_move_wire::Action::%s);mixer->release();return;}\n' % (name,name,name,action)
body=body.replace(_retain_dispatch,_insert_move_routes+_retain_dispatch,1)
_mixdown_start = 'start_headless_audio_export'
assert body.count(_insert_move_allow_anchor)==1,'mixdown_start_scope_gate'
body=body.replace(_insert_move_allow_anchor,_insert_move_allow_anchor+'&&strncmp(op,"%s:",sizeof("%s:")-1)&&strcmp(op,"%s")' % (_mixdown_start,_mixdown_start,_mixdown_start),1)
assert body.count(_retain_dispatch)==1,'mixdown_start_dispatch_anchor'
body=body.replace(_retain_dispatch,'    if(!strcmp(op,"%s")){controlError(f,"audio_export_exact_scope_required");mixer->release();return;}\n    if(channels&&!strncmp(op,"%s:",sizeof("%s:")-1)){p0_mixdown_headless::start(f,channels,op+sizeof("%s:")-1);mixer->release();return;}\n' % (_mixdown_start,_mixdown_start,_mixdown_start,_mixdown_start)+_retain_dispatch,1)
if _batch_a_meters:
    _meter_filter_anchor = '&&strncmp(op,"ensure_plugin_parameter_automation_lane:",40)'
    assert body.count(_meter_filter_anchor)==1, 'live_meter_scope_gate'
    body=body.replace(_meter_filter_anchor,_meter_filter_anchor+''.join(
        '&&strncmp(op,"%s:",sizeof("%s:")-1)&&strcmp(op,"%s")' % (name,name,name)
        for name,_,_ in _batch_a_meters),1)
    _meter_route=''
    for name,reader,_ in _batch_a_meters:
        _meter_route+='    if(!strcmp(op,"%s")){fputs("\\\"ok\\\":false,\\\"read_only\\\":true,\\\"error\\\":\\\"meter_exact_project_scope_required\\\"}",f);mixer->release();return;}\n' % name
        _meter_route+='    if(!strncmp(op,"%s:",sizeof("%s:")-1)){%s(f,channels,id,op+sizeof("%s:")-1);mixer->release();return;}\n' % (name,name,reader,name)
    assert body.count(_retain_dispatch)==1,'live_meter_dispatch_anchor'
    body=body.replace(_retain_dispatch,_meter_route+_retain_dispatch,1)
if _batch_a_wav_ops:
    _wav_anchor='    if(!strncmp(op,"import_midi_file_headless:",26)){p0_smf_import::run(f,id,op+26);return;}'
    assert body.count(_wav_anchor)==1,'headless_wav_dispatch_anchor'
    _wav_route=''
    for name,action in _batch_a_wav_ops:
        _wav_route+='    if(!strcmp(op,"%s")){controlError(f,"wav_import_exact_scope_required");return;}\n' % name
        _wav_route+='    if(!strncmp(op,"%s:",sizeof("%s:")-1)){p0_headless_wav_import::run(f,id,op+sizeof("%s:")-1,p0_headless_wav_import::Action::%s);return;}\n' % (name,name,name,action)
    body=body.replace(_wav_anchor,_wav_route+_wav_anchor,1)

# THE FILES ARE WRITTEN HERE, ONCE, IN THIS ORDER, AND THAT ORDER IS THE MECHANISM.
#
# `build_agent.cmd` refuses to compile when the generated sources are stale, and the staleness test is
# a CONTENT comparison against `multi_bridge.manifest.json`. So the manifest and the two generated
# files must be produced by the SAME run, after every mutation of `body`/`source` above: an earlier
# version of this generator computed the manifest at the identity block near the top and wrote the
# files here, which left the manifest describing a tree that the remaining four hundred lines of
# substitutions then changed -- i.e. exactly the "guard passes while the artifact differs" failure the
# manifest exists to prevent.
#
# The `build_id` is NOT a hash of these files (see the identity block): it is a hash of the INPUTS, so
# it is known before the first write and cannot be invalidated by a later substitution. What is
# recorded about the generated files is their own hash, for the freshness comparison.

# Deploy 30 patch: channel-chain routes (filter + route, never one without the other) and the mailbox runtime.
_d30_gate = '&&strncmp(op,"inspect_plugin_automation_lanes:",32)'
assert body.count(_d30_gate) == 1, 'd30 gate anchor'
body = body.replace(_d30_gate, _d30_gate + '&&strncmp(op,"inspect_plugin_parameter_values:",32)&&strncmp(op,"inspect_plugin_program_lists:",29)&&strncmp(op,"resolve_plugin_parameter_display:",33)', 1)
_d30_anchor = '    if(channels&&!strncmp(op,"inspect_plugin_automation_lanes:",32))'
assert body.count(_d30_anchor) == 1, 'd30 route anchor'
_d30_end = body.index(chr(10), body.find(_d30_anchor))
body = (body[:_d30_end] + chr(10)
        + '    if(channels&&!strncmp(op,"inspect_plugin_parameter_values:",32)){HWND owner=hostMenuOwner();pluginParameterValuesOperation(f,channels,op+32,false,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}' + chr(10)
        + '    if(channels&&!strncmp(op,"inspect_plugin_program_lists:",29)){HWND owner=hostMenuOwner();pluginParameterValuesOperation(f,channels,op+29,true,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId());mixer->release();return;}' + chr(10)
        + '    if(channels&&!strncmp(op,"resolve_plugin_parameter_display:",33)){HWND owner=hostMenuOwner();pluginParameterValuesOperation(f,channels,op+33,false,owner&&GetWindowThreadProcessId(owner,nullptr)==GetCurrentThreadId(),true);mixer->release();return;}   // build 54.1 (R92): the opt-in probe, a WRITE'
        + body[_d30_end:])
def _d30(old, new):
    global body
    assert body.count(old) == 1, ('d30 template anchor', old)
    body = body.replace(old, new, 1)
_d30('FILE* req=nullptr;_wfopen_s(&req,input,L"rb");if(!req)return;',
     'FILE* req=nullptr;_wfopen_s(&req,input,L"rb");if(!req)return;'
     'const unsigned long long d30SeenQpc=bridge_timing::qpcUs(),d30SeenUtc=bridge_timing::utcUs();FILETIME d30Written{};GetFileTime((HANDLE)_get_osfhandle(_fileno(req)),nullptr,nullptr,&d30Written);')
# D97. Only the outer bridge loop may consume a phrase. No event-file
# handling or re-entrant host commands inside another operation.
_d30('    wchar_t input[1024],output[1024],temp[1024];',
     '    if(!bridgeLeaseTickActive&&!track_preset_native::reserved()){\n'
     '        phrase_transport::tick();\n'
     '        if(bridgeStopping){stopBridge();return;}\n'
     '    }\n'
     '    wchar_t input[1024],output[1024],temp[1024];')
_d30('    if(!stopPendingDispatchThread()){',
     '    phrase_transport::job.close(phrase_job::detached);\n'
     '    if(!stopPendingDispatchThread()){')
# The deferred MediaBay command can run a host modal loop outside bridgeBusy.
# Do not expire unrelated dialog leases or release the broker in that loop.
_d30('if(!bridgeLeaseTickActive){', 'if(!bridgeLeaseTickActive&&!track_preset_native::reserved()){')
_d30('if(bridgeBusy){logEvent("bridge.stop_deferred_active_request");return;}',
     'if(bridgeBusy||track_preset_native::deferStop()){logEvent("bridge.stop_deferred_active_request");return;}')
_d30('if(!liveBroker||bridgeStopping||GetCurrentThreadId()!=bridgeThread)return;',
     'if(!liveBroker||bridgeStopping||GetCurrentThreadId()!=bridgeThread)return;\n    bridge_timing::TickScope callbackTiming;')
_d30('bridgeReadOperationDynamic<BRIDGE_OP_BUFFER>(req,id,operation,operationOverflow,operationReadError);',
     'bridgeReadOperationDynamic<BRIDGE_OP_BUFFER>(req,id,operation,operationOverflow,operationReadError,lastRequest);')
_d30('if(parsed!=2||!id||id<=lastRequest)return;',
     'if(parsed!=2||!id||id<=lastRequest)return;\n    if(bridge_timing::gestureBudget.defer(id,operationReadError?nullptr:op,d30SeenQpc,bridge_timing::dragging(),bridgeTimer!=0))return;')
_d30('lastRequest=id;bridgeBusy=true;', 'callbackTiming.accept();lastRequest=id;bridge_timing::accepted(bridge_timing::unixUs(d30Written),d30SeenQpc,d30SeenUtc);bridgeBusy=true;if(!operationReadError)pendingReply.directJournalOp(op,MIXER_SCENE_BUILD_ID);')
_d30('LARGE_INTEGER handlerStart{};QueryPerformanceCounter(&handlerStart);', 'bridge_timing::start();LARGE_INTEGER handlerStart{};QueryPerformanceCounter(&handlerStart);')
_d30('{LARGE_INTEGER handlerEnd{};QueryPerformanceCounter(&handlerEnd);', '{LARGE_INTEGER handlerEnd{};QueryPerformanceCounter(&handlerEnd);bridge_timing::end();')
_d30('fprintf(out,",\\"main_thread_us\\":%llu,\\"ui_pumped_ticks\\":%u,\\"ui_max_stall_us\\":%llu}",bridgeHandlerUs,bridgePumpedTicks,bridgeMaxStallUs);',
     '{fprintf(out,",\\"main_thread_us\\":%llu,\\"ui_pumped_ticks\\":%u,\\"ui_max_stall_us\\":%llu",bridgeHandlerUs,bridgePumpedTicks,bridgeMaxStallUs);bridge_timing::append(out);fputc(0x7d,out);}')
_d30('}else bridgePublicationLog("published",id,pendingReply.attempts(),0);}',
     '}else{bridgePublicationLog("published",id,pendingReply.attempts(),0);bridge_timing::published(id);bridge_event_pickup::signalResponse();}}')
_d30('bridgePublicationLog("published_recovered",replyId,pendingReply.attempts(),0);',
     'bridgePublicationLog("published_recovered",replyId,pendingReply.attempts(),0);bridge_timing::published(replyId);bridge_event_pickup::signalResponse();')
_d30('bridgeTimer=SetTimer(nullptr,0,50,bridgeTick);logEvent("bridge.timer",bridgeTimer?0:1);',
     'bridgeTimer=SetTimer(nullptr,0,50,bridgeTick);logEvent("bridge.timer",bridgeTimer?0:1);bridge_event_pickup::start();')
_d30('if(bridgeTimer){KillTimer(nullptr,bridgeTimer);bridgeTimer=0;}', 'if(bridgeTimer){KillTimer(nullptr,bridgeTimer);bridgeTimer=0;}bridge_event_pickup::stop();')

# Deploy 31 patch: publish first, then the archive's durability and the self-check (the ~20 ms between handler end
# and publish measured live in build 30 was the archive flush + write-through rename + prune and the self-check read).
def _d31(old, new):
    global body
    assert body.count(old) == 1, ('d31 template anchor', old)
    body = body.replace(old, new, 1)
_d31('        bridgeReplySelfCheck(temp,op);' + chr(10), '')
_d31('if(!pendingReply.publish(temp,output)){' + chr(10) + '            logEvent("bridge.reply_publish_failed",(int)pendingReply.error());',
     'if(!pendingReply.publish(temp,output,true)){pendingReply.completeArchive();bridgeReplySelfCheck(temp,op);' + chr(10) + '            logEvent("bridge.reply_publish_failed",(int)pendingReply.error());')
_d31('}else{bridgePublicationLog("published",id,pendingReply.attempts(),0);bridge_timing::published(id);bridge_event_pickup::signalResponse();}}',
     '}else{bridge_timing::published(id);bridge_event_pickup::signalResponse();pendingReply.completeArchive();'
     'const unsigned long long d31Check=bridge_timing::qpcUs();bridgeReplySelfCheck(output,op);'
     'bridge_timing::phases(pendingReply.stageUs(),pendingReply.renameUs(),pendingReply.archiveUs(),bridge_timing::qpcUs()-d31Check);'
     'bridgePublicationLog("published",id,pendingReply.attempts(),0);}}')
# D98, after D31 has split publication from archive durability.

_d31(r'\"archive_pruned\":%u,\"op\":',
     r'\"archive_pruned\":%u,\"archive_background\":%s,\"archive_total_us\":%llu,\"archive_queue_us\":%llu,\"archive_open_us\":%llu,\"archive_flush_us\":%llu,\"archive_move_us\":%llu,\"archive_prune_us\":%llu,\"op\":')
_d31('pendingReply.archive().pruned,bridgeTimedOp,',
     'pendingReply.archive().pruned,pendingReply.archive().background?"true":"false",pendingReply.archiveUs(),'
     'pendingReply.archive().queueUs,pendingReply.archive().openUs,pendingReply.archive().flushUs,'
     'pendingReply.archive().moveUs,pendingReply.archive().pruneUs,bridgeTimedOp,')
_d31('    wchar_t input[1024],output[1024],temp[1024];',
     '    // Keep UI and phrase ticks live. Never overwrite the singleton before archiving it.\n'
     '    if(!d98_archive::collect())return;\n'
     '    wchar_t input[1024],output[1024],temp[1024];')
_d31('bridge_timing::published(replyId);bridge_event_pickup::signalResponse();',
     'bridge_timing::published(replyId);bridge_event_pickup::signalResponse();'
     'bridge_timing::phases(pendingReply.stageUs(),pendingReply.renameUs(),pendingReply.archiveUs(),0);')
_d31('bridge_event_pickup::start();','bridge_event_pickup::start();d98_archive::start();')
_d31('    phrase_transport::job.close(phrase_job::detached);',
     '    d98_archive::stop();\n    phrase_transport::job.close(phrase_job::detached);')

_d31('        if(!pendingReply.publish(temp,output,true)){pendingReply.completeArchive();',
     '        // No host calls below the handoff. Fallback retains the D97 publication path.\n'
     '        if(d98_archive::slot.submit(pendingReply,temp,output))return;\n'
     '        if(!pendingReply.publish(temp,output,true)){pendingReply.completeArchive();')
_d31('        const auto replyId=pendingReply.id();\n        if(pendingReply.publish(temp,output)){',
     '        const auto replyId=pendingReply.id();\n'
     '        if(d98_archive::slot.submit(pendingReply,temp,output))return;\n'
     '        if(pendingReply.publish(temp,output)){')

# Record UI pump counters only while the measured handler is still executing.
# The independent phrase tick may itself pump after reply bytes have been closed.
_d31('static unsigned bridgePumpedTicks=0;', 'static unsigned bridgePumpedTicks=0;\nstatic bool bridgeMeasuringHandler=false;')
_d31('if(bridgeLastTickQpc.QuadPart){const auto gap=', 'if(bridgeMeasuringHandler&&bridgeLastTickQpc.QuadPart){const auto gap=')
_d31('bridge_timing::start();LARGE_INTEGER handlerStart{};', 'bridgeMeasuringHandler=true;bridge_timing::start();LARGE_INTEGER handlerStart{};')
_d31('~RequestGuard(){bridgeBusy=false;', '~RequestGuard(){bridgeMeasuringHandler=false;bridgeBusy=false;')
_d31('bridge_timing::end();bridgeHandlerUs=', 'bridgeMeasuringHandler=false;bridge_timing::end();bridgeHandlerUs=')


# D149 standalone fader/send intent handoff
_d31('bridge_event_pickup::start();d98_archive::start();','bridge_event_pickup::start();d98_archive::start();\n    if(bridge_timing::eventsAvailable)volume_wal::writer.start(bridge_event_pickup::requestEvent,bridgeDir);')
_d31('    d98_archive::stop();','    if(volume_wal::writer.reserved()>lastRequest)lastRequest=volume_wal::writer.reserved();\n    volume_wal::writer.stop();\n    d98_archive::stop();')
_d31('if(!d98_archive::collect())return;','if(!d98_archive::collect() || volume_wal::writer.waiting())return;')
_d31('    if(parsed!=2||!id||id<=lastRequest)return;','    const auto reservedVolume=volume_wal::writer.reserved();\n    if(reservedVolume && id!=reservedVolume){\n        volume_wal::writer.finish();\n        if(lastRequest<reservedVolume)lastRequest=reservedVolume;\n    }\n    if(parsed!=2||!id||id<=lastRequest)return;')
_d31('    // Reserve before opening temp: an unexpected occupied publisher cannot be overwritten.','    // D149. The first tick does not accept the request, enter a write path\n    // or retain host pointers. Only the original handler on a new UI tick\n    // may authorize a write after comparing the full mailbox operation.\n    if(!operationReadError && !operationOverflow && !volume_wal::writer.reserved()\n       && volume_wal::writer.available() && !track_preset_native::reserved()\n       && !strncmp(op,"set_mixer_volume_db:",20)){\n        const auto entered=volume_wal::now();\n        volume_wal::Target t;\n        if(!t.parse(op) && t.pid==GetCurrentProcessId() && t.epoch==controlEpoch){\n            volume_wal::Transport stamp{};\n            bridgeBusySince=GetTickCount();bridgeBusyWarning=false;bridgeBusy=true;\n            const bool have=mixerVolumeStamp(stamp);\n            bridgeBusy=false;\n            if(bridgeStopping){stopBridge();return;}\n            if(have && volume_wal::writer.submit(id,op,t,stamp,entered))return;\n            operationReadError=have?"volume_intent_queue_unavailable":"volume_intent_transport_unavailable";\n        }\n    }\n    // Reserve before opening temp: an unexpected occupied publisher cannot be overwritten.')
_d31('    callbackTiming.accept();lastRequest=id;','    if(volume_wal::writer.active(id)){\n        const auto* reason=volume_wal::writer.authorize(id,operationReadError||operationOverflow?nullptr:op);\n        if(reason)operationReadError=reason;\n    }\n    callbackTiming.accept();lastRequest=id;')
_d31('~RequestGuard(){bridgeMeasuringHandler=false;bridgeBusy=false;','~RequestGuard(){bridgeMeasuringHandler=false;volume_wal::writer.finish();bridgeBusy=false;')
# D150 standalone slot preparation
_d31('    // Reserve before opening temp: an unexpected occupied publisher cannot be overwritten.','    // D150 dedicated first pass. No mutation, ledger entry, receipt or\n    // retained reference. Never dispatch on a worker or pump messages.\n    if(!operationReadError && !operationOverflow && !volume_wal::writer.reserved()\n       && volume_wal::writer.acceptsPlugin() && !track_preset_native::reserved()\n       && p0_background_plugin_load::stageCandidate(op)){\n        bridgeBusySince=GetTickCount();bridgeBusyWarning=false;bridgeBusy=true;\n        bool waiting=false;\n        try{waiting=p0_background_plugin_load::stageBefore(id,op,operationReadError);}\n        catch(...){operationReadError="plugin_journal_preparation_exception";}\n        bridgeBusy=false;\n        if(bridgeStopping){stopBridge();return;}\n        if(waiting)return;\n    }\n    // Reserve before opening temp: an unexpected occupied publisher cannot be overwritten.')
_d31('static void CALLBACK bridgeTick(HWND,UINT,UINT_PTR,DWORD){','#include "plugin-load-preparation.inc"\nstatic void CALLBACK bridgeTick(HWND,UINT,UINT_PTR,DWORD){')
# Deploy 34 patch
# Deploy 35 patch
_inc_text = _write_generated(_build_id, _build_id)
if '__BRIDGE_BUILD_ID__' in _inc_text or '__BRIDGE_SOURCE_FINGERPRINT__' in _inc_text:
    raise SystemExit(
        'a build-identity placeholder reached the generated file; refusing to stage a bridge whose '
        '`status` reply would carry a placeholder where its version belongs')
if _build_id not in _inc_text:
    raise SystemExit(
        'the build id is not in the generated file, so the host could not report it; refusing')
(root / 'multi_bridge.cpp').write_bytes(source.encode('utf-8'))
_manifest['build_id'] = _build_id
_manifest['source_fingerprint'] = _build_id
_manifest['generated']['multi_bridge.inc'] = _sha256_bytes(_inc_text.encode('utf-8'))
_manifest['generated']['multi_bridge.cpp'] = _sha256_bytes(source.encode('utf-8'))
# AND THE FILE THAT CARRIES THE IDENTITY MUST HASH TO THE IDENTITY'S OWN RECORD OF ITSELF.
if _manifest['generated']['multi_bridge.inc'] != _sha256_file(root / 'multi_bridge.inc'):
    raise SystemExit('multi_bridge.inc on disk is not the text just written; refusing')
(root / 'multi_bridge.manifest.json').write_text(
    json.dumps(_manifest, indent=1, ensure_ascii=False, sort_keys=True), encoding='utf-8')
print(f'manifest written: build_id={_manifest["build_id"]} '
      f'inc={_manifest["generated"]["multi_bridge.inc"]} '
      f'cpp={_manifest["generated"]["multi_bridge.cpp"]}')

# ══ THE TRIPLE CHECK, ON THE GENERATED FILE RATHER THAN ON THIS SCRIPT'S INTENT ═══════════════════
#
# `dispatched:false`, `routed but not let through`, and an advertised operation no tool reaches are all
# the same underlying mistake seen from three sides: the three tables that must agree -- the advertised
# `operations` list, the dispatch chain, and the allow-list conjunction -- are maintained separately, and
# two of them agreeing looks like all three agreeing.
#
# So every newly wired operation is checked against the FILE THAT WILL BE COMPILED:
#   1. it is in the emitted `diagnostic_operations` array;
#   2. its route exists in the emitted dispatch chain AND sits textually above the allow-list line;
#   3. its name is inside the emitted allow-list conjunction.
# Position alone is NOT checked as a proxy for reachability, because position is not what the filter
# tests -- the allow-list is.
#
# THE FOURTH TABLE IS THE NAME READERS THEMSELVES, and it is checked here too. Three readers answer
# "what does the host advertise" with different character classes (this file's emitted-array reader
# accepts any non-quote; `capability_manifest.advertised()` matches `[a-z0-9_]+`; the reachability gate
# has its own). A name that one reader accepts and another cannot match makes the TOTALS disagree by a
# count with no entry attached to it, so every advertised name is required to be nameable by the
# strictest reader: bare `[a-z0-9_]+`, no colon, no punctuation.
_allow_line_start = _inc_text.find('if(strncmp(op,"insert_plugin:",14)')
_allow_line_end = _inc_text.find('\n', _allow_line_start)
_allow_line = _inc_text[_allow_line_start:_allow_line_end]
# THE START OFFSET IS THE MARKER PLUS THE MARKER'S OWN LENGTH, AND THE LENGTH IS THE WHOLE POINT.
#
# The first version of this line advanced by `len('\\"diagnostic_operations\\":')` -- nineteen
# characters -- while the marker it searched for is `\\"diagnostic_operations\\":[`, twenty. The
# remaining `[` plus the tail of the key therefore fell inside the sliced "array", the name regex read
# `diagnostic_operations` out of it, and the count came out ONE HIGH. That is exactly the fault this
# whole check exists to catch (a name that is not in `operations` appearing in the advertised set),
# produced by the checker itself -- and it is the second time in this file that a hand-counted length
# was wrong. So the offset is computed from the marker, never written out.
_array_marker = '\\"diagnostic_operations\\":['
_array_at = _inc_text.find(_array_marker)
if _array_at < 0:
    raise SystemExit('the emitted `diagnostic_operations` marker is not in the generated file')
_array_start = _array_at + len(_array_marker)
_array_end = _inc_text.find(']', _array_start)
if _array_end < 0:
    raise SystemExit('the emitted `diagnostic_operations` array is not closed')
_advertised_text = _inc_text[_array_start:_array_end]

# ── THE FOURTH TABLE IS THE NAME READERS THEMSELVES ─────────────────────────────────────────────
#
# Three readers answer "what does the host advertise" with DIFFERENT CHARACTER CLASSES: this file's
# emitted-array reader accepts any non-quote, `capability_manifest.advertised()` matches `[a-z0-9_]+`,
# and the reachability gate has its own. A name one reader accepts and another cannot match makes the
# TOTALS disagree by a count with no entry attached to it -- measured this round as 112 vs 111, caused
# by the single entry `nudge:`, whose colon `[a-z0-9_]+` can never match. So every advertised name is
# required to be nameable by the strictest reader.
_advertised_names = [tok for tok in re.findall(r'\\"([^\\"]*)\\"', _advertised_text) if tok]
if len(_advertised_names) != len(operations):
    raise SystemExit(
        f'the emitted array has {len(_advertised_names)} names but `operations` has {len(operations)}; '
        'the two are supposed to be the same list')
for _name in _advertised_names:
    if not re.fullmatch(r'[a-z0-9_]+', _name):
        raise SystemExit(
            f'the advertised name {_name!r} is not bare `[a-z0-9_]+`, so at least one reader of the '
            'advertisement cannot see it and the totals will differ by a count with no entry attached '
            'to it. Advertise the bare operation and keep punctuation in the ROUTE and the allow-list, '
            'where it decides reachability.')
_checks = {
    'nudge_census': ('if(!strcmp(op,"nudge_census"))', 'strcmp(op,"nudge_census")'),
    'nudge': ('if(!strncmp(op,"nudge:",6))', 'strncmp(op,"nudge:",6)'),
}
for _name, (_route, _allow) in _checks.items():
    if f'\\"{_name}\\"' not in _advertised_text:
        raise SystemExit(f'{_name} is routed but NOT advertised; refusing')
    _route_at = _inc_text.find(_route)
    if _route_at < 0:
        raise SystemExit(f'{_name} is advertised but its route is not in the generated file; refusing')
    if not (_route_at < _allow_line_start):
        raise SystemExit(f'{_name} is routed BELOW the allow-list, so the filter refuses it first')
    if _allow not in _allow_line:
        raise SystemExit(
            f'{_name} is routed above the allow-list but NOT NAMED IN IT, so the filter still refuses '
            'it -- this is the `insert_midi_notes_undo` shape exactly')
    print(f'triple check ok: {_name} advertised, routed above the allow-list, and named in it')
build = (root / 'build_crud_bridge.cmd').read_text(encoding='utf-8')
build = build.replace('crud_bridge.cpp', 'multi_bridge.cpp').replace('CodexCrudBridge.dll', 'CodexMultiBridge.dll')
# `winmm.lib` IS ADDED HERE, IN THE GENERATOR, AND THAT PLACE IS THE POINT.
#
# `build_multi_bridge.cmd` is a GENERATED file (CRUD's command line with two substitutions), so an edit
# made directly to it survives exactly until the next generator run. That is not a theory: the first
# fix for this was a hand edit to the generated file, the next `prepare_multi_bridge.py` overwrote it,
# and the rebuild failed with 17 unresolved `midi*` symbols -- `host_objects.inc` links winmm and the
# command line had never been updated to match. The repository already carries this rule ("do not
# hand-edit inside the banners: hand-maintaining both sides is what produced nine rules naming commands
# that do not exist"); it applies to build commands too.
#
# It is added to the MULTI build only, not to `build_crud_bridge.cmd`: the CRUD bridge carries no
# winmm caller, and adding the library there would make its command line claim a dependency its source
# does not have.
if 'winmm.lib' not in build:
    build = build.replace('user32.lib', 'user32.lib winmm.lib')
# D103. Speed optimization with precise FP, explicit inlining only, no COMDAT folding.
# Do not enable fast-math or change security cookies, iterator checks or exception model.
build = build.replace('/EHsc', '/EHsc /bigobj /O2 /Ob1 /fp:precise /GS').replace('/link /OUT:', '/link /OPT:NOICF /OUT:')
# Build 46a (R46): the same gate runs in the build command itself, so a hand edit after generation is caught.
build = build.replace('cd /d "%~dp0"\n', 'cd /d "%~dp0"\npython "%~dp0check_raw_memory_gate.py"\nif errorlevel 1 exit /b 1\n', 1)
if 'check_raw_memory_gate.py' not in build:
    raise SystemExit('could not insert the raw-memory gate into build_multi_bridge.cmd')
(root / 'build_multi_bridge.cmd').write_text(build, encoding='utf-8')
test = build.replace('/LD', '/LD /DCUBASE_BRIDGE_TEST').replace('CodexMultiBridge.dll', 'CodexMultiBridgeTest.dll')
test = test.replace('/link', '/Fomulti_bridge_test.obj /link /IMPLIB:multi_bridge_test.lib')
(root / 'build_multi_bridge_test.cmd').write_text(test, encoding='utf-8')
print('Combined feature candidate staged; no installation or host calls.')
