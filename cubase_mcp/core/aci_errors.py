"""SWE-agent / Anthropic-style Agent-Computer Interface (ACI) self-correcting error diagnostics.

Maps low-level Cubase bridge / validation failures into concise, deterministic recovery actions
so LLM agents self-correct in 1 turn instead of blindly retrying.
"""

from __future__ import annotations

_RECOVERY_RULES: tuple[tuple[str, str], ...] = (
    (
        "did not answer",
        "Call `cubase_status` to check if Cubase 15 is running. If Cubase is not running, call `cubase_launch(wait_for_bridge=true)` to start it and wait for CodexMultiBridge.dll. Do NOT retry write tools while offline.",
    ),
    (
        "did not reply",
        "Call `cubase_status` to check if Cubase 15 is running. If Cubase is not running, call `cubase_launch(wait_for_bridge=true)` to start it and wait for CodexMultiBridge.dll. Do NOT retry write tools while offline.",
    ),
    (
        "active project changed",
        "Call `project_overview` to refresh the active project ID and entity references, then re-issue the edit.",
    ),
    (
        "expected_active_project_mismatch",
        "Call `cubase_status` or `project_overview` to verify the active project root (or call `project_switch` first).",
    ),
    (
        "stop_transport",
        "Stop playback first with `transport_control(action='stop')`, then retry the operation.",
    ),
    (
        "stopped playback",
        "Stop playback first with `transport_control(action='stop')`, then retry.",
    ),
    (
        "pending_mixer_edits",
        "A previous native edit receipt is still open. Check `cubase_status().pending_receipts` and settle or reconcile before sending new edits.",
    ),
    (
        "settle_existing",
        "An earlier write receipt is still pending; reconcile or settle it instead of blindly retrying.",
    ),
    (
        "requires_foreground_ui",
        "This slot/action can trigger a Cubase UI confirmation dialog. Re-call with `allow_foreground_ui=true` only when safe, or skip in unattended background runs.",
    ),
    (
        "unnamed_project_refused",
        "Headless `project_save` modes require a named source .cpr. Use Cubase Save As to name this project, or start a named project with `project_create`.",
    ),
    (
        "target_exists_overwrite_refused",
        "Overwrite is refused by safety policy. Choose a new unused filename/path.",
    ),
    (
        "overwrite_refused",
        "Overwrite is refused by safety policy. Choose a fresh non-existing destination path.",
    ),
    (
        "sample_rate_differs",
        "Headless WAV import currently requires the WAV sample rate to match the active project sample rate. Check project rate or pre-convert the WAV offline.",
    ),
    (
        "not_in_stock_export_list",
        "Use a standard Cubase export sample rate (e.g. 44100, 48000, 88200, 96000).",
    ),
    (
        "native_application_singleton_type_mismatch",
        "The loaded CodexMultiBridge.dll rejected Cubase's application singleton vtable (requires patched build 055b432400d8b5ce+). Do NOT retry; deploy the patched DLL and restart Cubase 15.",
    ),
    (
        "has no audio mixer channel",
        "Pure MIDI, Folder, and Marker tracks do not have audio mixer channels, VST3 insert slots, or audio channel automation. Use an Audio or Instrument track (create one with `tracks_create(kind='instrument')` for an instrument, `kind='audio'` for audio effects) and do NOT retry on this MIDI track.",
    ),
    (
        "source_track_has_no_renderable_audio_events",
        "Render in Place requires at least one audio event/part on the target Audio track. Import or record audio onto the track first before calling `audio_export_render(action='render_in_place')`.",
    ),
    (
        "previous_render_in_place_receipt_must_be_retained_or_undone",
        "An earlier Render in Place receipt is still pending in the bridge. Do NOT retry `render_in_place`; report the pending receipt status honestly or use `mixdown_start` instead.",
    ),
    (
        "foreground_changed_during_setfx",
        "Another window stole foreground focus during plugin insertion. Re-call `plugin_load` once Cubase is idle, or verify with `plugins_read_slots` first.",
    ),
    (
        "invalid_or_stale_scoped_insert_move_request",
        "Re-read `plugins_read_slots` to refresh slot occupancy/instances, and ensure Cubase 15 is running patched unified 623-op CodexMultiBridge.dll (055b432400d8b5cf+). Do NOT retry identically without checking `cubase_status`.",
    ),
    (
        "channel_automation_unqualified_mixer_owner",
        "The channel's native mixer owner vtable was rejected by the loaded bridge. Ensure Cubase 15 is running patched unified 623-op CodexMultiBridge.dll (055b432400d8b5cf+), or use `target='channel_volume'` for basic volume automation.",
    ),
    (
        "concrete_unlocked_part_without_opaque_attributes",
        "Verify the MIDI Part is unlocked and not shared/aliased; if using `crossing_note_policy`, ensure Cubase 15 is running patched unified 623-op CodexMultiBridge.dll (055b432400d8b5cf+).",
    ),
    (
        "no_empty_slot_for_reorder",
        "Ticket 2R lossless insert reorder requires at least one empty slot among slots 0..15 for safe recovery. Clear an unused slot first.",
    ),
    (
        "all 16 insert slots are occupied",
        "Clear at least one unused insert slot (0..15) so lossless empty-slot recovery has headroom.",
    ),
    (
        "does not advertise",
        "Inspect `cubase_status().capabilities` to see which native bridge features are supported by the currently loaded CodexMultiBridge.dll build.",
    ),
    (
        "does not support",
        "Inspect `cubase_status().capabilities` to confirm whether this operation requires the unified 623-op CodexMultiBridge.dll build.",
    ),
    (
        "cubase could not verify",
        "Re-read fresh state (e.g. `project_overview`, `mixer_read`, `midi_read_notes`, or `automation_read`) before retrying—stale object tokens or revision drift can cause verification refusal.",
    ),
    (
        "unknown arguments",
        "Check the tool's parameter names in its schema and remove unrecognized keys.",
    ),
    (
        "pass a current mixer channel id",
        "Call `mixer_read` or `project_overview` and pass a current channel name or ID.",
    ),
    (
        "pass a current plugin_id",
        "Call `plugins_read_slots` to get the current `plugin_id` (format: `<channel_id>.insert.<slot>.<node>.<ctrl>`).",
    ),
    (
        "effective_priority_mismatch",
        "Cubase's Project Window is not the active internal command recipient (e.g. MixConsole or a plugin/editor window currently holds Cubase focus). Do NOT retry identically—ask the user to focus the Cubase Project window, or move on to background-safe operations.",
    ),
    (
        "current_output_is_not_mme",
        "This MIDI track's output currently goes to a non-MME destination (usually a VST instrument) and Cubase's MME device could not be located from it. Call `midi_routing_read(mode='vst_instrument')` to see the current target. To move the track back to an MME port, call `midi_routing_set(mode='mme', destinations=[...])` with a `port_ref` taken from `midi_routing_read(mode='mme')` on a track that already uses an MME output, or reassign the output in Cubase's Inspector. Do not retry the same call unchanged.",
    ),
    (
        "mme_catalog_or_graph_incomplete",
        "Cubase's MME port catalog for this track could not be proven complete (the detail after the colon names the failing step). Read the track with `midi_routing_read(mode='vst_instrument')` to check whether it routes to a VST instrument, and report the detail instead of retrying unchanged.",
    ),
    (
        "no current piano editor view",
        "No Key Editor window is open for this part. Re-call the same MIDI read tool (`midi_read_notes`, `midi_read_controls` or `midi_read_lanes`) with default `scope='part'` (omit `scope`), or ask the user to open the part in the Key Editor before using `scope='editor_selection'`.",
    ),
    (
        "complete_selected_root_midi_or_folder_midi_subtree",
        "Cubase's native `remove_project_tracks` only deletes root MIDI/Folder tracks when the Project window is the active command recipient and no unsupported audio/subtype constraint blocks project snapshot capture. Do NOT retry the same call — delete individual parts with `parts_delete` instead, or focus the Cubase Project window.",
    ),
    (
        "unsupported_operation",
        "The currently loaded `CodexMultiBridge.dll` build does not export this native operation. Call `cubase_status` to inspect `capabilities` and `build_id`, and report the missing capability honestly instead of retrying.",
    ),
    (
        "nativeplanned_move_requires_explicit_canonical_duration",
        "Native note timing moves require explicit canonical duration alongside start time. Refresh `midi_read_notes` and retry with duration preserved.",
    ),
    (
        "crossing_note_policy",
        "Omit `crossing_note_policy` on pre-1c8a bridges to split with Cubase's default policy, or upgrade to the unified 623-op CodexMultiBridge.dll for explicit 'split'/'keep_left' policy.",
    ),
    (
        "select exactly one midi part",
        "Pass a MIDI Part name or ID from `project_overview` or `arrangement_read` instead of relying on Cubase's current selection.",
    ),
    (
        "pitch",
        "Remember Cubase/Yamaha pitch convention: Middle C (MIDI 60) = 'C3' (not C4). Valid examples: 'C3', 'F#4', 'Bb2', or integer 0..127.",
    ),
)


def enrich_error_message(message: str) -> str:
    """Append a concise, deterministic ACI recovery hint when a known failure pattern matches."""
    if not message or "[Recovery Hint]" in message:
        return message
    lowered = message.casefold()
    for needle, hint in _RECOVERY_RULES:
        if needle in lowered:
            return f"{message}\n[Recovery Hint] {hint}"
    return message
