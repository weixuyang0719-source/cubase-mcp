"""Agent-first facade (`CubaseStudio`) over verified Cubase 15.0.30 core & adapter layers.

Design goals for LLM ergonomics:
- Target tracks, mixer channels, and parts by exact ID, unique name, or current Cubase selection.
- Accept musical shorthand positions ('2:1', '2:1:240', {'bar': 2, 'beat': 1}, {'project_tick': ...}),
  Cubase note names ('C3' = MIDI 60) or MIDI integers, and duration_beats / duration_ticks / end.
- Enrich readbacks with human-readable musical positions, note names, CC names, and dB values.
- Treat optimistic-concurrency `expected_*` fields as optional: enforced when provided, auto-read
  freshly before native CAS writes when omitted.
"""

from __future__ import annotations

from collections import Counter
from collections.abc import Callable, Sequence
from itertools import batched
from contextvars import ContextVar
from fractions import Fraction
import hashlib
import json
import math
import os
import tempfile
from .system_paths import folder as system_folder
from pathlib import Path, PureWindowsPath
import re
import time
from typing import Annotated, Any, Literal

from pydantic import BaseModel, ConfigDict, Field, model_validator

from .core.automation_edits import AutomationValueEdit, point_receipt, value_edits
from .core.batch_result import batch_status
from .adapters.audio_event_ops import (
    AudioEditAction,
    create_audio_crossfade,
    delete_audio_events,
    duplicate_audio_event,
    duplicate_audio_event_chunks,
    edit_audio_event,
    edit_audio_event_fades,
    edit_audio_events_many,
    duplicate_pages,
    edit_audio_event_properties,
    explain_audio_edit_refusal,
    read_audio_event,
    read_audio_event_fades,
    split_audio_event,
    _READ_BACK_PREDICATES as _DUP_READ_BACK_PREDICATES,
)
from .adapters.audio_import_ops import import_wav_headless, preflight_wav_source, supports_headless_wav_import
from .adapters.export_ops import (
    PENDING_JOB_MIN,
    ExportBitDepth,
    RenderInPlaceType,
    cancel_audio_export_headless,
    export_failure_context,
    poll_audio_export_headless,
    poll_pending_export,
    run_render_in_place,
    start_audio_export_headless,
    undo_render_in_place_native,
)
from .adapters.mixdown_status import observe_mixdown_status, validate_token
from .adapters.automation_ops import (
    ChannelAutoCurveShape,
    ChannelAutoKey,
    ChannelAutoPointOp,
    VolumePointInsert,
    add_volume_automation_points,
    delete_volume_automation_points,
    edit_channel_automation_curve,
    ensure_channel_automation_lane,
    ensure_volume_automation_lane,
    map_musical_positions_to_seconds,
    lane_from_preview,
    mutate_channel_automation_points,
    preview_channel_lane,
    read_channel_automation_keys,
    read_channel_automation_lane,
    set_channel_automation_values,
    supports_channel_automation_curve_edit,
    supports_channel_automation_lane_create,
    supports_channel_automation_points,
    validate_channel_automation_curve,
    validate_channel_automation_gain,
    validate_channel_automation_normalized,
    verify_channel_automation_add_gains,
)
from .adapters.host_lifecycle import (
    detect_blocking_dialogs,
    inspect_process_windows,
    launch_cubase_host,
    list_cubase_processes,
)
from .adapters.mediabay_cache_ops import search_mediabay_cache
from .adapters.meter_ops import (channel_meters_wire, read_master_loudness, read_meter_sample,
                                   read_mixer_channel_meters)
from .adapters.mix_coach import LoudnessTargetProfile, diagnose_mix_meters
from .adapters.midi_cc_curve import CurveFamily, CurveKind, edit_curve_shape
from .adapters.midi_delete import delete_part_events
from .adapters.midi_event_channels import MidiEventChannelEdit, edit_midi_event_channels
from .adapters.midi_lane_modify import LaneFieldEditSpec, LaneValueEditSpec, edit_lane_fields, edit_lane_values
from .adapters.midi_note_edit import PlannedNoteChange, edit_notes_planned, inspect_note_mutes, set_note_mutes
from .adapters.midi_routing_ops import (
    load_instrument_preset, midi_insert_labels, read_midi_output_routing, read_midi_track_io,
    set_midi_output_routing, set_midi_track_io,
)
from .adapters.midi_transform import NoteTransformParams, TransformKind, transform_midi_notes
from .adapters.mixer_cas_ops import (ExtendedMixerField, inspect_mixer_field, inspect_mixer_fields, set_mixer_extended_field,
                                     supports_extended_mixer_cas)
from .adapters.note_expression_ops import (
    NoteExpressionFieldEditSpec,
    NoteExpressionPointSpec,
    NoteExpressionValueEditSpec,
    edit_note_expression_collection,
    edit_note_expression_fields,
    edit_note_expression_values,
    initialize_note_expression,
    read_instrument_note_expression_types,
    read_part_note_expression,
)
from .adapters.project_templates import (
    discover_project_templates,
    resolve_new_project_path,
    resolve_template,
    stage_new_project_file, discard_staged,
)
from .adapters.part_ops import (
    CrossingNotePolicy,
    PartEditAction,
    batch_delta_midi_parts,
    delete_midi_parts,
    edit_midi_part,
    export_midi_part_smf,
    GLUE_MAX_PER_EXCHANGE,
    glue_midi_parts,
    import_smf_into_part,
    split_midi_part,
)
from .adapters.plugin_ops import (
    PluginParamWrite,
    apply_slot_preset,
    clear_insert_slot,
    clear_insert_wire,
    clear_instrument_slot_native,
    clear_scoped_plugin_slot,
    supports_scoped_clear,
    inspect_slot_power,
    inspect_slot_controls,
    inspect_slot_preset_state,
    load_plugin_suppress_editor,
    ensure_slot_power_on,
    read_slot_power,
    slot_power_key,
    slot_power_summary,
    move_insert_slot,
    search_plugin_parameters,
    set_slot_power,
    set_plugin_parameters,
    set_slot_bypass,
    supports_background_plugin_load,
)
from .adapters.project_lifecycle_ops import (
    open_project_native,
    save_project_copy_native,
    save_project_inplace_native,
    supports_headless_project_save_copy,
)
from .adapters.smf_exchange_ops import bundle_type1_smf, inspect_smf_file, split_type1_smf
from .adapters.strip_ops import (
    StripParamChange,
    clear_strip_slot,
    edit_strip_parameters,
    eq_alias_route,
    load_empty_strip_slot,
    read_channel_strip,
    read_strip_module_options,
)
from .adapters.tempo_ops import (
    TempoAction,
    TempoCurveKind,
    TimeSigAction,
    edit_tempo,
    edit_time_signature,
    read_grid_and_tempo,
)
from .adapters.track_ops import (
    activate_project,
    group_selected_tracks_to_folder,
    move_tracks_to_folder,
    read_track_color,
    read_track_color_palette,
    read_history_tops,
    remove_project_tracks,
    remove_tracks_any,
    rename_root_track,
    rename_track_by_ref,
    reorder_tracks,
    resolve_project_hwnd,
    resolve_track_mixer_channel_id,
    select_project_midi_parts,
    select_project_tracks,
    set_track_color,
)
from .adapters.transport_ops import (
    DirectTransportAction,
    ExtendedTransportAction,
    MarkerType,
    dispatch_project_undo_redo,
    extended_transport,
    mutate_marker,
    read_marker_tracks,
    read_markers,
    read_midi_track_routing,
    read_native_transport_positions,
    read_project_history,
    set_transport_seconds,
)
from .adapters.wav_verify_ops import TerminalSignal, WavBaselineStore, inspect_wav_file
from .core import transaction as _txn
from .core import cooperation as _cooperation
from .core import resource_pressure as _pressure
from .core.arrangement import read_arrangement, read_audio_starts, read_with_grid, track_midi_bounds
from .core.audio_import import import_local_wav
from .core.automation import (
    AutomationPointEdit,
    PluginAutomationPointEdit,
    PluginAutomationPointInsert,
    add_plugin_automation_points,
    delete_plugin_automation_points,
    edit_automation_point,
    edit_plugin_automation_curve,
    edit_plugin_automation_point,
    ensure_plugin_automation_lane,
    read_automation_points,
    read_plugin_automation_lanes,
    read_plugin_automation_rows,
    read_plugin_automation_points,
    set_plugin_automation_values,
)
from .core.prewrite_refusals import PreWriteRefusal
from .core.lenient import clamp_level, free_export_stem, plugin_add_summary, renamed_output, swap_range
from .core.control_insert import ControlPoint, add_control_points
from .core.control_move import ControlMove, move_control_points
from .core.control_values import ControlValueEdit, edit_control_values
from .core.host import (
    HEX_HANDLE,
    TRACK_ROWS,
    track_rows_wire,
    Cubase,
    Part,
    Project,
    active_project,
    checked,
    choose_audio_track,
    choose_part,
    current_midi_parts,
    map_ticks,
    midi_parts,
    project_reads,
    project_track_grid,
    read_bridge_status,
    status_and_gate,
    selected_parts,
)
from .core.instruments import load_instrument, read_instrument_slots, search_instrument_catalog
from .core.mailbox import BridgeError, MailboxSession, ModalDialogUp, NativeMailbox


def render_in_place_empty_track_error(project_id: str, rows: dict, track_ref: str) -> str | None:
    """Render in Place on an Audio track with no audio events is refused natively
    (source_track_has_no_renderable_audio_events). Say so before any write, naming the tracks that do qualify.

    Only a complete, stable track-row reply is trusted; a track counts as empty only when no node at all lies
    below it, so an unrecognised child type never blocks a render the bridge would accept."""
    if rows.get("formal_track_traversal_complete") is not True or rows.get("two_track_snapshots_stable") is not True:
        return None
    tree = [n for n in rows.get("tree") or [] if isinstance(n, dict) and isinstance(n.get("event_path"), list)]
    target = next((n for n in tree if n.get("event_ref") == track_ref), None)
    if target is None:
        return None

    def below(track: dict) -> list[dict]:
        path = track["event_path"]
        return [n for n in tree if len(n["event_path"]) > len(path) and n["event_path"][: len(path)] == path]

    if below(target):
        return None
    eligible = []
    for node in tree:
        family = node.get("native_class_family")
        if (node.get("formal_track_compatible") is True and isinstance(family, str)
                and family.startswith("native_audio_track_event") and isinstance(node.get("event_ref"), str)
                and any((n.get("typed_content_identity") or {}).get("kind") == "audio_event" for n in below(node))):
            eligible.append(f"{node.get('name')!r} (id={project_id}.{node['event_ref']})")
    choices = (f"Audio tracks that hold audio events: {', '.join(eligible[:8])}"
               + (f" (+{len(eligible) - 8} more)" if len(eligible) > 8 else "") + "."
               if eligible else "No Audio track in this project holds audio events yet.")
    return (f"Nothing was written: track {target.get('name')!r} has no audio events, so Render in Place has nothing "
            f"to render. Render in Place only works on Audio tracks that already hold audio events. {choices} "
            "To print an Instrument or MIDI track to audio, use audio_export_render(action='mixdown_start', "
            "channel=<that track's mixer channel>, directory=..., file_stem=..., start=..., end=...) and then "
            "audio_import the WAV onto an Audio track.")


# Native refusals meaning "the Project window is not Cubase's command recipient" (a MixConsole/editor/plug-in
# window was active last inside Cubase); measured live on deploy 16.
_RECIPIENT_REFUSALS = frozenset({"explicit_Project_route_priority_or_sole_registry", "recipient_route",
                                 "exact_Project_HWND_Focus_owner", "Project_window_is_not_the_verified_command_recipient",
                                 "matching_owner_count"})


# Value scale of every automation target, each measured live on deploy 18 (render level == static setting, and the
# parked-cursor value == the requested value).
_SHAPE_NOTE = ("curve_shape on a point shapes the segment that STARTS at that point (bezier verified audible). "
               "Raw shape_kind=1 covers both step and linear. Use curve_shape when available. "
               "plugin lanes do not keep step/hold.")
_VALUE_CONVENTION = {
    "plugin_parameter": "normalized 0..1 is the plugin parameter's own normalized value, exactly what Cubase plays.",
    "volume": "db (0.0 = unity) or linear_gain (1.0 = unity): the fader value Cubase plays.",
    "pan": "normalized 0..1: 0 = hard left, 0.5 = center, 1 = hard right.",
    "mute": "normalized 0 or 1 (1 = muted).",
    "send": "db or linear_gain of the send level (same scale as the fader).",
}


def _window_gone(lane, handle) -> bool:
    """project_close: the project window is gone. d44 step 4: with a keep/delete-new-files dialog up, the UI lane's
    window list can time out; that is "not closed yet" (settle_prompts goes on to answer the dialog), not a failure."""
    try:
        return all(w.get("handle") != handle for w in ui_ops.windows(lane))
    except BridgeError:
        return False


def _clean_surrogates(value: Any) -> Any:
    """Replace lone UTF-16 surrogates (unencodable in UTF-8 JSON) by U+FFFD, recursively."""
    if isinstance(value, str):
        return value.encode("utf-8", "surrogatepass").decode("utf-8", "replace") if any(
            "\ud800" <= ch <= "\udfff" for ch in value) else value
    if isinstance(value, dict):
        return {_clean_surrogates(k): _clean_surrogates(v) for k, v in value.items()}
    if isinstance(value, list):
        return [_clean_surrogates(v) for v in value]
    if isinstance(value, tuple):
        return tuple(_clean_surrogates(v) for v in value)
    return value


def automation_value_convention(target: str, parameter_key: str | None = None) -> str:
    key = "plugin_parameter" if target == "plugin_parameter" else "volume" if target == "channel_volume" else (
        "send" if (parameter_key or "").startswith("send") else parameter_key or "volume")
    return f"{_VALUE_CONVENTION.get(key, _VALUE_CONVENTION['volume'])} {_SHAPE_NOTE}"


_SEND_NUMBERS = {f"send{i}_level": i + 1 for i in range(8)}


def _automation_lane_key(target: str, parameter_key: ChannelAutoKey | None, send_number: int | None):
    """Use Cubase's 1-based send at the API and keep the existing native lane key."""
    if send_number is not None:
        if type(send_number) is not int or not 1 <= send_number <= 8:
            raise ValueError("Use send_number=1..8, as in MixConsole.")
        if target != "channel_lane":
            raise ValueError(f"send_number={send_number} needs target='channel_lane' (or omit target).")
        key = f"send{send_number - 1}_level"
        if parameter_key is not None and parameter_key != key:
            raise ValueError(f"send_number={send_number} selects {key}, not {parameter_key!r}. "
                             "Omit parameter_key to use the MixConsole send number.")
        return key
    if target == "channel_lane" and parameter_key is None:
        raise ValueError("Specify send_number=1..8 or parameter_key (volume, pan, mute, send0_level..send7_level).")
    if target != "channel_lane" and parameter_key in _SEND_NUMBERS:
        raise ValueError(f"Use target='channel_lane' with send_number={_SEND_NUMBERS[parameter_key]}.")
    return parameter_key


def _send_receipt(result: dict, parameter_key: str | None) -> dict:
    if parameter_key in _SEND_NUMBERS and isinstance(result, dict):
        result.setdefault("parameter_key", parameter_key)
        result["send_number"] = _SEND_NUMBERS.get(result["parameter_key"])
    return result


_GUARDED_MIXER_FIELDS = {"volume_db": "volume", "pan_normalized": "pan", "mute": "mute"}

# Blind r23 (50faf9d4, measured on HALion 7): its 9,793 VST3 parameters are 64 slot controls (S<n> Mute/Solo/Volume/Pan/
# Program Change, S<n> QC1..QC10) plus MIDI-controller mirrors ("Contr. n", Modulation, Expression...) and 512
# "Automation n" slots; no synthesis parameter (Cutoff/Resonance/Attack/Filter/Macro: 0 matches).
_HALION_SLOT_TITLE = re.compile(r"^S\d+ (Program Change|QC\d+\b)")
_HALION_PARAMETER_NOTE = (
    "HALion publishes slot-level controls (S<n> Volume/Pan/Mute/Program Change and Quick Controls S<n> QC1..QC10) and "
    "MIDI-controller mirrors, not its internal synthesis parameters, so searches like 'Cutoff' or 'Attack' find nothing. "
    "Quick Controls read 'not in use' until a program is loaded: load one (instrument_preset_load) and use the named "
    "S1 QC1..QC10, or use an instrument that exposes its synth parameters directly (e.g. Retrologue).")

def _halion_program_state(slot_row: dict, qc_titles: list[str]) -> dict:
    """slot_row: a loaded instrument slot (name, plugin_id); qc_titles: titles of 'S1 QC' parameters."""
    empty = bool(qc_titles) and all(t.rstrip().casefold().endswith("not in use") for t in qc_titles)
    return {"plugin": slot_row.get("name"), "plugin_id": slot_row.get("plugin_id"), "program_loaded": not empty,
            "evidence": f"{len(qc_titles)} 'S1 QC' titles" + (" all read 'not in use'" if empty else " name a loaded program")}


def _silent_instrument_cause(power: bool | None, muted: bool | None, program: dict | None) -> dict:
    """Map the measured instrument/channel state to {cause, next_step} for an all-zero Instrument render."""
    if power is False:
        return {"cause": "instrument_slot_switched_off",
                "next_step": "The instrument slot is switched off, so it rendered silence. Switch it on with "
                             "plugin_slot_control(action='set_power', section='Instrument', slot_index=0, power=true) and render again."}
    if muted is True:
        return {"cause": "channel_muted",
                "next_step": "The Instrument channel is muted, so it rendered silence. Unmute it with "
                             "mixer_edit(edits=[{'channel': ..., 'mute': false}]) and render again."}
    if program is not None and program.get("program_loaded") is False:
        name = program.get("plugin") or "HALion"
        return {"cause": "instrument_has_no_program", "evidence": program,
                "next_step": f"{name} is loaded with an empty slot (no program: its Quick Controls read 'not in use'), so it "
                             "plays no sound (factory sounds live in .vstsound libraries the bridge cannot open). Load an "
                             "auto_loadable preset with instrument_preset_load (from media_search(sound_types=['preset'])), "
                             "replace it with an instrument that sounds from its default patch (e.g. Retrologue, Padshop, "
                             "Vital, or Serum 2), or copy the MIDI onto another track with part_duplicate."}
    return {"cause": "instrument_on_but_silent",
            "next_step": "The instrument slot is on and active but rendered silence. If MIDI notes play in this range, the "
                         "instrument's program is probably missing its sound source (seen with Padshop saved without its "
                         "sample). Load a preset with instrument_preset_load and render again."}


def _silence_note(name: str, start, end, exported: dict) -> dict | None:
    """Blind r29 (user feedback): a silent print is information, not a failure. Measured note for an all-zero export."""
    signal = exported.get("signal") or {}
    if signal.get("silent") is not True:
        return None
    return {"silent": True, "peak": 0.0, "basis": signal.get("basis"), "file": exported.get("target_path"),
            "cause": exported.get("silence_cause") or "unknown",
            "next_step": exported.get("silence_hint") or "Check the channel's instrument, mute and the MIDI in this range.",
            "summary": f"The print of {name!r} for {start}..{end} is silent (every sample is zero); it was still created as requested."}


def _instrument_on_midi_track_message(detail: str, channel: str) -> str:
    """Blind r29: plugin_load(kind='instrument') on a MIDI track - say how to get an instrument there in one step."""
    return (f"{detail.split(' Available mixer channels:')[0]} Nothing was written. An instrument needs an Instrument track: "
            f"create one with tracks_create(tracks=[{{'kind': 'instrument', 'name': '{channel} Inst'}}]) and plugin_load onto it, "
            f"then either copy this track's MIDI parts there (part_duplicate with target_track) or route {channel!r} to it "
            "with midi_routing_set. If this MIDI track is empty you may instead delete it (tracks_delete) and create the "
            "Instrument track under the same name.")


def _midi_destination_labels(row: dict) -> tuple[str, list[str]]:
    """(display label, accepted names) of one midi_routing_read destination: the port ('Input 2'), the instrument track,
    and 'track - port'. Blind r29: the port label sits under row['port'] and was never matched."""
    port = row.get("port") if isinstance(row.get("port"), dict) else {}
    stored = row.get("native_stored_name") or port.get("native_stored_name")
    port_label = (stored.get("label") if isinstance(stored, dict) else None) or row.get("name") or row.get("display_name")
    if row.get("destination_kind") == "insert_effect_midi_input":
        display = str(row.get("display_name") or port_label or "")
        return display, [str(n) for n in (display, row.get("plugin_id"), row.get("plugin_name")) if n]
    track = row.get("instrument_track_name")
    names = [str(n) for n in (port_label, track) if n]
    if track and port_label:
        names += [f"{track} - {port_label}", f"{track}: {port_label}", f"{track} {port_label}"]
    display = f"{track} - {port_label}" if track and port_label else str(track or port_label or "")
    return display, names


def _midi_destination_names(avail: list) -> list[str]:
    return [_midi_destination_labels(r)[0] for r in avail if isinstance(r, dict)]


def _match_midi_destination(avail: list, wanted: str) -> list[tuple[str, str]]:
    """(ref, display) candidates for a requested destination name. Exact names win over substrings; a bare Instrument
    track name with several inputs (HALion has 4) picks that instrument's first input (bus 0)."""
    needle = wanted.strip().casefold()
    exact, partial = [], []
    for row in avail:
        if not isinstance(row, dict):
            continue
        ref = row.get("port_ref") or row.get("destination_ref") or row.get("ref")
        if not isinstance(ref, str):
            continue
        display, names = _midi_destination_labels(row)
        folded = [n.casefold() for n in names]
        if needle in folded:
            exact.append((ref, display, row))
        elif any(needle in n for n in folded):
            partial.append((ref, display, row))
    chosen = exact or partial
    if len(chosen) > 1:
        by_track = [c for c in chosen if str(c[2].get("instrument_track_name") or "").casefold() == needle]
        if by_track and len(by_track) == len(chosen) and len({str(c[2].get("instrument_track_name")) for c in by_track}) == 1:
            first = [c for c in by_track if c[2].get("native_input_bus_index") == 0]
            if len(first) == 1:
                chosen = first
    return [(ref, display) for ref, display, _ in chosen]


class _RenderRangeChanged(BridgeError):
    """A partial inventory cannot justify a whole-channel mute."""


def _bar_beat_key(position) -> tuple[float, float, float] | None:
    """'5:1' / '9:1:0' / Cubase's '9.1.1.0' -> (bar, beat, tick from the beat) for ordering musical positions (the
    shared field-count grammar, core/tick_inputs.py); None if not a bar/beat position."""
    from .core.tick_inputs import position_fields
    text = str(position or "")
    if ":" not in text and text.count(".") < 2:
        return None   # '12.5' here is a time, not bar 12 beat 5
    try:
        pos = position_fields(text)
    except ValueError:
        return None
    return None if pos is None else (float(pos.bar), float(pos.beat), float(pos.beat_tick))


def _emulate_plugin_steps(rows: list[tuple], gap: float = 10.0) -> tuple[list[tuple], dict]:
    """rows: (tick, normalized, shape, bezier). A 'step'/'hold' point becomes 'linear' plus a hold point (same value)
    `gap` ticks before the next requested point, so the value jumps there - what Cubase keeps on plugin lanes."""
    rows = sorted(rows, key=lambda r: r[0])
    out, holds, last_open = [], [], []
    for i, (tick, value, shape, bez, *source) in enumerate(rows):
        if shape not in ("step", "hold"):
            out.append((tick, value, shape, bez, *source))
            continue
        out.append((tick, value, "linear", None, *source))
        nxt = rows[i + 1][0] if i + 1 < len(rows) else None
        if nxt is not None and nxt - gap > tick:
            out.append((nxt - gap, value, "linear", None))
            holds.append(nxt - gap)
        elif nxt is None:
            last_open.append(tick)
    note = {"requested_shape": "step/hold", "applied_as": "linear point + hold point just before the next point (jump)",
            "hold_points_added_at_ticks": holds,
            "reason": "Cubase plays and saves plugin-lane step/hold segments as ramps (measured), so the jump is built from points."}
    if last_open:
        note["last_point_note"] = ("The last step/hold point has no later point in this request; the segment after it "
                                   "ramps to the next existing point, if any. Add a point to end the hold.")
    return sorted(out, key=lambda r: r[0]), note


# Project id -> channel ids exported in this server session ("*" = an output channel, i.e. every channel rendered).
# Measured live on 4a386bd9 (diag20 e16-e23): exporting a channel while its Channel Strip module is untouched fixes
# that module's rendered state; later static strip edits read back but are not in later exports (any provider:
# component handler, host parameter alias; Read on, playback, bypass cycle do not help). An edit made before the
# first export renders exactly; reopening the project (save, close, project_switch) renders the edited values again.
_EXPORTED_CHANNELS: dict[str, set[str]] = {}
_EDITED_PLUGINS: set[str] = set()  # plugin_ids whose parameters this server changed
# Blind r33: audio event id retired by a split -> (left piece id, right piece id), for a clearer not-found answer.
_SPLIT_PIECES: dict[str, tuple[str | None, str | None]] = {}
_DELETED_AUDIO_EVENTS: dict[str, str] = {}  # d54.1 d7: event id -> request id of the audio_events_delete that removed it


# Blind r34: curve_shape='bezier' without bezier_xyw. Measured live (deploy24 r34 p6, rising -30 -> -6 dB over 4 bars):
# (0.5, 0.5, 1) plays exactly like linear; (0.25, 0.75, 1) is a gentle ease (-14.5/-9.8/-7.4 dB at the quarter points
# against linear -20.3/-14.2/-9.6), and it follows the segment's direction on a falling segment.
_DEFAULT_BEZIER_XYW = (0.25, 0.75, 1.0)


def _default_bezier(points, curve_shape, bezier_xyw):
    """Fill the default curve where curve_shape='bezier' has no bezier_xyw; report where it was used."""
    used: list = []
    if curve_shape == "bezier" and bezier_xyw is None:
        bezier_xyw = _DEFAULT_BEZIER_XYW
        used.append("curve_shape")
    if points:
        filled = []
        for p in points:
            if getattr(p, "curve_shape", None) == "bezier" and getattr(p, "bezier_xyw", None) is None:
                p = p.model_copy(update={"bezier_xyw": _DEFAULT_BEZIER_XYW})
                used.append(p.position if isinstance(p.position, (str, int, float)) else str(p.position))
            filled.append(p)
        points = filled
    info = ({"bezier_xyw": list(_DEFAULT_BEZIER_XYW), "where": used,
             "meaning": "a gentle ease: most of the change early in the segment, then levelling off (x=0.5, y=0.5 "
                        "would be a straight line; a larger w bends it more)"} if used else None)
    return points, curve_shape, bezier_xyw, info


def _merge_duplicate_parameter_writes(parameters) -> tuple[list[PluginParamWrite], list[dict]]:
    """One write per parameter_id, in first-seen order; a repeated id takes its last value (blind r33)."""
    last: dict[int, float] = {}
    given: dict[int, list[float]] = {}
    for p in parameters:
        last[p.parameter_id] = p.normalized
        given.setdefault(p.parameter_id, []).append(p.normalized)
    writes = [PluginParamWrite(parameter_id=pid, normalized=value) for pid, value in last.items()]
    merged = [{"parameter_id": pid, "values_given": values, "used": last[pid]}
              for pid, values in given.items() if len(values) > 1]
    return writes, merged


def _measured(row: dict) -> bool:
    return row.get("availability") == "live" or row.get("measurement") == "meter_cache_steady"


def compact_meters(out: dict) -> dict:
    """Deploy 29 (blind g2: a full meter read overflowed a play-measure-stop script): the few numbers a mix check needs."""
    def r1(v):
        return round(float(v), 1) if isinstance(v, (int, float)) else None
    ch = out.get("channel_meters") if "channel_meters" in out else (out if isinstance(out.get("channels"), list) else None)
    ml = out.get("master_loudness") if "master_loudness" in out else (out if "momentary_lufs" in out else None)
    res: dict[str, Any] = {"compact": True}
    unavailable: dict[str, Any] = {}
    if isinstance(ch, dict):
        rows = [r for r in ch.get("channels") or [] if isinstance(r, dict)]
        # Pass 4 (blind g6): a verdict only from a measurement - a row that is not live has no peak and no clip value.
        res["channels"] = [{"channel": r.get("name") or r.get("channel_name") or r.get("channel") or r.get("track_id"),
                            "level_db": r1(r.get("level_db")), "peak_db": r1(r.get("peak_db")),
                            "clip": bool(r.get("clip")) if _measured(r) else None,
                            **({"measurement": r["measurement"]} if r.get("measurement") else {}),
                            **({} if _measured(r) else
                               {"meter_unavailable": r.get("availability_reason") or r.get("availability") or "not live"})}
                           for r in rows]
        live = [r for r in res["channels"] if r["clip"] is not None]
        res["any_clip"] = any(r["clip"] for r in live) if live else None
        if rows and not live:
            reasons = sorted({str(r.get("meter_unavailable")) for r in res["channels"]})
            unavailable["channels"] = (f"no channel meter was live ({', '.join(reasons)}); peaks and clip were not "
                                       "measured")
    elif out.get("channel_meters_error"):
        unavailable["channels"] = out["channel_meters_error"]
    if isinstance(ml, dict):
        res["main"] = {"momentary_lufs": r1(ml.get("momentary_lufs")), "short_term_lufs": r1(ml.get("short_term_lufs")),
                       "integrated_lufs": r1(ml.get("integrated_lufs")), "true_peak_dbtp": r1(ml.get("true_peak_dbtp")),
                       "live": ml.get("availability") == "live", "playing": ml.get("transport_playing")}
        if ml.get("availability") != "live" or res["main"]["momentary_lufs"] is None:
            unavailable["main"] = (ml.get("availability_note") or ml.get("availability_reason")
                                   or ml.get("availability") or "no loudness value")
    elif out.get("master_loudness_error"):
        unavailable["main"] = out["master_loudness_error"]
    if unavailable:
        res["meter_unavailable"] = unavailable
    w = out.get("witness") or {}
    res["moving"] = w.get("live_movement_confirmed")
    for k in ("channel_meters_error", "master_loudness_error", "mix_diagnosis"):
        if out.get(k) is not None:
            res[k] = out[k]
    return res


NO_LIVE_METER = "no_live_meter_group_fx_or_input"
NO_LIVE_METER_HINT = ("Group, FX and input channels have no live meter on this Cubase build (native: unqualified_channel). "
                      "Measure one with mixer_meters_read(scope='range_loudness', channel=<its name>, play_from=..., "
                      "play_seconds=...): an offline render of that channel, exact LUFS and true peak.")


def name_meter_rows(out: dict, names: dict[str, str]) -> list[str]:
    """Blind d6: meter rows carried only native ids ('12137c386818-106'). Each row gets its MixConsole name (the id
    stays as channel_id); a group/FX row (native 'unqualified_channel') says so. Returns those rows' names."""
    unmetered: list[str] = []
    tables = [out.get("channels"), (out.get("channel_meters") or {}).get("channels") if isinstance(out.get("channel_meters"), dict) else None]
    for rows in tables:
        for r in rows or []:
            if not isinstance(r, dict):
                continue
            native = str(r.get("track_id") or r.get("channel") or "")
            if native in names:
                r["channel_id"] = r.get("channel_id") or native
                r["channel"] = names[native]
            if "unqualified_channel" in (r.get("meter_unavailable"), r.get("availability_reason")):
                if "meter_unavailable" in r:
                    r["meter_unavailable"] = NO_LIVE_METER
                unmetered.append(str(r.get("channel")))
    if unmetered:
        out["group_fx_meters"] = {"channels": sorted(set(unmetered)), "how": NO_LIVE_METER_HINT}
    return unmetered


def audition_meters_for_diagnosis(summary: dict) -> dict:
    """An audition summary in the shape diagnose_mix_meters reads (loudest peak per channel, last Main loudness)."""
    rows = [{"channel": r.get("channel"),
             "peak_db": r.get("window_peak_dbfs") if r.get("held_peak_stale") else r.get("peak_db"),
             "clip": r.get("clip"),
             "availability": "live" if r.get("live_snapshots") else "unavailable"} for r in summary.get("channels") or []]
    main = summary.get("main") if isinstance(summary.get("main"), dict) else None
    loud = None
    if main is not None:
        live = any(isinstance(main.get(k), (int, float)) for k in ("momentary_lufs", "short_term_lufs", "integrated_lufs"))
        loud = {"availability": "live" if live else "unavailable",
                "integrated_lufs": main.get("integrated_lufs"),
                "short_term_lufs": main.get("short_term_lufs") if isinstance(main.get("short_term_lufs"), (int, float))
                else main.get("max_momentary_lufs"),
                "true_peak_dbtp": main.get("max_true_peak_dbtp")}
    return {"channel_meters": {"channels": rows} if rows else None, "master_loudness": loud}


def audition_summary(snaps: list[dict]) -> dict:
    """Compact meter snapshots taken while playing -> the loudest peak per channel, per-window live peak (ignoring
    sticky pre-play held peaks), any clip, the last loudness, and whether anything moved between snapshots."""
    peaks: dict[str, dict] = {}
    win: dict[str, dict] = {}
    for snap in snaps:
        for row in snap.get("channels") or []:
            name = str(row.get("channel"))
            best = peaks.setdefault(name, {"channel": row.get("channel"), "peak_db": None, "clip": None, "live_snapshots": 0})
            w = win.setdefault(name, {"has_level": False, "max_level": None, "first_held": None, "max_held": None, "held_rose": False})
            if "level_db" in row:
                w["has_level"] = True
                if isinstance(row.get("level_db"), (int, float)) and (w["max_level"] is None or row["level_db"] > w["max_level"]):
                    w["max_level"] = row["level_db"]
            if isinstance(row.get("peak_db"), (int, float)):
                p_val = row["peak_db"]
                if w["first_held"] is None:
                    w["first_held"] = p_val
                elif p_val > w["first_held"] + 0.05:
                    w["held_rose"] = True
                if w["max_held"] is None or p_val > w["max_held"]:
                    w["max_held"] = p_val
                if best["peak_db"] is None or p_val > best["peak_db"]:
                    best["peak_db"] = p_val
            if row.get("clip") is not None:  # measured in this snapshot
                best["clip"] = bool(best["clip"]) or bool(row["clip"])
                best["live_snapshots"] += 1
            elif row.get("meter_unavailable"):
                best.setdefault("meter_unavailable", row["meter_unavailable"])
    any_stale = False
    for name, best in peaks.items():
        w = win[name]
        if w["has_level"]:
            max_lvl, max_held, rose = w["max_level"], w["max_held"], w["held_rose"]
            if rose and max_held is not None:
                w_peak = max(max_lvl, max_held) if max_lvl is not None else max_held
            else:
                w_peak = max_lvl
            w_active = bool(max_lvl is not None or rose)
            stale = bool(max_held is not None and not rose and (max_lvl is None or max_held > max_lvl + 0.5))
            best["window_peak_dbfs"] = w_peak
            best["window_active"] = w_active
            best["held_peak_stale"] = stale
            if stale:
                any_stale = True
    out: dict[str, Any] = {"compact": True, "snapshots": len(snaps)}
    if peaks:
        out["channels"] = list(peaks.values())
        measured = [r for r in peaks.values() if r["clip"] is not None]
        out["any_clip"] = any(r["clip"] for r in measured) if measured else None
        if any_stale:
            out["meter_window_note"] = (
                "Cubase holds channel peak_db across playbacks (held_peak_stale=true); use window_peak_dbfs "
                "(live VUMeterValue during this window) and window_active for per-pass comparisons."
            )
    mains = [s["main"] for s in snaps if isinstance(s.get("main"), dict)]
    if mains:
        out["main"] = {**mains[-1], "max_momentary_lufs": max((m["momentary_lufs"] for m in mains
                                                                if isinstance(m.get("momentary_lufs"), (int, float))), default=None),
                       "max_true_peak_dbtp": max((m["true_peak_dbtp"] for m in mains
                                                  if isinstance(m.get("true_peak_dbtp"), (int, float))), default=None)}
    signature = [json.dumps([s.get("channels"), (s.get("main") or {}).get("momentary_lufs")], default=str) for s in snaps]
    out["moving"] = len(set(signature)) > 1
    for snap in snaps:
        for k in ("channel_meters_error", "master_loudness_error"):
            if snap.get(k) is not None:
                out.setdefault(k, snap[k])
    unavailable: dict[str, Any] = {}
    if peaks and out.get("any_clip") is None:
        unavailable["channels"] = next((sn["meter_unavailable"]["channels"] for sn in snaps
                                        if (sn.get("meter_unavailable") or {}).get("channels")), "no live channel meter")
    if not any(isinstance(m.get("momentary_lufs"), (int, float)) for m in mains):
        unavailable["main"] = next((sn["meter_unavailable"]["main"] for sn in reversed(snaps)
                                    if (sn.get("meter_unavailable") or {}).get("main")), "no loudness value")
    if unavailable:
        out["meter_unavailable"] = unavailable
    return out


def _note_split_pieces(result: dict) -> dict:
    """A split gives both pieces new IDs; say so in the result and remember them (blind r33)."""
    source, left, right = (result.get(k) for k in ("source_event_id", "left_event_id", "right_event_id"))
    if result.get("status") == "applied" and source and (left or right) and source not in (left, right):
        _SPLIT_PIECES[source] = (left, right)
        result["source_event_id_retired"] = True
        # d58py (g14): every split (one cut or several) returns piece_ids, the pieces in time order.
        result["piece_ids"] = [p for p in (left, right) if p]
        result["piece_count"] = len(result["piece_ids"])
        result["ids_note"] = (f"{source} no longer exists: piece_ids are the pieces in time order (left_event_id "
                              f"{left} before the cut, right_event_id {right} from it).")
    return result


def _parameter_ref(value: Any) -> int | str:
    """A parameter_id as given: an int (or digit string) is an id, any other string is a parameter name."""
    if isinstance(value, str) and value.strip().isdigit():
        return int(value.strip())
    return value.strip() if isinstance(value, str) else value


def resolve_parameter_name(name: str, published: dict[int, dict]) -> tuple[int, str]:
    """(parameter_id, title) for a parameter NAME: exact title (case-insensitive), else '<unit_name> <title>' or
    the one title containing it. Blind r36c / d11: disambiguates duplicate titles using unit_name."""
    want = re.sub(r"\s+", " ", name).strip().casefold()
    rows = [(pid, str(row.get("title") or ""), str(row.get("unit_name") or "")) for pid, row in published.items()]
    exact = [(pid, t, u) for pid, t, u in rows if re.sub(r"\s+", " ", t).strip().casefold() == want]
    if not exact and want:
        norm_want = re.sub(r"[\s/>|:]+", " ", want).strip()
        exact = [
            (pid, t, u) for pid, t, u in rows
            if u and re.sub(r"[\s/>|:]+", " ", f"{u} {t}").strip().casefold() == norm_want
        ]
    hits = exact or [
        (pid, t, u) for pid, t, u in rows
        if want and (want in t.casefold() or (u and want in f"{u} {t}".casefold()))
    ]
    if not hits and want:   # d55 (g11): 'Frequency' names 'Freq', 'Attack' names 'Atk' (core/param_words)
        from .core.param_words import canonical
        cw = " ".join(canonical(want).split())
        hits = ([(pid, t, u) for pid, t, u in rows if " ".join(canonical(t).split()) == cw]
                or [(pid, t, u) for pid, t, u in rows if cw in " ".join(canonical(f"{u} {t}" if u else t).split())])
    if len(hits) == 1:
        return hits[0][0], hits[0][1]
    if len(hits) > 1:
        shown = ", ".join(
            f"{t!r}" + (f" [{u}]" if u else "") + f" (id {pid})"
            for pid, t, u in hits[:8]
        )
        raise ValueError(f"Nothing was written: parameter name {name!r} matches {len(hits)} parameters: {shown}"
                         f"{' ...' if len(hits) > 8 else ''}. Pass the numeric parameter_id (or '<unit_name> / <title>').")
    import difflib
    close = difflib.get_close_matches(want, {t.casefold(): t for _, t, _ in rows}, n=5, cutoff=0.5)
    titles = {t.casefold(): (pid, t) for pid, t, _ in rows}
    shown = ", ".join(f"{titles[c][1]!r} (id {titles[c][0]})" for c in close)
    raise ValueError(f"Nothing was written: this plugin has no parameter named {name!r}"
                     + (f"; closest: {shown}" if shown else "")
                     + ". plugin_parameters_read(plugin_id=..., query=...) lists names and ids.")


def _resolve_parameter_refs(parameters, published: dict[int, dict] | None) -> tuple[list, list[dict]]:
    """Replace names in parameter writes by ids; report every name that was resolved."""
    resolved: list[dict] = []
    out = []
    for p in parameters:
        ref = _parameter_ref(p.parameter_id)
        if isinstance(ref, str):
            if not published:
                raise ValueError("Nothing was written: Cubase did not list this plugin's parameters, so the name "
                                 f"{ref!r} cannot be matched; pass the numeric parameter_id from plugin_parameters_read.")
            pid, title = resolve_parameter_name(ref, published)
            resolved.append({"name": ref, "parameter_id": pid, "title": title})
            ref = pid
        out.append(p.model_copy(update={"parameter_id": ref}) if hasattr(p, "model_copy") else p)
    return out, resolved
# Blind r28: activation cycles re-issue mixer channel IDs. old channel id -> current one; plugin_id -> plugin name seen.
_CHANNEL_ID_REMAP: dict[str, str] = {}
# Blind r34: (pid, thread, channel token) -> (project root, channel name) for every mixer channel ID this server has
# seen. Cubase's channel tokens count up across the whole session, so a token names one channel ever issued.
_CHANNEL_NAMES: dict[tuple[str, str, str], tuple[str, str]] = {}
# Blind r34: project root token -> .cpr path, for projects this server created or opened.
_ROOT_PATHS: dict[str, str] = {}


def _path_key(value: str) -> str:
    return os.path.normcase(str(Path(value).expanduser().resolve()))


def _remember_root_path(out) -> None:
    if isinstance(out, dict) and isinstance(out.get("project_root_token"), str) and isinstance(out.get("path"), str):
        try:
            _ROOT_PATHS[out["project_root_token"]] = _path_key(out["path"])
        except (OSError, ValueError):
            pass


# Re-resolutions made during the current tool call (server._run reports them as channel_id_resolved).
_CHANNEL_RESOLUTIONS: list[dict] = []


from .core import instance_identity as _identity  # noqa: E402


def _remember_channel_names(channels) -> None:
    for ch in channels or []:
        parts = str(ch.get("id") or "").split(".")
        if len(parts) == 4 and isinstance(ch.get("name"), str) and ch["name"]:
            _CHANNEL_NAMES[(parts[0], parts[1], parts[3])] = (parts[2], ch["name"])
    _identity.note_channels(channels)


def _proven_remap(old_channel_id: str) -> str | None:
    """_CHANNEL_ID_REMAP[old] when a native track join proved it (core/instance_identity); an entry without that
    proof (a name-only mapping left by older code) is dropped, never followed. Every consumer of the table reads
    it through here."""
    new = _CHANNEL_ID_REMAP.get(old_channel_id) if isinstance(old_channel_id, str) else None
    if new is None:
        return None
    if _identity.proven_reissue(old_channel_id) == new:
        return new
    _CHANNEL_ID_REMAP.pop(old_channel_id, None)
    return None


def _note_track_join(channel_id: str | None, track_ref: str | None) -> None:
    """Remember a native track->channel join that was read anyway (no request; bookkeeping must never fail a tool)."""
    try:
        _identity.note_track_channel(channel_id, track_ref)
    except Exception:  # noqa: BLE001
        pass


def _track_channel_join(session, project, track_ref: str) -> str | None:
    """resolve_track_mixer_channel_id, remembering the join as the evidence a later channel-ID re-issue needs."""
    joined = resolve_track_mixer_channel_id(session, project, track_ref)
    _note_track_join(joined, track_ref)
    return joined


def _gone_channel_successor(project, old_channel_id: str, channels, session=None,
                            *, instance_candidate: bool = False) -> tuple[str | None, str, str | None]:
    """(current channel ID | None, reason code, remembered name) for a mixer channel ID that is no longer listed.

    A successor is named only when (a) this server observed the project being de-activated after the ID was issued
    and no ID of that age survived, AND (b) the project track the old ID was natively joined to is, asked now, joined
    to a listed channel that did not exist beside the old ID. (b) costs ONE read-only
    inspect_project_track_mixer_identity for this one ID, only on this path (the ID is already gone); success is
    kept in _CHANNEL_ID_REMAP so it is asked once. Same name, same role and an observed re-activation are NOT enough:
    a track deleted and re-created under the name, or renamed while a new track took the name, is never a successor.

    `instance_candidate` provides a same-name/same-role hint for diagnostics only (reason NAME_CANDIDATE).
    Old object selectors must never follow such a hint or save it as a channel translation."""
    parts = old_channel_id.split(".") if isinstance(old_channel_id, str) else []
    if len(parts) != 4 or (parts[0], parts[1], parts[2]) != (str(project.pid), str(project.thread), project.root):
        return None, "other_project_or_host", None
    known = _CHANNEL_NAMES.get((parts[0], parts[1], parts[3]))
    name = known[1] if known and known[0] == project.root else None
    listing = list(channels or [])
    ref, why = _identity.reissue_track(old_channel_id, listing)
    if ref is None:
        if why == _identity.NO_TRACK_EVIDENCE and instance_candidate:
            cand, cand_why = _identity.name_candidate(old_channel_id, name, listing)
            if cand is not None and cand.startswith(f"{project.id}."):
                return cand, cand_why, name
        return None, why, name
    if session is None:
        return None, why, name
    with _batch_scope.fresh_reads():
        joined = resolve_track_mixer_channel_id(session, project, ref)
    new_ch, why = _identity.confirm_reissue(old_channel_id, joined, listing)
    if new_ch is not None:
        _CHANNEL_ID_REMAP[old_channel_id] = new_ch
    return new_ch, why, name


def read_mixer_state(session, project, *, controls_only=False):
    state = (_read_mixer_state_raw(session, project, controls_only=True)
             if controls_only else _read_mixer_state_raw(session, project))
    try:
        _remember_channel_names(state.get("channels"))
    except Exception:  # noqa: BLE001 - bookkeeping only
        pass
    return state
_PLUGIN_NAMES: dict[str, str] = {}
# Build 59 (blind g16/g17): bounded plugin instance registry so insert reorders & same-project re-activations
# resolve unambiguously without silent cross-project or wrong-slot substitution.
_PLUGIN_REGISTRY: dict[str, dict[str, Any]] = {}
_PLUGIN_REGISTRY_MAX = 2048
# Deploy 33 (blind d2-b31): plugin_id handed out -> the id the same instance has now (found by its node identity after a
# channel-ID re-issue or a slot move). Consulted before every plugin_id use, so an id stays valid for the instance's life.
_PLUGIN_ID_ALIAS: dict[str, str] = {}
_PLUGIN_ID_RE = re.compile(r"(?P<ch>.+-\d+)\.(?P<kind>insert|instrument|strip)\.(?P<slot>\d+)\.(?P<node>[0-9a-f]+)\.(?P<ctrl>[0-9a-f]+)")
_CLASS_ID_RE = re.compile(r"^[0-9A-Fa-f]{32}$")


def _remember_plugin(
    plugin_id: str | None,
    *,
    name: str | None = None,
    class_id: str | None = None,
    track_name: str | None = None,
) -> None:
    if not isinstance(plugin_id, str) or not plugin_id:
        return
    if name:
        _PLUGIN_NAMES[plugin_id] = name
    m = _PLUGIN_ID_RE.fullmatch(plugin_id)
    if not m:
        return
    ch_id = m["ch"]
    parts = ch_id.split(".")
    proj_id = ".".join(parts[:3]) if len(parts) == 4 else ""
    t_name = track_name
    if not t_name and len(parts) == 4:
        kn = _CHANNEL_NAMES.get((parts[0], parts[1], parts[3]))
        if kn:
            t_name = kn[1]
    prev = _PLUGIN_REGISTRY.get(plugin_id) or {}
    new_class = class_id.upper() if isinstance(class_id, str) and class_id else None
    if new_class and prev.get("class_id") and prev["class_id"] != new_class:
        # The same id string (channel, slot, node AND controller) now names a plug-in of another class: Cubase reused
        # both addresses for a different plug-in. Nothing remembered under this id describes it.
        from .adapters.plugin_ops import forget_published
        from .core.param_display import forget_unit_names
        forget_published(plugin_id)
        forget_unit_names(plugin_id)
        _EDITED_PLUGINS.discard(plugin_id)
        if not name:
            _PLUGIN_NAMES.pop(plugin_id, None)
        prev = {"track_name": prev.get("track_name")}
    rec = {
        "project_id": proj_id,
        "ch_id": ch_id,
        "track_name": t_name or prev.get("track_name"),
        "section": m["kind"],
        "slot": int(m["slot"]),
        "node": m["node"],
        "controller": m["ctrl"],
        "name": name or prev.get("name") or _PLUGIN_NAMES.get(plugin_id),
        "class_id": (class_id.upper() if isinstance(class_id, str) and class_id else None) or prev.get("class_id"),
    }
    if plugin_id not in _PLUGIN_REGISTRY and len(_PLUGIN_REGISTRY) >= _PLUGIN_REGISTRY_MAX:
        _PLUGIN_REGISTRY.pop(next(iter(_PLUGIN_REGISTRY)))
    _PLUGIN_REGISTRY[plugin_id] = rec
    # Every caller passes an id Cubase reported just now. An older alias FROM this exact id (the instance once moved
    # away, and the addresses were reused here since) must not redirect the id that is live again.
    _PLUGIN_ID_ALIAS.pop(plugin_id, None)


_STEPPED_POINTS_TEXT = ("This is a stepped (switch/choice) parameter: its automation lane exists, but this Cubase bridge "
                        "reads and writes automation points only on continuous parameters "
                        "(continuous_native_parameter_range_not_observed_0_32767). Draw these points in Cubase, "
                        "or automate a continuous parameter. Nothing was written to the lane.")
_SAME_INSTANCE_REASON = ("same plug-in instance, found in another slot / under its channel's re-issued ID by its node "
                         "and controller tokens (and class)")
_RELOCATING: ContextVar[bool] = ContextVar("cubase_plugin_relocating", default=False)
_AUTO_EDIT_WRAPPED: ContextVar[bool] = ContextVar("cubase_auto_edit_wrapped", default=False)


def _alias_plugin_id(old: str, new: str) -> None:
    if old == new:
        _PLUGIN_ID_ALIAS.pop(old, None)
        return
    # Remove any outgoing alias from `new` (e.g. slot moved 0 -> 2 -> 0) and avoid self-aliases.
    _PLUGIN_ID_ALIAS.pop(new, None)
    for k, v in list(_PLUGIN_ID_ALIAS.items()):
        if v == old:  # keep chains short
            if k == new:
                _PLUGIN_ID_ALIAS.pop(k, None)
            else:
                _PLUGIN_ID_ALIAS[k] = new
    _PLUGIN_ID_ALIAS[old] = new


def _forget_plugin_entries(predicate: Callable[[str], bool], *, keep: str | None = None) -> None:
    """Drop stale aliases, registry rows, names, edited markers, published lists and unit names matching predicate."""
    from .adapters.plugin_ops import forget_published
    from .core.param_display import forget_unit_names

    for old, new in list(_PLUGIN_ID_ALIAS.items()):
        if (predicate(old) or predicate(new)) and new != keep:
            _PLUGIN_ID_ALIAS.pop(old, None)
    for pid in [k for k in _PLUGIN_REGISTRY if predicate(k) and k != keep]:
        _PLUGIN_REGISTRY.pop(pid, None)
    for pid in [k for k in _PLUGIN_NAMES if predicate(k) and k != keep]:
        _PLUGIN_NAMES.pop(pid, None)
    for pid in [k for k in _EDITED_PLUGINS if predicate(k) and k != keep]:
        _EDITED_PLUGINS.discard(pid)
    from .adapters import plugin_ops as _pops
    from .core import param_display as _pdisp
    for pid in [k for k in _pops._PUBLISHED_CACHE if predicate(k) and k != keep]:
        forget_published(pid)
    for pid in [k for k in _pdisp._UNIT_NAME_CACHE if predicate(k) and k != keep]:
        forget_unit_names(pid)


def _forget_slot_plugins(ch_id: str, kind: str, slot: int | None = None, *, keep: str | None = None) -> None:
    sec = "instrument" if kind in ("instrument", "Instrument", "Synth") else (
        "strip" if kind in ("strip", "Strips") else "insert")
    prefix = f"{ch_id}.{sec}." if slot is None else f"{ch_id}.{sec}.{int(slot)}."
    _forget_plugin_entries(lambda pid: pid.startswith(prefix), keep=keep)


def _forget_slot_parameter_caches(ch_id: str, kind: str, slot: int | None = None) -> None:
    """Clear only cached parameter listings and IUnitInfo names after a preset/program change on the same instance."""
    from .adapters.plugin_ops import forget_published
    from .core.param_display import forget_unit_names
    sec = "instrument" if kind in ("instrument", "Instrument", "Synth") else (
        "strip" if kind in ("strip", "Strips") else "insert")
    prefix = f"{ch_id}.{sec}." if slot is None else f"{ch_id}.{sec}.{int(slot)}."
    forget_published(prefix=prefix)
    forget_unit_names(prefix=prefix)


def _forget_channel_ids(ch_ids: set[str]) -> None:
    if not ch_ids:
        return
    prefixes = tuple(f"{cid}." for cid in ch_ids)
    _forget_plugin_entries(lambda pid: pid.startswith(prefixes))
    for old, new in list(_CHANNEL_ID_REMAP.items()):
        if old in ch_ids or new in ch_ids:
            _CHANNEL_ID_REMAP.pop(old, None)
    for cid in ch_ids:
        parts = cid.split(".")
        if len(parts) == 4:
            _CHANNEL_NAMES.pop((parts[0], parts[1], parts[3]), None)
    _identity.forget_channels(ch_ids)


def _forget_project_root(root: str | None) -> None:
    if not isinstance(root, str) or not root:
        return
    marker = f".{root}."
    _forget_plugin_entries(lambda pid: marker in pid)
    for old, new in list(_CHANNEL_ID_REMAP.items()):
        if marker in old or marker in new:
            _CHANNEL_ID_REMAP.pop(old, None)
    for key, val in list(_CHANNEL_NAMES.items()):
        if val[0] == root:
            _CHANNEL_NAMES.pop(key, None)
    for key in [k for k in _TRACK_CHANNEL_JOIN if k[0].endswith(f".{root}")]:
        _TRACK_CHANNEL_JOIN.pop(key, None)
    for key in [k for k in _CONFIGURED_BUSES if k[0].endswith(f".{root}")]:
        _CONFIGURED_BUSES.discard(key)
    for key in [k for k in _CUBASE_RENAMED_TRACKS if k[0].endswith(f".{root}")]:
        _CUBASE_RENAMED_TRACKS.pop(key, None)
    for key in [k for k in _FORMER_NAMES if k[0].endswith(f".{root}")]:
        _FORMER_NAMES.pop(key, None)
    _ROOT_PATHS.pop(root, None)
    _identity.forget_project(root, by_root=True)


def _reset_all_host_state() -> None:
    """Clear every process-wide host-bound registry, alias and cache (e.g. Cubase restart / reconnect)."""
    from .adapters.plugin_ops import forget_published
    from .core.param_display import forget_unit_names
    from .core import own_receipts as _own, automation as _auto

    _PLUGIN_ID_ALIAS.clear()
    _PLUGIN_REGISTRY.clear()
    _PLUGIN_NAMES.clear()
    _EDITED_PLUGINS.clear()
    _CHANNEL_ID_REMAP.clear()
    _CHANNEL_NAMES.clear()
    _TRACK_CHANNEL_JOIN.clear()
    _CONFIGURED_BUSES.clear()
    _CUBASE_RENAMED_TRACKS.clear()
    _FORMER_NAMES.clear()
    _ROOT_PATHS.clear()
    _UNDO_BLOCKED_BY_REMOVAL.clear()
    _REMOVAL_UNDO_TOP.clear()
    forget_published()
    forget_unit_names()
    _own.OWN.clear()
    _auto._PRE_RETAINED.clear()
    _identity.reset()


def _on_host_project_change(host_changed: bool, prior_project: Project | None, current_project: Project | None) -> None:
    if host_changed:
        _reset_all_host_state()
        return
    # The prior project stopped being the active one: the only event after which Cubase re-issues its mixer channel
    # IDs. Counted so a channel ID that later turns out to be gone can be told apart from a deleted channel.
    _identity.note_project_deactivated(getattr(prior_project, "id", None))
    # Same Cubase process, active project switched: drop volatile per-project caches while keeping
    # root-scoped registries/names (guarded strictly by root == project.root) for A -> B -> A reactivation.
    from .adapters.plugin_ops import forget_published
    from .core.param_display import forget_unit_names
    forget_published()
    forget_unit_names()
    _forget_track_joins()


from .core.host import register_project_observer as _register_project_observer  # noqa: E402
_register_project_observer(_on_host_project_change)
# (project id, track ref) -> mixer channel ID from a native inspect_project_track_mixer_identity join (project_overview).
_TRACK_CHANNEL_JOIN: dict[tuple[str, str], str] = {}
# (project id, bus track ref) -> True once read_bus_configuration confirmed a configured (non-empty) bus.
_CONFIGURED_BUSES: set[tuple[str, str]] = set()


def _forget_track_joins() -> None:
    """Track creation, deletion and undo can reuse a track ref: drop the cached joins (they are re-read natively)."""
    _TRACK_CHANNEL_JOIN.clear()
    _CONFIGURED_BUSES.clear()
# project_id -> what plugin_remove removed there: Edit|Undo/Redo is refused in that project (see undo_edit).
_UNDO_BLOCKED_BY_REMOVAL: dict[str, str] = {}
# Deploy 25: project_id -> (undo top when a scoped clear ran, what was removed). The clear is not a history step, so
# Edit|Undo right after it would revert the step BEFORE it (measured b4, corruption-free 3/3 incl. save+reopen) instead of
# bringing the plug-in back: that one undo is refused with the reason; once a later history step exists, undo is normal.
_REMOVAL_UNDO_TOP: dict[str, tuple[str | None, str]] = {}
_CLEAR_REFUSAL_HINTS = {
    "stop_transport_and_resolve_pending_changes_before_SetFx_clear":
        "Stop the transport (transport_control stop) and settle pending edits (cubase_status) first, then retry.",
    "verified_closed_plugin_editor_required_for_background_clear":
        "The plug-in's editor window is open in Cubase; close it, then retry.",
    "settle_scoped_plugin_load_receipt_before_clear": "A plug-in load is still being settled; retry in a moment.",
    "slot_does_not_hold_the_expected_plugin_class": "The slot changed since it was read; read plugins_read_slots and retry.",
}
_STRIP_EQ_CLASS_ID = "297BA567D83144E1AE921DEF07B41156"  # Cubase Channel Strip EQ module


def _not_insert_message(plugin: str) -> str:
    return (f"Nothing was written: Cubase does not accept {plugin!r} in an Insert slot - it is a Channel Strip module "
            "(edit it with channel_strip_edit) or not an insert effect. plugins_search(kind='effect') lists only "
            "insert effects; for an EQ insert use StudioEQ, for a compressor Compressor.")
_STRIP_EQ_UNSYNCED_WARNING = (
    "The EQ value is set (it reads back) but may NOT be audible: once audio has passed through this Channel Strip EQ, "
    "Cubase ignores further EQ edits until the module is re-activated. This Cubase build does not re-activate it on the "
    "write: switch the EQ module off and on, or switch to another project and back (project_switch), then export.")
_STRIP_EXPORT_FREEZE_NOTE = (
    "This channel was exported earlier in this Cubase session. Cubase renders the Channel Strip state its modules had at "
    "that first export, so this change reads back but may be missing from the next export. To render it: project_save, "
    "project_close, then project_switch(open_path=...) to reopen, and export again (measured to render the new value).")


def _lane_summary(points: list, key: str | None) -> dict:
    """Points count, time span and value range of an automation lane (channel lane rows or plugin points)."""
    times, values = [], []
    for row in points if isinstance(points, list) else []:
        if not isinstance(row, dict):
            continue
        t_ = row.get("project_seconds", row.get("context_scalar_time"))
        if type(t_) in (int, float):
            times.append(float(t_))
        if key is None:  # plugin parameter: normalized 0..1
            v = row.get("normalized")
        elif key == "volume" or key.endswith("_level"):
            g = row.get("linear_gain")
            v = (round(20 * math.log10(g), 2) if g > 0 else "-inf") if type(g) in (int, float) else None
        else:  # pan 0..1 (0.5 centre), mute 0/1
            v = row.get("native_float_value")
            v = round(v, 4) if type(v) in (int, float) else None
        if v is not None:
            values.append(v)
    out: dict[str, Any] = {"points": len(points) if isinstance(points, list) else None}
    if times:
        out["from_seconds"], out["to_seconds"] = round(min(times), 3), round(max(times), 3)
    nums = [v for v in values if type(v) in (int, float)]
    if nums:
        out["min"], out["max"] = min(nums), max(nums)
        if "-inf" in values:
            out["min"] = "-inf"
    out["unit"] = ("dB" if key is not None and (key == "volume" or key.endswith("_level")) else
                   "0=off 1=on" if key == "mute" else "normalized 0..1")
    return out


def _automation_priority_answer(conflicts: list[dict]) -> dict:
    """Uniform zero-write answer for a static write on a control driven by its automation curve (user decision, d25):
    Cubase gives the curve priority, so nothing is written; the model gets the lane facts and asks the user."""
    controls = []
    for c in conflicts:
        row = {"control": (f"{c['channel']} plugin parameter {c['parameter_id']}" + (f" ({c['title']})" if c.get("title") else "")
                           if "parameter_id" in c else f"{c['channel']} {c['parameter_key']}"),
               "automation_read": True, "value_at_cursor": c.get("value_at_cursor"),
               **(c.get("lane") or {"points": c.get("point_count")})}
        controls.append(row)
    return {"status": "refused", "written": False, "reason": "automation_curve_has_priority",
            "message": ("Nothing was written, by design: these controls follow their automation curve (Read is on), which "
                        "has priority in Cubase, so a static value would not hold. Ask the user where in the song and how "
                        "the curve should change, then use automation_edit (add_points / edit_point / delete_points, or "
                        "offset_points for the whole lane or a position..end range)."),
            "automated_controls": controls}


_DELETABLE_TRACK_FAMILIES = frozenset({"native_midi_track_event", "native_folder_track"})


def legacy_undeletable_tracks(tree: object, target_refs: list[str]) -> list[str]:
    """LEGACY bridges only (no `remove_tracks_any`, i.e. before deploy 16): describe targets the old
    `remove_project_tracks` path cannot delete -- anything that is not a top-level MIDI or Folder track.
    Current bridges delete every track kind through `_tracks_delete_any` and never call this.

    Targets whose kind the tree does not state are left to the native preview (not listed)."""
    if not isinstance(tree, list):
        return []
    nodes = {n.get("event_ref"): n for n in tree if isinstance(n, dict)}
    out = []
    for ref in target_refs:
        node = nodes.get(ref)
        family = node.get("native_class_family") if node else None
        if not isinstance(family, str):
            continue
        name = node.get("name") or ref
        if family not in _DELETABLE_TRACK_FAMILIES:
            kind = next((label for key, label in (("audio", "an audio track"), ("instrument", "an instrument track"),
                                                  ("sampler", "a sampler track"), ("group", "a group channel"),
                                                  ("fx", "an FX channel")) if key in family), "not a MIDI or Folder track")
            out.append(f"{name!r} is {kind}")
        elif node.get("parent_event_ref") in nodes:
            out.append(f"{name!r} is inside a folder (move it to the top level first, or delete the folder)")
    return out


def fades_clamped(length: float, current: dict, fade_in: float | None,
                  fade_out: float | None) -> tuple[float | None, float | None, dict | None]:
    """Deploy 33: fades that do not fit are shortened to fit (as Cubase does by hand) and reported, never refused.
    Only the sides the caller asked for are changed; two requested sides shrink in proportion."""
    if not length or length <= 0.0:
        return fade_in, fade_out, None
    want_in = float(current.get("fade_in_seconds") or 0.0) if fade_in is None else float(fade_in)
    want_out = float(current.get("fade_out_seconds") or 0.0) if fade_out is None else float(fade_out)
    if want_in + want_out <= length + 1e-6:
        return fade_in, fade_out, None
    if fade_in is not None and fade_out is not None:
        scale = length / (want_in + want_out)
        new_in, new_out = want_in * scale, want_out * scale
    elif fade_in is not None:
        new_in, new_out = max(0.0, length - want_out), want_out
    else:
        new_in, new_out = want_in, max(0.0, length - want_in)
    clamp = {"requested": {"fade_in_seconds": want_in, "fade_out_seconds": want_out},
             "applied": {"fade_in_seconds": round(new_in, 6), "fade_out_seconds": round(new_out, 6)},
             "event_length_seconds": round(length, 6),
             "note": (f"fade_in {want_in:g}s + fade_out {want_out:g}s is longer than the event ({length:g}s); the fades "
                      "were shortened to fit.")}
    return (round(new_in, 6) if fade_in is not None else None), (round(new_out, 6) if fade_out is not None else None), clamp


from .core.media import LocalMedia
from .core.sound_library import (STATE_APPLY_UNSUPPORTED, SoundLibrary, default_sound_roots, snapshot_dir, sound_id_for,
                                 sound_index_path, vstpreset_class)
from .core.repeat import MAX_PLACEMENTS, Follow, Repeat, TimeAxis, parse_length, placements, placements_seconds
from .adapters.sound_ops import capture_instrument_snapshot
from .core.midi_lane_edits import (
    ChannelPressurePoint,
    MidiLanePoint,
    PitchBendPoint,
    PolyPressurePoint,
    ProgramChangePoint,
    add_midi_lane_points,
)
from .core.midi_lanes import MidiLaneKind, read_midi_lanes
from .core.midi_values import read_event_payload
from .core import track_delete as tdel
from .adapters import removal_reads as _removal
from .core.mixer import MixerState, parse_mixer_state, raw_of as mixer_raw_of, read_mixer_state as _read_mixer_state_raw
from .core.mixer_sends import edit_mixer_send, mixer_send
from .core.mixer_write import (
    MixerEdit,
    MixerMuteEdit,
    MixerPanEdit,
    MixerSoloEdit,
    MixerVolumeEdit,
    edit_mixer,
)
from .core.music import MusicalPosition, Note, Position, ProjectPosition, ProjectSeconds, ProjectTick, ScoreGrid, Tick, resolve_tick
from .core.music_theory import PatternKind, VelocityContour, compose_progression, octave_notation
from .core.note_edits import NoteEdit, edit_note_values
from .core.part_create import create_midi_part
from .core import batch_scope as _batch_scope
from .core.plugins import _page_wire
from .core.plugins import (_channel_address, _parameter_address, _parameter_page, insert_plugin, read_insert_slots, read_plugin_parameters, search_plugin_catalog,
                           strip_plugin_id)
from .core.project_backup import preserve_project_backup
from .core.project_save import project_file_fingerprint, project_save_destination, save_project_copy
from .core.project_time import bars_beats_supported, map_bars_beats, map_project_ticks
from .core.routing import RouteKind, read_routing, set_routing_destination
from .core.sidechain import connect_sidechain, read_plugin_sidechain
from .core.track_create import TrackSpec, create_tracks, read_bus_configuration, _current_tracks as _formal_tracks
from .core.transport import _read as read_native_transport
from .core.ui_lane import UiLane, bgra_to_png, external_capture, external_census, image_is_uniform, utf16_hex
from .adapters import ui_ops, load_progress as _load_progress
from .musical_notation import (
    TempoMap,
    cc_name,
    compact_position,
    db_to_linear,
    duration_beats_to_ticks,
    format_tick_position,
    linear_to_db,
    midi_to_note_name,
    parse_musical_position,
    parse_pitch,
    parse_position,
    tick_literal,
    ticks_to_beats,
)


# ---------------------------------------------------------------------------
# Ergonomic Pydantic Input Schemas
# ---------------------------------------------------------------------------

PositionSpec = str | Position | ProjectTick
ProjectPositionSpec = str | Position | ProjectTick | ProjectSeconds
AutomationSeconds = Annotated[float, Field(strict=True, ge=0, allow_inf_nan=False)]
AutomationPositionSpec = ProjectPositionSpec | AutomationSeconds


def _automation_position(value) -> ProjectPosition:
    """Numeric automation positions reuse readback seconds. Bare strings keep the legacy musical grammar."""
    if type(value) in (int, float):
        return ProjectSeconds(project_seconds=value)
    return parse_position(value, allow_seconds=True)


def _automation_write_position(value) -> ProjectPosition:
    pos = _automation_position(value)
    # APX and PPX enforce this for explicit point times. Check before creating a lane or submitting a batch.
    if isinstance(pos, ProjectSeconds) and pos.project_seconds > 1_000_000:
        raise ValueError("Cubase's automation writer accepts project seconds from 0 through 1000000.")
    return pos


class AutomationRepeat(Repeat):
    until: AutomationPositionSpec | None = None


def _automation_tick(position: ProjectPosition, axis: TimeAxis) -> float:
    if isinstance(position, ProjectSeconds):
        if axis.tempo is None:
            raise ValueError("Cubase did not provide the tempo map needed to combine seconds and musical steps.")
        return axis.tempo.seconds_to_tick(position.project_seconds)
    return float(resolve_tick(position, axis.grid))


_NOTE_LENGTH_HELP = "Quarter count, '1/8', '1/8T', '1/8D', '240 ticks', '1 bar', '0.1.0.0' (one meter beat) or '0.5s'."


def _note_length(value: str | Tick):
    length = parse_length(value)
    if not math.isfinite(length.amount) or length.amount <= 0:
        raise ValueError("Note duration must be a positive finite length.")
    return length


def _note_duration_ticks(value: str | Tick, start: Tick, axis: TimeAxis) -> Tick:
    length = _note_length(value)
    if length.unit == "beat":
        return duration_beats_to_ticks(length.amount, axis.grid)
    ticks = length.amount if length.unit == "tick" else axis.shift(start, length) - start
    if not math.isfinite(ticks) or ticks <= 0:
        raise ValueError(f"Duration {value!r} must end after the note start.")
    return int(ticks) if ticks.is_integer() else ticks


def _note_tempo(session, project, native_grid, items) -> TempoMap | None:
    # Do not pay for a tempo query on the musical-time path.
    if any(item.duration is not None and _note_length(item.duration).unit == "s" for item in items):
        return read_grid_and_tempo(session, project, time_grid_frame=native_grid, scoped=True)[1]
    return None


class AgentNoteInput(BaseModel):
    """One note to add. Cubase C3 and scientific sci:C4 both denote MIDI 60."""

    model_config = ConfigDict(extra="forbid")

    pitch: int | str = Field(description="MIDI 0..127, Cubase C3=60 or scientific sci:C4=60.")
    start: PositionSpec = Field(description="Start position bar.beat.16th.tick ('3.2.3.0').")
    duration: str | Tick | None = Field(default=None, description=_NOTE_LENGTH_HELP)
    duration_beats: float | None = Field(default=None, gt=0, description="Duration in quarter-note beats (e.g. 1.0=quarter, 0.5=eighth, 4.0=4/4 bar).")
    duration_ticks: Tick | None = Field(default=None, gt=0, description="Duration in native ticks (alternative to duration_beats or end).")
    end: PositionSpec | None = Field(default=None, description="Exclusive musical end position (alternative to duration_beats/duration_ticks).")
    velocity: int | None = Field(default=None, ge=1, le=127, description="Note-on velocity 1..127. Omit to use default_velocity (100).")
    channel: int | None = Field(default=None, ge=1, le=16, description="MIDI channel 1..16. Omit to use default_channel (1).")

    @model_validator(mode="after")
    def _validate_length(self) -> AgentNoteInput:
        specified = sum(x is not None for x in (self.duration, self.duration_beats, self.duration_ticks, self.end))
        if specified == 0:
            raise ValueError("Specify duration, duration_beats, duration_ticks, or end for each note.")
        if (specified == 2 and self.end is None and self.duration is None
                and abs(float(self.duration_beats) * 480.0 - float(self.duration_ticks)) <= 1.0):
            # DeepSeek d3 validator review: the same length given twice (beats and 480-per-beat ticks) is fine.
            object.__setattr__(self, "duration_ticks", None)
            return self
        if specified > 1:
            raise ValueError("Specify only one of duration, duration_beats, duration_ticks, or end (beats and ticks may both be "
                             "given when they agree, 480 ticks per beat).")
        if self.duration is not None:
            _note_length(self.duration)
        return self


class AgentNoteEditInput(BaseModel):
    """Edit an existing note's pitch, velocity, timing, duration, and/or mute state."""

    model_config = ConfigDict(extra="forbid")

    id: str = Field(description="Existing note ID from midi_read_notes.")
    pitch: int | str | None = Field(default=None, description="MIDI 0..127, Cubase C3=60 or scientific sci:C4=60.")
    velocity: int | None = Field(default=None, ge=1, le=127, description="New note-on velocity 1..127.")
    start: PositionSpec | None = Field(default=None, description="New start musical position.")
    duration: str | Tick | None = Field(default=None, description=_NOTE_LENGTH_HELP)
    duration_beats: float | None = Field(default=None, gt=0, description="New duration in quarter-note beats.")
    duration_ticks: Tick | None = Field(default=None, gt=0, description="New duration in native ticks.")
    end: PositionSpec | None = Field(default=None, description="New exclusive musical end position.")
    muted: bool | None = Field(default=None, description="Set note mute state (true=muted, false=unmuted).")
    expected_pitch: int | None = Field(default=None, ge=0, le=127, description="Refuse the edit unless the current pitch equals this.")
    expected_velocity: int | None = Field(default=None, ge=0, le=127, description="Refuse the edit unless the current velocity equals this.")

    @model_validator(mode="after")
    def _validate_change(self) -> AgentNoteEditInput:
        dur_specs = sum(x is not None for x in (self.duration, self.duration_beats, self.duration_ticks, self.end))
        if dur_specs > 1:
            raise ValueError("Specify at most one of duration, duration_beats, duration_ticks, or end.")
        if self.duration is not None:
            _note_length(self.duration)
        if not dur_specs and all(x is None for x in (self.pitch, self.velocity, self.start, self.muted)):
            raise ValueError("Specify at least one field to change (pitch, velocity, start, duration/end, or muted).")
        return self


class AgentControlInput(BaseModel):
    """One MIDI Control Change point to insert."""

    model_config = ConfigDict(extra="forbid")

    controller: int = Field(ge=0, le=127, description="MIDI CC number (e.g. 1=Mod, 11=Expression, 64=Sustain, 74=Cutoff).")
    value: int = Field(ge=0, le=127, description="7-bit CC value 0..127.")
    position: PositionSpec = Field(description="Musical position bar.beat.16th.tick ('3.2.3.0').")
    channel: int | None = Field(default=None, ge=1, le=16, description="MIDI channel 1..16. Omit to use default_channel (1).")


class AgentControlEditInput(BaseModel):
    """Edit an existing MIDI CC point's value, position, and/or curve shape."""

    model_config = ConfigDict(extra="forbid")

    id: str = Field(description="Existing CC point ID from midi_read_controls.")
    value: int | None = Field(default=None, ge=0, le=127, description="New 7-bit CC value 0..127.")
    position: PositionSpec | None = Field(default=None, description="New musical position to move this CC point to.")
    curve: CurveKind | None = Field(default=None, description="New curve shape: 'linear', 'hold', or 'bezier'.")
    bezier_xyw: tuple[float, float, float] | None = Field(default=None, description="Required (x, y, w) when curve='bezier'.")
    expected_value: int | None = Field(default=None, ge=0, le=127, description="Refuse the edit unless the current value equals this.")
    expected_project_tick: Tick | None = Field(default=None, description="Refuse the edit unless the current project_tick equals this.")

    @model_validator(mode="after")
    def _validate(self) -> AgentControlEditInput:
        if self.value is None and self.position is None and self.curve is None:
            raise ValueError("Specify at least one of value, position, or curve.")
        if self.curve == "bezier" and self.bezier_xyw is None:
            raise ValueError("curve='bezier' requires bezier_xyw=[x, y, w].")
        if self.curve != "bezier" and self.bezier_xyw is not None:
            raise ValueError("bezier_xyw is only valid when curve='bezier'.")
        return self


class AgentLaneAddInput(BaseModel):
    """One non-CC MIDI lane point to add (Pitch Bend, Program Change, Pressure)."""

    model_config = ConfigDict(extra="forbid")

    kind: Literal["pitch_bend", "program_change", "channel_pressure", "poly_pressure"]
    position: PositionSpec = Field(description="Musical position bar.beat.16th.tick ('3.2.3.0').")
    channel: int | None = Field(default=None, ge=1, le=16, description="MIDI channel 1..16 (defaults to default_channel=1).")
    value: int | None = Field(default=None, ge=0, le=16383, description="For pitch_bend: unsigned 14-bit 0..16383 (center 8192).")
    signed_value: int | None = Field(default=None, ge=-8192, le=8191, description="Alternative for pitch_bend: signed -8192..8191 (center 0).")
    program_number: int | None = Field(default=None, ge=0, le=127, description="For program_change: 0..127.")
    pressure: int | None = Field(default=None, ge=0, le=127, description="For channel_pressure or poly_pressure: 0..127.")
    note_number: int | str | None = Field(default=None, description="For poly_pressure: MIDI key 0..127 or note name ('C3').")


class AgentLaneEditInput(BaseModel):
    """Edit an existing non-CC MIDI lane event (value, position, channel, poly key, or curve)."""

    model_config = ConfigDict(extra="forbid")

    id: str = Field(description="Existing lane event ID from midi_read_lanes.")
    value: int | None = Field(default=None, ge=0, le=16383, description="New value (0..16383 pitch_bend, 0..127 program/pressure).")
    signed_pitch_bend: int | None = Field(default=None, ge=-8192, le=8191, description="Alternative signed value for pitch_bend (-8192..8191).")
    sysex_hex: str | None = Field(default=None, description="For sysex: full hex message starting with f0 and ending with f7.")
    position: PositionSpec | None = Field(default=None, description="New musical position.")
    channel: int | None = Field(default=None, ge=1, le=16, description="New MIDI channel 1..16 (not applicable to sysex).")
    note_number: int | str | None = Field(default=None, description="For poly_pressure: new MIDI key 0..127 or note name.")
    curve: CurveKind | None = Field(default=None, description="New curve shape ('linear', 'hold', 'bezier') for PB/pressure.")
    bezier_xyw: tuple[float, float, float] | None = Field(default=None, description="Required (x, y, w) when curve='bezier'.")


class AgentMixerEditInput(BaseModel):
    model_config = ConfigDict(extra="forbid")

    channel: str = Field(description="Channel ID, audio/instrument track ID or unique name (e.g. Stereo Out).")
    volume_db: float | None = Field(default=None, description="Fader -60..+6 dB.")
    pan: float | None = Field(default=None, ge=0.0, le=1.0, description="0 left, 0.5 center, 1 right.")
    mute: bool | None = Field(default=None)
    solo: bool | None = Field(default=None)
    solo_linked_effects: Literal["mute", "mute_and_solo"] = Field(
        default="mute_and_solo",
        description="Allowed native Solo links.",
    )
    record_enable: bool | None = Field(default=None)
    monitor: bool | None = Field(default=None)
    automation_read: bool | None = Field(default=None)
    automation_write: bool | None = Field(default=None, description="Enabling W also enables R.")
    phase_invert: bool | None = Field(default=None)
    pre_gain: float | None = Field(default=None, ge=0.0, le=1.0)
    pre_low_cut: float | str | None = Field(default=None, description="0..1 or 20..20000 Hz.")
    pre_high_cut: float | str | None = Field(default=None, description="0..1 or 20..20000 Hz.")
    pre_low_cut_on: bool | None = Field(default=None)
    pre_high_cut_on: bool | None = Field(default=None)

    @model_validator(mode="before")
    @classmethod
    def _readback_pan(cls, values):
        if not isinstance(values, dict) or "pan_normalized" not in values:
            return values
        data = dict(values)
        value = data.pop("pan_normalized")
        if "pan" in data and data["pan"] != value:
            raise ValueError("pan and pan_normalized refer to the same 0..1 control. Supply one value.")
        data["pan"] = value
        return data

    @model_validator(mode="after")
    def _require_any(self) -> AgentMixerEditInput:
        if all(
            x is None
            for x in (
                self.volume_db,
                self.pan,
                self.mute,
                self.solo,
                self.record_enable,
                self.monitor,
                self.automation_read,
                self.automation_write,
                self.phase_invert,
                self.pre_gain,
                self.pre_low_cut,
                self.pre_high_cut,
                self.pre_low_cut_on,
                self.pre_high_cut_on,
            )
        ):
            raise ValueError("Specify at least one mixer control to change.")
        from .adapters.mixer_cas_ops import parse_pre_filter_value
        if self.pre_low_cut is not None:
            parse_pre_filter_value(self.pre_low_cut, "preLowCut")
        if self.pre_high_cut is not None:
            parse_pre_filter_value(self.pre_high_cut, "preHighCut")
        return self


class AgentPluginParamInput(BaseModel):
    """One VST3 insert parameter change."""

    # DeepSeek d3: harmless extra keys are ignored (not refused).
    model_config = ConfigDict(extra="ignore")

    parameter_id: Annotated[int, Field(ge=0, le=0xFFFF_FFFF)] | str | None = Field(
        default=None, description="id or exact title.")
    normalized: float | None = Field(default=None, ge=0.0, le=1.0, description="0.0..1.0")
    display: str | int | float | None = Field(
        default=None, description="As shown ('1.4 s', '1/8T', option); bare number: its unit; '+3 dB', 'x2'.")
    delta: str | None = None
    steps: int | None = None
    factor: float | None = None
    to: Literal["min", "max", "default"] | None = None
    match: Literal["exact", "nearest"] | None = None
    max_error: str | None = None

    @model_validator(mode="before")
    @classmethod
    def _title_alias(cls, data):
        if isinstance(data, dict) and data.get("parameter_id") is None:
            label = data.get("title") or data.get("name") or data.get("parameter")
            if label is not None:
                data = {**data, "parameter_id": label}
        if (isinstance(data, dict) and isinstance(data.get("value"), str) and data.get("display") is None
                and data.get("normalized") is None):
            data = {**data, "display": data["value"]}  # DeepSeek d5: {'title': 'Filter Cutoff', 'value': '900 Hz'}
        return data

    @model_validator(mode="after")
    def _one_value(self):
        if self.parameter_id is None:
            raise ValueError("Give parameter_id (or the parameter's title/name) for each parameter.")
        if isinstance(self.display, (int, float)) and not isinstance(self.display, bool):
            object.__setattr__(self, "display", f"{self.display:g}" if isinstance(self.display, float) else str(self.display))
        if isinstance(self.display, str) and not 1 <= len(self.display.strip()) <= 63:
            raise ValueError("display must be 1..63 characters.")
        if self.normalized is None and self.display is None and self.delta is None and self.steps is None                 and self.factor is None and self.to is None:
            raise ValueError("Give normalized (0..1), display (the plug-in's text), delta, steps, factor or to for each "
                             "parameter.")
        return self


class AgentAutomationPointInput(BaseModel):
    model_config = ConfigDict(extra="forbid")

    position: AutomationPositionSpec | None = None
    project_seconds: AutomationSeconds | None = Field(default=None, exclude=True)
    project_tick: Tick | None = Field(default=None, exclude=True)

    @model_validator(mode="before")
    @classmethod
    def _absolute_time(cls, values):
        if not isinstance(values, dict):
            return values
        fields = [k for k in ("position", "project_seconds", "project_tick") if values.get(k) is not None]
        if len(fields) > 1:
            raise ValueError("Give a point's time once via position, project_seconds or project_tick.")
        if fields and fields[0] != "position":
            values = dict(values)
            values["position"] = {fields[0]: values.pop(fields[0])}
        return values

    offset: float | str | None = Field(default=None, description="From repeat/follow starts in beats, ticks or s.")
    normalized: float | None = Field(default=None, ge=0.0, le=1.0)
    option: str | None = Field(default=None, description="Option or shown value ('1.4 s').")
    db: float | Literal["negative_infinity"] | None = Field(default=None)
    linear_gain: float | None = Field(default=None, ge=0.0)
    curve_shape: ChannelAutoCurveShape | None = Field(
        default=None, description="Outgoing shape."
    )
    bezier_xyw: tuple[float, float, float] | None = Field(default=None, description="Bezier x,y 0..1, w 0.05..20.")


class AgentStripParamInput(BaseModel):
    """One Channel Strip parameter change."""

    model_config = ConfigDict(extra="forbid")

    parameter_id: int = Field(ge=0, description="Parameter ID from channel_strip_read(include_parameters=true).")
    value: float = Field(description="Target value (0.0..1.0 when mode='normalized', or native plain value when mode='plain').")
    mode: Literal["normalized", "plain"] = Field(default="normalized", description="Whether value is normalized (0..1) or plain native unit.")


class AgentNoteExpressionPointInput(BaseModel):
    """One Note Expression point to create."""

    model_config = ConfigDict(extra="forbid")

    parameter_id: int | None = Field(default=None, ge=0, description="VST3 Note Expression parameter ID (e.g. 0=Volume, 1=Pan, 2=Tuning, or SDK type_id from note_expression_read). Required for initialize.")
    position: PositionSpec = Field(description="Musical position bar.beat.16th.tick ('3.2.3.0').")
    normalized: float = Field(ge=0.0, le=1.0, description="Normalized expression value 0.0..1.0.")


class AgentNoteExpressionEditInput(BaseModel):
    """One edit to an existing Note Expression point."""

    model_config = ConfigDict(extra="forbid")

    note_id: str = Field(description="Parent MIDI note ID.")
    point_id: str = Field(description="Note Expression point event_id from note_expression_read.")
    parameter_id: int = Field(ge=0, description="Note Expression parameter_id.")
    normalized: float | None = Field(default=None, ge=0.0, le=1.0, description="New normalized value 0.0..1.0.")
    position: PositionSpec | None = Field(default=None, description="Optional new musical position.")

    @model_validator(mode="after")
    def _require_change(self) -> AgentNoteExpressionEditInput:
        if self.normalized is None and self.position is None:
            raise ValueError("Specify normalized and/or position to edit a Note Expression point.")
        return self


# ---------------------------------------------------------------------------
# Default Mailbox Discovery
# ---------------------------------------------------------------------------

def discover_default_mailbox() -> Path | None:
    """Use the explicit environment setting or the per-user native bridge default."""
    env = os.environ.get("CUBASE_BRIDGE_ROOT")
    if env:
        return Path(env)
    local = system_folder("LOCALAPPDATA")
    return local / "Cubase MCP" / "cubase-internals"


def snap_seconds_to_native_tick(seconds: float, tempo, map_tick: Callable[[int], float]) -> tuple[float, dict]:
    """Snap raw project seconds to the nearest native tick and return Cubase's own seconds for that tick.

    Native marker create/edit re-reads the staged start and requires it to match the request within
    1e-9; the host derives a musical-timebase event's seconds from its tick, so only host-mapped values
    (as produced for musical positions) verify.
    """
    tick = round(tempo.seconds_to_tick(seconds))
    applied = map_tick(tick)
    return applied, {"requested_seconds": seconds, "native_tick": tick, "applied_seconds": applied}


# Tracks Cubase renamed to the loaded instrument's name and that could not be renamed back:
# (project_id, old name casefolded) -> (track_id, current name). Used only to explain lookups.
_CUBASE_RENAMED_TRACKS: dict[tuple[str, str], tuple[str, str]] = {}
_MIXER_CHANNEL_ID = re.compile(r"^(?:[1-9][0-9]*\.){2}[0-9a-f]+\.[0-9a-f]+-[0-9]+$")


def _wav_signal_summary(path: Path, max_bytes: int | None = None) -> dict | None:
    """Check actual digital zero across all frames; timbre analysis samples a smaller window."""
    from .core.wav_timbre import analyze_wav_timbre, parse_wav_header

    hdr = parse_wav_header(path)
    if not hdr:
        return None
    floating, width = hdr["code"] == 3, hdr["bits_per_sample"] // 8
    remaining = hdr["data_bytes"]
    silent = True
    try:
        if max_bytes is not None and path.stat().st_size > max_bytes:
            return None
        with path.open("rb") as f:
            f.seek(hdr["data_offset"] - 4)
            if int.from_bytes(f.read(4), "little") != remaining:
                return None  # truncated or incomplete frames
            while remaining:
                n = min(remaining, 1024 * 1024)
                block = f.read(n)
                if len(block) != n:
                    return None
                remaining -= n
                if block.count(128 if width == 1 else 0) == n:
                    continue
                # IEEE negative zero is zero too. Do not threshold tiny nonzero samples.
                if floating and not (block[width-1::width].strip(b"\x00\x80") or
                                     any(block[i::width].strip(b"\0") for i in range(width - 1))):
                    continue
                silent = False
                break
    except OSError:
        return None
    if floating or width == 1:
        basis = "all samples zero" if silent else "non-zero samples present"
    else:
        basis = "all PCM sample bytes zero" if silent else "non-zero PCM samples present"
    out: dict[str, Any] = {
        "frames": hdr["frames"],
        "silent": silent,
        "basis": basis,
    }
    if silent:
        out["peak"] = 0.0
    elif (timbre := analyze_wav_timbre(path)) is not None:
        out["timbre"] = timbre
        if timbre.get("silent"):
            out["timbre_note"] = "No measurable signal in the sampled analysis. Full-file check found nonzero samples."
    return out


_SEARCH_CURSOR = re.compile(r"snd:(\d{1,4}):([0-9a-f]{8})")


def _search_start(offset: int | None, cursor: str | None, search_key: str) -> tuple[int, str | None]:
    """(first row, note) for media_search paging. Blind r36c: the model passed offset=0, cursor '0' and 'next'.
    offset wins; a cursor of this search continues it; a bare number is an offset; anything else restarts (noted)."""
    if offset is not None:
        return max(0, min(int(offset), 380)), None
    if cursor is None or not str(cursor).strip():
        return 0, None
    text = str(cursor).strip()
    m = _SEARCH_CURSOR.fullmatch(text)
    if m and m.group(2) == search_key:
        return min(int(m.group(1)), 380), None
    if text.isdigit():
        return min(int(text), 380), None
    why = "it belongs to a different query or filters" if m else "it is not a cursor this search returned"
    return 0, f"cursor {text!r} ignored ({why}); showing the first page. Use next_cursor or offset to page."


# DeepSeek d4: native track-rename refusals that mean "the snapshot/slot did not qualify" (nothing written).
_RENAME_SNAPSHOT_REFUSALS = frozenset({
    "fresh_formal_track_and_name_snapshot_required", "target_rename_slot_or_formal_parent_context_unqualified",
    "finish_pending_receipts_before_track_rename", "previous_native_history_entry_unavailable",
})
# Deploy 28 (blind r36c): names a track had before track_rename: (project_id, old name casefolded) -> (track_id, new name).
_FORMER_NAMES: dict[tuple[str, str], tuple[str, str]] = {}


def _rename_by_ref(session, project, ref, name, new_name, checkpoint) -> dict:
    """rename_track_by_ref; a refusal raised before any change (PreWriteRefusal) comes back as the same result shape."""
    try:
        return dict(rename_track_by_ref(session, project, ref, name, new_name, checkpoint))
    except PreWriteRefusal as exc:
        if exc.code not in _RENAME_SNAPSHOT_REFUSALS:
            raise
        return {"track_identity": f"{project.id}.{ref}", "before_name": name, "after_name": new_name,
                "status": "incomplete", "request_id": str(exc.request_id) if exc.request_id is not None else None,
                "result_unknown": False, "error": exc.code}
# Old names resolved during the current tool call (server._run reports them as name_resolved).
_NAME_RESOLUTIONS: list[dict] = []


def _former_track(project_id: str, target: str) -> tuple[str, str] | None:
    """(track_id, current name) of the track that was called `target` before a rename, if known."""
    key = (project_id, (target or "").strip().casefold())
    return _FORMER_NAMES.get(key) or _CUBASE_RENAMED_TRACKS.get(key)


def _note_former_name(target: str, track_id: str, name: str) -> None:
    entry = {"requested": target, "used": name, "track_id": track_id,
             "reason": f"{target!r} is this track's former name (renamed to {name!r})."}
    if entry not in _NAME_RESOLUTIONS:
        _NAME_RESOLUTIONS.append(entry)


def _renamed_track_hint(project_id: str, target: str) -> str:
    hit = _CUBASE_RENAMED_TRACKS.get((project_id, target.casefold()))
    if not hit:
        return ""
    return (f" Note: Cubase renamed the track {target!r} to {hit[1]!r} when its instrument was loaded "
            f"(the track_id {hit[0]} is unchanged); use that ID or the new name.")


def _with_switch_id_notice(result: dict) -> dict:
    result = dict(result)
    result["ids_reissued_note"] = (
        "Cubase re-issues mixer channel IDs and plugin_ids when a project is switched or opened, and IDs read in "
        "another project never apply here. This project's track IDs stay valid; re-read mixer_read / "
        "plugins_read_slots (or use names) before using any channel or plugin ID."
    )
    return result


_TEMPLATE_MARKER = b"MediaTemplateCategory"


def cpr_is_project_template(path: str) -> bool:
    """A factory/user project TEMPLATE .cpr (RIFF/NUND with MediaTemplateCategory) makes Cubase ask for a project
    folder in a modal dialog on open. Saved projects (RIF2, or RIFF without the marker) are never flagged."""
    try:
        p = Path(path)
        if not p.is_file() or p.stat().st_size > 256 * 1024 * 1024:
            return False
        data = p.read_bytes()
    except OSError:
        return False
    return data[:4] == b"RIFF" and data[8:12] == b"NUND" and _TEMPLATE_MARKER in data


def _spec_kind(spec: Any) -> str | None:
    kind = spec.get("kind") if isinstance(spec, dict) else getattr(spec, "kind", None)
    return kind if isinstance(kind, str) else None


# ---------------------------------------------------------------------------
# Agent Facade
# ---------------------------------------------------------------------------


def _chord_readings(voicings: list | None) -> list[dict]:
    """Chords whose written spelling is not the canonical quality name (or carries an octave digit): how they were read."""
    out = []
    for v in voicings or []:
        sym, quality = str(v.get("chord") or ""), v.get("quality")
        m = re.match(r"([A-Ga-g](?:#|b)?)(.*)$", sym.split(":", 1)[0])
        if not m or quality is None:
            continue
        written = m.group(2).split("/", 1)[0].strip() if "6/9" not in m.group(2) else m.group(2).strip()
        if v.get("octave") is None and written == ("" if quality == "major" else quality):
            continue
        out.append({"chord": sym, "read_as": f"{m.group(1)} {quality}" + (f", octave {v['octave']}" if v.get("octave") is not None else ""),
                    "notes": v.get("notes") or [v.get("bass_root")]})
    return out


def _wav_import_why_not(path: str) -> str | None:
    """None when the headless WAV import will accept the file, else a plain reason (the import's own preflight)."""
    try:
        preflight_wav_source(path)
    except ValueError as exc:
        m = re.search(r"importable headlessly: (.+?)\. Cubase", str(exc))
        why = m.group(1).replace("format code 3 is not integer PCM", "32-bit float samples") if m else None
        return f"This WAV cannot be imported directly ({why}); only 16/24-bit PCM mono or stereo WAVs load." if why else str(exc)
    return None


class CubaseStudio:
    """High-level agent-ergonomic interface to Cubase 15.0.30."""

    def __init__(
        self,
        mailbox: NativeMailbox,
        media: LocalMedia | None = None,
        project_output_root: Path | None = None,
        project_backup_source: Path | None = None,
        cubase_exe: Path | None = None,
        sound_library: SoundLibrary | None = None,
        sound_roots: Sequence[Path] = (),
    ) -> None:
        self.mailbox = mailbox
        self.media = media if media is not None else LocalMedia(())
        self._sound_library = sound_library
        self._sound_roots = tuple(sound_roots)
        self.project_output_root = project_output_root
        self.project_backup_source = project_backup_source
        self.cubase_exe = cubase_exe
        self.core = Cubase(mailbox, self.media, project_output_root)
        self.wav_baselines = WavBaselineStore()
        # tracks_delete request_id -> what undo_edit(scope='track_removal') needs to prove a restoration.
        self._track_removals: dict[str, dict] = {}
        # Deploy 31: sources this Cubase session's DLL already refused to Duplicate/Split because of their fades.

    # ---- Status, Host Launch & Project Overview --------------------------

    def modal_window_up(self) -> str | None:
        """One cheap read: a sentence naming the modal window that blocks Cubase, or None."""
        if not (Path(self.mailbox.root) / "bridge-response.json").exists():
            return None  # no bridge has ever answered here: the write itself will say so
        with self.mailbox.session() as session:
            try:
                reply = session.call("inspect_plugin_windows")
            except BridgeError:
                return None  # the check is best effort; the write itself still reports what Cubase did
        modal = [w.get("title") or "untitled" for w in reply.get("windows") or [] if isinstance(w, dict) and w.get("likely_modal")]
        if modal:
            return f"a plug-in dialog is open in Cubase ({', '.join(map(str, modal[:3]))})."
        if (reply.get("disabled_visible_roots") or 0) > 0:
            return "a modal window is open in Cubase (its main window is disabled)."
        return None

    def batch_census(self) -> dict:
        """Deploy 29 Part D: the one state check at the end of a cubase_batch (and after a failure inside one).

        Returns only what needs attention: pending receipts, a window that blocks Cubase (a modal: Cubase's own
        or a plug-in's), or no stable active project. {} when all is well, so routine state stays out of results."""
        out: dict[str, Any] = {}
        with self.mailbox.session() as session:
            # g7: gate + window census in ONE exchange (read_batch) when the bridge has it.
            gate = windows = None
            try:
                _reply, items = _txn.read_items(session, ["inspect_native_project_activation_gate", "inspect_plugin_windows"])
                if items is not None and all(isinstance(i, dict) for i in items):
                    gate, windows = items
            except BridgeError:
                gate = windows = None
            if gate is None:
                gate = session.call("inspect_native_project_activation_gate")
            pending = gate.get("pending_receipt_count")
            if isinstance(pending, int) and pending > 0:
                out["pending_receipts"] = pending
                out["pending_receipt_kinds"] = sorted({str(p.get("kind") or p.get("owner") or "receipt")
                                                       for p in gate.get("pending_receipts") or [] if isinstance(p, dict)})[:6]
            if gate.get("ok") is not True:
                out["active_project"] = "Cubase did not report one stable active project."
            if windows is None:
                try:
                    windows = session.call("inspect_plugin_windows")
                except BridgeError:
                    windows = {}
            blocking = [w for w in windows.get("windows") or [] if isinstance(w, dict) and w.get("likely_modal")]
            if blocking or (windows.get("disabled_visible_roots") or 0) > 0:
                out["blocking_window"] = ([w.get("title") for w in blocking[:3]]
                                          or "a modal window is up (Cubase's main window is disabled)")
        if out:
            out["note"] = "Cubase needs attention before more edits: answer the dialog / settle the receipt first."
        return out

    def plan_edits(self, calls: list[tuple[str, dict]], *, label: str = "MCP edits",
                   checkpoint: Callable[[], None] | None = None) -> dict:
        """d40: many audio_event_edit / markers_edit(create) calls as one set: one context read, one state read, the
        writes in as few transactions as the bridge allows, one independent read-back. Raises PlanFallback (nothing
        written) when the set cannot be planned; the caller then runs the calls one by one."""
        from .adapters.audio_plan import AudioPlan, PlanFallback
        with self.mailbox.session() as session:
            project = active_project(session)
            try:
                plan = AudioPlan(self, session, project, calls, on_error="rollback", label=label, checkpoint=checkpoint)
                results = plan.run()
            except PlanFallback as exc:
                return {"fallback": str(exc)}
            return {"results": results, "plan": plan.summary}

    def fold_scope_history(self, scope: Any) -> dict | None:
        """Build 42: at the end of a tool call or cubase_batch, fold the scope's own committed transaction entries into
        ONE History entry (one Undo for the whole call/batch). Sent alone; refused by the bridge while a receipt is
        pending or when the top entries are not all listed (nothing changes then). Never fails the call."""
        plan = _txn.fold_plan(scope)
        if plan is None or "skipped" in plan:
            return plan
        try:
            with self.mailbox.session() as session:
                reply = session.call(_txn.fold_wire(plan["entries"], scope.label), writes=True, defer=False)
        except Exception as exc:  # noqa: BLE001 - the edits stand; only the grouping is reported
            return {"ok": False, "entries": len(plan["entries"]), "error": str(exc)}
        extra = {"after": plan["after"]} if plan.get("after") else {}
        return {"entries": len(plan["entries"]), **extra, **_txn.fold_result(scope, reply)}

    @_pressure.observed
    def status(self, *, probe_timeout: float | None = None) -> dict:
        """Check bridge connectivity, Cubase PID, build ID, advertised capabilities, open projects, and actionable diagnostics."""
        mailbox_path = Path(self.mailbox.root)
        try:
            with self.mailbox.session() as session:
                if probe_timeout is not None and hasattr(session, "timeout"):
                    session.timeout = float(probe_timeout)
                raw_status, gate = status_and_gate(session)  # g7: one read_batch exchange on build 44+
                raw = read_bridge_status(session, raw_status)
                ops = set(raw.get("diagnostic_operations") or [])
                capabilities = {
                    "project_document_path": "inspect_native_project_path" in ops,
                    "midi_event_channels": "edit_exclusive_midi_event_channels" in ops,
                    "midi_edit_delete": "delete_existing_part_events" in ops and "edit_midi_notes_batch_native_planned" in ops,
                    "midi_cc_and_lanes": "insert_midi_family_into_existing_part" in ops and "edit_midi_family_values_batch" in ops,
                    "note_expression": "inspect_native_note_expression_census" in ops and "edit_native_note_expression_values" in ops,
                    "part_geometry_and_delete": "edit_midi_part_geometry" in ops and "delete_midi_parts" in ops,
                    "part_split_and_batch_move": "split_midi_part" in ops and "move_midi_parts_by_delta" in ops,
                    "midi_split_crossing_policy": {"split_midi_part", "reconcile_midi_part_split"} <= ops,
                    "midi_part_signed_slip": {"slip_midi_parts_by_delta", "retain_midi_part_slip_delta", "undo_midi_part_slip_delta"} <= ops,
                    "midi_part_background_glue": {"glue_midi_parts", "retain_midi_parts_glue", "undo_midi_parts_glue"} <= ops,
                    "smf_headless_io": {"export_midi_file_headless", "import_midi_file_headless", "retain_midi_file_import"} <= ops,
                    "track_create_and_rename": "create_tracks" in ops and "rename_root_track" in ops,
                    "nested_track_rename": {"rename_track_by_ref", "retain_track_rename_by_ref", "undo_track_rename_by_ref"} <= ops,
                    "track_color_edit": {"inspect_track_creation_palette", "set_project_track_color", "retain_track_color_edit"} <= ops,
                    "track_move_reorder": {"move_tracks_to_folder", "reorder_project_tracks", "retain_project_track_move"} <= ops,
                    "track_delete_and_folder": "remove_project_tracks" in ops and "create_selected_tracks_new_folder" in ops,
                    "track_delete_any_kind": {"remove_tracks_any", "inspect_project_history_tops"} <= ops,
                    "mixer_and_routing": "inspect_mixer_channel_state" in ops and "assign_mixer_routing_destination" in ops,
                    "mixer_extended_cas": {"inspect_mixer_field_raw", "set_mixer_field_raw"} <= ops,
                    "midi_output_routing": "vst_instrument_output_routing" in ops or "midi_output_routing" in ops,
                    "plugin_direct_set_and_clear": "set_plugin_parameter" in ops and "clear_insert_plugin" in ops,
                    "insert_slot_bypass": {"inspect_insert_slot_controls", "set_insert_slot_bypass", "retain_insert_slot_bypass"} <= ops,
                    "strip_slot_bypass": {"inspect_strip_slot_controls", "set_strip_slot_bypass", "retain_strip_slot_bypass", "undo_strip_slot_bypass"} <= ops,
                    "insert_slot_power": {"inspect_insert_slot_power", "set_insert_slot_power", "retain_insert_slot_power"} <= ops,
                    "strip_slot_power": {"inspect_strip_slot_power", "set_strip_slot_power", "retain_strip_slot_power", "undo_strip_slot_power"} <= ops,
                    "insert_slot_move": {"move_insert_slot_to_empty", "reorder_insert_slot", "retain_insert_slot_move", "undo_insert_slot_move", "reconcile_insert_slot_move"} <= ops,
                    "insert_plugin_preset": {"insert_plugin_preset_state", "retain_insert_plugin_preset_state"} <= ops,
                    "background_plugin_load": {"insert_plugin_suppress_editor_window", "load_instrument_suppress_editor_window", "retain_scoped_plugin_load"} <= ops,
                    "instrument_slot_clear": {"clear_instrument_slot", "reconcile_instrument_slot_clear"} <= ops,
                    "instrument_preset_load": "instrument_preset_state" in ops,
                    "channel_strip_read": "inspect_strip_module_selection" in ops,
                    "channel_strip_edit": "apply_strip_parameter_group_keep" in ops and "load_empty_strip_module" in ops,
                    "strip_slot_clear": {"clear_strip_module", "retain_strip_module_clear", "undo_strip_module_clear"} <= ops,
                    "automation_volume_and_plugin": "edit_existing_automation_points" in ops and "edit_plugin_automation_points" in ops,
                    "instrument_plugin_automation": {"inspect_plugin_automation_lanes", "edit_plugin_automation_points",
                                                     "edit_plugin_automation_curve"} <= ops,
                    "channel_automation_lanes": {"inspect_channel_automation_lane", "preview_channel_automation_points", "edit_channel_automation_points", "retain_channel_automation_points"} <= ops,
                    "channel_automation_lane_create": {"ensure_channel_automation_lane", "retain_channel_automation_lane", "undo_channel_automation_lane"} <= ops,
                    "channel_automation_curve_edit": {"edit_channel_automation_curve", "retain_channel_automation_curve", "undo_channel_automation_curve"} <= ops,
                    "wav_file_preflight_native": "inspect_wav_file_preflight" in ops,
                    "tempo_map_read": "inspect_tempo_map" in ops and "inspect_time_grid" in ops,
                    "tempo_edit": {"set_tempo", "edit_tempo_node", "add_tempo_node", "delete_tempo_node", "retain_tempo_edit"} <= ops,
                    "time_signature_edit": {"add_time_signature_event", "edit_time_signature_event", "delete_time_signature_event", "retain_time_signature_edit"} <= ops,
                    "direct_transport_seconds": {"inspect_native_transport_positions", "set_transport_position", "set_transport_locators"} <= ops,
                    "marker_tracks_crud": {"inspect_marker_tracks", "create_marker", "edit_marker", "delete_marker", "retain_marker_edit"} <= ops,
                    "audio_event_geometry": "edit_audio_event_geometry" in ops,
                    "audio_event_delete": {"delete_audio_events", "retain_deleted_audio_events", "undo_deleted_audio_events"} <= ops,
                    "audio_event_properties": {"inspect_audio_event_properties", "edit_audio_event_properties", "retain_audio_event_properties"} <= ops,
                    "audio_event_fades": {"inspect_audio_event_fades", "edit_audio_event_fades", "retain_audio_event_fades"} <= ops,
                    "audio_crossfade": {"create_crossfade", "retain_crossfade", "undo_crossfade"} <= ops,
                    "audio_event_duplicate": {"duplicate_audio_event", "retain_duplicate_audio_event"} <= ops,
                    "audio_event_split": {"split_audio_event", "retain_split_audio_event"} <= ops,
                    "headless_wav_import": {"import_wav_to_track_headless", "retain_wav_import", "undo_wav_import", "reconcile_wav_import"} <= ops,
                    "headless_audio_export": {"start_headless_audio_export", "poll_headless_audio_export", "cancel_headless_audio_export"} <= ops,
                    "render_in_place": {"start_render_in_place", "retain_render_in_place", "undo_render_in_place", "reconcile_render_in_place"} <= ops,
                    "mixer_channel_meters": "inspect_mixer_channel_meters" in ops or "inspect_mixer_channel_meter" in ops,
                    "master_loudness": "inspect_master_loudness" in ops,
                    "headless_project_save": "save_native_project" in ops,
                    "headless_project_save_copy": "save_project_copy" in ops,
                    "headless_project_open": "open_native_project" in ops,
                    "project_switch": "activate_native_project" in ops,
                    "native_midi_undo": "undo_observed_project_part_history" in ops,
                }
                registry = gate.get("registry") or {}
                root = registry.get("active_project_root")
                has_project = (
                    gate.get("ok") is True
                    and isinstance(root, str)
                    and HEX_HANDLE.fullmatch(root) is not None
                    and registry.get("available") is True
                    and gate.get("broker_matches_active_root") is True
                    and root == gate.get("broker_project_root")
                )
                project_id = f"{gate['pid']}.{gate['thread']}.{root}" if has_project else None
                doc_path = None
                doc_state = None
                if has_project and capabilities["project_document_path"]:
                    try:
                        doc = session.call(f"inspect_native_project_path:expected_pid={gate['pid']}:expected_root={root}")
                        if doc.get("ok") is True and doc.get("native_path_verified") is True:
                            doc_state = doc.get("path_state")
                            doc_path = doc.get("path")
                    except BridgeError:
                        pass
                open_projects = [
                    {
                        "root": p.get("project_root_token"),
                        "active": bool(p.get("active")),
                        "project_id": f"{gate['pid']}.{gate['thread']}.{p['project_root_token']}"
                        if isinstance(p.get("project_root_token"), str)
                        else None,
                    }
                    for p in (registry.get("open_projects") or [])
                    if isinstance(p, dict)
                ]
                out_status = {
                    "connected": True,
                    "cubase_pid": raw.get("pid"),
                    "bridge_thread": raw.get("thread"),
                    "build_id": raw.get("build_id"),
                    "mailbox": str(self.mailbox.root),
                    "active_project": has_project,
                    "project_id": project_id,
                    "document_status": doc_state,
                    "document_path": doc_path,
                    "open_project_count": len(open_projects),
                    "open_projects": open_projects,
                    "pending_receipts": gate.get("ordinary_edit_blocking_receipt_count", gate.get("pending_receipt_count")),
                    "capabilities": capabilities,
                    # Blind r26: a model called 'audio_event_duplicate' (a flag here) as a tool three times.
                    "capabilities_note": ("Feature flags, not tool names. Audio event duplicate/split/fades/properties/crossfade "
                                          "are audio_event_edit(action=...); audio_event_delete is audio_events_delete."),
                    "native_operation_count": len(ops),
                }
                if not has_project:
                    out_status["actionable_hint"] = (
                        "Cubase 15 is connected at the Hub with no active project. "
                        "Call `project_create(name=...)` to create & open a brand-new project headlessly, "
                        "or `project_switch(open_path=...)` to open an existing .cpr."
                    )
                connected_pid = raw.get("pid")
                if isinstance(connected_pid, int):
                    try:
                        running_pids = list_cubase_processes()
                    except OSError:
                        running_pids = []
                    if connected_pid in running_pids and len(running_pids) > 1:
                        others = [p for p in running_pids if p != connected_pid]
                        out_status["other_cubase_pids"] = others
                        out_status["multi_instance_warning"] = (
                            f"Multiple Cubase15.exe processes are running ({running_pids}); this bridge is connected "
                            f"to PID {connected_pid}. If edits are not visible in the desktop Cubase window, quit the "
                            f"unwanted background instance (project_close(quit_cubase=true, unsaved='discard')) so the "
                            f"visible Cubase window takes over the bridge mailbox."
                        )
                return out_status
        except (BridgeError, OSError) as exc:
            # Never crash blindly on offline/timeout — return structured diagnostics so LLMs stop blind retries!
            mailbox_exists = mailbox_path.is_dir()
            req_file = mailbox_path / "bridge-request.txt"
            pending_req = None
            if req_file.is_file():
                try:
                    raw_req = req_file.read_text(encoding="ascii", errors="replace").strip().split(maxsplit=1)
                    if raw_req and raw_req[0].isdigit():
                        pending_req = raw_req[0]
                except OSError:
                    pass
            pids = list_cubase_processes()
            visible_wins = inspect_process_windows(pids) if pids else []
            blockers = detect_blocking_dialogs(visible_wins)
            ui_lane_state = None
            modal_detail: list[dict] = []
            if pids:
                ui_lane_state = self._ui_status_quiet()
                modal_detail = self._modal_dialogs(pids[0])
                blockers += [d["title"] for d in modal_detail if d["title"] not in blockers]
            if not mailbox_exists:
                hint = "Mailbox directory does not exist; pass --mailbox or set CUBASE_BRIDGE_ROOT."
            elif not pids:
                hint = (
                    "Cubase 15 is not running. Call `cubase_launch(wait_for_bridge=True)` to launch Cubase 15 "
                    "and wait for CodexMultiBridge.dll to connect."
                )
            elif blockers:
                hint = (
                    f"Cubase 15 is running (PID {pids}), but a startup/modal dialog appears active: {blockers}. "
                    "Dismiss it in Cubase (avoid 'Disable third-party plugins' in Safe Mode), then call `cubase_status`."
                )
            else:
                hint = (
                    f"Cubase 15 is running (PID {pids}), but did not answer the bridge mailbox. "
                    "Verify Cubase is not blocked by a modal dialog or Safe Mode and has CodexMultiBridge.dll loaded. Do not retry blindly."
                )
            return {
                "connected": False,
                "reason": str(exc),
                "request_id": str(exc.request_id) if isinstance(exc, BridgeError) and exc.request_id is not None else None,
                "mailbox": str(self.mailbox.root),
                "mailbox_exists": mailbox_exists,
                "last_mailbox_request_id": pending_req,
                "cubase_process_running": bool(pids),
                "cubase_process_pids": pids,
                "visible_windows": visible_wins,
                "blocking_dialogs": blockers,
                "blocking_dialog_detail": modal_detail,
                "ui_lane": ui_lane_state,
                "active_project": False,
                "actionable_hint": hint + (
                    " A whitelisted dialog is open: answer it with cubase_ui(action='answer_dialog', ...) "
                    "(maintenance profile) or in Cubase." if any(d.get("whitelisted") for d in modal_detail) else ""),
            }

    def launch_cubase(
        self,
        *,
        project_path: str | None = None,
        wait_for_bridge: bool = True,
        timeout_seconds: float = 120.0,
        executable_path: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Launch Cubase 15 (if not already running), wait for CodexMultiBridge.dll readiness, and optionally open a .cpr."""
        exe_override: str | Path | None = executable_path if executable_path is not None else self.cubase_exe
        return launch_cubase_host(
            probe_status=lambda t: self.status(probe_timeout=t),
            open_project=lambda p: self.project_switch(open_path=p, checkpoint=checkpoint),
            executable_path=exe_override,
            project_path=project_path,
            wait_for_bridge=wait_for_bridge,
            timeout_seconds=timeout_seconds,
            checkpoint=checkpoint,
        )

    def _settle_own_receipts(self, why: str) -> dict | None:
        """d55 decision 1: retain the active project's own pending receipts before a project change (core/own_receipts)."""
        from .core import own_receipts
        try:
            with self.mailbox.session() as session:
                return own_receipts.settle(session, why)
        except Exception:  # noqa: BLE001 - settling is best effort; the project change itself decides and reports
            return None

    def project_create(self, **kwargs) -> dict:
        settled = None if kwargs.get("list_templates") else self._settle_own_receipts("creating a project")
        out = self._project_create(**kwargs)
        if settled and isinstance(out, dict):
            out = {**out, "receipts_settled": settled["fact"]}
        _remember_root_path(out)  # blind r34: project_switch(target_root=<its .cpr path>) can name it
        return out

    def _project_create(
        self,
        *,
        path: str | None = None,
        name: str | None = None,
        directory: str | None = None,
        template: str | None = None,
        template_path: str | None = None,
        bpm: float | None = None,
        tracks: list[TrackSpec] | None = None,
        save_after_setup: bool = True,
        list_templates: bool = False,
        allow_hub: bool = True,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Create from the requested template, or make an empty project using a local blank seed or the Hub."""
        if list_templates:
            tpls = discover_project_templates()
            return {
                "status": "templates_listed",
                "template_count": len(tpls),
                "templates": tpls,
                "default_projects_dir": str(resolve_new_project_path(name="_probe").parent.parent),
            }

        target_cpr = resolve_new_project_path(path=path, name=name, directory=directory)
        # Factory/user TEMPLATE files (MediaTemplateCategory) make Cubase ask for the project folder; with the
        # bridge UI lane that dialog is answered with the new project's own folder (build 7583990f+).
        from .adapters.project_templates import EmptyTemplateUnavailable
        try:
            tpl_file, tpl_name = resolve_template(template=template, template_path=template_path, allow_folder_dialog=True)
        except EmptyTemplateUnavailable:
            if not allow_hub:
                raise
            from .adapters.empty_project import create_in_hub
            result = create_in_hub(self, target_cpr, checkpoint)
            if result.get("status") != "created":
                return result
            return self._setup_new_project(result, bpm, tracks, save_after_setup, checkpoint)
        if cpr_is_project_template(str(tpl_file)) and self._ui_status_quiet() is None:
            raise ValueError(
                f"Template {tpl_name!r} is a Steinberg project template: opening it makes Cubase ask for a project folder, "
                "and this bridge has no UI lane to answer that (build 7583990f+). Use template='empty' and add tracks/BPM "
                "via project_create(..., bpm=..., tracks=...), or pass a normal saved .cpr via template_path.")
        staged = stage_new_project_file(target_cpr, tpl_file, create_audio_folder=True)
        from_template_dialog = cpr_is_project_template(str(target_cpr))

        # Open & activate headlessly via Ticket 5 open_native_project
        try:
            if from_template_dialog:
                opened = self._project_switch(open_path=str(target_cpr), checkpoint=checkpoint,
                                              template_folder=str(target_cpr.parent))
            else:
                self._skip_settle_once = True
                try:
                    opened = self.project_switch(open_path=str(target_cpr), checkpoint=checkpoint)
                finally:
                    self._skip_settle_once = False
        except BridgeError as exc:
            if exc.outcome == "not_submitted":
                discard_staged(target_cpr, staged)
            raise

        # d54.1 live: with another project open, the tempo/track setup below still used the remembered (previous)
        # project - tempo refused (fresh_project_tempo_owner_required), tracks sent to the old project id. The active
        # project changed here, so it is resolved again.
        self._forget_project()
        if opened.get("status") not in ("opened", "applied"):
            if (opened.get("open_dispatched") is False and not opened.get("active")
                    and not opened.get("project_root_token")):
                discard_staged(target_cpr, staged)
            return {
                "status": "incomplete",
                "path": str(target_cpr),
                "template_used": tpl_name,
                "cleaned_up_staged_file": not target_cpr.exists(),
                **({"busy": True, "reason": opened.get("reason", "modal_dialog_open"),
                    "project_opened": opened.get("project_opened"), "automatic_retry_allowed": False}
                   if opened.get("busy") else {}),
                "open_result": opened,
                "error": opened.get("error") or "Cubase did not open the newly created project.",
            }

        result: dict[str, Any] = {
            "status": "created",
            "path": staged["path"],
            "project_dir": staged["project_dir"],
            "audio_dir": staged["audio_dir"],
            "template_used": tpl_name,
            "template_path": str(tpl_file),
            "project_root_token": opened.get("project_root_token"),
            "project_id": opened.get("project_id"),
            "active": bool(opened.get("active")),
            "dialog_path_used": from_template_dialog,
            "open_request_id": opened.get("request_id") or opened.get("original_request_id"),
        }
        answered = opened.get("dialogs_answered") or []
        if answered:
            result["dialogs_answered"] = [{k: a.get(k) for k in ("rule", "answer", "pressed_button", "status")} for a in answered]
        if any(a.get("rule") == "missing_files" for a in answered):
            result["warning"] = ("The template references media that is not installed (Cubase's missing-files dialog was "
                                 "closed): those events are offline in the new project.")

        return self._setup_new_project(result, bpm, tracks, save_after_setup, checkpoint,
                                       from_template_dialog=from_template_dialog)

    def _setup_new_project(self, result, bpm, tracks, save_after_setup, checkpoint, *, from_template_dialog=False):
        target_cpr = Path(result["path"])
        expected = result.get("project_id")
        if (bpm is not None or tracks or from_template_dialog) and (not expected or not result.get("active")):
            return dict(result, status="incomplete", automatic_retry_allowed=False,
                        error="Cannot identify the newly opened project. Setup was not submitted.")
        # The requested project opened successfully. Its own initialization
        # now belongs to the new identity, even within a resumed batch.
        if (scope := _batch_scope.current()) and scope.resume_project_id:
            scope.resume_project_id = result.get("project_id")
        did_setup = from_template_dialog  # the staged file is still a template until it is saved once
        if from_template_dialog and not save_after_setup:
            result["save_warning"] = ("save_after_setup=false: the file on disk is still the template, so opening it "
                                      "again asks for a project folder. Save the project once.")
        if bpm is not None:
            try:
                tempo_res = self.tempo_edit("set_tempo", bpm=bpm, checkpoint=checkpoint, project_id=expected)
            except (BridgeError, ValueError) as exc:
                # d54.1 live: with another project open the tempo write was refused AFTER the new project opened; the
                # project exists and stays open, so the result says so instead of raising.
                unknown = getattr(exc, "outcome", None) == "unknown"
                tempo_res = {"status": "unknown" if unknown else "refused", "error": str(exc)[:400]}
                if unknown:
                    return dict(result, status="incomplete", tempo=tempo_res, result_unknown=True,
                                automatic_retry_allowed=False, error=str(exc)[:400])
                result["status"] = "incomplete"
                result["error"] = (f"The project was created and opened, but its tempo was not set: {str(exc)[:300]} "
                                   "Set it with tempo_edit once this project is active.")
            result["tempo"] = tempo_res
            if tempo_res.get("status") in ("applied", "no_change"):
                did_setup = True
            else:
                return dict(result, status="incomplete", automatic_retry_allowed=False,
                            error=result.get("error") or tempo_res.get("error") or "Tempo setup incomplete.")
        if tracks:
            try:
                tracks_res = self.tracks_create(tracks, project_id=expected, checkpoint=checkpoint)
            except (BridgeError, ValueError) as exc:
                if getattr(exc, "outcome", None) == "unknown":
                    return dict(result, status="incomplete", error=str(exc)[:400],
                                automatic_retry_allowed=False, result_unknown=True)
                tracks_res = {"status": "refused", "error": str(exc)[:400]}
                result["status"] = "incomplete"
                result.setdefault("error", f"The project was created and opened, but its tracks were not: {str(exc)[:300]}")
            result["tracks_created"] = tracks_res
            if tracks_res.get("status") == "applied":
                did_setup = True
            else:
                return dict(result, status="incomplete", automatic_retry_allowed=False,
                            error=result.get("error") or tracks_res.get("error") or "Track setup incomplete.")
        if save_after_setup and did_setup:
            try:
                result["save"] = self.project_save(mode="headless_save", project_id=result["project_id"], checkpoint=checkpoint)
            except BridgeError as exc:
                result["save_warning"] = str(exc)
                if exc.outcome == "unknown":
                    result["result_unknown"] = True
            if (result.get("save") or {}).get("status") != "saved":
                result.update(status="incomplete", automatic_retry_allowed=False,
                              save_warning=result.get("save_warning") or "First setup save was not confirmed.")
            if from_template_dialog:
                # Measured on build 7583990f: Cubase's own save of a project opened from a template keeps the
                # template container (RIFF + MediaTemplateCategory). Reopening that saved file did not ask for a
                # folder (Classic House, live); project_switch still answers such a prompt with the file's folder.
                saved = result.get("save") or {}
                result["saved_to_target"] = saved.get("status") == "saved" and saved.get("write_observed") is True
                result["file_keeps_template_format"] = cpr_is_project_template(str(target_cpr))
                if result["file_keeps_template_format"]:
                    result["note"] = ("Cubase saved this project in its template container format. Reopen it with "
                                      "project_switch(open_path=...): any project-folder prompt is answered with this "
                                      "project's own folder.")
                if not result["saved_to_target"]:
                    result["status"] = "incomplete"
                    result["error"] = "The project opened but its first save to the target path was not observed."
        return result

    def project_switch(
        self,
        target_root: str | None = None,
        *,
        open_path: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Background-safely switch to an open project (target_root) OR open & activate a .cpr file directly (open_path, Ticket 5 cfbb+)."""
        self._close_cached_browsers()
        from_path = None
        if open_path is None and isinstance(target_root, str) and (
                target_root.lower().endswith(".cpr") or "\\" in target_root or "/" in target_root):
            # Blind r34: target_root given as the .cpr path of an open project -> that project's root token.
            from_path = {"path": target_root, "root": self._root_for_path(target_root)}
            target_root = from_path["root"]
        try:
            template = open_path is not None and cpr_is_project_template(open_path)
        except Exception:  # noqa: BLE001
            template = False
        skip_settle = bool(getattr(self, "_skip_settle_once", False))
        settled = None if (template or skip_settle) else self._settle_own_receipts(
            "opening a project" if open_path is not None else "switching projects")
        out = self._project_switch(target_root, open_path=open_path, checkpoint=checkpoint)
        self._forget_project()
        if settled and isinstance(out, dict):
            out = {**out, "receipts_settled": settled["fact"]}
        if open_path is not None:
            _remember_root_path(out)
        if from_path and isinstance(out, dict):
            out = {**out, "target_root_from_path": from_path}
        return out  # blind g9 (C6): ids_reissued_note (_with_switch_id_notice) says IDs do not carry over

    @staticmethod
    def _forget_project() -> None:
        """The active project changed inside this call: later steps of the same call resolve it again."""
        from .core import batch_scope as _bs
        from .core.host import forget_active_project
        forget_active_project()
        scope = _bs.current()
        if scope is not None:
            scope.reset()

    def _root_for_path(self, path: str) -> str:
        with self.mailbox.session() as session:
            registry = checked(session, "inspect_native_project_activation_gate").get("registry") or {}
        open_roots = [p.get("project_root_token") for p in registry.get("open_projects") or [] if isinstance(p, dict)]
        try:
            key = _path_key(path)
        except (OSError, ValueError):
            key = None
        hits = [root for root in open_roots if key is not None and _ROOT_PATHS.get(root) == key]
        if len(hits) == 1:
            return hits[0]
        raise ValueError(
            f"target_root takes an open project's root token (open now: {', '.join(map(str, open_roots)) or 'none'}; "
            f"cubase_status lists them). {path!r} is not a project this server created or opened that is still open; "
            "to open a .cpr file use project_switch(open_path=<path>).")

    def _project_switch(
        self,
        target_root: str | None = None,
        *,
        open_path: str | None = None,
        checkpoint: Callable[[], None] | None = None,
        template_folder: str | None = None,
    ) -> dict:
        if (target_root is None) == (open_path is None):
            raise ValueError("Provide exactly one of target_root (open project token) or open_path (absolute .cpr path).")
        if open_path is not None and template_folder is None and cpr_is_project_template(open_path):
            # A project created from a template keeps Cubase's template container: opening it asks for the
            # project folder. Outside Steinberg's install folders (never write there) answer with its own folder.
            parent = Path(open_path).parent
            installed = any(part.casefold() in ("program files", "program files (x86)", "programdata") for part in parent.parts)
            if not installed and (parent / "Audio").is_dir() and self._ui_status_quiet() is not None:
                return self._project_switch(open_path=open_path, checkpoint=checkpoint, template_folder=str(parent))
            raise ValueError(
                f"{open_path} is a Cubase project TEMPLATE (it carries MediaTemplateCategory). Opening it makes Cubase "
                "ask for a project folder. Start a new project from it with project_create(template_path=<this file>, "
                "name=..., directory=...): the template is copied, the folder dialog is answered for you, and the copy "
                "is saved as a normal project."
            )
        with self.mailbox.session() as session:
            gate = checked(session, "inspect_native_project_activation_gate")
            registry = gate.get("registry") or {}
            cur_root = registry.get("active_project_root")
            if not isinstance(cur_root, str) or HEX_HANDLE.fullmatch(cur_root) is None:
                cur_root = None
            if open_path is not None:
                st = read_bridge_status(session)
                ops = frozenset(op for op in (st.get("diagnostic_operations") or []) if isinstance(op, str))
                if hasattr(session, "timeout"):
                    session.timeout = max(float(session.timeout), 45.0)
                # Dialogs the open raises (project moved, template folder, missing media) are answered on the UI
                # lane while the main lane waits inside the open handler (build 7583990f+).
                watch = None
                if self._ui_status_quiet() is not None:
                    # Live 2026-12-07 (R28_COPY): a headless save-copy .cpr opened from a new folder also raises the
                    # project-folder picker. Its non-destructive answer is the .cpr's own folder (never an install folder).
                    own = Path(open_path).parent
                    own_ok = own.is_dir() and not any(part.casefold() in ("program files", "program files (x86)", "programdata")
                                                      for part in own.parts)
                    watch = ui_ops.OpenDialogWatch(self._ui_lane(), folder=template_folder or (str(own) if own_ok else None))
                elif template_folder is not None:
                    raise BridgeError("Opening a project template needs the bridge UI lane (build 7583990f+).")
                def open_checkpoint():
                    if checkpoint is not None:
                        checkpoint()
                    if watch is not None:
                        watch.start(getattr(session, "last_id", None))

                try:
                    try:
                        opened = open_project_native(session, int(gate["pid"]), ops, cur_root, open_path, open_checkpoint)
                    finally:
                        watched = watch.stop() if watch is not None else {"answered": []}
                except ui_ops.OpenAlreadyBlocked as exc:
                    return {**exc.busy, "open_dispatched": False, "path": open_path}
                except BridgeError as exc:
                    if watched.get("stopped_on"):
                        return {"status": "incomplete", "busy": True, "reason": watched.get("reason", "modal_dialog_open"),
                                "path": open_path, "stopped_on": watched["stopped_on"],
                                "dialogs_answered": watched["answered"], "request_id": str(exc.request_id),
                                "result_unknown": exc.outcome != "not_submitted", "native_error": str(exc),
                                "automatic_retry_allowed": False,
                                "error": watched.get("error") or "Check the project state after the window closes."}
                    if watched.get("answered"):
                        confirmed = self._confirm_open(session, int(gate["pid"]), open_path, watched["answered"], exc)
                        if confirmed is not None:
                            return confirmed
                    blockers = detect_blocking_dialogs(inspect_process_windows(list_cubase_processes()))
                    blockers += [d["title"] or d["buttons"] for d in self._modal_dialogs(int(gate["pid"])) if d["title"] not in blockers]
                    if not blockers:
                        raise
                    raise BridgeError(
                        f"Opening {open_path} is blocked by a modal Cubase dialog {blockers}. Confirm or cancel it in "
                        "Cubase yourself, then call cubase_status: its open_projects list settles whether the project "
                        f"opened. Do not repeat this open (request {exc.request_id}).",
                        outcome=exc.outcome, request_id=exc.request_id, pending_batch=exc.pending_batch,
                    ) from exc
                if watched.get("stopped_on"):
                    return {**opened, "status": "incomplete", "busy": True,
                            "reason": watched.get("reason", "modal_dialog_open"),
                            "project_opened": True if opened.get("status") == "opened" else None,
                            "native_open_status": opened.get("status"), "automatic_retry_allowed": False,
                            "stopped_on": watched["stopped_on"], "dialogs_answered": watched["answered"],
                            "error": opened.get("error") or watched.get("error") or "Leave the dialog to the user."}
                if watched.get("error"):
                    opened = {**opened, "window_check_error": watched["error"]}
                if watched.get("answered"):
                    opened = {**opened, "dialogs_answered": watched["answered"]}
                    ports = [a for a in watched["answered"] if str(a.get("rule", "")).startswith("missing_ports")]
                    if ports:
                        opened["missing_ports_dismissed"] = {"ports": [p for a in ports for p in a.get("ports") or []],
                                                             "mapping_changed": False}
                    if any(a.get("rule") == "newer_backup_exists" for a in watched["answered"]):
                        opened["newer_backup_declined"] = True
                        opened["newer_backup_hint"] = (
                            "Cubase reported a newer backup (.bak in the project's 'Auto Saves' folder). The saved .cpr was "
                            "opened instead; to use the backup, copy it to a new .cpr name and open that copy.")
                    if opened.get("status") != "opened":
                        confirmed = self._confirm_open(session, int(gate["pid"]), open_path, watched["answered"], None)
                        if confirmed is not None:
                            return confirmed
                return _with_switch_id_notice(opened)
            assert target_root is not None
            switched = dict(activate_project(session, int(gate["pid"]), target_root, cur_root, checkpoint))
            if switched.get("status") in ("applied", "no_change") and session.identity is not None:
                # Deploy 29 D5: say which project is now active (id + .cpr path), not just its root token.
                switched["project_id"] = f"{session.identity.pid}.{session.identity.thread}.{target_root}"
                try:
                    doc = session.call(f"inspect_native_project_path:expected_pid={gate['pid']}:expected_root={target_root}")
                    if doc.get("ok") is True and doc.get("native_path_verified") is True and isinstance(doc.get("path"), str):
                        switched["path"] = doc["path"]
                except BridgeError:
                    pass  # the switch itself is verified; the path is a convenience
            return _with_switch_id_notice(switched)

    @_pressure.observed
    def project_overview(
        self,
        *,
        identity_only: bool = False,
        include_mixer: bool = True,
        include_inserts: bool = True,
    ) -> dict:
        """One-shot studio overview: project, tempo/meter, transport, tracks+mixer+inserts, parts, audio items, selection."""
        with _batch_scope.fresh_reads(), self.mailbox.session() as session:
            try:
                project = active_project(session)
            except BridgeError as exc:
                if "No project is open (Cubase is at the Hub)" not in str(exc):
                    raise
                # Blind r34: "is a project open?" is a fair question; answer it instead of failing.
                return {"project": None, "project_open": False, "at_hub": True,
                        "next": "Create a project with project_create(name=..., directory=...) or open one with "
                                "project_switch(open_path=<.cpr>)."}
            if identity_only:
                return {"project": {"id": project.id, "name": None, "build_id": project.build_id}}

            fast = project.supports("inspect_overview_track_rows") and project.supports("inspect_overview_mixer_state")
            for attempt in range(2):
                snapshot, changed = self._read_project_overview(session, project, include_mixer, include_inserts, fast)
                if not changed:
                    return snapshot
            snapshot["snapshot_consistency"] = "project_history_changed_during_read"
            return snapshot

    def _overview_track_rows(self, session, project, include_mixer: bool) -> dict:
        scope = f"{project.wire}:mixer={int(include_mixer)}"
        if project.supports("inspect_overview_track_page"):
            for attempt in range(2):
                job = 0
                observed = -1
                repeated = False
                while True:
                    reply = session.call(f"inspect_overview_track_page:{scope}:job={job}", defer=False)
                    if reply.get("ok") is not True:
                        if reply.get("error") == "overview_active_project_changed":
                            raise BridgeError("The active project changed while reading overview tracks.")
                        break
                    issued = reply.get("job")
                    if type(issued) is not int or issued <= 0 or (job and issued != job):
                        break
                    if reply.get("more") is False and isinstance(reply.get("tree"), list):
                        return reply
                    count = reply.get("observed_nodes")
                    if (reply.get("more") is not True or type(count) is not int or count < observed
                            or (count == observed and repeated)):
                        break
                    repeated = count == observed
                    observed = count
                    job = issued
                if reply.get("error") != "overview_snapshot_invalidated":
                    break
        return checked(session, f"inspect_overview_track_rows:{scope}")

    def _read_project_overview(self, session, project, include_mixer: bool, include_inserts: bool,
                               fast: bool) -> tuple[dict, bool]:
        before = None
        transport_frame = None
        if fast:
            if project.supports("inspect_overview_track_page") and project.supports("read_batch"):
                from .core.transaction import encode_read_batch
                batch = session.call(encode_read_batch(["inspect_project_history_tops", "transport_status"]), defer=False)
                items = batch.get("items")
                if batch.get("read_batch") is True and isinstance(items, list) and len(items) == 2:
                    if isinstance(items[0], dict) and items[0].get("ok") is True:
                        before = items[0]
                    if isinstance(items[1], dict) and items[1].get("ok") is True:
                        transport_frame = items[1]
            if before is None:
                before = checked(session, "inspect_project_history_tops")
            if before.get("root") != project.root:
                raise BridgeError("The active project changed before project_overview.")
            native_grid = checked(session, "inspect_time_grid")
        else:
            rows, native_grid = project_reads(session, project, f"{TRACK_ROWS}:{project.wire}", "inspect_time_grid")
        grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=native_grid)

        # Document path (when supported by 8ad7+ bridge)
        doc_info: dict[str, Any] = {"status": "unavailable_on_bridge", "path": None}
        if project.supports("inspect_native_project_path"):
            try:
                doc = checked(session, f"inspect_native_project_path:{project.wire}")
                if doc.get("native_path_verified") is True:
                    doc_info = {"status": doc.get("path_state"), "path": doc.get("path")}
            except BridgeError:
                pass

        # Transport
        transport_info: dict[str, Any] | None = None
        try:
            tstate = (read_native_transport(session, frame=transport_frame) if transport_frame is not None
                      else read_native_transport(session))
            transport_info = {**tstate}
            self._annotate_seconds(transport_info, tstate["position_seconds"], grid, tempo)
        except BridgeError:
            pass

        # Mixer & Inserts (optional)
        mixer_by_id: dict[str, dict] = {}
        mixer_channels: list[dict] = []
        inserts_by_channel: dict[str, list[dict]] = {}
        insert_inventory_error = None
        def read_mix_projection(mixer_session, mixer_project):
            nonlocal mstate
            native = mixer_session.call("inspect_overview_mixer_state", defer=False)
            mstate = parse_mixer_state(native, mixer_project)
            return mstate

        mstate = None
        if include_mixer:
            try:
                mstate = read_mix_projection(session, project) if fast else read_mixer_state(session, project)
            except BridgeError:
                pass
            if mstate is not None:
                mixer_channels = mstate["channels"]
            if include_inserts and mixer_channels:
                try:
                    ins = (read_insert_slots(session, project, initial_mixer=mstate, mixer_reader=read_mix_projection)
                           if fast else read_insert_slots(session, project))
                    if ins.get("complete") is False:
                        insert_inventory_error = "Some insert selectors were unavailable. See plugins_read_slots."
                    for ch_ins in ins["channels"]:
                        occupied = [
                            {"slot_index": s["slot_index"], "name": s["name"], "plugin_id": s["plugin_id"]}
                            for s in ch_ins["slots"]
                            if s["state"] == "occupied"
                        ]
                        if occupied:
                            inserts_by_channel[ch_ins["channel_id"]] = occupied
                except BridgeError as exc:
                    insert_inventory_error = str(exc)

        if mstate is not None:
            mixer_channels = mstate["channels"]
            mixer_by_id = {ch["id"]: ch for ch in mixer_channels}

        # Read both selections after any long insert inventory.
        if fast:
            rows = self._overview_track_rows(session, project, include_mixer)
        parts = midi_parts(rows, project)
        selection = selected_parts(session, parts)
        links = rows.get("overview_mixer_links")

        # Assemble unified tracks with native track <-> mixer channel join!
        nodes = rows.get("tree") or []
        tracks_by_ref = {node["event_ref"]: node for node in nodes if node.get("formal_track_compatible")}
        selected_refs = set(rows.get("selected_track_refs") or [])
        tracks_out: list[dict] = []
        for ref, node in tracks_by_ref.items():
            track_id = f"{project.id}.{ref}"
            kind = node.get("native_class_family")
            entry: dict[str, Any] = {
                "id": track_id,
                "name": node.get("name"),
                "kind": kind,
                "selected": ref in selected_refs if rows.get("selected_set_complete") is True else None,
            }
            parent_ref = node.get("parent_event_ref")
            if parent_ref in tracks_by_ref:
                entry["parent_track_id"] = f"{project.id}.{parent_ref}"
            if include_mixer and isinstance(kind, str) and kind.startswith(
                ("native_audio_track_event", "native_instrument_track_event")
            ):
                native_id = links.get(ref) if isinstance(links, dict) else None
                ch_id = f"{project.id}.{native_id}" if isinstance(native_id, str) else None
                if ch_id:
                    _note_track_join(ch_id, ref)
                if not ch_id:
                    cached = _TRACK_CHANNEL_JOIN.get((project.id, ref)) if not fast else None
                    if (cached in mixer_by_id and isinstance(node.get("name"), str)
                            and mixer_by_id[cached].get("name") == node.get("name")):
                        ch_id = cached
                    else:
                        ch_id = _track_channel_join(session, project, ref)
                        if ch_id and not fast:
                            _TRACK_CHANNEL_JOIN[(project.id, ref)] = ch_id
                if ch_id and ch_id in mixer_by_id:
                    ch = mixer_by_id[ch_id]
                    entry["channel_id"] = ch_id
                    entry["mixer"] = {
                        "volume_db": ch["volume_db"],
                        "pan": ch["pan_normalized"],
                        "mute": ch["mute"],
                        "solo": ch["solo"],
                    }
                    if ch_id in inserts_by_channel:
                        entry["inserts"] = inserts_by_channel[ch_id]
            tracks_out.append(entry)

        # Audio items directly under tracks
        audio_items = []
        for node in nodes:
            identity = node.get("typed_content_identity") or {}
            kind = identity.get("kind")
            if kind not in ("audio_event", "audio_part"):
                continue
            ref, parent_ref, path = node.get("event_ref"), node.get("parent_event_ref"), node.get("event_path")
            parent = tracks_by_ref.get(parent_ref)
            if (
                parent is not None
                and isinstance(path, list)
                and path[:-1] == parent.get("event_path")
                and identity.get("generic_event_id") == ref
                and identity.get("parent_event_ref") == parent_ref
            ):
                audio_items.append(
                    {"id": f"{project.id}.{ref}", "track_id": f"{project.id}.{parent_ref}", "name": node.get("name"), "kind": kind}
                )

        project_name = next(
            (node["name"] for node in nodes if node.get("event_path") == [] and node.get("name_complete")), None
        )
        # Also include non-track mixer buses (OutputChannel, InputChannel, FxChannel, GroupChannel)
        linked_ch_ids = {t.get("channel_id") for t in tracks_out if "channel_id" in t}
        extra_channels = [
            {
                "id": ch["id"],
                "name": ch["name"],
                "role": ch["role"],
                "volume_db": ch["volume_db"],
                "pan": ch["pan_normalized"],
                "mute": ch["mute"],
                "solo": ch["solo"],
                **({"inserts": inserts_by_channel[ch["id"]]} if ch["id"] in inserts_by_channel else {}),
            }
            for ch in mixer_channels
            if ch["id"] not in linked_ch_ids
        ]

        history_changed = False
        if fast:
            closing = checked(session, "inspect_project_history_tops")
            if closing.get("root") != project.root:
                raise BridgeError("The active project changed during project_overview. Read the active project again.")
            revision_keys = ("undo_entry", "redo_entry", "undo_state", "redo_state", "inhibited_or_active_group")
            history_changed = any(closing.get(key) != before.get(key) for key in revision_keys)

        return {
            "project": {"id": project.id, "name": project_name, "build_id": project.build_id, "document": doc_info},
            "grid": grid.describe() if grid is not None else None,
            "tempo": tempo.describe(grid) if tempo is not None else None,
            "transport": transport_info,
            "tracks": tracks_out,
            **({"channel_configuration_hint": "Mono/stereo: track_organize(action='read_channel_configuration', "
                "tracks=[track_id, ...])."} if any(str(t.get("kind")).startswith("native_audio_track")
                and not t.get("channel_configuration") for t in tracks_out) else {}),
            "mixer_buses_and_unlinked_channels": extra_channels,
            "parts": [
                {"id": part.id, "name": part.node.get("name"), "track_id": f"{project.id}.{part.node['parent_event_ref']}"}
                for part in parts
            ],
            "audio_items": audio_items,
            "selected_part_ids": selection,
            **({"insert_inventory_error": insert_inventory_error} if insert_inventory_error is not None else {}),
            "middle_c_convention": "C3 = MIDI 60 (Cubase)",
        }, history_changed

    def arrangement_read(self, tracks: list[str] | None = None, offset: int = 0, limit: int = 32) -> dict:
        """Read paginated clips with Cubase's four display fields and the unrounded source coordinates."""
        return self._arrangement_page(tracks, offset, limit)[0]

    def _arrangement_page(self, tracks, offset, limit) -> tuple[dict, ScoreGrid | None]:
        """Keep the page's meter map available to internal range comparisons, without a second host read."""
        with self.mailbox.session() as session:
            project = active_project(session)
            # Keep the selection and history guards, but use the same fresh
            # observation for track resolution and clip inventory. Avoid caching
            # a second copy of a large reply or serving an earlier page's tree.
            _batch_scope.forget(TRACK_ROWS)
            _batch_scope.forget("inspect_project_track_tree")
            with _batch_scope.fresh_reads():
                wire = track_rows_wire(project, "page" if tracks is None else "all", offset, limit)
                rows, native_grid = project_reads(session, project, wire, "inspect_time_grid")
                grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=native_grid, scoped=True)
                resolved_ids = (
                    [self._resolve_track_id(project, rows, t) for t in tracks] if tracks is not None else None
                )
                page = read_arrangement(session, project, resolved_ids, offset, limit,
                                        track_rows=rows, paged=":view=page:" in wire)
            enriched_items = []
            for item in page["items"]:
                row = dict(item)
                # Audio is verified in seconds. Keep its inverse tempo mapping distinct from a
                # stored native MIDI tick, including sub-ticks. A partial row has no trusted end.
                for edge in ("start", "end"):
                    tk, sec = f"project_{edge}_tick", f"project_{edge}_seconds"
                    if tempo is not None and tk not in row and sec in row:
                        row[tk] = tempo.seconds_to_tick(row[sec])
                        row["tick_source"] = "tempo_map_from_seconds"
                at = compact_position(grid, tempo, tick=row.get("project_start_tick"), seconds=row.get("project_start_seconds"))
                if at:
                    row["at"] = at
                    if "bbt" in at:
                        row["start_position"] = at["bbt"]
                    elif grid is not None and "project_start_tick" in row:
                        row["start_position"] = format_tick_position(grid, row["project_start_tick"])["formatted"]
                if grid is not None and "project_end_tick" in row:
                    row["end_position"] = format_tick_position(grid, row["project_end_tick"])["formatted"]
                enriched_items.append(row)
            return {**page, "items": enriched_items}, grid

    def project_history(self, request_id: str | None = None) -> dict:
        """Read project undo/redo availability and optionally inspect a recorded write request ID."""
        if request_id is not None:
            status = self.mailbox.request_status(request_id)
            return {"request_status": status}
        with self.mailbox.session() as session:
            project = active_project(session)
            hist = read_project_history(session)
            return {"project_id": project.id, **hist}

    def project_save(
        self,
        mode: Literal["save", "save_copy", "preserve_auto_save", "headless_save", "headless_save_copy"],
        name: str | None = None,
        *,
        target_path: str | None = None,
        project_id: str | None = None,
        after_utc=None,
        allow_foreground_ui: bool = True,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Save the current project, save a copy, or preserve an Auto Save backup."""
        if mode == "save":
            if name is not None or target_path is not None or after_utc is not None:
                raise ValueError("mode='save' updates the active file. Use save_copy + name, "
                                 "headless_save_copy + target_path, or preserve_auto_save for backups.")
            mode = "headless_save"
        if mode == "preserve_auto_save":
            if not name:
                raise ValueError("mode='preserve_auto_save' requires name.")
            if self.project_backup_source is None:
                raise ValueError("Configure --project-backup-source <authorized .cpr> to use preserve_auto_save.")
            return dict(preserve_project_backup(self.project_backup_source, name, after_utc))
        with self.mailbox.session() as session:
            project = active_project(session)
            if project_id is not None and project.id != project_id:
                raise BridgeError("The active project changed. Call project_overview before saving.")
            if mode == "headless_save":
                if hasattr(session, "timeout"):
                    session.timeout = max(float(session.timeout), 30.0)
                return save_project_inplace_native(session, project, checkpoint)
            if mode == "headless_save_copy":
                dest_str = target_path
                if not dest_str:
                    if not name:
                        raise ValueError("mode='headless_save_copy' requires target_path or name.")
                    dest_str = str(project_save_destination(self.project_output_root, name, next_free=True))
                # Blind r30/r32 (target_directory_missing): a new folder for the copy inside the places exports may
                # create folders in (project folder, output/media roots; at most two new levels) is created first.
                created = self._ensure_export_directory(session, project, str(Path(dest_str).parent), what="save")
                if hasattr(session, "timeout"):
                    session.timeout = max(float(session.timeout), 30.0)
                out = None
                try:
                    out = save_project_copy_native(session, project, dest_str, checkpoint)
                finally:
                    if created and (out is None or out.get("status") != "saved_copy"):
                        try:  # leave nothing behind when the copy did not happen
                            Path(created).rmdir()
                        except OSError:
                            pass
                if created and out.get("status") == "saved_copy":
                    out["created_directory"] = created
                if not target_path and name and Path(dest_str).name != name:
                    out["name_adjusted"] = {"requested": name, "name_used": Path(dest_str).name,
                                            "reason": "that name already exists; save_copy never overwrites"}
                return out
            if not name:
                raise ValueError("mode='save_copy' requires name.")
            destination, adjusted, created = self._save_copy_destination(session, project, name)
            try:
                out = self._save_copy_to(session, project, destination, allow_foreground_ui, checkpoint)
            except BaseException:
                self._remove_created(created)
                raise
            if out.get("status") != "saved":
                self._remove_created(created)
            if adjusted:
                out["name_adjusted"] = adjusted
            if created and out.get("status") == "saved":
                out["created_directory"] = created
            return out

    def _save_copy_destination(self, session, project, name: str) -> tuple[Path, dict | None, str | None]:
        """Blind r34: name without '.cpr' gets it; a name with folders is split into folder + file name, the folder
        created inside the allowed places (project folder, output/media roots; at most two new levels). Never overwrites."""
        raw = name.strip()
        p = PureWindowsPath(raw)
        file_name = p.name
        if file_name and not file_name.lower().endswith(".cpr"):
            file_name += ".cpr"
        folder = None
        if str(p.parent) not in ("", "."):
            if ".." in p.parent.parts:
                raise ValueError("save_copy name must not contain '..'.")
            if self.project_output_root is None and not p.is_absolute():
                raise ValueError("Configure a project output folder before saving a new project.")
            folder = Path(str(p.parent)) if p.is_absolute() else Path(self.project_output_root) / str(p.parent)
        created = self._ensure_export_directory(session, project, str(folder), what="save") if folder else None
        try:
            destination = project_save_destination(folder if folder else self.project_output_root, file_name,
                                                   next_free=True)
        except BaseException:
            self._remove_created(created)
            raise
        adjusted = None if (folder is None and file_name == name) else {
            "requested": name, "folder_used": str(destination.parent), "name_used": destination.name}
        if destination.name != file_name:
            adjusted = {"requested": name, "folder_used": str(destination.parent), "name_used": destination.name,
                        "reason": f"{file_name!r} already exists there; save_copy never overwrites, so the next free "
                                  "name was used."}
        return destination, adjusted, created

    @staticmethod
    def _remove_created(created: str | None) -> None:
        if not created:
            return
        try:
            Path(created).rmdir()  # only when still empty; same rule as headless_save_copy
        except OSError:
            pass

    def _save_copy_to(self, session, project, destination: Path, allow_foreground_ui: bool,
                      checkpoint: Callable[[], None] | None) -> dict:
            if supports_headless_project_save_copy(project):
                if hasattr(session, "timeout"):
                    session.timeout = max(float(session.timeout), 30.0)
                legacy_result: dict[str, Any] = {
                    "project_id": project.id, "name": destination.name, "status": "unconfirmed", "reopen_verified": False,
                }
                try:
                    copied = save_project_copy_native(session, project, str(destination), checkpoint)
                except BridgeError as exc:
                    legacy_result.update(status="not_submitted" if exc.outcome == "not_submitted" else "unconfirmed", error=str(exc))
                    if exc.request_id is not None:
                        legacy_result["submit_request_id"] = str(exc.request_id)
                    return legacy_result
                legacy_result.update(copied, status="unconfirmed", submit_request_id=copied["request_id"])
                if copied["status"] != "saved_copy":
                    return legacy_result
                fingerprint = project_file_fingerprint(destination, require_cpr_header=False)
                facts = copied.get("copy")
                if (copied.get("dirty_preserved") is not True or copied.get("dialog_path_used") is not False
                        or fingerprint is None or not isinstance(facts, dict)
                        or facts.get("cpr_container_valid") is not True
                        or fingerprint != (facts.get("bytes"), facts.get("sha256"))):
                    legacy_result["error"] = "The native save reported success, but its no-dialog copy and file fingerprint were not verified."
                    return legacy_result
                legacy_result.update(status="saved", file_bytes=fingerprint[0], sha256=fingerprint[1])
                return legacy_result
            if not allow_foreground_ui:
                raise BridgeError("The loaded bridge needs the Save As dialog for save_copy, which is disabled in --background-only mode.")
            return dict(save_project_copy(session, project, destination, checkpoint))

    # ---- Transport & Markers ---------------------------------------------

    def transport_read(self, *, include_markers: bool = False) -> dict:
        """Read playhead position in both musical bar:beat:tick and seconds, locators (f994+), tempo/meter, and optional markers."""
        from .core.host import transport_frames
        with self.mailbox.session() as session:
            project, frame, grid_frame, locator_frame = transport_frames(session, with_positions=True)
            state = read_native_transport(session, frame=frame)
            grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=grid_frame)
            out: dict[str, Any] = {"project_id": project.id, **state}
            self._annotate_seconds(out, state["position_seconds"], grid, tempo)
            native_pos = read_native_transport_positions(session, project, frame=locator_frame)
            if native_pos is not None:
                out["locators_and_punch"] = native_pos
                if "metronome_enabled" in native_pos:
                    out["metronome_enabled"] = native_pos["metronome_enabled"]
            if include_markers:
                try:
                    out["markers"] = read_markers(session)
                except BridgeError as exc:
                    out["markers_error"] = str(exc)
                if project.supports("inspect_marker_tracks"):
                    try:
                        mt = read_marker_tracks(session, project)
                        for tr in mt["tracks"]:
                            for mk in tr["markers"]:
                                if type(mk.get("start_seconds")) in (int, float):
                                    self._annotate_seconds(mk, float(mk["start_seconds"]), grid, tempo)
                        out["marker_tracks"] = mt["tracks"]
                    except BridgeError as exc:
                        out["marker_tracks_error"] = str(exc)
            return out

    def transport_control(
        self,
        action: ExtendedTransportAction | DirectTransportAction,
        *,
        marker_slot: int | None = None,
        position: ProjectPositionSpec | None = None,
        left: ProjectPositionSpec | None = None,
        right: ProjectPositionSpec | None = None,
        seconds: float | None = None,
        left_seconds: float | None = None,
        right_seconds: float | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Control Cubase playback, cursor navigation (musical bar:beat or seconds), locators, markers, cycle, and metronome."""
        with self.mailbox.session() as session:
            if action == "status":
                # Use the same project-bound observation as transport_read,
                # without reading locators or markers this action never returns.
                from .core.host import transport_context
                project, frame, grid_frame = transport_context(session)
                out = {"action": action, "status": "observed", **read_native_transport(session, frame=frame)}
                grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=grid_frame)
                self._annotate_seconds(out, out["position_seconds"], grid, tempo)
                return out
            project = active_project(session)
            turn = _cooperation.current()
            if turn is not None and action in ("play", "stop", "set_position", "set_locators"):
                if turn.takeover:
                    return {**turn.hand_back("transport_control", turn.takeover), "action": action, "project_id": project.id}
                protected = ((action == "play" and turn.cursor_guard is not None and _cooperation.GUARD_OWN_TRANSPORT)
                             or (action == "stop" and turn.watch and turn.recording is False and turn.playing is not None))
                if (protected and not (project.supports("set_transport_playback")
                                       and project.supports("inspect_transport_playback"))):
                    return {**turn.hand_back("transport_control", "native_guard_unsupported"),
                            "action": action, "project_id": project.id}
            if (action in ("play", "stop") and project.supports("set_transport_playback")
                    and project.supports("inspect_transport_playback")):
                from .adapters.transport_ops import scoped_playback
                result, grid_frame = scoped_playback(session, project, action, checkpoint)
                if _cooperation.paused(result):
                    return result
                grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=grid_frame, scoped=True)
                out = dict(result)
                self._annotate_seconds(out, result["position_seconds"], grid, tempo)
                return out
            if action in ("set_position", "set_locators"):
                # Resolve both locators against one native tempo snapshot.
                # Preserve explicit seconds (including 0) and argument validation.
                pairs = ((position, seconds), (left, left_seconds), (right, right_seconds))
                specs = [spec for spec, raw in pairs if raw is None and spec is not None]
                with _batch_scope.fresh_reads():
                    mapped = iter(self._positions_seconds(session, project, specs, None)) if specs else iter(())
                targets = dict(zip(("seconds", "left_seconds", "right_seconds"),
                                   (raw if raw is not None or spec is None else next(mapped) for spec, raw in pairs)))
                res = set_transport_seconds(session, project, action, checkpoint=checkpoint, **targets)
                if res.get("status") == "refused" and "record" not in str(res.get("error") or "").lower():
                    if (hasattr(project, "supports") and project.supports("set_transport_playback")
                            and project.supports("inspect_transport_playback")):
                        from .adapters.transport_ops import playback_move_fallback
                        return playback_move_fallback(session, project, action, res, targets, checkpoint)
                    # No scoped fallback on legacy bridges. Never run blind Stop/Play.
                    res["fallback_unavailable"] = "no_scoped_playback_guard"
                out: dict[str, Any] = dict(res)
                # Native set_* already returns the verified before/after snapshots.
                # Read grid metadata only for results that actually use annotations.
                if isinstance(out.get("position_seconds"), (int, float)):
                    grid_out, tempo_out = read_grid_and_tempo(session, project)
                    self._annotate_seconds(out, float(out["position_seconds"]), grid_out, tempo_out)
                return out
            res = extended_transport(session, action, marker_slot=marker_slot, checkpoint=checkpoint,
                                     expected_root=project.root, project=project)
            out: dict[str, Any] = dict(res)
            if action in ("toggle_cycle", "toggle_metronome") and "project_id" in res:
                # The result is scoped. Bare tempo/grid reads could see a later active project.
                return out
            grid, tempo = read_grid_and_tempo(session, project)
            self._annotate_seconds(out, res["position_seconds"], grid, tempo)
            return out

    def markers_read(self) -> dict:
        with self.mailbox.session() as session:
            active_project(session)
            return read_markers(session)

    def tempo_edit(
        self,
        action: TempoAction,
        *,
        project_id: str | None = None,
        bpm: float | None = None,
        position: ProjectPositionSpec | None = None,
        curve_type: TempoCurveKind | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Edit fixed tempo or add/edit/delete tempo-track nodes at musical positions or seconds (f994+)."""
        with self.mailbox.session() as session:
            project = active_project(session)
            if project_id is not None and project.id != project_id:
                raise BridgeError("The active project changed before tempo setup.")
            proj_tick: float | None = None
            sec: float | None = None
            if position is not None:
                parsed = parse_position(position, allow_seconds=True)
                if isinstance(parsed, ProjectSeconds):
                    sec = parsed.project_seconds
                else:
                    grid = (
                        ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
                        if isinstance(parsed, Position)
                        else None
                    )
                    proj_tick = float(resolve_tick(parsed, grid))
            return edit_tempo(
                session,
                project,
                action,
                bpm=bpm,
                project_tick=proj_tick,
                seconds=sec,
                curve_type=curve_type,
                checkpoint=checkpoint,
            )

    def time_signature_edit(
        self,
        action: TimeSigAction,
        bar: int,
        *,
        numerator: int | None = None,
        denominator: int | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Add, edit, or delete a time-signature event at 1-based musical bar number (f994+)."""
        if type(bar) is not int or bar < 1:
            raise ValueError("bar must be a 1-based positive integer (bar 1 = project start).")
        with self.mailbox.session() as session:
            project = active_project(session)
            exists = "time_signature_event_already_exists_at_bar"
            try:
                out = edit_time_signature(session, project, action, bar - 1, numerator=numerator,
                                          denominator=denominator, checkpoint=checkpoint)
            except PreWriteRefusal as exc:
                if action != "add" or exc.code != exists:
                    raise
                out = {"error": exists}
            if action == "add" and exists in str(out.get("error") or ""):
                # Constraint audit: 'add' where a signature already sits means "make it this" - edit it instead.
                out = dict(edit_time_signature(session, project, "edit", bar - 1, numerator=numerator,
                                               denominator=denominator, checkpoint=checkpoint))
                out["note"] = f"Bar {bar} already had a time signature, so it was edited instead of adding a second one."
            return out

    def markers_edit(
        self,
        action: Literal["read", "create", "edit", "delete"],
        *,
        track: str | None = None,
        marker: str | int | None = None,
        marker_type: MarkerType | None = None,
        start: ProjectPositionSpec | None = None,
        end: ProjectPositionSpec | None = None,
        description: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Read, create, edit, or delete native Position or Cycle markers on Marker Tracks (f994+)."""
        if action == "create" and marker_type == "cycle" and end is None:
            # Live d52b: checked before any track is resolved or created (was: 'Multiple Marker Tracks' first, or a
            # new Marker track made and then the cycle refused).
            raise ValueError("Nothing was written: a cycle marker is a range, so it needs end as well as start "
                             "(e.g. start='1:1', end='3:1' for two bars of 4/4). For a single point use "
                             "marker_type='position' (no end).")
        with self.mailbox.session() as session:
            project = active_project(session)
            if getattr(project, "wire", None):
                from .core.batch_scope import prefetch
                prefetch(session, "inspect_time_grid", f"inspect_marker_tracks:{project.wire}")
            grid, tempo = read_grid_and_tempo(session, project)
            mt = read_marker_tracks(session, project)
            for tr in mt["tracks"]:
                for mk in tr["markers"]:
                    if type(mk.get("start_seconds")) in (int, float):
                        self._annotate_seconds(mk, float(mk["start_seconds"]), grid, tempo)
            if action == "read":
                return mt

            tracks_list = mt["tracks"]
            created_marker_track = None
            asked_track, mt_before = track, bool(tracks_list)

            def _matches(t: dict) -> bool:
                return track in (t.get("track_id"), t.get("track_ref")) or (
                    isinstance(t.get("name"), str) and t["name"].casefold() == str(track).strip().casefold())

            # A track given as an ID (a ref or a dotted track ID) is not a name to give a new Marker track (d4: the
            # model passed '0adc9b7e' and got a Marker track named '0adc9b7e', so 'Sections' never matched after).
            id_like = isinstance(track, str) and bool(re.fullmatch(r"(?:[0-9]+\.)*[0-9a-fA-F]{6,16}", track.strip()))
            if action == "create" and (not tracks_list or (
                    track is not None and not id_like and not any(_matches(t) for t in tracks_list))):
                # Blind r35 / DeepSeek d4: markers were asked for and no Marker track matched (or none exists).
                # Create the Marker track with the asked name and go on; the result says so.
                name = track.strip() if isinstance(track, str) and track.strip() and not id_like else "Markers"
                made = create_tracks(session, project, [TrackSpec(kind="marker", name=name)], checkpoint)
                if made.get("status") != "applied" or not made.get("tracks"):
                    raise BridgeError(f"No Marker Track matched and creating one failed: {made.get('error') or made}")
                created_marker_track = made["tracks"][0]
                known = {t.get("track_ref") for t in tracks_list}
                mt = read_marker_tracks(session, project)
                tracks_list = mt["tracks"]
                new = [t for t in tracks_list if t.get("track_ref") not in known]
                track = str(new[0]["track_id"]) if len(new) == 1 else (None if len(tracks_list) == 1 else name)
            id_fallback = None
            if (track is not None and id_like and len(tracks_list) == 1 and not created_marker_track
                    and not _matches(tracks_list[0])):
                # Regress d4b: an ID that names no Marker track, and the project has exactly one: that one is meant.
                id_fallback = {"given": track, "used": tracks_list[0].get("track_id"), "name": tracks_list[0].get("name")}
                track = None
            if not tracks_list:
                raise BridgeError("No Marker Track exists in the active project. Create one with `tracks_create(tracks=[{\"kind\": \"marker\", \"name\": \"Markers\"}])` and retry.")
            chosen_tr = None
            if track is None:
                if len(tracks_list) == 1:
                    chosen_tr = tracks_list[0]
                else:
                    names = ", ".join(f"{t.get('name')!r} ({t.get('track_id')})" for t in tracks_list[:8])
                    raise ValueError(f"Multiple Marker Tracks exist; specify track: {names}")
            else:
                for t in tracks_list:
                    if track in (t.get("track_id"), t.get("track_ref")) or (
                        isinstance(t.get("name"), str) and t["name"].casefold() == track.strip().casefold()
                    ):
                        chosen_tr = t
                        break
                if chosen_tr is None:
                    names = ", ".join(f"{t.get('name')!r} ({t.get('track_id')})" for t in tracks_list[:8])
                    raise BridgeError(f"No Marker Track matched {track!r}. Marker tracks: {names}.")
            track_ref = str(chosen_tr["track_ref"])

            snapped: dict[str, dict] = {}
            # Tick-first (owner): a musical position goes to Cubase as a project tick (start/end_project_native,
            # build 43+; gated on the build-46 coordinate read); Cubase maps it itself, no seconds round trip.
            native_ticks: dict[str, float] = {}
            send_ticks = tempo is not None and bars_beats_supported(project)

            def _to_sec(spec: ProjectPositionSpec | None, field: str) -> float | None:
                if spec is None:
                    return None
                parsed = parse_position(spec, allow_seconds=True)
                if isinstance(parsed, ProjectSeconds):
                    if tempo is None:
                        return parsed.project_seconds
                    # Marker events live on the musical timeline; the native create/edit verifies the
                    # staged start against the request within 1e-9, so a raw seconds value that the host
                    # re-derives from ticks is refused (live 88320ebe: start=4.0 s ->
                    # marker_stage_or_before_state_unverified, zero write). Snap to the nearest native
                    # tick and ask Cubase for that tick's exact project seconds, like musical positions.
                    applied, snapped[field] = snap_seconds_to_native_tick(
                        parsed.project_seconds, tempo,
                        lambda tick: map_project_ticks(session, project, (tick,))[0])
                    return applied
                tick = resolve_tick(parsed, grid)
                if send_ticks:
                    native_ticks[field] = float(tick)
                    return tempo.tick_to_seconds(float(tick))  # ordering / reporting only; the wire carries the tick
                return map_project_ticks(session, project, (tick,))[0]

            event_ref: str | None = None
            if action in ("edit", "delete"):
                if marker is None:
                    raise ValueError(f"action={action!r} requires marker (event ID, event_ref, or numeric marker_id).")
                matched = []
                for mk in chosen_tr["markers"]:
                    if isinstance(marker, int) and mk.get("marker_id") == marker:
                        matched.append(mk)
                    elif isinstance(marker, str) and (
                        marker in (mk.get("id"), mk.get("event_ref"))
                        or (marker.isdigit() and mk.get("marker_id") == int(marker))
                        or (isinstance(mk.get("description"), str) and mk["description"].casefold() == marker.strip().casefold())
                    ):
                        matched.append(mk)
                if len(matched) == 1:
                    event_ref = str(matched[0]["event_ref"])
                elif len(matched) > 1:
                    raise ValueError(f"Marker {marker!r} is ambiguous; pass exact marker id or event_ref.")
                else:
                    raise BridgeError(f"No marker matched {marker!r} on Marker Track {chosen_tr.get('name')!r}.")

            start_seconds, end_seconds = _to_sec(start, "start"), _to_sec(end, "end")
            # Constraint audit 2 (item 7): a cycle range given end-before-start is swapped, written and reported.
            swapped = None
            if action in ("create", "edit") and marker_type in (None, "cycle"):
                start_seconds, end_seconds, did = swap_range(start_seconds, end_seconds)
                if did:
                    native_ticks = {{"start": "end", "end": "start"}[k]: v for k, v in native_ticks.items()}
                    swapped = {"requested": {"start": start, "end": end, "start_seconds": end_seconds,
                                             "end_seconds": start_seconds},
                               "used": {"start": end, "end": start, "start_seconds": start_seconds,
                                        "end_seconds": end_seconds},
                               "note": f"The cycle end ({start_seconds:.3f} s) was before its start ({end_seconds:.3f} s); "
                                       "start and end were swapped."}
            # A create without marker_type takes the obvious kind: a range is a cycle marker, a point a position marker.
            type_inferred = None
            if action == "create" and marker_type is None:
                marker_type = "cycle" if end_seconds is not None else "position"
                type_inferred = marker_type
            result = mutate_marker(
                session,
                project,
                action,
                track_ref,
                event_ref=event_ref,
                marker_type=marker_type,
                start_seconds=start_seconds,
                end_seconds=end_seconds,
                description=description,
                checkpoint=checkpoint,
                start_tick=native_ticks.get("start"),
                end_tick=native_ticks.get("end"),
            )
            if native_ticks:
                result["sent_as_project_ticks"] = native_ticks
            if snapped:
                result["seconds_snapped_to_native_tick"] = snapped
            if type_inferred:
                result["marker_type_used"] = type_inferred
            if swapped:
                result["swapped_range"] = swapped
            if id_fallback:
                result["track_resolved"] = id_fallback
                result["note"] = (f"{id_fallback['given']!r} is not a Marker track ID; the project's only Marker track "
                                  f"{id_fallback['name']!r} ({id_fallback['used']}) was used.")
            if created_marker_track:
                result["created_marker_track"] = created_marker_track
                result["note"] = ((f"No Marker track was named {asked_track!r}; " if asked_track and mt_before
                                   else "The project had no Marker track; ")
                                  + f"created {created_marker_track.get('name')!r} and added the marker to it.")
            return result

    # ---- Tracks, Parts & Audio Events ------------------------------------

    def tracks_create(
        self,
        tracks: list[TrackSpec],
        *,
        project_id: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        _forget_track_joins()
        with self.mailbox.session() as session:
            project = active_project(session)
            if project_id is not None and project.id != project_id:
                raise BridgeError("The active project changed. Refresh project_overview before creating tracks.")
            result = dict(create_tracks(session, project, tracks, checkpoint))
            buses = [t for t in result.get("tracks") or [] if t.get("requested_kind") in ("group", "fx")]
            if buses:
                # Preparation is local to one sender and one menu. Never activate another project.
                refresh = self._prepare_created_bus_menus(session, project, buses, checkpoint)
                result["routing_refresh"] = refresh
                result["routing_menus_refreshed"] = refresh["status"] == "visible"
                if not result["routing_menus_refreshed"]:
                    result["routing_note"] = ("The channel creation result is independent of menu availability. "
                                              "routing_set refreshes its own source and slot in the current project.")
        if any(_spec_kind(spec) == "midi" for spec in tracks):
            # Live b1103d99: a new MIDI track's output defaults to an MME port, not to an instrument.
            result["midi_output_note"] = (
                "New MIDI tracks output to Cubase's default MIDI port, not to an instrument. To hear them, "
                "route them with midi_routing_set(track=..., destinations=[<instrument track name>]) "
                "(midi_routing_read lists the choices), or compose on an Instrument track instead."
            )
        return result

    @classmethod
    def _prepare_created_bus_menus(cls, session, project, buses, checkpoint):
        # One representative source, independent of the number of new buses. Each subsequent
        # assignment prepares its own menu because eligibility is source- and slot-dependent.
        result = {"status": "on_demand", "scope": "source_and_slot", "menus": []}
        try:
            channels = read_mixer_state(session, project)["channels"]
            source = next((row for row in channels if row.get("role") in ("AudioChannel", "Synth")), None)
            if not source:
                result["reason"] = "no_audio_or_instrument_source"
                return result
            result["channel_id"] = source["id"]
            from collections import Counter
            # Seeing just one old menu item cannot establish visibility of a second namesake.
            requested = Counter(b["name"].strip().casefold() for b in buses)
            actual = Counter(str(c.get("name") or "").strip().casefold() for c in channels
                             if c.get("role") in ("GroupChannel", "FxChannel"))
            menus = [("output", None, buses)]
            fx = [b for b in buses if b["requested_kind"] == "fx"]
            if fx:
                menus.append(("send", 1, fx))
            for kind, number, targets in menus:
                state = read_routing(session, project, source["id"], kind, number, prepare_choices=True,
                                     checkpoint=checkpoint)
                row = {"route": kind, "send_number": number, "menu": state["menu"],
                       "request_id": state.get("menu_request_id"), "visible": [], "unresolved": []}
                result["menus"].append(row)
                for bus in targets:
                    name = bus["name"]
                    normalized = name.strip().casefold()
                    if requested[normalized] > 1 or actual[normalized] > 1:
                        row["unresolved"].append(name)
                        continue
                    try:
                        choice = cls._match_routing_choice(state["choices"], name)
                    except ValueError:
                        row["unresolved"].append(name)
                    else:
                        row["visible"].append({"name": name, "choice_id": choice})
            result["status"] = ("visible" if all(not m["unresolved"] and m["menu"] == "complete"
                                                for m in result["menus"]) else "partial")
        except BridgeError as exc:
            # Creation already completed. A menu problem must never invite a duplicate create.
            result.update(status="unconfirmed", reason=str(exc))
            if exc.request_id is not None:
                result["request_id"] = str(exc.request_id)
        return result

    def track_rename(
        self,
        track: str,
        new_name: str,
        *,
        occurrence_index: int | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Rename a track identified by its current name or project track ID."""
        with self.mailbox.session() as session:
            project = active_project(session)
            if all(project.supports(op) for op in (
                "rename_track_by_ref", "retain_track_rename_by_ref", "undo_track_rename_by_ref",
            )):
                tree = checked(session, f"inspect_project_track_tree:{project.wire}")
                nodes = tree.get("nodes") or []
                identity = self._resolve_track_id(project, {"tree": nodes}, track, occurrence_index=occurrence_index)
                ref = identity[len(project.id) + 1:]
                name = next((node.get("name") for node in nodes if node.get("event_ref") == ref), None)
                if not isinstance(name, str):
                    raise BridgeError("Cubase could not read the current name of the requested track.")
                out = _rename_by_ref(session, project, ref, name, new_name, checkpoint)
                if out.get("error") in _RENAME_SNAPSHOT_REFUSALS and not out.get("result_unknown"):
                    # DeepSeek d4: a refusal that only says "your snapshot is stale" is handled here (fresh read,
                    # one retry), never handed to the model as "re-read and retry".
                    first = {k: out.get(k) for k in ("error", "request_id")}
                    tree = checked(session, f"inspect_project_track_tree:{project.wire}")
                    nodes = tree.get("nodes") or []
                    identity = self._resolve_track_id(project, {"tree": nodes}, track, occurrence_index=occurrence_index)
                    ref = identity[len(project.id) + 1:]
                    node = next((n for n in nodes if n.get("event_ref") == ref), {})
                    name = node.get("name") if isinstance(node.get("name"), str) else name
                    out = _rename_by_ref(session, project, ref, name, new_name, checkpoint)
                    out["retried_after"] = first
                    path = node.get("event_path") if isinstance(node.get("event_path"), list) else []
                    if (out.get("error") in _RENAME_SNAPSHOT_REFUSALS and not out.get("result_unknown")
                            and len(path) == 1 and project.supports("rename_root_track")):
                        # The scoped rename covers MIDI/Instrument/Audio/Group/Folder tracks only (the Marker track
                        # is refused with the same text). A root-level track is renamed by its exact name instead.
                        same = sorted((n.get("event_path") or [0])[0] for n in nodes
                                      if n.get("name") == name and len(n.get("event_path") or []) == 1)
                        by_name = dict(rename_root_track(session, name, new_name,
                                                         occurrence_index=same.index(path[0]) if len(same) > 1 else None,
                                                         checkpoint=checkpoint))
                        by_name.update(track_identity=identity, renamed_via="rename_root_track",
                                       scoped_rename_refused=out.get("error"))
                        out = by_name
                if out.get("status") == "applied" and name.casefold() != new_name.casefold():
                    # Blind r36c: the model kept using the old name right after renaming. It still resolves (same
                    # track) while no other track takes it; say so here.
                    _FORMER_NAMES[(project.id, name.casefold())] = (identity, new_name)
                    _FORMER_NAMES.pop((project.id, new_name.casefold()), None)
                    out["name_now"] = new_name
                    out["note"] = (f"Track and mixer channel are now named {new_name!r} (track_id {identity} unchanged). "
                                   f"The old name {name!r} still finds this track for now; use the new name.")
                return out
            current_name = track
            if track.startswith(project.id + "."):
                rows = checked(session, track_rows_wire(project, "tracks"))
                ref = track[len(project.id) + 1 :]
                node = next((n for n in rows.get("tree") or [] if n.get("event_ref") == ref and n.get("formal_track_compatible")), None)
                if node is None or not isinstance(node.get("name"), str):
                    raise BridgeError("Track ID not found in current project. Refresh project_overview.")
                if node.get("parent_event_ref") and any(
                    n.get("event_ref") == node["parent_event_ref"] and n.get("formal_track_compatible")
                    for n in rows.get("tree") or []
                ):
                    raise BridgeError("Tracks nested inside folders cannot be renamed via rename_root_track.")
                current_name = node["name"]
            return dict(rename_root_track(session, current_name, new_name, occurrence_index=occurrence_index, checkpoint=checkpoint))

    def project_select(
        self,
        *,
        tracks: list[str] | None = None,
        parts: list[str] | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Set native Project track and/or MIDI Part selection, reporting observed membership separately."""
        from .adapters.track_ops import _selection_ids

        if tracks is None and parts is None:
            raise ValueError("Provide tracks (list of track IDs/names) and/or parts (list of MIDI part IDs/names).")
        with self.mailbox.session() as session:
            project = active_project(session)
            rows_wire = track_rows_wire(project, "midi")
            with _batch_scope.fresh_reads():
                rows = checked(session, rows_wire)
            selected_track_refs = rows.get("selected_track_refs")
            if (rows.get("selected_set_complete") is not True or _selection_ids(project, selected_track_refs) is None
                    or rows.get("active_root", project.root) != project.root):
                raise BridgeError("Cubase did not identify the active project's current track selection.")
            # Resolve both inputs before changing either selection. Names and IDs may refer to the same object.
            target_track_refs = None if tracks is None else list(dict.fromkeys(
                self._resolve_track_id(project, rows, track).removeprefix(f"{project.id}.") for track in tracks))
            all_parts = midi_parts(rows, project) if parts is not None else []
            target_parts = None if parts is None else list({p.ref: p for p in (
                self._resolve_part(session, project, all_parts, name) for name in parts)}.values())
            owner_hint = next((part.node["parent_event_ref"] for part in target_parts or all_parts
                               if isinstance(part.node.get("parent_event_ref"), str)
                               and HEX_HANDLE.fullmatch(part.node["parent_event_ref"])), None)
            anchor = target_track_refs or selected_track_refs or ([owner_hint] if owner_hint else None)
            hwnd = resolve_project_hwnd(session, project,
                                        current_track_refs=selected_track_refs, target_track_refs=anchor)
            out: dict[str, Any] = {"project_id": project.id}
            t_res = None

            def read_tracks(result):
                # Legacy replies and pre-write refusals can omit the observed set. Never replay a selection.
                try:
                    with _batch_scope.fresh_reads():
                        actual = checked(session, rows_wire)
                    observed = (_selection_ids(project, actual.get("selected_track_refs"))
                                if actual.get("selected_set_complete") is True
                                and actual.get("active_root", project.root) == project.root else None)
                except BridgeError as exc:
                    observed = None
                    result["read_error"] = str(exc)
                result.update(selected_track_ids=observed, selection_complete=observed is not None,
                              selection_source="project_rows" if observed is not None else "unknown")
                expected = result.get("effective_track_ids", result.get("requested_track_ids"))
                if observed is None or (expected is not None and set(observed) != set(expected)):
                    result["status"] = "incomplete"
                    result.setdefault("error", "Cubase did not confirm the effective track selection.")

            if target_track_refs is not None:
                t_res = select_project_tracks(session, project, selected_track_refs, target_track_refs,
                                              hwnd=hwnd, checkpoint=checkpoint, use_current=True)
                out["track_selection"] = t_res
                if not t_res.get("selection_complete") and not t_res.get("result_unknown"):
                    read_tracks(t_res)
            if target_parts is not None:
                # Track selection itself may move the Part selection. Take the expected set *after* it.
                p_res = {"project_id": project.id, "requested_part_ids": [p.id for p in target_parts],
                         "selected_part_ids": None, "selection_complete": False, "status": "incomplete"}
                skipped = t_res is not None and t_res["status"] == "incomplete"
                try:
                    current = (None if t_res and (t_res.get("result_unknown") or t_res.get("read_error"))
                               else selected_parts(session, all_parts))
                    if skipped:
                        p_res.update(submitted=False, error="Part selection skipped after incomplete track selection.",
                                     selected_part_ids=current, selection_complete=current is not None)
                    elif current is None:
                        p_res.update(submitted=False, error="The current MIDI Part selection is unavailable.")
                    else:
                        current_refs = [part.removeprefix(f"{project.id}.") for part in current]
                        p_res = select_project_midi_parts(session, project, current_refs, target_parts,
                                                         hwnd=hwnd, checkpoint=checkpoint)
                        if not p_res["selection_complete"] and not p_res.get("result_unknown"):
                            observed = selected_parts(session, all_parts)
                            p_res.update(selected_part_ids=observed, selection_complete=observed is not None,
                                         selection_source="project_objects" if observed is not None else "unknown")
                            if observed is None or set(observed) != set(p_res["requested_part_ids"]):
                                p_res["status"] = "incomplete"
                                p_res.setdefault("error", "Cubase did not confirm the MIDI Part selection.")
                except BridgeError as exc:
                    p_res.update(status="incomplete", read_error=str(exc))
                    p_res.setdefault("error", "MIDI Part selection read failed.")
                if (t_res and not skipped and p_res.get("track_selection_preserved") is not True
                        and p_res["status"] != "no_change" and p_res.get("submitted") is not False
                        and not p_res.get("result_unknown") and not p_res.get("read_error")):
                    read_tracks(t_res)
                out["part_selection"] = p_res
            states = {out[k]["status"] for k in ("track_selection", "part_selection") if k in out}
            out["status"] = "incomplete" if "incomplete" in states else "applied" if "applied" in states else "no_change"
            return out

    def tracks_delete(
        self,
        tracks: list[str],
        *,
        content_policy: Literal["refuse_contents", "include_contents", "include_folder_contents"] = "refuse_contents",
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Delete tracks of any kind (Cubase's Remove Selected Tracks; bridge 'remove_tracks_any'), else root MIDI/Folder only."""
        if not tracks:
            raise ValueError("Provide at least one track ID/name to delete.")
        _forget_track_joins()
        with _batch_scope.fresh_reads(), self.mailbox.session() as session:
            project = active_project(session)
            if project.supports("remove_tracks_any") and project.supports("inspect_project_history_tops"):
                return self._tracks_delete_any(session, project, tracks, content_policy, checkpoint)
            rows = checked(session, f"{TRACK_ROWS}:{project.wire}")
            tgt_refs = [
                self._resolve_track_id(project, rows, t).removeprefix(f"{project.id}.")
                for t in tracks
            ]
            targets = set(tgt_refs)
            tree = rows.get("tree")
            unsupported = legacy_undeletable_tracks(tree, tgt_refs)
            if unsupported:
                raise ValueError(
                    "Nothing was deleted or selected. The loaded bridge predates remove_tracks_any, so tracks_delete can only "
                    "remove top-level MIDI and Folder tracks; "
                    "these are not: " + "; ".join(unsupported) + ". Audio, Instrument, Group, FX and other tracks "
                    "need the bridge op remove_tracks_any (cubase_status capabilities.track_delete_any_kind) or Cubase itself. Alternatives: mute the track (mixer_edit), empty it "
                    "(parts_delete / audio_events_delete), or move it out of the way (track_organize)."
                )
            if (
                content_policy == "refuse_contents" and isinstance(tree, list)
                and rows.get("pid") == project.pid and rows.get("thread") == project.thread
                and rows.get("expected_pid") == project.pid and rows.get("active_root") == project.root
                and all(rows.get(flag) is True for flag in (
                    "read_only", "active_root_unchanged", "history_unchanged", "two_track_snapshots_stable",
                    "formal_track_traversal_complete",
                ))
                and any(isinstance(node, dict) and node.get("parent_event_ref") in targets for node in tree)
            ):
                return {
                    "project_id": project.id, "status": "incomplete", "removed_track_ids": [],
                    "preflight": "nonempty_target", "submitted": False, "request_id": str(rows["id"]),
                    "error": "A target track contains content. Use include_contents for MIDI tracks or include_folder_contents for folders to remove it.",
                }
            cur_refs = [r for r in (rows.get("selected_track_refs") or []) if isinstance(r, str)]
            hwnd = resolve_project_hwnd(session, project, current_track_refs=cur_refs, target_track_refs=tgt_refs)
            if set(cur_refs) != targets:
                sel = select_project_tracks(session, project, cur_refs, tgt_refs, hwnd=hwnd, checkpoint=checkpoint)
                if sel["status"] == "incomplete":
                    raise BridgeError(sel.get("error") or "Failed to select target tracks before deleting.")
            return dict(remove_project_tracks(session, project, tgt_refs, content_policy=content_policy, hwnd=hwnd, checkpoint=checkpoint))

    # ---- tracks_delete on every kind (bridge op remove_tracks_any, deploy 16) -------------------------

    def _resolve_track_channels_batch(
        self, session: MailboxSession, project: Project, refs: list[str]
    ) -> dict[str, str]:
        """Resolve Audio/Instrument track refs to mixer channel IDs in ONE read_batch exchange (Build 59)."""
        out: dict[str, str] = {}
        todo: list[str] = []
        for ref in refs:
            cached = _TRACK_CHANNEL_JOIN.get((project.id, ref))
            if cached:
                out[ref] = cached
            elif ref not in todo:
                todo.append(ref)
        if not todo:
            return out
        caps = set(getattr(session, "capabilities", ()) or ())
        if len(todo) > 1 and "read_batch" in caps:
            wires = [f"inspect_project_track_mixer_identity:{project.wire}:track_ref={r}" for r in todo]
            try:
                _, items = _txn.read_items(session, wires)
            except BridgeError:
                items = None
            if items is not None and len(items) == len(todo):
                for ref, rep in zip(todo, items):
                    if (isinstance(rep, dict) and rep.get("ok") is True and rep.get("read_only") is True
                            and rep.get("join_is_native_identity") is True and rep.get("channel_handle_verified") is True
                            and isinstance(rep.get("channel_track_id"), str)):
                        cid = f"{project.id}.{rep['channel_track_id']}"
                        out[ref] = cid
                        _TRACK_CHANNEL_JOIN[(project.id, ref)] = cid
                        _note_track_join(cid, ref)
                return out
        for ref in todo:
            cid = _track_channel_join(session, project, ref)
            if cid:
                out[ref] = cid
                _TRACK_CHANNEL_JOIN[(project.id, ref)] = cid
        return out

    def _delete_channel_map(self, session: MailboxSession, project: Project, tree: list[dict],
                            kinds: dict[str, str], channels: list[dict],
                            only_refs: set[str] | None = None) -> dict[str, dict]:
        """track ref -> mixer channel row. Audio/Instrument through the native track->channel identity; channel
        tracks (Group/FX/VCA) and Sampler tracks by their unique (name, role) in the mixer."""
        tracks = tdel.track_nodes(tree)
        by_id = {ch["id"]: ch for ch in channels}
        out: dict[str, dict] = {}
        ai_refs = [ref for ref, kind in kinds.items()
                   if kind in ("audio", "instrument") and (only_refs is None or ref in only_refs)]
        if _removal.enabled(session):
            resolved = _removal.channel_ids(session, project, ai_refs)
        else:
            resolved = self._resolve_track_channels_batch(session, project, ai_refs) if ai_refs else {}
        for ref, cid in resolved.items():
            if _removal.enabled(session) and (cid not in by_id or by_id[cid].get("role") != tdel.TRACK_CHANNEL_ROLE[kinds[ref]]):
                raise BridgeError("The target no longer matches the current mixer. Refresh project_overview.")
            if cid in by_id:
                out[ref] = by_id[cid]
        by_role_name = {}
        for ch in channels:
            by_role_name.setdefault((ch.get("role"), ch.get("name")), []).append(ch)
        for ref, kind in kinds.items():
            if only_refs is not None and ref not in only_refs:
                continue
            if ref not in resolved and kind in tdel.TRACK_CHANNEL_ROLE:
                role = tdel.TRACK_CHANNEL_ROLE[kind]
                hits = by_role_name.get((role, tracks[ref].get("name")), ())
                if len(hits) == 1:
                    out[ref] = hits[0]
        return out

    def _delete_routing(self, session: MailboxSession, project: Project, channels: list[dict], frame: dict,
                        skip: set[str]) -> dict[str, dict]:
        """channel id -> {name, output, sends} for every routable channel not being deleted."""
        sends = tdel.send_destinations(frame)
        out: dict[str, dict] = {}
        sources = [ch for ch in channels if ch["id"] not in skip and ch.get("role") in
                   ("AudioChannel", "Synth", "SamplerChannel", "GroupChannel", "FxChannel")]
        for view, group in _removal.output_window(session, project, sources):
            for ch in group:
                try:
                    cur = read_routing(view, project, ch["id"], "output").get("current")
                    output = cur.get("name") if isinstance(cur, dict) else None
                except BridgeError:
                    output = None
                native = ch["id"].removeprefix(f"{project.id}.")
                out[ch["id"]] = {"name": ch.get("name"), "output": output,
                                 "sends": [s for s in sends.get(native, []) if s["destination"] not in ("无总线", "No Bus")]}
        return out

    @staticmethod
    def _tempo_fingerprint(session: MailboxSession, project: Project) -> object:
        try:
            grid, tempo = read_grid_and_tempo(session, project)
        except BridgeError:
            return None
        return (grid.describe() if grid is not None else None, tempo.describe() if tempo is not None else None)

    def _removal_refs(self, project: Project, rows: dict, targets: list[str]) -> list[str]:
        """Index one current tree. Keep normal ambiguity, previous-name and error handling."""
        prefix = f"{project.id}."
        by_id, exact, folded = set(), {}, {}
        for row in rows.get("tree") or ():
            ref = row.get("event_ref")
            if row.get("formal_track_compatible") is not True or not isinstance(ref, str) or not HEX_HANDLE.fullmatch(ref):
                continue
            by_id.add(ref)
            name = row.get("name")
            if isinstance(name, str):
                exact.setdefault(name, []).append(ref)
                folded.setdefault(name.casefold(), []).append(ref)
        refs = []
        for target in targets:
            if target.startswith(prefix):
                ref = target[len(prefix):]
                if ref in by_id:
                    refs.append(ref)
                    continue
            else:
                hits = exact.get(target) or folded.get(target.casefold(), ())
                if len(hits) == 1:
                    refs.append(hits[0])
                    continue
            refs.append(self._resolve_track_id(project, rows, target).removeprefix(prefix))
        return refs

    def _tracks_delete_any(self, session: MailboxSession, project: Project, tracks: list[str],
                           content_policy: str, checkpoint: Callable[[], None] | None) -> dict:
        if hasattr(session, "timeout"):
            session.timeout = max(float(session.timeout), 30.0)
        rows_wire = f"{TRACK_ROWS}:{project.wire}"
        opening = _removal.packet(session, project, [rows_wire, _removal.MIXER])
        rows = checked(opening, rows_wire)
        tree = [n for n in rows.get("tree") or [] if isinstance(n, dict)]
        targets = self._removal_refs(project, rows, tracks)
        # Deploy 33 (build 32): Cubase edits while playing; only recording is refused (by the DLL, per op).
        frame = opening.call(_removal.MIXER)
        channels = list(parse_mixer_state(frame, project)["channels"])
        kinds = tdel.classify(tree, channels)
        tracks_by_ref = tdel.track_nodes(tree)
        scope = tdel.scope_refs(tree, targets)
        channel_of = self._delete_channel_map(session, project, tree, kinds, channels, only_refs=scope)
        scoped = {channel_of[r]["id"] for r in scope if r in channel_of}
        inserts: dict[str, list[dict]] = {}
        instruments: dict[str, dict] = {}
        automation: dict[str, Any] = {}
        incomplete_inventory: list[str] = []
        unresolved = [f"{project.id}.{ref}" for ref, kind in kinds.items()
                      if ref in scope and kind in ("audio", "instrument") and ref not in channel_of]
        if scoped and _removal.enabled(session):
            focus = [ch for ch in channels if ch["id"] in scoped]
            inserts, instruments, automation, incomplete_inventory = _removal.contents(session, project, focus)
        elif scoped:
            # Build 59: only inspect insert slots for channels in scope (avoids scanning every channel in the project).
            try:
                for cid in sorted(scoped):
                    for row in read_insert_slots(session, project, cid)["channels"]:
                        if row["channel_id"] in scoped:
                            inserts[row["channel_id"]] = [s for s in row["slots"] if s["state"] == "occupied"]
            except TypeError:
                try:
                    for row in read_insert_slots(session, project)["channels"]:
                        if row["channel_id"] in scoped:
                            inserts[row["channel_id"]] = [s for s in row["slots"] if s["state"] == "occupied"]
                except BridgeError:
                    pass
            except BridgeError:
                pass
            for ref in scope:
                ch = channel_of.get(ref)
                if not ch:
                    continue
                if ch.get("role") == "Synth":
                    try:
                        slot = read_instrument_slots(session, project, ch["id"])["slots"][0]
                        if slot.get("state") == "loaded":
                            instruments[ch["id"]] = slot
                    except (BridgeError, IndexError, KeyError):
                        pass
                if ch.get("role") in ("AudioChannel", "Synth"):
                    points = 0
                    for key in ("volume", "pan", "mute"):
                        try:
                            lane = read_channel_automation_lane(session, project, ch["id"], key, include_preview=False)
                            points += len(lane.get("points") or []) if lane.get("lane_present") else 0
                        except BridgeError:
                            points = -1
                            break
                    automation[ch["id"]] = points if points >= 0 else "not_readable"
                else:
                    automation[ch["id"]] = "not_readable"
        markers: dict[str, int] = {}
        if any(kinds.get(r) == "marker" for r in scope):
            try:
                for mt in read_marker_tracks(session, project)["tracks"]:
                    if isinstance(mt.get("track_ref"), str):
                        markers[mt["track_ref"]] = len(mt.get("markers") or [])
            except (BridgeError, KeyError):
                pass
        p = tdel.plan(tree, kinds, targets, channel_of=channel_of, inserts=inserts, instruments=instruments,
                      automation=automation, markers=markers)
        if p["refusals"]:
            raise ValueError("Nothing was deleted or selected. " + "; ".join(p["refusals"]) + ".")
        for report in p["reports"]:
            ch = channel_of.get(report["track_id"])
            report["track_id"] = f"{project.id}.{report['track_id']}"
            for child in report["child_tracks"]:
                child["track_id"] = f"{project.id}.{child['track_id']}"
                child["parent_track_id"] = f"{project.id}.{child['parent_track_id']}"
            if ch:
                report["channel_id"] = ch["id"]
        base: dict[str, Any] = {"project_id": project.id, "content_policy": content_policy, "will_delete": p["reports"]}
        if p["covered_by_ancestor"]:
            base["included_with_parent_folder"] = {f"{project.id}.{k}": f"{project.id}.{v}" for k, v in p["covered_by_ancestor"].items()}
        if incomplete_inventory:
            base["incomplete_channel_ids"] = incomplete_inventory
        if unresolved:
            base["unresolved_track_ids"] = unresolved
        why = tdel.policy_refusal(p, content_policy)
        if why:
            return {**base, "status": "refused", "submitted": False, "preflight": "nonempty_target",
                    "request_id": str(rows.get("id")), "error": why}
        if (incomplete_inventory or unresolved) and content_policy == "refuse_contents":
            return {**base, "status": "incomplete", "submitted": False, "preflight": "contents_not_readable",
                    "request_id": str(rows.get("id")),
                    "error": "Cubase could not establish that the listed targets are empty. Nothing was selected "
                             "or deleted. Refresh project_overview or use content_policy='include_contents' "
                             "if the tracks and their contents should go."}
        # Who routes or sends into a Group/FX channel that is going away (Cubase re-routes them).
        removed_channels = {channel_of[r]["id"] for r in scope if r in channel_of}
        bus_names = {channel_of[r].get("name") for r in scope if kinds.get(r) in ("group", "fx") and r in channel_of}
        routing_before = self._delete_routing(session, project, channels, frame, removed_channels) if bus_names else {}
        affected = {cid: r for cid, r in routing_before.items()
                    if r["output"] in bus_names or any(s["destination"] in bus_names for s in r["sends"])}
        cur_refs = [r for r in (rows.get("selected_track_refs") or []) if isinstance(r, str)]
        before = _removal.packet(session, project, ["inspect_native_window_controllers", "inspect_time_grid",
                                                     "inspect_project_history_tops"])
        hwnd = resolve_project_hwnd(before, project, current_track_refs=cur_refs, target_track_refs=p["targets"])
        tempo_before = self._tempo_fingerprint(before, project)
        _removal.check_fallback(before)
        tops_before = read_history_tops(before)
        # Measured live (deploy 16): when the selection spans folder levels, Remove Selected Tracks removes only
        # the shallowest selected tracks. So one native removal per level, deepest first; same-level targets in
        # different folders (e.g. a Group and an FX channel, or a nested MIDI track and a Group) go together.
        depth = {r: len(tracks_by_ref[r].get("event_path") or []) for r in p["targets"]}
        batches = [[r for r in p["targets"] if depth[r] == d] for d in sorted(set(depth.values()), reverse=True)]
        results: list[dict] = []
        activation: dict | None = None
        watch = ui_ops.ModalWatch(self._ui_lane(3.0))
        try:
            for batch in batches:
                res = remove_tracks_any(session, project, batch, content_policy=content_policy, hwnd=hwnd,
                                        checkpoint=checkpoint)
                if (res.get("submitted") is not True and res.get("error") in _RECIPIENT_REFUSALS and activation is None
                        and project.supports("ui_activate")):
                    activation = self._activate_project_window(hwnd)
                    if activation.get("activated"):
                        res = remove_tracks_any(session, project, batch, content_policy=content_policy, hwnd=hwnd,
                                                checkpoint=checkpoint)
                results.append(res)
                if res.get("submitted") is not True or res.get("undo_entry_after") in (None, "0", res.get("undo_entry_before")):
                    break
        finally:
            if activation is not None:
                activation["restore"] = self._restore_active_window(activation, hwnd)
            dialogs = watch.stop()
        submitted = [r for r in results if r.get("submitted") is True]
        res = results[-1]
        out: dict[str, Any] = {**base, "status": res["status"], "submitted": bool(submitted),
                               "request_id": (submitted[0] if submitted else res).get("request_id"), "dialogs": dialogs}
        if len(batches) > 1:
            out["batches"] = [{"targets": [f"{project.id}.{r}" for r in b], "request_id": r.get("request_id"),
                               "status": r.get("status")} for b, r in zip(batches, results)]
        if activation is not None:
            out["project_window_activation"] = activation
        if dialogs["unexpected_dialogs"] or dialogs["dialogs_still_open"]:
            out["dialog_note"] = ("A window appeared during deletion. The observer left it untouched. "
                                  "See dialogs.unexpected_dialogs and dialogs.dialogs_still_open.")
            if dialogs["dialogs_still_open"]:
                out.update(busy=True, reason="modal_dialog_open",
                           needs_user="Leave this dialog to the user. Check the deletion result before resuming.")
        if not submitted:
            err = res.get("error")
            if err in _RECIPIENT_REFUSALS:
                err = (f"{err}: Cubase's Project window is not its active window (a MixConsole, editor or plug-in window "
                       "was used last) and it could not be made active from inside Cubase. Nothing was deleted.")
            out.update(error=err, selection_restored=res.get("selection_restored"), native=res.get("native"))
            return out
        # Independent re-read (Cubase may finish settling the view just after the command returns).
        removed_refs = sorted({x for r in submitted for x in (r.get("removed_refs") or [])}) or sorted(scope)
        vanishable = sorted({x for r in submitted for x in ((r.get("native") or {}).get("vanished_container_refs") or
                             (r.get("preview") or {}).get("vanishable_container_refs") or []) if isinstance(x, str)})
        incomplete_batches = len(submitted) < len(batches)
        check: dict = {}
        tree_after: list[dict] = []
        for _ in range(12):
            rows_after = checked(session, rows_wire)
            tree_after = [n for n in rows_after.get("tree") or [] if isinstance(n, dict)]
            check = tdel.verify_removed(tree, tree_after, removed_refs, vanishable)
            if check["verified"]:
                break
            time.sleep(0.25)
        gone_scope = scope.intersection(removed_refs)
        post = [_removal.MIXER, "inspect_project_history_tops"]
        if tempo_before is not None:
            post.append("inspect_time_grid")
        after = _removal.packet(session, project, post)
        mixer_after = read_mixer_state(after, project)
        channels_after = list(mixer_after["channels"])
        expected_channels = [(channel_of[r].get("name"), channel_of[r].get("role")) for r in gone_scope if r in channel_of]
        mixer_check = tdel.channel_diff(channels, channels_after, expected_channels)
        tops_after = read_history_tops(after)
        entries = len(submitted)
        history_ok = (tops_after["undo_entry"] not in (None, "0", tops_before["undo_entry"])
                      and tops_after["redo_entry"] in (None, "0")
                      and submitted[-1].get("undo_entry_after") in (None, tops_after["undo_entry"])
                      and all(a.get("undo_entry_after") == b.get("undo_entry_before") for a, b in zip(submitted, submitted[1:])))
        tempo_same = None if tempo_before is None else tempo_before == self._tempo_fingerprint(after, project)
        _removal.check_fallback(after)
        rerouted = []
        if affected:
            frame_after = mixer_raw_of(mixer_after) or session.call(_removal.MIXER)
            affected_channels = [ch for ch in channels_after if ch["id"] in affected]
            after_routing = self._delete_routing(session, project, affected_channels, frame_after, set())
            for cid, before in affected.items():
                now = after_routing.get(cid, {})
                rerouted.append({"channel_id": cid, "name": before["name"],
                                 "output_before": before["output"], "output_after": now.get("output"),
                                 "sends_before": before["sends"], "sends_after": now.get("sends")})
        removed_names = [{"track_id": f"{project.id}.{r}", "name": tracks_by_ref[r].get("name"), "kind": kinds.get(r, "other")}
                         for r in removed_refs if r in tracks_by_ref]
        _forget_channel_ids({channel_of[r]["id"] for r in gone_scope if r in channel_of})
        verified = check["verified"] and mixer_check["verified"] and history_ok and not incomplete_batches
        out.update(
            status="applied" if verified else "unverified",
            removed=removed_names,
            verification={"native_effect_verified": all(r["status"] == "applied" for r in submitted),
                          "tree_reread": check, "mixer_channels": mixer_check, "history_entries_added": entries,
                          "one_new_history_entry_per_level": history_ok, "tempo_map_unchanged": tempo_same},
            routing_changes=rerouted,
            undo=({"tool": "undo_edit", "scope": "track_removal", "request_id": out["request_id"],
                   "note": "Undoes exactly this delete through Cubase's history (" + str(entries) + " step(s)) and "
                           "re-reads the tracks; restored tracks may get new IDs."} if history_ok else None),
        )
        unproven = [r for r in submitted if r["status"] != "applied"]
        if verified and unproven and all(tdel.selection_follow_only(r.get("native") or {}, tree_after) for r in unproven):
            # Blind r31: the native proof failed only because Cubase selected the Folder track next to the removed one.
            out["verification"]["native_unverified_reason"] = "selection_follow_onto_folder"
            out["verification"]["native_note"] = (
                "Cubase moved the selection to a neighbouring Folder track after the removal, which changes that "
                "Folder's selected flag; the native strict comparison counts that as a difference. Tracks, channels "
                "and history were verified independently above.")
        if bus_names and not affected:
            out["routing_note"] = "No other channel routed or sent to the deleted Group/FX channel(s)."
        if any(kinds.get(r) == "vca" for r in gone_scope):
            out["vca_note"] = "Channels linked to a deleted VCA fader are released by Cubase; links are not readable here."
        if not verified:
            out["error"] = ((res.get("error") or "A later folder level was not removed.") if incomplete_batches else
                            res.get("error") or ("Cubase ran Remove Selected Tracks, but the independent re-read did not "
                                                 "match exactly; see verification. Use undo_edit(scope='track_removal')."))
        if history_ok and out["request_id"]:
            self._track_removals[str(out["request_id"])] = {
                "project_id": project.id, "undo_before": tops_before["undo_entry"], "undo_after": tops_after["undo_entry"],
                "steps": entries, "redo_after_full_undo": submitted[0].get("undo_entry_after"),
                "signature": tdel.signature(tree, kinds),
                "channels": sorted(((c.get("name"), c.get("role")) for c in channels), key=str),
                "removed": removed_names,
            }
        return out

    def _activate_project_window(self, hwnd: str) -> dict:
        """Make the Project window Cubase's active window from inside Cubase (UI lane SetActiveWindow)."""
        lane = self._ui_lane(3.0)
        try:
            prev = lane.call("ui_active_window").get("active_window")
            reply = lane.call(f"ui_activate:{hwnd}")
        except (BridgeError, OSError, ValueError) as exc:
            return {"activated": False, "error": str(exc)}
        return {"activated": reply.get("ok") is True, "previous_active_window": prev, "project_window": hwnd,
                "cubase_was_foreground": reply.get("cubase_was_foreground"),
                "foreground_changed": reply.get("foreground_changed_by_call")}

    def _restore_active_window(self, activation: dict, hwnd: str) -> dict:
        prev = activation.get("previous_active_window")
        if not activation.get("activated") or not prev or prev in ("0", hwnd):
            return {"restored": None, "note": "nothing to restore"}
        try:
            reply = self._ui_lane(3.0).call(f"ui_activate:{prev}")
        except (BridgeError, OSError, ValueError) as exc:
            return {"restored": False, "error": str(exc)}
        return {"restored": reply.get("ok") is True, "window": prev, **({} if reply.get("ok") else {"error": reply.get("error")})}

    def undo_track_removal(self, request_id: str, checkpoint: Callable[[], None] | None = None) -> dict:
        """Undo one tracks_delete through Edit|Undo, proven by history tokens and a structural re-read."""
        rec = self._track_removals.get(str(request_id))
        if rec is None:
            raise ValueError("No tracks_delete with this request_id in this server session. Use undo_edit(scope='project_undo') "
                             "to undo Cubase's last step instead.")
        with self.mailbox.session() as session:
            project = active_project(session)
            if project.id != rec["project_id"]:
                raise BridgeError("The active project is not the one the tracks were deleted from; switch back first.")
            tops = read_history_tops(session)
            if tops["undo_entry"] != rec["undo_after"]:
                raise ValueError("Nothing was undone: Cubase's history moved on after this delete (later edits sit on "
                                 "top). Undo those first, or use undo_edit(scope='project_undo') step by step.")
            dispatched: dict = {}
            for _ in range(int(rec.get("steps", 1))):
                dispatched = dispatch_project_undo_redo(session, "undo", checkpoint)
                time.sleep(0.15)
            restored, tree, kinds = False, [], {}
            for _ in range(16):
                tops = read_history_tops(session)
                rows = checked(session, f"{TRACK_ROWS}:{project.wire}")
                tree = [n for n in rows.get("tree") or [] if isinstance(n, dict)]
                channels = list(read_mixer_state(session, project)["channels"])
                kinds = tdel.classify(tree, channels)
                redo_expected = rec.get("redo_after_full_undo") or rec["undo_after"]
                restored = (tops["undo_entry"] == rec["undo_before"] and tops["redo_entry"] == redo_expected
                            and tdel.signature(tree, kinds) == rec["signature"]
                            and sorted(((c.get("name"), c.get("role")) for c in channels), key=str) == rec["channels"])
                if restored:
                    break
                time.sleep(0.25)
            names = {r["name"] for r in rec["removed"]}
            back = [{"track_id": f"{project.id}.{ref}", "name": n.get("name"), "kind": kinds.get(ref, "other")}
                    for ref, n in tdel.track_nodes(tree).items() if n.get("name") in names]
            if restored:
                self._track_removals.pop(str(request_id), None)
            return {"status": "applied" if restored else "unverified", "scope": "track_removal",
                    "undo_request_id": dispatched.get("request_id"), "restored_tracks": back,
                    "history_back_to_pre_delete_top": tops["undo_entry"] == rec["undo_before"],
                    "structure_and_channels_identical": restored,
                    **({} if restored else {"error": "Edit|Undo ran, but the tracks/channels did not re-read exactly as "
                                                     "before the delete; inspect with project_overview."})}

    def tracks_group_to_folder(
        self,
        tracks: list[str],
        *,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Move one or more root MIDI/Instrument/Audio/Folder tracks into a new Folder track (auto-selects targets)."""
        if not tracks:
            raise ValueError("Provide at least one root track ID/name to group into a Folder.")
        with self.mailbox.session() as session:
            project = active_project(session)
            rows = checked(session, track_rows_wire(project, "tracks"))
            hwnd = resolve_project_hwnd(session, project)
            tgt_refs = [
                self._resolve_track_id(project, rows, t).removeprefix(f"{project.id}.")
                for t in tracks
            ]
            cur_refs = [r for r in (rows.get("selected_track_refs") or []) if isinstance(r, str)]
            if set(cur_refs) != set(tgt_refs):
                sel = select_project_tracks(session, project, cur_refs, tgt_refs, hwnd=hwnd, checkpoint=checkpoint)
                if sel["status"] == "incomplete":
                    raise BridgeError(sel.get("error") or "Failed to select target tracks before folder grouping.")
            return dict(group_selected_tracks_to_folder(session, project, tgt_refs, hwnd=hwnd, checkpoint=checkpoint))

    def track_organize(
        self,
        action: Literal[
            "read_channel_configuration", "set_channel_configuration",
            "read_palette", "read_color", "set_color", "move_to_folder", "reorder",
            "show_used_automation", "expand_automation", "collapse_automation",
            "expand_folder", "collapse_folder",
        ],
        *,
        track: str | None = None,
        tracks: list[str] | None = None,
        palette_index: int | None = None,
        target_folder: str | None = None,
        before_track: str | None = None,
        scope: Literal["selection", "tracks", "all"] | None = None,
        channel_configuration: Literal["mono", "stereo"] | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Organize tracks or change automation/folder visibility in the Project window."""
        view_actions = {
            "show_used_automation": "show_used",
            "expand_automation": "show_automation",
            "collapse_automation": "hide_automation",
            "expand_folder": "expand_folder",
            "collapse_folder": "collapse_folder",
        }
        if action in view_actions:
            return self._set_track_visibility(view_actions[action], track, tracks, scope, checkpoint)
        if action in ("read_channel_configuration", "set_channel_configuration"):
            from .core.channel_configuration import configure
            writing = action == "set_channel_configuration"
            if writing and channel_configuration not in ("mono", "stereo"):
                raise ValueError("Pass channel_configuration='mono' or 'stereo'.")
            with self.mailbox.session() as session:
                project = active_project(session)
                return configure(self, session, project, track, tracks, scope,
                                 channel_configuration if writing else None, checkpoint)
        with self.mailbox.session() as session:
            project = active_project(session)
            if action == "read_palette":
                return read_track_color_palette(session, project)
            rows = checked(session, track_rows_wire(project, "tracks"))
            if action == "set_color":
                if track is None or palette_index is None:
                    raise ValueError("action='set_color' requires track and palette_index (0..511).")
                tid = self._resolve_track_id(project, rows, track)
                try:
                    return set_track_color(session, project, tid.removeprefix(f"{project.id}."), palette_index, checkpoint)
                except PreWriteRefusal as exc:
                    # Cubase already checks its own palette. Fetch choices only for a confirmed invalid index
                    # (or the legacy bridge's combined error), never for each successful color assignment.
                    if exc.code not in ("track_color_palette_index_out_of_range",
                                        "qualified_attached_track_and_existing_palette_choice_required"):
                        raise
                    try:
                        count = read_track_color_palette(session, project)["choice_count"]
                    except (BridgeError, KeyError, TypeError, AttributeError):
                        count = 0
                    if count and palette_index >= count:
                        raise PreWriteRefusal(exc.operation, exc.code,
                            f"This project has {count} colours. Use palette_index 0..{count-1}.",
                            exc.request_id, exc.reply) from exc
                    raise
            if action == "read_color":
                targets = ([track] if track else []) + list(tracks or [])
                if not targets:
                    raise ValueError("Provide track or tracks for read_color.")
                tids = dict.fromkeys(self._resolve_track_id(project, rows, t) for t in targets)
                items = []
                for tid in tids:
                    ref = tid.removeprefix(f"{project.id}.")
                    found = session.call(f"inspect_project_track_color:{project.wire}:track_ref={ref}")
                    match = (found.get("ok") is True and found.get("track_ref") == ref
                             and found.get("two_reads_stable") is True)
                    if match:
                        items.append({"track_id": tid, "status": "read",
                                      "palette_index": found.get("palette_index") if found.get("index_available") else None,
                                      "color_override": found.get("color_override_property_present"),
                                      "custom_color": found.get("custom_color_property_present")})
                    else:
                        items.append({"track_id": tid, "status": "incomplete",
                                      "error": found.get("error") or "Cannot verify target color."})
                return {"project_id": project.id, "results": items, "scope": "assigned_palette_not_inherited_rgb",
                        "status": "read" if all(x["status"] == "read" for x in items) else "incomplete"}
            if not tracks:
                raise ValueError(f"action={action!r} requires a non-empty tracks list.")
            t_refs = [self._resolve_track_id(project, rows, t).removeprefix(f"{project.id}.") for t in tracks]
            b_ref = (
                self._resolve_track_id(project, rows, before_track).removeprefix(f"{project.id}.")
                if before_track is not None
                else None
            )
            if action == "move_to_folder":
                f_ref = (
                    self._resolve_track_id(project, rows, target_folder, allowed_families=("native_folder_track",)).removeprefix(f"{project.id}.")
                    if target_folder is not None
                    else None
                )
                try:
                    return move_tracks_to_folder(session, project, t_refs, f_ref, before_ref=b_ref, checkpoint=checkpoint)
                except PreWriteRefusal as exc:
                    # d58py (d11 + live): the bridge's track-move plan only moves tracks whose native type it has
                    # verified (audio, MIDI, instrument, folder); FX/Group channel tracks are refused with this code.
                    # That is the bridge's limit (a native change), not a Cubase rule - name it and the way on.
                    verified = ("native_audio_track_event", "native_midi_track_event",
                                "native_instrument_track_event", "native_folder_track")
                    fam = {n.get("event_ref"): n.get("native_class_family") for n in rows.get("tree") or []
                           if isinstance(n, dict)}
                    other = [name for name, ref in zip(tracks, t_refs) if fam.get(ref) not in verified]
                    if exc.code != "known_track_subtrees_and_valid_insertion_point_required" or not other:
                        raise
                    raise PreWriteRefusal(exc.operation, exc.code, (
                        f"{', '.join(map(str, other))}: this bridge moves only audio, MIDI, instrument and folder tracks "
                        "(on Build 58+, FX/Group/VCA/Sampler/Marker tracks also move into user folders, while system "
                        "I/O buses and Cubase's built-in 'FX/Group Channels' system folders cannot be moved/targeted). "
                        "Move eligible tracks into a user Folder track."), exc.request_id, exc.reply) from None
            return reorder_tracks(session, project, t_refs, before_ref=b_ref, checkpoint=checkpoint)

    def _set_track_visibility(
        self,
        action: str,
        track: str | None,
        tracks: list[str] | None,
        scope: Literal["selection", "tracks", "all"] | None,
        checkpoint: Callable[[], None] | None,
    ) -> dict:
        targets = ([track] if track is not None else []) + (tracks or [])
        resolved_scope = scope or ("tracks" if targets else "selection")
        if resolved_scope == "tracks" and not targets:
            raise ValueError("scope='tracks' needs track or tracks.")
        if targets and resolved_scope != "tracks":
            raise ValueError("To name tracks, omit scope or use scope='tracks'. Use scope='selection' or 'all' without track names.")

        with self.mailbox.session() as session:
            project = active_project(session)
            wire = f"track_view_visibility:{project.wire}:action={action}:scope={resolved_scope}"
            prefix = f"{project.id}."
            if targets:
                refs: set[str] = set()
                rows = None
                for target in targets:
                    if target.startswith(prefix) and HEX_HANDLE.fullmatch(target[len(prefix):]):
                        refs.add(target[len(prefix):])
                        continue
                    if rows is None:
                        rows = checked(session, track_rows_wire(project, "tracks"))
                    refs.add(self._resolve_track_id(project, rows, target).removeprefix(prefix))
                wire += ":tracks=" + ",".join(sorted(refs, key=lambda ref: int(ref, 16)))

            reply = checked(session, wire, writes=True, checkpoint=checkpoint)
            out = {key: reply[key] for key in (
                "status", "track_count", "native_command", "native_result", "view_confirmed", "error"
            ) if key in reply}
            if "results" in reply:
                out["results"] = [
                    {"track_id": prefix + row["track_ref"], **{key: value for key, value in row.items() if key != "track_ref"}}
                    for row in reply["results"]
                ]
            return {"scope": resolved_scope, **out}

    def parts_glue(
        self,
        parts: list[str],
        *,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Glue 2 or more same-track MIDI parts into one merged part (64 per native exchange; more are glued in
        chunks: the merged part plus the next 63)."""
        if len(parts) < 2:
            raise ValueError("Provide at least 2 same-track MIDI parts to glue.")
        with self.mailbox.session() as session:
            pending = list(parts)
            first: list[str] = pending[:GLUE_MAX_PER_EXCHANGE]
            del pending[:GLUE_MAX_PER_EXCHANGE]
            results: list[dict] = []
            while True:
                project, all_parts = current_midi_parts(session)
                resolved = [self._resolve_part(session, project, all_parts, p) for p in first]
                hwnd = resolve_project_hwnd(session, project)
                cur_sel = selected_parts(session, all_parts)
                cur_part_refs = [pid.removeprefix(f"{project.id}.") for pid in (cur_sel or [])]
                if set(cur_part_refs) != {p.ref for p in resolved}:
                    sel = select_project_midi_parts(
                        session, project, cur_part_refs, resolved, hwnd=hwnd, checkpoint=checkpoint
                    )
                    if sel["status"] == "incomplete":
                        raise BridgeError(sel.get("error") or "Failed to select target MIDI parts before gluing.")
                out = glue_midi_parts(session, project, resolved, hwnd, checkpoint)
                results.append(out)
                if out.get("status") != "applied" or not pending:
                    break
                first = [out["merged_part_id"], *pending[:GLUE_MAX_PER_EXCHANGE - 1]]
                del pending[:GLUE_MAX_PER_EXCHANGE - 1]
            if len(results) == 1:
                return results[0]
            last = results[-1]
            return {**last, "source_part_ids": list(parts), "native_exchanges": len(results), "undo_steps": len(results),
                    "chunks": [{k: r.get(k) for k in ("request_id", "status", "merged_part_id", "error")} for r in results],
                    **({"status": "incomplete"} if last.get("status") != "applied" and len(results) > 1 else {})}

    @_pressure.observed
    @_cooperation.direct_edit
    def part_create(
        self,
        name: str,
        start: ProjectPositionSpec,
        end: ProjectPositionSpec,
        *,
        track: str | None = None,
        allow_overlap: bool = True,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        parsed_start = parse_position(start, allow_seconds=True)
        parsed_end = parse_position(end, allow_seconds=True)
        with self.mailbox.session() as session:
            project = active_project(session)
            res = create_midi_part(
                session, project, track, name, parsed_start, parsed_end, allow_overlap, checkpoint,
                resolve_track=lambda rows, target: self._resolve_track_id(
                    project, rows, target, allowed_families=("native_midi_track_event", "native_instrument_track_event")
                ),
            )
            return dict(res)

    def part_edit(
        self,
        part: str | None,
        action: PartEditAction,
        position: ProjectPositionSpec,
        *,
        crossing_note_policy: CrossingNotePolicy | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Move, resize_left, resize_right, slip, stretch_left, stretch_right, or split an existing MIDI Part."""
        parsed = parse_position(position, allow_seconds=True)
        with self.mailbox.session() as session:
            project = active_project(session)
            needs_grid = isinstance(parsed, Position)
            rows, grid = project_track_grid(session, project, needs_grid, view="midi")
            all_parts = midi_parts(rows, project)
            target_part = self._resolve_part(session, project, all_parts, part)
            if isinstance(parsed, ProjectSeconds):
                target_sec = parsed.project_seconds
            else:
                tick = resolve_tick(parsed, grid)
                target_sec = map_project_ticks(session, project, (tick,))[0]
            if action == "split":
                if project.supports("reconcile_midi_part_split"):
                    # Ticket 0 (1c8a+/623-op): p0_split::edit is 100% background-safe without Project Window focus or UI selection!
                    policy: CrossingNotePolicy = crossing_note_policy or "split"
                    res = split_midi_part(
                        session, target_part, None, target_sec, checkpoint, crossing_note_policy=policy
                    )
                else:
                    hwnd = resolve_project_hwnd(session, project)
                    cur_sel = selected_parts(session, all_parts)
                    cur_part_refs = [pid.removeprefix(f"{project.id}.") for pid in (cur_sel or [])]
                    if cur_part_refs != [target_part.ref]:
                        sel = select_project_midi_parts(
                            session, project, cur_part_refs, [target_part], hwnd=hwnd, checkpoint=checkpoint
                        )
                        if sel["status"] == "incomplete":
                            raise BridgeError(sel.get("error") or "Failed to select target MIDI part before splitting.")
                    res = split_midi_part(
                        session, target_part, hwnd, target_sec, checkpoint, crossing_note_policy=crossing_note_policy
                    )
            else:
                res = edit_midi_part(session, target_part, action, target_sec, checkpoint)
            out = dict(res)
            if grid is None:
                grid, tempo = read_grid_and_tempo(session, project)
            else:
                _, tempo = read_grid_and_tempo(session, project)
            if out.get("accepted_seconds") is not None:
                self._annotate_seconds(out, out["accepted_seconds"], grid, tempo)
            return out

    def parts_batch_move(
        self,
        parts: list[str],
        mode: Literal["move", "slip"] = "move",
        *,
        delta_beats: float | None = None,
        delta_seconds: float | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Move or slip MIDI Parts together (chunks of 8 in one transaction) by delta_beats or explicit delta_seconds (background-safe)."""
        if (delta_beats is None) == (delta_seconds is None):
            raise ValueError("Provide exactly one of delta_beats or delta_seconds.")
        with self.mailbox.session() as session:
            project, all_parts = current_midi_parts(session)
            resolved = [self._resolve_part(session, project, all_parts, p) for p in parts]
            if delta_seconds is not None:
                d_sec = float(delta_seconds)
            else:
                assert delta_beats is not None
                grid, tempo = read_grid_and_tempo(session, project)
                if grid is None or tempo is None:
                    raise BridgeError("Could not read project tempo/grid to convert delta_beats to seconds.")
                # Convert relative beats at the first target part's start position using exact project tempo map
                ep = session.call(
                    f"inspect_midi_part_endpoint_frames:{project.wire}:part_paths={resolved[0].path}:scope=part_bounds"
                )
                ref_sec = (((ep.get("parts") or [{}])[0].get("Part_start") or {}).get("native_inverse_scalar") or {}).get("value")
                base_tick = tempo.seconds_to_tick(float(ref_sec)) if type(ref_sec) in (int, float) else 0.0
                target_tick = base_tick + float(delta_beats) * grid.ppq
                secs = map_project_ticks(session, project, (base_tick, target_tick))
                d_sec = secs[1] - secs[0]
            return dict(batch_delta_midi_parts(session, project, resolved, mode, d_sec, checkpoint))

    def part_duplicate(
        self,
        source_part: str | None,
        start: PositionSpec | list[PositionSpec] | None,
        *,
        target_track: str | None = None,
        name: str | None = None,
        include_controls: bool = True,
        allow_overlap: bool = True,
        repeat: Repeat | dict | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Duplicate a MIDI Part (with all notes and optional CCs) to a new musical start position (and optional track)."""
        if isinstance(repeat, dict):
            repeat = Repeat.model_validate(repeat)
        if repeat is not None or isinstance(start, list):
            return self._part_duplicate_many(source_part, start, repeat, target_track=target_track, name=name,
                                             include_controls=include_controls, allow_overlap=allow_overlap,
                                             checkpoint=checkpoint)
        if start is None:
            raise ValueError("part_duplicate needs start (or repeat).")
        from .core.part_duplicate import populate, read_music
        parsed_start = parse_musical_position(start)
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid = ScoreGrid.from_native(native_grid)
            src = self._resolve_part(session, project, midi_parts(rows, project), source_part)
            dest_track_id = (
                self._resolve_track_id(
                    project, rows, target_track, allowed_families=("native_midi_track_event", "native_instrument_track_event")
                )
                if target_track is not None
                else f"{project.id}.{src.node['parent_event_ref']}"
            )
            new_name = name or f"{src.node.get('name') or 'MIDI Part'} (Copy)"

            music = read_music(session, src, include_controls).at(resolve_tick(parsed_start, grid))
        receipt = {
            "source_part_id": src.id,
            "target_track_id": dest_track_id,
            "name": new_name,
            "start_position": format_tick_position(grid, music.start)["formatted"],
            "end_position": format_tick_position(grid, music.end)["formatted"],
        }
        created = self.part_create(new_name, ProjectTick(project_tick=music.start), ProjectTick(project_tick=music.end),
                                   track=dest_track_id, allow_overlap=allow_overlap, checkpoint=checkpoint)
        return populate(self, created, receipt, music, include_controls, checkpoint)

    def parts_delete(
        self,
        parts: list[str],
        *,
        include_contents: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Delete one or more MIDI parts (by ID or unique name). Set include_contents=true for non-empty parts."""
        if not parts:
            raise ValueError("Provide at least one MIDI part ID or name to delete.")
        with self.mailbox.session() as session:
            project, all_parts = current_midi_parts(session)
            resolved = [self._resolve_part(session, project, all_parts, p) for p in parts]
            return dict(delete_midi_parts(session, project, resolved, include_contents=include_contents, checkpoint=checkpoint))

    def audio_event_read(self, event: str) -> dict:
        """Read an audio event's exact geometry (musical + seconds) and source WAV paths."""
        with self.mailbox.session() as session:
            project = active_project(session)
            from .core.host import require_ok
            scope = _batch_scope.current()
            if (scope is None or scope.per_call or _batch_scope.needs_fresh_reads()
                    or not project.supports("audio_geometry_detail_v1")):
                scope = None
            hint = scope.audio_paths.get(event) if scope and event.startswith(project.id + ".") else None
            with _batch_scope.fresh_reads():
                if hint:
                    # The native reader checks both the full path and event ID twice. Only the
                    # hint is reused. The existing full-graph fallback can relocate a moved ID.
                    frames = []
                    detail = read_audio_event(session, project, list(hint), event.rsplit(".", 1)[1], _grid_out=frames)
                    native_grid = frames[0] if frames else None
                else:
                    wire = f"inspect_project_track_tree:{project.wire}"
                    tree, native_grid = read_with_grid(session, project, wire)
                    require_ok(tree, wire, writes=False)
                    if tree.get("active_root", project.root) != project.root:
                        raise BridgeError("The active project changed during the audio event lookup.")
                    nodes = self._audio_event_nodes(tree.get("nodes") or [])
                    path, ref = self._match_audio_event(project, event, nodes)
                    if scope is not None:
                        scope.audio_paths = {project.id + "." + n["event_ref"]: tuple(n["event_path"]) for n in nodes}
                    detail = read_audio_event(session, project, path, ref)
                grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=native_grid)
            out: dict[str, Any] = dict(detail)
            out.pop("state_token", None)
            if grid is not None and tempo is not None:
                out["start_position"] = format_tick_position(grid, tempo.seconds_to_tick(detail["project_start_seconds"]))["formatted"]
                out["end_position"] = format_tick_position(grid, tempo.seconds_to_tick(detail["project_end_seconds"]))["formatted"]
            at = compact_position(grid, tempo, seconds=detail.get("project_start_seconds"))
            if at:
                out["at"] = at
            return out

    def _part_duplicate_many(self, source_part: str | None, start, repeat: Repeat | None, *, target_track: str | None,
                             name: str | None, include_controls: bool, allow_overlap: bool,
                             checkpoint: Callable[[], None] | None) -> dict:
        """Several copies of one MIDI Part (start list or repeat): one verified copy after another, stop at the first
        failure, then an independent re-read of the destination track."""
        ignored_repeat = None
        if isinstance(start, list) and repeat is not None:
            # d58py (d11): a start list with a stray repeat/every - the list names every copy, so it wins.
            ignored_repeat, repeat = "repeat was ignored: the start list names every copy.", None
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid = ScoreGrid.from_native(native_grid)
            src = self._resolve_part(session, project, midi_parts(rows, project), source_part)
            dest_track_id = (self._resolve_track_id(project, rows, target_track,
                                                    allowed_families=("native_midi_track_event", "native_instrument_track_event"))
                             if target_track is not None else f"{project.id}.{src.node['parent_event_ref']}")
        axis = TimeAxis(grid)
        if repeat is not None:
            bounds = self.core.read_midi_notes(src.id, "part").get("part_bounds") or {}
            if start is None:
                if "project_start_tick" not in bounds:
                    raise BridgeError("Could not read the source MIDI Part's start.")
                first, skip = float(bounds["project_start_tick"]), True
            else:
                first, skip = float(resolve_tick(parse_musical_position(start), grid)), False
            until = float(resolve_tick(parse_musical_position(repeat.until), grid)) if repeat.until is not None else None
            if parse_length(repeat.every).unit == "s":
                raise ValueError("MIDI Part copies step in musical time: give every in beats, bars or ticks.")
            ticks = placements(axis, first, repeat.every, repeat.count, until, skip_first=skip)
        else:
            if not start:
                raise ValueError("The start list is empty.")
            if len(start) > MAX_PLACEMENTS:
                raise ValueError(f"At most {MAX_PLACEMENTS} copies per call.")
            ticks = [float(resolve_tick(parse_musical_position(p), grid)) for p in start]
        created: list[dict] = []
        stopped = None
        for i, t in enumerate(ticks):
            tick = int(t) if float(t).is_integer() else t
            try:
                if checkpoint is not None:
                    checkpoint()
                res = self.part_duplicate(src.id, ProjectTick(project_tick=tick), target_track=dest_track_id, name=name,
                                          include_controls=include_controls, allow_overlap=allow_overlap,
                                          checkpoint=checkpoint)
            except ModalDialogUp:
                raise
            except Exception as exc:  # noqa: BLE001 - stop and report what exists (also on cancellation)
                res = {"status": "stopped", "error": str(exc)}
                if getattr(exc, "outcome", None) == "unknown":
                    res.update(status="incomplete", result_unknown=True, request_id=getattr(exc, "request_id", None))
            new_id = res.get("new_part_id") or res.get("part_id")
            if res.get("status") != "applied" or not isinstance(new_id, str):
                stopped = {**res, "copy_index": i + 1, "position": format_tick_position(grid, t)["formatted"],
                           "status": res.get("status"), "error": res.get("error") or "Cubase did not verify this copy."}
                break
            created.append({"part_id": new_id, "tick": t, "notes_copied": res.get("notes_copied"),
                            "controls_copied": res.get("controls_copied"), "events_verified": res.get("events_verified")})
        read_back_error = None
        found: dict[str, float] = {}
        if created and not (stopped and (stopped.get("result_unknown") or stopped.get("pending_batch")
                                         or stopped.get("stage_outcome") == "applied_pending")):
            with self.mailbox.session() as session:
                project = active_project(session)
                try:
                    with _batch_scope.fresh_reads():
                        dest = checked(session, track_rows_wire(project, "midi"))
                        wanted = {copy["part_id"] for copy in created}
                        for item in track_midi_bounds(session, project, dest_track_id, dest, requested=wanted):
                            if type(item.get("project_start_tick")) in (int, float):
                                found[item["id"]] = float(item["project_start_tick"])
                except ModalDialogUp:
                    raise
                except (BridgeError, ValueError) as exc:
                    # Keep the successful copy IDs if the independent read-back failed.
                    read_back_error = str(exc)
        copies = []
        for c in created:
            got = found.get(c["part_id"])
            copies.append({"part_id": c["part_id"], "start_position": format_tick_position(grid, got)["formatted"] if got is not None else None,
                           "notes_copied": c["notes_copied"], "controls_copied": c["controls_copied"],
                           "events_verified": c["events_verified"], "read_back": got is not None and abs(got - c["tick"]) < 0.5})
        read_back = sum(c["read_back"] for c in copies)
        out: dict[str, Any] = {"status": "applied" if stopped is None and read_back == len(ticks) else ("incomplete" if created else "refused"),
                               "source_part_id": src.id, "requested_copies": len(ticks), "created": len(created),
                               "read_back": read_back, "copies": copies}
        if copies:
            out["first"], out["last"] = copies[0]["start_position"], copies[-1]["start_position"]
        if stopped is not None:
            out["stopped_at"] = stopped
            if stopped.get("new_part_id") or stopped.get("status") == "incomplete":
                out["status"] = "incomplete"
            if stopped.get("result_unknown"):
                out["result_unknown"] = True
            out["error"] = (f"Stopped at copy {stopped['copy_index']} of {len(ticks)}: {stopped['error']} "
                            f"{len(created)} copies completed. Inspect stopped_at before continuing.")
        elif read_back != len(ticks):
            out["error"] = f"{len(created)} copies were reported, but only {read_back} read back at their starts."
        if read_back_error:
            out.update(read_back_error=read_back_error, automatic_retry_allowed=False)
        if ignored_repeat:
            out["note"] = ignored_repeat
        return out

    def audio_event_edit(
        self,
        event: str | list[str],
        action: Literal[
            "move",
            "trim_left",
            "trim_right",
            "set_properties",
            "set_fades",
            "duplicate",
            "split",
            "crossfade",
        ],
        position: ProjectPositionSpec | list[ProjectPositionSpec] | None = None,
        *,
        right_event: str | None = None,
        gain_db: float | None = None,
        muted: bool | None = None,
        fade_in_seconds: float | None = None,
        fade_out_seconds: float | None = None,
        repeat: Repeat | dict | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Edit an Audio event: move/trim (57f1+) OR set_properties/set_fades/duplicate/split/crossfade (f994+)."""
        if isinstance(repeat, dict):
            repeat = Repeat.model_validate(repeat)
        if isinstance(position, list) and len(position) == 1 and not isinstance(event, list):
            position = position[0]
        if isinstance(event, list) and len(event) == 1:
            event = event[0]
        if action == "split" and isinstance(position, list):
            return self._split_audio_many(event, position, checkpoint)
        if (action in ("move", "trim_left", "trim_right") and isinstance(event, list) and isinstance(position, list)):
            if len(event) != len(position):
                raise ValueError(f"Give one position per event ({len(event)} events, {len(position)} positions).")
            return self._edit_audio_pairs(event, action, position, checkpoint)
        if action == "duplicate" and isinstance(event, list):
            return self._duplicate_audio_group(event, position, repeat, checkpoint)
        if repeat is not None and action != "duplicate":
            raise ValueError("repeat is only used by action='duplicate'.")
        if isinstance(position, list) and action != "duplicate":
            raise ValueError("A position list is used by action='duplicate' and 'split' (one event), or by "
                             "'move'/'trim_left'/'trim_right' with an event list of the same length.")
        if isinstance(event, list) and action not in ("set_fades", "set_properties"):
            raise ValueError("A list of events is taken by set_fades / set_properties (one transaction), duplicate (the "
                             "group is copied together), and move / trim_left / trim_right with one position per event; "
                             f"action={action!r} takes one event.")
        with self.mailbox.session() as session:
            project = active_project(session)
            if (action in ("duplicate", "split", "move", "trim_left", "trim_right") and repeat is None
                    and isinstance(position, str) and not isinstance(event, list)):
                # d53c: the position's coordinate read rides in the tree read's exchange (4 -> 3 per single edit)
                try:
                    parsed = parse_position(position, allow_seconds=True)
                except ValueError:
                    parsed = None
                if isinstance(parsed, Position):
                    from .core.project_time import prefetch_bars_beats
                    prefetch_bars_beats(session, project, [parsed])
            elif action == "duplicate" and (repeat is not None or isinstance(position, list)):
                from .core.batch_scope import prefetch
                prefetch(session, "inspect_time_grid")
            tree = checked(session, f"inspect_project_track_tree:{project.wire}")
            nodes = self._audio_event_nodes(tree.get("nodes") or [])
            if isinstance(event, list):
                refs = [self._match_audio_event(project, e, nodes)[1] for e in event]
                if gain_db is not None:
                    gain_db, _ = clamp_level(gain_db, "gain_db")
                has_fades = fade_in_seconds is not None or fade_out_seconds is not None
                has_props = gain_db is not None or muted is not None
                if has_fades and has_props:
                    # DeepSeek d3 validator review: fades and properties together = both edits, one after the other.
                    first = edit_audio_events_many(session, project, refs, fade_in_seconds=fade_in_seconds,
                                                   fade_out_seconds=fade_out_seconds, checkpoint=checkpoint)
                    second = edit_audio_events_many(session, project, refs, gain_db=gain_db, muted=muted,
                                                    checkpoint=checkpoint)
                    both = [first.get("status"), second.get("status")]
                    return {"status": "applied" if both == ["applied", "applied"] else "incomplete",
                            "fades": first, "properties": second}
                return edit_audio_events_many(session, project, refs, fade_in_seconds=fade_in_seconds,
                                              fade_out_seconds=fade_out_seconds, gain_db=gain_db, muted=muted,
                                              checkpoint=checkpoint)
            path, ref = self._match_audio_event(project, event, nodes)
            if action == "duplicate" and (repeat is not None or isinstance(position, list)):
                node = next(n for n in nodes if n["event_ref"] == ref)
                return self._duplicate_audio_many(session, project, path, ref, node, position, repeat, checkpoint)

            if action == "set_properties":
                clamp = None
                if gain_db is not None:  # constraint audit 2 (item 6): clamp to the event gain range and report
                    gain_db, clamp = clamp_level(gain_db, "gain_db")
                out = edit_audio_event_properties(session, project, ref, gain_db=gain_db, muted=muted, checkpoint=checkpoint)
                if clamp:
                    out = {**out, "clamped": clamp}
                return out
            if action == "set_fades":
                # Cubase clamps fades that do not fit inside the event, which the native write then cannot verify:
                # shorten them to fit first and report it (deploy 33: clamp + report, never refuse).
                # Deploy 22: geometry + one fades read (was geometry, source files, properties, fades, then fades
                # again inside the edit); the same fades read feeds the edit's state_token.
                try:
                    if getattr(project, "wire", None):
                        from .core.batch_scope import prefetch
                        prefetch(
                            session,
                            f"inspect_audio_event_geometry:{project.wire}:event_path={'.'.join(map(str, path))}:event_id={ref}",
                            f"inspect_audio_event_fades:{project.wire}:event_id={ref}",
                        )
                    detail = read_audio_event(session, project, path, ref, details=False)
                    length = float(detail.get("duration_seconds") or 0.0)
                    current = read_audio_event_fades(session, project, ref)
                except (BridgeError, TypeError, ValueError):
                    length, current = 0.0, {}
                fade_in_seconds, fade_out_seconds, fit = fades_clamped(length, current, fade_in_seconds, fade_out_seconds)
                out = edit_audio_event_fades(
                    session,
                    project,
                    ref,
                    fade_in_seconds=fade_in_seconds,
                    fade_out_seconds=fade_out_seconds,
                    checkpoint=checkpoint,
                    current=current or None,
                )
                return {**out, "clamped": fit} if fit else out
            if action == "crossfade":
                if not right_event:
                    raise ValueError("action='crossfade' requires right_event (ID or unique name of overlapping right event).")
                r_path, r_ref = self._match_audio_event(project, right_event, nodes)
                return create_audio_crossfade(session, project, path, ref, r_path, r_ref, checkpoint)

            if position is None:
                raise ValueError(f"action={action!r} requires position (musical 'bar:beat' or project seconds).")
            target_sec = self._position_seconds(session, project, position, None)

            if action in ("duplicate", "split"):
                result = self._duplicate_or_split_once(session, project, path, ref, action, target_sec, checkpoint)
                return _note_split_pieces(result) if action == "split" else result
            start_before = None
            if action == "move":
                try:
                    start_before = float(read_audio_event(session, project, path, ref, details=False)["project_start_seconds"])
                except (BridgeError, KeyError, TypeError, ValueError):
                    start_before = None
            out = dict(edit_audio_event(session, project, path, ref, action, target_sec, checkpoint))
            if action == "move" and out.get("status") not in ("applied", "no_change") and not out.get("result_unknown"):
                why: list[str] = []
                if out.get("undone") is True or self._event_start_unchanged(session, project, f"{project.id}.{ref}",
                                                                            start_before):
                    node = next((n for n in nodes if n["event_ref"] == ref), {})
                    moved = self._move_by_copy(session, project, ref, node, target_sec, checkpoint, why=why)
                    if moved is not None:
                        return moved
                else:
                    why.append(f"the event did not stay where it was (undone={out.get('undone')!r}, start before "
                               f"{start_before!r})")
                out["move_by_copy_not_used"] = "; ".join(why)[:600]
                if out.get("undone") is True:
                    out["note"] = ("Nothing changed: the event is where it was. Cubase cannot verify an Audio event placed "
                                   "exactly on another event's start on this build (moved or copied there). Move it a "
                                   "little later (e.g. +1 tick), or delete or move the other event first.")
            return out

    @staticmethod
    def _plugin_step_count(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int) -> int:
        """Steps of one plug-in parameter (0 = continuous; 0 too when the bridge cannot say)."""
        from .core.param_display import parameter_values
        try:
            reply = parameter_values(session, project, plugin_id, [int(parameter_id)], steps=True)
        except (BridgeError, ValueError):
            return 0
        row = next((p for p in (reply or {}).get("parameters") or [] if p.get("id") == int(parameter_id)), {})
        steps = row.get("step_count")
        return steps if type(steps) is int and steps > 0 else 0

    @staticmethod
    def _option_values(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int,
                       names: list[str]) -> dict[str, float]:
        """Automation point values given as text -> normalized, through the d55 intent resolver (core/param_intent):
        an option name of a stepped parameter (exact, case/spacing, aliases), or a display quantity ('1.4 s', '-6 dB')
        found on the plug-in's own formatter (never its text->value). Exact only; nothing is set here."""
        if not names:
            return {}
        from .core import param_intent as PI
        from .core.param_display import _formats, parameter_values, usable_labels
        pid = int(parameter_id)
        reply = parameter_values(session, project, plugin_id, [pid], steps=True)
        row = next((p for p in (reply or {}).get("parameters") or [] if p.get("id") == pid), {})
        steps, labels = row.get("step_count"), row.get("step_labels")
        if type(steps) is int and steps > 0 and not usable_labels(labels, steps):
            labels = [d for _, d in _formats(session, project, plugin_id, pid, [i / steps for i in range(steps + 1)])]                 if steps <= 256 else None
            if not usable_labels(labels, steps):
                why = row.get("step_labels_status") or "no step labels"
                raise ValueError(f"Parameter {parameter_id} has no readable option names ({why}): give normalized "
                                 f"instead (step k of N = k/N).")
        out: dict[str, float] = {}
        for name in names:
            it = PI.bind_shorthand(PI.parse_shorthand(str(name)), row, labels)
            if it.mode != "display":
                raise ValueError(f"Automation point value {name!r}: give an absolute value (option name or display "
                                 "text such as '1.4 s'), or normalized.")
            target = PI.target_of(it, None, row.get("units"))
            if type(steps) is int and steps > 0:
                units = row.get("units")
                plan = PI.resolve_stepped(it, labels, 0.0, target, PI.with_units(row.get("display"), units), units)
            else:
                plan = PI.resolve_continuous(it, lambda vals: _formats(session, project, plugin_id, pid, vals), target,
                                             row.get("units"), None, row.get("display"))
            if isinstance(plan, PI.Refusal) or plan.nearest_ok:
                reason = ("this plug-in shows only its current value, so a text cannot be mapped for a point"
                          if isinstance(plan, PI.Refusal) and plan.reason == "formatter_current_only"
                          else plan.reason if isinstance(plan, PI.Refusal)
                          else f"the closest value it shows is {plan.display!r}, not equal")
                alts = plan.alternatives if isinstance(plan, PI.Refusal) else [{"display": plan.display,
                                                                                "normalized": round(plan.normalized, 7)}]
                raise ValueError(f"Nothing was written: point value {name!r} for parameter {parameter_id}: {reason}."
                                 + (f" Closest: {alts[:4]}." if alts else "") + " Give normalized instead.")
            out[name] = float(plan.normalized)
        return out

    @staticmethod
    def _lane_only(lane: dict, error: str) -> dict:
        """The lane was created (a verified write that stays: Cubase keeps no Undo/delete for it) and no point was
        written: an exact partial result - the project holds one new empty lane and nothing else."""
        return {"status": "partial", "plugin_id": lane.get("plugin_id"), "parameter_id": lane.get("parameter_id"),
                "lane_created": True, "points_added": 0, "lane_request_id": lane.get("request_id"),
                "lane_id": lane.get("lane_id"), "error": error,
                "project_state": "The project now has this parameter's empty automation lane; nothing else changed."}

    def _event_start_unchanged(self, session: MailboxSession, project: Project, event_id: str,
                               start_before: float | None) -> bool:
        """True when the event is still where it was before a move that did not verify (nothing changed)."""
        if start_before is None:
            return False
        try:
            pending = session.call("inspect_native_project_activation_gate").get("pending_receipt_count")
            if not isinstance(pending, int) or pending > 0:
                return False  # a kept receipt means the move may still be there
            tree = checked(session, f"inspect_project_track_tree:{project.wire}")
            path, ref = self._match_audio_event(project, event_id, self._audio_event_nodes(tree.get("nodes") or []))
            now = float(read_audio_event(session, project, path, ref, details=False)["project_start_seconds"])
        except (BridgeError, KeyError, TypeError, ValueError):
            return False
        return abs(now - start_before) <= 1e-6

    def _move_by_copy(self, session: MailboxSession, project: Project, ref: str, node: dict, target_sec: float,
                      checkpoint: Callable[[], None] | None, *, why: list[str] | None = None) -> dict | None:
        """DeepSeek d2/d4 regress: Cubase makes a move onto the exact start of another event but cannot verify it (it
        re-stacks the two) and the bridge has no acknowledge for geometry edits, so the move was undone. A copy at that
        start IS settled by read-back (d3), so the move is made as copy + delete of the original (two undo steps;
        the event gets a new ID). Only when another event starts exactly there; None otherwise."""
        track_id = f"{project.id}.{node.get('parent_event_ref')}"
        starts = self._track_audio_starts(session, project, track_id)
        source_id = f"{project.id}.{ref}"
        # within 1 ms: a bar:beat target converts to seconds with tick rounding; the copy goes to that event's start
        same = [s for eid, s in starts.items() if eid != source_id and abs(s - target_sec) <= 1e-3]
        if not same:
            if why is not None:
                why.append(f"no other event on the track starts at {target_sec:.6f} s (starts: "
                           f"{sorted(round(v, 6) for v in starts.values())[:8]})")
            return None
        target_sec = min(same, key=lambda s: abs(s - target_sec))
        tree = checked(session, f"inspect_project_track_tree:{project.wire}")
        nodes = self._audio_event_nodes(tree.get("nodes") or [])
        path, ref = self._match_audio_event(project, source_id, nodes)
        # sent on its own (never with a retain riding in a transaction): the content read-back settle (d3) needs the
        # receipt kept so it can acknowledge it
        copy = explain_audio_edit_refusal(
            duplicate_audio_event(session, project, path, ref, target_sec, checkpoint, alone=True), "duplicate")
        new_id = copy.get("new_event_id")
        if copy.get("status") != "applied" or not new_id:
            if why is not None:
                why.append(f"the copy to that start was not made ({copy.get('status')}: {copy.get('error')}; native "
                           f"predicate {copy.get('native_unverified_predicate')!r}, read-back: "
                           f"{copy.get('read_back_not_settled')!r})")
            return None
        tree = checked(session, f"inspect_project_track_tree:{project.wire}")
        nodes = self._audio_event_nodes(tree.get("nodes") or [])
        gone = delete_audio_events(session, project, [self._match_audio_event(project, source_id, nodes)], checkpoint)
        if gone.get("status") != "applied":
            return {"status": "incomplete", "event_id": new_id, "source_event_id": source_id,
                    "error": (f"The event was copied to the new start ({new_id}) but the original could not be removed: "
                              f"{gone.get('error') or gone.get('status')}. Delete {source_id} with audio_events_delete.")}
        return {"status": "applied", "action": "move", "event_id": new_id, "replaces_event_id": source_id,
                "project_start_seconds": round(target_sec, 9), "moved_by": "copy_then_delete", "undo_steps": 2,
                "copy_request_id": copy.get("request_id"), "delete_request_id": gone.get("request_id"),
                "note": ("Moved onto the exact start of another event. Cubase cannot verify that move itself, so the event "
                         f"was copied there and the original removed: its ID is now {new_id}.")}

    def _duplicate_or_split_once(self, session: MailboxSession, project: Project, path: list[int], ref: str,
                                 action: str, target_sec: float | list[float],
                                 checkpoint: Callable[[], None] | None) -> dict:
        """One native Duplicate (1..16 positions) or Split. Deploy 33 (build 32): Cubase copies fades, lock/group bits,
        snap and custom attributes itself (reply "carried"); there is no fade set-aside route any more."""
        if action != "duplicate":
            return explain_audio_edit_refusal(
                split_audio_event(
                    session, project, path, ref, target_sec, checkpoint,
                    grid_tempo_reader=lambda: read_grid_and_tempo(session, project),
                ),
                action,
            )
        out = duplicate_audio_event(session, project, path, ref, target_sec, checkpoint)
        if out.get("rolled_back") and out.get("native_unverified_predicate") in _DUP_READ_BACK_PREDICATES:
            # DeepSeek d4: inside a transaction an unverified copy (e.g. one stacked on an event with the same start)
            # is rolled back with it, so the content read-back never runs. Nothing changed: send it once more on its
            # own, where Cubase keeps it and the track is read back (d3 settle).
            again = duplicate_audio_event(session, project, path, ref, target_sec, checkpoint, alone=True)
            again["resent_outside_transaction"] = out.get("native_unverified_predicate")
            out = again
        return explain_audio_edit_refusal(out, action)

    def _split_audio_many(self, event: str, positions: list, checkpoint: Callable[[], None] | None) -> dict:
        """DeepSeek d3: split one Audio event at several positions in one call. The cuts are made left to right, each
        on the right-hand piece of the previous cut (Cubase: one undo step per cut); the pieces come back in time
        order. A cut that fails stops the call and the result lists the pieces that exist."""
        if not positions:
            raise ValueError("The position list is empty.")
        with self.mailbox.session() as session:
            project = active_project(session)
            secs = sorted(set(round(s, 9) for s in self._positions_seconds(session, project, positions, None)))
            tree = checked(session, f"inspect_project_track_tree:{project.wire}")
            nodes = self._audio_event_nodes(tree.get("nodes") or [])
            path, ref = self._match_audio_event(project, event, nodes)
            source_id = f"{project.id}.{ref}"
            # Regress d3g: a cut outside the event (or within 0.0001 s of its edges) cannot be made; it is skipped up
            # front and reported, the others are made (was: the first ones made, then a stop at the outside one).
            skipped: list[float] = []
            bounds: dict = {}
            try:
                bounds = read_audio_event(session, project, path, ref, details=False)
                lo, hi = float(bounds["project_start_seconds"]) + 1e-4, float(bounds["project_end_seconds"]) - 1e-4
                skipped = [s for s in secs if not lo <= s <= hi]
                secs = [s for s in secs if lo <= s <= hi]
            except (BridgeError, KeyError, TypeError, ValueError):
                pass
            if not secs:
                s0, s1 = bounds.get("project_start_seconds"), bounds.get("project_end_seconds")
                bbt_note = ""
                if type(s0) in (int, float) and type(s1) in (int, float):
                    try:
                        grid, tempo = read_grid_and_tempo(session, project)
                        b0 = format_tick_position(grid, tempo.seconds_to_tick(float(s0)))["formatted"]
                        b1 = format_tick_position(grid, tempo.seconds_to_tick(float(s1)))["formatted"]
                        cuts_bbt = [format_tick_position(grid, tempo.seconds_to_tick(float(c)))["formatted"] for c in skipped[:4]]
                        bbt_note = f" (musical: event spans {b0} .. {b1}" + (f", requested cut(s): {', '.join(cuts_bbt)}" if cuts_bbt else "") + ")"
                    except Exception:  # noqa: BLE001
                        pass
                    span_txt = f"{float(s0):.6f}-{float(s1):.6f} s{bbt_note}"
                else:
                    span_txt = "event bounds"
                raise ValueError(f"No cut position lies inside the event ({len(skipped)} given, all outside "
                                 f"{span_txt}); nothing was cut.")
            pieces: list[str] = []
            steps: list[dict] = []
            current, stopped = source_id, None
            for i, sec in enumerate(secs):
                if i:
                    if checkpoint is not None:
                        checkpoint()
                    tree = checked(session, f"inspect_project_track_tree:{project.wire}")
                    nodes = self._audio_event_nodes(tree.get("nodes") or [])
                    path, ref = self._match_audio_event(project, current, nodes)
                try:
                    res = _note_split_pieces(self._duplicate_or_split_once(session, project, path, ref, "split", sec,
                                                                           checkpoint))
                except (BridgeError, ValueError) as exc:
                    res = {"status": "not_attempted", "error": str(exc)}
                steps.append({k: res.get(k) for k in ("status", "cut_seconds", "left_event_id", "right_event_id",
                                                      "request_id", "error", "user_message") if res.get(k) is not None})
                if res.get("status") != "applied" or not res.get("left_event_id") or not res.get("right_event_id"):
                    stopped = {"cut_index": i + 1, "seconds": round(sec, 6),
                               "error": res.get("user_message") or res.get("error") or "Cubase did not verify this cut."}
                    break
                pieces.append(res["left_event_id"])
                current = res["right_event_id"]
            pieces.append(current)
            made = len(steps) - (1 if stopped else 0)
            pieces_detail: list[dict[str, Any]] = []
            if made:
                s0, s1 = bounds.get("project_start_seconds"), bounds.get("project_end_seconds")
                made_cuts = [float(st["cut_seconds"]) for st in steps[:made] if type(st.get("cut_seconds")) in (int, float)]
                if type(s0) in (int, float) and type(s1) in (int, float) and len(made_cuts) == made and len(pieces) == made + 1:
                    edges = [float(s0), *made_cuts, float(s1)]
                    g_sp, t_sp = None, None
                    try:
                        g_sp, t_sp = read_grid_and_tempo(session, project)
                    except Exception:  # noqa: BLE001
                        pass
                    for pid_i, a_sec, b_sec in zip(pieces, edges[:-1], edges[1:]):
                        row: dict[str, Any] = {
                            "event_id": pid_i,
                            "start_seconds": round(a_sec, 6),
                            "end_seconds": round(b_sec, 6),
                        }
                        if g_sp is not None and t_sp is not None:
                            try:
                                row["start_position"] = format_tick_position(g_sp, t_sp.seconds_to_tick(a_sec))["formatted"]
                                row["end_position"] = format_tick_position(g_sp, t_sp.seconds_to_tick(b_sec))["formatted"]
                            except Exception:  # noqa: BLE001
                                pass
                        pieces_detail.append(row)
            out: dict[str, Any] = {
                "status": "applied" if stopped is None else ("incomplete" if made else "refused"),
                "action": "split", "source_event_id": source_id, "cuts_requested": len(secs) + len(skipped), "cuts_made": made,
                "cut_seconds": [round(s, 6) for s in secs], "piece_ids": pieces if made else [source_id],
                "piece_count": len(pieces) if made else 1,
                **({"pieces": pieces_detail} if pieces_detail else {}),
                "steps": steps, "undo_steps": made,
                "ids_note": (
                    f"{source_id} no longer exists; only use piece_ids / pieces (in time order) — "
                    "intermediate right_event_ids in earlier steps were split again and retired."
                    if made else "Nothing was cut."
                ),
            }
            if stopped:
                out["stopped_at"] = stopped
            if skipped:
                out["skipped_outside_event"] = [round(s, 6) for s in skipped]
                out["note"] = (f"{len(skipped)} cut position(s) lie outside the event and were skipped; the cuts inside "
                               "it were made.")
            return out

    def _edit_audio_pairs(self, events: list[str], action: str, positions: list,
                          checkpoint: Callable[[], None] | None) -> dict:
        """Move/trim several Audio events in one call, one position per event. Blind g8 (52.1): the set goes through
        the planner (one context read, one state read, the writes in as few transactions as the bridge allows, one
        read-back, folded into one Undo step at the end of the tool call); a set the planner cannot take (nothing
        written) runs pair by pair as before. An event already at its target is `no_change` - a success."""
        results: list[dict] = []
        planned = None
        if len(events) > 1 and all(isinstance(e, str) for e in events) and not any(isinstance(p, list) for p in positions):
            calls = [("audio_event_edit", {"event": ev, "action": action, "position": pos})
                     for ev, pos in zip(events, positions)]
            try:
                planned = self.plan_edits(calls, label=f"MCP audio_event_edit {action}", checkpoint=checkpoint)
            except (BridgeError, ValueError) as exc:
                planned = {"fallback": str(exc)}
            if "fallback" not in planned:
                for ev, pos, res in zip(events, positions, planned["results"]):
                    results.append({"event": ev, "position": pos, **res})
        if planned is None or "fallback" in planned:
            for ev, pos in zip(events, positions):
                if checkpoint is not None:
                    checkpoint()
                try:
                    res = self.audio_event_edit(ev, action, pos, checkpoint=checkpoint)
                except (BridgeError, ValueError) as exc:
                    res = {"status": "refused", "error": str(exc)}
                results.append({"event": ev, "position": pos, **res})
        out = batch_status(results, action=action)
        if planned is not None and "fallback" not in planned:
            out["planned"] = {k: planned["plan"].get(k) for k in ("undo_entries", "history_fold")}
        elif planned is not None:
            out["plan_fallback"] = planned["fallback"][:300]
        return out

    def _duplicate_audio_group(self, events: list[str], position, repeat: Repeat | None,
                               checkpoint: Callable[[], None] | None) -> dict:
        """Blind d6: several Audio events duplicated together in ONE call (a sliced groove copied every bar).

        The group keeps its internal timing: the earliest event is the anchor; with repeat, every copy of the group is
        one step later (from the group's own start, or from `position` for the first copy); with a position list, the
        group is copied to each listed position (anchor there). Each event's copies go as its own native set (the
        page size follows bridge capabilities); the tool call folds them into ONE Undo step."""
        if repeat is None and position is None:
            raise ValueError("Duplicating several events needs repeat={'every': ..., 'count' or 'until'} or a "
                             "position list (the group is copied to each position).")
        if len(set(events)) != len(events):
            raise ValueError("The event list names an event twice.")
        with self.mailbox.session() as session:
            project = active_project(session)
            tree = checked(session, f"inspect_project_track_tree:{project.wire}")
            nodes = self._audio_event_nodes(tree.get("nodes") or [])
            members = []
            for e in events:
                path, ref = self._match_audio_event(project, e, nodes)
                node = next(n for n in nodes if n["event_ref"] == ref)
                start = float(read_audio_event(session, project, path, ref, details=False)["project_start_seconds"])
                members.append((path, ref, node, start))
            grid, tempo = read_grid_and_tempo(session, project)
            anchor_sec = min(m[3] for m in members)
            anchors = self._group_anchor_seconds(session, project, grid, tempo, anchor_sec, position, repeat)
            group_note: str | None = None
            sorted_a = sorted(anchors)
            for a0, a1 in zip(sorted_a, sorted_a[1:]):
                if abs(a1 - a0) <= 1e-4:
                    raise ValueError(
                        f"Nothing was written: action='duplicate' with event=[{len(members)} events] copies the whole "
                        f"group to EACH position in position=[...], and target position {a0:.4f} s appears twice. "
                        "Pass a single anchor position (e.g. position='9:1') for one group copy, or distinct bar "
                        "anchors (e.g. position=['9:1', '10:1']) for multiple copies."
                    )
            if repeat is None and isinstance(position, list) and len(anchors) == len(members) and len(members) >= 3:
                # Build 59 (blind d15): passing 1-to-1 shifted per-event positions (like action='move') would otherwise
                # trigger an N x N Cartesian explosion (e.g. 15 x 15 = 225 overlapping copies). Detect matching relative
                # offsets and copy the group once to its anchor.
                m_offs = sorted(m[3] - anchor_sec for m in members)
                a_min = sorted_a[0]
                a_offs = [a - a_min for a in sorted_a]
                if all(abs(ao - mo) <= 0.025 for ao, mo in zip(a_offs, m_offs)):
                    anchors = [a_min]
                    group_note = (
                        f"position=[{len(position)} positions] matched the relative offsets of the {len(members)} "
                        "source events, so the group was duplicated once to its first anchor (avoiding an "
                        f"{len(members)}x{len(members)} overlapping copy explosion). Next time pass one anchor "
                        "position (e.g. position='9:1') or distinct bar anchors (e.g. ['9:1', '10:1'])."
                    )
            if len(anchors) * len(members) > MAX_PLACEMENTS:
                raise ValueError(f"At most {MAX_PLACEMENTS} copies per call ({len(anchors)} x {len(members)} requested).")
            per_event = self._group_member_seconds(session, project, tempo, anchor_sec, anchors, members, repeat)
            results, status = [], "applied"
            for (path, ref, node, _), secs in zip(members, per_event):
                res = self._duplicate_audio_many(session, project, path, ref, node, None, None, checkpoint, secs=secs)
                results.append(res)
                if res.get("status") != "applied":
                    status = "incomplete" if any(r.get("created") for r in results) else "refused"
                    break
        created = sum(r.get("created") or 0 for r in results)
        out: dict[str, Any] = {
            "status": status, "events": len(members), "group_copies": len(anchors), "requested_copies": len(anchors) * len(members),
            "created": created, "read_back": sum(r.get("read_back") or 0 for r in results),
            "per_event": [{"source_event_id": r.get("source_event_id"), "created": r.get("created"),
                           "first": r.get("first"), "last": r.get("last"), "status": r.get("status"),
                           **{k: r[k] for k in ("duplicate_timing_ms", "duplicate_pages") if k in r},
                           **({"error": r["error"]} if r.get("error") else {})} for r in results],
            "new_event_ids": [c["event_id"] for r in results for c in r.get("copies") or []],
            "undo_steps": 1 if created else 0,
        }
        if group_note:
            out["note"] = group_note
        if status != "applied":
            out["not_run_events"] = [f"{project.id}.{m[1]}" for m in members[len(results):]]
            last = results[-1]
            if last.get("result_unknown") or last.get("readback_error"):
                out.update(status="incomplete", automatic_retry_allowed=False, undo_steps=None, last_event=last,
                           error=last.get("error"))
                if last.get("result_unknown"):
                    out.update(result_unknown=True, request_id=last.get("request_id"))
                return out
            out["error"] = (f"Stopped at event {len(results)} of {len(members)}: "
                            f"{results[-1].get('error') or results[-1].get('status')}. The copies listed in per_event "
                            "exist; one Undo removes everything this call made.")
        return out

    def _group_anchor_seconds(self, session, project, grid, tempo, anchor_sec: float, position, repeat) -> list[float]:
        """Seconds of each copy of the group's anchor (earliest event)."""
        axis = TimeAxis(grid, tempo)
        if repeat is None:
            positions = position if isinstance(position, list) else [position]
            return list(self._positions_seconds(session, project, positions, grid))
        step = parse_length(repeat.every)
        until_sec = self._position_seconds(session, project, repeat.until, grid) if repeat.until is not None else None
        firsts = ([None] if position is None else
                  list(self._positions_seconds(session, project, position if isinstance(position, list) else [position], grid)))

        def series(first: float | None) -> list[float]:
            start, skip = (anchor_sec, True) if first is None else (first, False)
            if step.unit == "s":
                return list(placements_seconds(start, step.amount, repeat.count, until_sec, skip_first=skip))
            if tempo is None:
                raise ValueError("Cubase did not report a tempo map; give the copies as a position list instead.")
            ticks = placements(axis, tempo.seconds_to_tick(start), repeat.every, repeat.count,
                               tempo.seconds_to_tick(until_sec) if until_sec is not None else None, skip_first=skip)
            return list(map_project_ticks(session, project, [round(t, 6) for t in ticks]))

        if len(firsts) > 1:
            # Blind d6 (both calls): the position list WAS the repeat series (start=['2:1'..'16:1'] with count 15 every
            # 1 bar). Then the list is used as given - one copy per listed position, not a series at each of them.
            from_first = series(firsts[0])
            if len(from_first) == len(firsts) and all(abs(a - b) <= 1e-4 for a, b in zip(from_first, firsts)):
                return list(firsts)
        out: list[float] = []
        for first in firsts:
            out += series(first)
        return out

    @staticmethod
    def _group_member_seconds(session, project, tempo, anchor_sec: float, anchors: list[float], members, repeat) -> list[list[float]]:
        """Each member keeps its musical offset from the anchor (ticks when a tempo map exists, else seconds)."""
        if tempo is None or (repeat is not None and parse_length(repeat.every).unit == "s"):
            return [[a + (m[3] - anchor_sec) for a in anchors] for m in members]
        anchor_tick = tempo.seconds_to_tick(anchor_sec)
        offsets = [tempo.seconds_to_tick(m[3]) - anchor_tick for m in members]
        anchor_ticks = [tempo.seconds_to_tick(a) for a in anchors]
        wanted = sorted({round(a + o, 6) for a in anchor_ticks for o in offsets})
        secs = dict(zip(wanted, map_project_ticks(session, project, wanted)))
        return [[secs[round(a + o, 6)] for a in anchor_ticks] for o in offsets]

    def _duplicate_audio_many(self, session: MailboxSession, project: Project, path: list[int], ref: str, node: dict,
                              position, repeat: Repeat | None, checkpoint: Callable[[], None] | None, *,
                              secs: list[float] | None = None) -> dict:
        """Several copies of one Audio event in one call (a position list, or a repeat spec).

        One native submission per page, with the legacy size on bridges without duplicate batch v2.
        The first chunk that fails stops the call, and the result says exactly how many copies exist (independent
        re-read of the track), never that the whole request applied. Blind d6: a position list together with repeat
        starts one repeat series at each listed position."""
        grid, tempo = read_grid_and_tempo(session, project)
        axis = TimeAxis(grid, tempo)
        if secs is None and isinstance(position, list) and repeat is not None:
            # A supplied anchor never uses the source start. Its edit token is read just before the write.
            secs = self._group_anchor_seconds(session, project, grid, tempo, 0.0, position, repeat)
        if secs is not None:
            secs = list(secs)
        elif repeat is not None:
            step = parse_length(repeat.every)
            if position is None:
                source = read_audio_event(session, project, path, ref, details=False)
                first_sec, skip = float(source["project_start_seconds"]), True
            else:
                first_sec, skip = self._position_seconds(session, project, position, grid), False
            until_sec = self._position_seconds(session, project, repeat.until, grid) if repeat.until is not None else None
            if step.unit == "s":
                secs = placements_seconds(first_sec, step.amount, repeat.count, until_sec, skip_first=skip)
            else:
                if tempo is None:
                    raise ValueError("Cubase did not report a tempo map; give the copies as a position list instead.")
                first_tick = tempo.seconds_to_tick(first_sec)
                until_tick = tempo.seconds_to_tick(until_sec) if until_sec is not None else None
                ticks = placements(axis, first_tick, repeat.every, repeat.count, until_tick, skip_first=skip)
                secs = list(map_project_ticks(session, project, [round(t, 6) for t in ticks]))
        else:
            if not position:
                raise ValueError("The position list is empty.")
            if len(position) > MAX_PLACEMENTS:
                raise ValueError(f"At most {MAX_PLACEMENTS} copies per call.")
            secs = self._positions_seconds(session, project, position, grid)
        requested = len(secs)
        sorted_secs = sorted(secs)
        for s0, s1 in zip(sorted_secs, sorted_secs[1:]):
            if abs(s1 - s0) <= 1e-4:
                raise ValueError(
                    f"Nothing was written: target position {s0:.4f} s appears twice in one duplicate call. "
                    "Pass distinct target positions (to copy a group of events as one unit to a bar, pass a single "
                    "anchor position like position='30:1', not one position per event)."
                )
        created: list[dict] = []
        stopped = None
        exchanges = 0
        carried: list = []
        overlaps: list[str] = []
        retries: list[dict] = []
        timings = []
        seen_ids: set[str] = set()

        def uncertain(exc):
            return {"status": "incomplete", "result_unknown": True, "error": str(exc),
                    "request_id": getattr(exc, "request_id", None), "pending_batch": getattr(exc, "pending_batch", None)}

        def safe_refusal(result):
            return (not result.get("result_unknown") and not result.get("pending_batch")
                    and (result.get("status") == "refused" or result.get("rolled_back")
                         or result.get("outcome") == "not_submitted"))

        # Multiple pages share one transaction when supported. Never send a large page to a legacy parser.
        chunks = duplicate_pages(project, ref, secs)
        caps = set(getattr(session, "capabilities", ()) or ())
        one_txn = (len(chunks) > 1 and "transaction" in caps and _txn.current() is not None
                   and _txn.writes_deferrable(bool({"transaction_receipt", "retain_transaction"} & caps)))
        applied_pages = 0
        prepared: list[dict] | None = None
        if one_txn:
            try:
                prepared = [explain_audio_edit_refusal(r, "duplicate") for r in
                            duplicate_audio_event_chunks(session, project, path, ref, chunks, checkpoint)]
                exchanges = 1
            except Exception as exc:  # noqa: BLE001
                prepared = [uncertain(exc)]
            if (prepared and any(r.get("rolled_back") for r in prepared)
                    and not any(r.get("ran_alone") or r.get("result_unknown") or r.get("pending_batch")
                                for r in prepared)):
                # The one-transaction form rolled back whole because Cubase could not verify a copy (e.g. one that
                # starts where another event starts); nothing changed, so send the chunks one by one, where each
                # unverified chunk can be settled by reading the track back.
                one_txn, prepared, exchanges = False, None, 0
        for k, chunk in enumerate(chunks):
            first = len(created)
            try:
                if prepared is not None:
                    res = prepared[k] if k < len(prepared) else {"status": "not_attempted", "error": "not run"}
                else:
                    if checkpoint is not None:
                        checkpoint()
                    exchanges += 1
                    res = self._duplicate_or_split_once(session, project, path, ref, "duplicate", chunk, checkpoint)
            except Exception as exc:  # noqa: BLE001 - stop and report what exists (also on cancellation)
                res = uncertain(exc)
            ids = res.get("new_event_ids") or ([res.get("new_event_id")] if len(chunk) == 1 else [])
            if created and (res.get("status") != "applied" or len(ids) != len(chunk) or not all(ids)) \
                    and safe_refusal(res) and res.get("automatic_retry_allowed") is not False \
                    and not res.get("new_event_ids") and not res.get("new_event_id"):
                # DeepSeek d4: a later chunk refused with nothing of it made (e.g. the previous chunk's receipt was
                # still pending). Finish the call: send this chunk once more on its own, after the earlier ones
                # settled, instead of stranding the copies already made.
                retried_from = {k: res.get(k) for k in ("status", "error", "request_id") if res.get(k) is not None}
                try:
                    if checkpoint is not None:
                        checkpoint()
                    exchanges += 1
                    res = self._duplicate_or_split_once(session, project, path, ref, "duplicate", chunk, checkpoint)
                except Exception as exc:  # noqa: BLE001
                    res = uncertain(exc)
                res["retried_after"] = retried_from
                retries.append({"copy_index": first + 1, **retried_from, "retry_status": res.get("status")})
                ids = res.get("new_event_ids") or ([res.get("new_event_id")] if len(chunk) == 1 else [])
            if isinstance(res.get("duplicate_timing_ms"), dict):
                timings.append({"first_copy": first + 1, "duplicate_timing_ms": res["duplicate_timing_ms"]})
            if (res.get("status") != "applied" or len(ids) != len(chunk) or not all(ids)
                    or len(set(ids)) != len(ids) or not seen_ids.isdisjoint(ids)
                    or f"{project.id}.{ref}" in ids):
                stopped = {"copy_index": first + 1, "seconds": round(chunk[0], 6), "status": res.get("status"),
                           "error": res.get("user_message") or res.get("error") or "Cubase did not verify these copies.",
                           "request_id": res.get("request_id")}
                if res.get("executed") is False:
                    stopped.update(executed=False, native_error=res.get("error"), outcome=res.get("outcome"))
                if not safe_refusal(res):
                    stopped.update(result_unknown=True, reported_event_ids=[i for i in ids if i],
                                   pending_batch=res.get("pending_batch"))
                break
            applied_pages += 1
            seen_ids.update(ids)
            created += [{"event_id": i, "seconds": s, "request_id": res.get("request_id")} for i, s in zip(ids, chunk)]
            got = res.get("carried")
            carried += got if isinstance(got, list) else [got]
            overlaps += [o for o in res.get("overlaps") or [] if o not in overlaps]
        alone = bool(retries) or any(r.get("ran_alone") for r in prepared or [])
        undone_copies = None
        if stopped is not None and created and not stopped.get("result_unknown"):
            # DeepSeek d4: never strand part of a request. The copies this call made are removed again (one delete),
            # so the call is all-or-nothing; if that fails too, the result names every copy that remains.
            try:
                if checkpoint is not None:
                    checkpoint()
                tree = checked(session, f"inspect_project_track_tree:{project.wire}")
                nodes = self._audio_event_nodes(tree.get("nodes") or [])
                targets = [self._match_audio_event(project, c["event_id"], nodes) for c in created]
                gone = delete_audio_events(session, project, targets, checkpoint)
                undone_copies = {"status": gone.get("status"), "removed": len(created),
                                 "request_id": gone.get("request_id")}
                if gone.get("status") == "applied":
                    created = []
            except Exception as exc:  # noqa: BLE001
                undone_copies = {"status": "failed", "error": str(exc)}
        # Independent read-back: the track's events as Cubase lists them now.
        track_id = f"{project.id}.{node.get('parent_event_ref')}"
        found, readback_error = {}, None
        if created and not (stopped and stopped.get("result_unknown")):
            try:
                if "inspect_audio_event_geometry" in caps or "audio_duplicate_batch_v2" in caps:
                    found = read_audio_starts(session, project, track_id, seen_ids)
                else:
                    found = self._track_audio_starts(session, project, track_id)
            except Exception as exc:  # noqa: BLE001 - already written; keep IDs and never replay the edit
                readback_error = str(exc)
        rows = []
        for c in created:
            got = found.get(c["event_id"])
            ok = got is not None and abs(got - c["seconds"]) <= 1e-3
            row = {"event_id": c["event_id"], "start_seconds": round(got, 6) if got is not None else None, "read_back": ok}
            if grid is not None and tempo is not None and got is not None:
                row["start_position"] = format_tick_position(grid, tempo.seconds_to_tick(got))["formatted"]
            rows.append(row)
        read_back = sum(r["read_back"] for r in rows)
        out: dict[str, Any] = {
            "status": "applied" if stopped is None and read_back == requested else ("incomplete" if created else "refused"),
            "source_event_id": f"{project.id}.{ref}", "requested_copies": requested, "created": len(created),
            "read_back": read_back, "copies": rows,
            # Each standalone page is a native undo step, grouped pages share one.
            "undo_steps": ((1 if created else 0) if one_txn and not alone
                           else applied_pages if created else 0),
            "native_exchanges": exchanges,
        }
        if readback_error is not None:
            out.update(status="incomplete", readback_error=readback_error, automatic_retry_allowed=False)
        if timings:
            # Only stages measured by native duplicate, not RPC latency or the independent second observation.
            if len(chunks) == 1:
                out["duplicate_timing_ms"] = timings[0]["duplicate_timing_ms"]
            else:
                out["duplicate_pages"] = timings
        if retries:
            out["chunks_retried"] = retries
        if undone_copies is not None:
            out["copies_removed_again"] = undone_copies
        if carried and any(carried):
            out["carried"] = carried[0] if all(c == carried[0] for c in carried) else carried
        if overlaps:
            out["overlaps"] = overlaps
        if rows:
            out["first"], out["last"] = rows[0].get("start_position") or rows[0]["start_seconds"], rows[-1].get("start_position") or rows[-1]["start_seconds"]
        if stopped is not None:
            out["stopped_at"] = stopped
            if stopped.get("result_unknown"):
                out.update(status="incomplete", result_unknown=True, automatic_retry_allowed=False,
                           request_id=stopped.get("request_id"), undo_steps=None,
                           error=f"Unconfirmed copy {stopped['copy_index']}: {stopped['error']} Inspect before retrying.")
                if stopped.get("pending_batch"):
                    out["pending_batch"] = stopped["pending_batch"]
            elif created:
                out["error"] = (f"Stopped at copy {stopped['copy_index']} of {requested}: {stopped['error']} "
                                f"{len(created)} copies were made and remain (removing them again failed: "
                                f"{(undone_copies or {}).get('error') or (undone_copies or {}).get('status')}; remove "
                                "them with audio_events_delete(events=[...event_id])).")
            elif undone_copies is not None:
                out["error"] = (f"Stopped at copy {stopped['copy_index']} of {requested}: {stopped['error']} The "
                                f"{undone_copies['removed']} copies made before it were removed again: nothing changed.")
            else:
                out["error"] = f"Nothing was copied: {stopped['error']}"
        elif read_back != requested:
            out["error"] = f"{len(created)} copies were reported, but only {read_back} read back at their positions."
        return out

    def _positions_seconds(self, session: MailboxSession, project: Project, positions: list, grid: ScoreGrid | None) -> list[float]:
        """Several positions -> project seconds with ONE native read for all musical ones. Build 46: bar/beat/tick
        positions go as b-values in one coordinate read (no time-grid read); `grid` None = read it only if needed."""
        parsed = [parse_position(p, allow_seconds=True) for p in positions]
        musical = [i for i, v in enumerate(parsed) if not isinstance(v, ProjectSeconds)]
        if musical and all(isinstance(parsed[i], Position) for i in musical):
            one = map_bars_beats(session, project, [parsed[i] for i in musical])
            if one is not None:
                mapped = iter(one)
                return [v.project_seconds if isinstance(v, ProjectSeconds) else next(mapped) for v in parsed]
        if grid is None and any(isinstance(parsed[i], Position) for i in musical):
            grid = ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
        mapped = iter(map_project_ticks(session, project, [resolve_tick(parsed[i], grid) for i in musical])) if musical else iter(())
        return [v.project_seconds if isinstance(v, ProjectSeconds) else next(mapped) for v in parsed]

    def _position_seconds(self, session: MailboxSession, project: Project, position, grid: ScoreGrid | None) -> float:
        return self._positions_seconds(session, project, [position], grid)[0]

    @staticmethod
    def _track_audio_starts(session: MailboxSession, project: Project, track_id: str) -> dict[str, float]:
        """Verified project starts for direct Audio children, observed on one fresh tree."""
        return read_audio_starts(session, project, track_id)

    def audio_events_delete(self, events: list[str], *, checkpoint: Callable[[], None] | None = None) -> dict:
        """Delete audio events by IDs or unique names."""
        with self.mailbox.session() as session:
            project = active_project(session)
            tree = checked(session, f"inspect_project_track_tree:{project.wire}")
            nodes = self._audio_event_nodes(tree.get("nodes") or [])
            targets = [self._match_audio_event(project, event, nodes) for event in events]
            out = delete_audio_events(session, project, targets, checkpoint)
            for op in out.get("operations") or []:
                for eid in op.get("deleted_event_ids") or []:
                    _DELETED_AUDIO_EVENTS[str(eid)] = str(op.get("request_id"))
            return out

    # ---- MIDI Piano Roll: Notes, Controls & Lanes ------------------------

    def midi_read_notes(
        self,
        part: str | None = None,
        *,
        scope: Literal["part", "editor_selection"] = "part",
        start: PositionSpec | None = None,
        end: PositionSpec | None = None,
        include_mute: bool = False,
        offset: int = 0,
        limit: int | None = None,
    ) -> dict:
        """Read MIDI notes with musical bar:beat:tick positions, Cubase note names (C3=60), and optional range/mute/pagination."""
        if offset < 0:
            raise ValueError("offset must be >= 0.")
        if limit is not None and limit < 1:
            raise ValueError("limit must be >= 1.")
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=native_grid)
            resolved_part_id = None
            if part is not None:
                resolved_part_id = self._resolve_part(session, project, midi_parts(rows, project), part).id
        raw = self.core.read_midi_notes(resolved_part_id, scope)
        _cooperation.remember_notes(raw)

        start_tick = resolve_tick(parse_musical_position(start), grid) if start is not None else None
        end_tick = resolve_tick(parse_musical_position(end), grid) if end is not None else None

        mutes: dict[str, bool] = {}
        if include_mute and raw["notes"]:
            with self.mailbox.session() as session:
                project, all_parts = current_midi_parts(session)
                target_part = choose_part(session, all_parts, raw["part_id"])
                mutes = inspect_note_mutes(session, target_part, [n["id"] for n in raw["notes"]])

        if (start_tick is not None or end_tick is not None) and any(n.get("project_start_tick") is None for n in raw["notes"]):
            raise BridgeError("Cubase could not verify project-level tick positions for range filtering; omit start/end to read part-local ticks.")

        enriched = []
        for note in raw["notes"]:
            p_start = note.get("project_start_tick")
            if start_tick is not None and (p_start is None or p_start < start_tick):
                continue
            if end_tick is not None and (p_start is None or p_start >= end_tick):
                continue
            item = dict(note)
            item["note_name"] = midi_to_note_name(note["pitch"])
            if grid is not None:
                item["duration_beats"] = ticks_to_beats(note["duration_ticks"], grid.ppq)
                if p_start is not None:
                    pos = format_tick_position(grid, p_start)
                    item["position"] = pos["formatted"]
                    if "bbt" in item:
                        item["bbt"] = pos["formatted"]
                    item["bar"] = pos["bar"]
                    item["beat"] = pos["beat"]
                    item["tick"] = pos["tick"]
            if p_start is not None and (at := compact_position(grid, tempo, tick=p_start, seconds=note.get("seconds"))):
                item["at"] = at
            if include_mute and note["id"] in mutes:
                item["muted"] = mutes[note["id"]]
            enriched.append(item)

        total_count = len(enriched)
        if offset > 0 or limit is not None:
            page = enriched[offset : (offset + limit) if limit is not None else None]
            truncated = (offset + len(page)) < total_count
            next_offset = (offset + len(page)) if truncated else None
        else:
            page = enriched
            truncated = False
            next_offset = None

        out = dict(raw)
        out["notes"] = page
        out["note_count"] = len(page)
        out["total_note_count"] = total_count
        if offset > 0 or limit is not None:
            out["offset"] = offset
            out["truncated"] = truncated
            out["next_offset"] = next_offset
        out["middle_c_convention"] = "C3 = MIDI 60 (Cubase)"
        if grid is not None:
            out["ticks_per_quarter"] = grid.ppq
            if "part_bounds" in out:
                bounds = dict(out["part_bounds"])
                bounds["start_position"] = format_tick_position(grid, bounds["project_start_tick"])["formatted"]
                bounds["end_position"] = format_tick_position(grid, bounds["project_end_tick"])["formatted"]
                out["part_bounds"] = bounds
        return out

    @_pressure.observed
    @_cooperation.direct_edit
    def midi_add_notes(
        self,
        notes: list[AgentNoteInput],
        *,
        part: str | None = None,
        track: str | None = None,
        default_channel: int = 1,
        default_velocity: int = 100,
        repeat: Repeat | dict | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Add notes with musical positions, MIDI/Cubase/scientific pitches, and duration or end.
        Blind d6: track= (or a part= that names a MIDI/Instrument track) adds to that track's MIDI part that holds
        the notes, or creates one spanning their bars (as midi_compose does)."""
        if not notes:
            raise ValueError("Provide at least one note.")
        if not 1 <= default_channel <= 16:
            raise ValueError("default_channel must be 1..16.")
        if not 1 <= default_velocity <= 127:
            raise ValueError("default_velocity must be 1..127.")
        if isinstance(repeat, dict):
            repeat = Repeat.model_validate(repeat)

        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid = ScoreGrid.from_native(native_grid)
            tempo = _note_tempo(session, project, native_grid, notes)
            core_notes = self._core_notes(notes, grid, default_channel, default_velocity, tempo)
            groups = None
            if repeat is not None:
                core_notes, groups = self._repeat_notes(core_notes, grid, repeat, notes, tempo)
            part_note = None
            parts = midi_parts(rows, project)
            if part is None and track is None:
                resolved_part = self._resolve_part(session, project, parts, None)
            else:
                try:
                    if part is None:
                        raise LookupError
                    resolved_part = self._resolve_part(session, project, parts, part)
                except (BridgeError, ValueError, LookupError):
                    track_id = self._part_target_track(project, rows, part, track)
                    if track_id is None:
                        if part is not None:
                            raise
                        raise ValueError(f"No MIDI or Instrument track matches track={track!r}.")
                    resolved_part, part_note = self._part_for_notes(session, project, rows, grid, track_id,
                                                                    track or part, core_notes, checkpoint)
            # Performance (deploy 23): write in the same session; the part and grid were just read in it.
            res = self.core.add_midi_notes_resolved(session, resolved_part, grid, core_notes, checkpoint)
        out = self._enrich_added(res, grid)
        if part_note:
            out["part_used"] = part_note
        if groups is not None:
            out["repeat"] = {"groups": len(groups), "notes_per_group": len(core_notes) // len(groups),
                             "notes_requested": len(core_notes), "notes_added": len(res.get("added") or []),
                             "first_group": format_tick_position(grid, groups[0])["formatted"],
                             "last_group": format_tick_position(grid, groups[-1])["formatted"]}
        return out

    @staticmethod
    def _bar_of_tick(grid: ScoreGrid, tick: float) -> int:
        meter = grid.meters[0]
        for m in grid.meters:
            if m.native_tick <= tick:
                meter = m
        per_bar = meter.beats * meter.beat_ticks(grid.ppq)
        return meter.bar_index + 1 + int((Fraction(tick) - meter.native_tick) // per_bar)

    def _part_for_notes(self, session: MailboxSession, project: Project, rows: dict, grid: ScoreGrid, track_id: str,
                        track_label: str, core_notes: list[Note], checkpoint) -> tuple[Part, dict]:
        """Blind d6 (midi_add_notes track=...): the track's MIDI part that holds every note, else a new part from the
        first note's bar to the end of the last note's bar (one Undo step with the notes' own)."""
        starts = [float(resolve_tick(n.start, grid)) for n in core_notes]
        ends = [s + float(n.duration_ticks) if n.duration_ticks is not None else float(resolve_tick(n.end, grid))
                for s, n in zip(starts, core_notes)]
        lo, hi = min(starts), max(ends)
        for item in track_midi_bounds(session, project, track_id, rows):
            if (type(item.get("project_start_tick")) in (int, float)
                    and item["project_start_tick"] <= lo and item.get("project_end_tick", -1) >= hi):
                found = next((p for p in midi_parts(rows, project) if p.id == item["id"]), None)
                if found is not None:
                    return found, {"part_id": found.id, "name": item.get("name"), "created": False,
                                   "why": f"track {track_label!r}: its MIDI part that holds these notes"}
        first_bar, last_bar = self._bar_of_tick(grid, lo), self._bar_of_tick(grid, max(lo, hi - 1))
        start_tick, end_tick = grid.tick(Position(bar=first_bar)), grid.tick(Position(bar=last_bar + 1))
        name = f"{self._track_name(project, rows, track_id, track_label)} Part".strip()
        made = create_midi_part(session, project, track_id, name, ProjectTick(project_tick=start_tick),
                                ProjectTick(project_tick=end_tick), True, checkpoint)
        if made.get("status") != "applied" or not made.get("part_id"):
            raise BridgeError(made.get("error") or f"Could not create a MIDI part on track {track_label!r} for these notes.")
        fresh = checked(session, track_rows_wire(project, "midi"))
        found = next((p for p in midi_parts(fresh, project) if p.id == made["part_id"]), None)
        if found is None:
            raise BridgeError(f"The new MIDI part {made['part_id']} was created but could not be read back.")
        return found, {"part_id": found.id, "name": name, "created": True, "bars": f"{first_bar}..{last_bar}",
                       "why": f"track {track_label!r} had no MIDI part holding these notes"}

    @staticmethod
    def _repeat_notes(core_notes: list[Note], grid: ScoreGrid, repeat: Repeat,
                      inputs: list[AgentNoteInput] | None = None,
                      tempo: TempoMap | None = None) -> tuple[list[Note], list[float]]:
        """The given notes are group 1; each later group is shifted by the repeat step (bars follow the meter map)."""
        if parse_length(repeat.every).unit == "s":
            raise ValueError("Notes repeat in musical time: give every in beats, bars or ticks.")
        rows = []
        for n in core_notes:
            start = float(resolve_tick(n.start, grid))
            length = float(n.duration_ticks) if n.duration_ticks is not None else float(resolve_tick(n.end, grid)) - start
            rows.append((n, start, length))
        anchor = min(start for _, start, _ in rows)
        until = float(resolve_tick(parse_musical_position(repeat.until), grid)) if repeat.until is not None else None
        axis = TimeAxis(grid, tempo)
        groups = placements(axis, anchor, repeat.every, repeat.count, until)
        if len(groups) * len(rows) > 4096:
            raise ValueError("repeat would add more than 4096 notes in one call; use fewer groups.")
        out: list[Note] = []
        for g in groups:
            delta = g - anchor
            for i, (n, start, length) in enumerate(rows):
                t = start + delta
                # A bar, meter beat or time span may change length at the new location.
                if delta and inputs and inputs[i].duration is not None:
                    length = _note_duration_ticks(inputs[i].duration, t, axis)
                out.append(Note(pitch=n.pitch, velocity=n.velocity, channel=n.channel,
                                start=ProjectTick(project_tick=int(t) if float(t).is_integer() else t),
                                duration_ticks=int(length) if float(length).is_integer() else length))
        return out, groups

    @staticmethod
    def _core_notes(notes: list[AgentNoteInput], grid: ScoreGrid, default_channel: int, default_velocity: int,
                    tempo: TempoMap | None = None) -> list[Note]:
        axis = TimeAxis(grid, tempo)
        core_notes: list[Note] = []
        for item in notes:
            pitch = parse_pitch(item.pitch)
            start_pos = parse_musical_position(item.start)
            vel = item.velocity if item.velocity is not None else default_velocity
            ch = item.channel if item.channel is not None else default_channel
            if item.end is not None:
                end_pos = parse_musical_position(item.end)
                core_notes.append(Note(pitch=pitch, velocity=vel, channel=ch, start=start_pos, end=end_pos))
            elif item.duration is not None:
                dur_ticks = _note_duration_ticks(item.duration, resolve_tick(start_pos, grid), axis)
                core_notes.append(Note(pitch=pitch, velocity=vel, channel=ch, start=start_pos, duration_ticks=dur_ticks))
            elif item.duration_beats is not None:
                dur_ticks = duration_beats_to_ticks(item.duration_beats, grid)
                core_notes.append(Note(pitch=pitch, velocity=vel, channel=ch, start=start_pos, duration_ticks=dur_ticks))
            else:
                assert item.duration_ticks is not None
                core_notes.append(Note(pitch=pitch, velocity=vel, channel=ch, start=start_pos, duration_ticks=item.duration_ticks))
        return core_notes

    @staticmethod
    def _enrich_added(res: dict, grid: ScoreGrid) -> dict:
        # Enrich added echo with note_name and formatted musical start position
        enriched_added = []
        for row in res.get("added") or []:
            item = dict(row)
            item["note_name"] = midi_to_note_name(row["pitch"])
            item["duration_beats"] = ticks_to_beats(row["duration_ticks"], grid.ppq)
            start_dict = row.get("start")
            if isinstance(start_dict, dict) and ("bar" in start_dict or "project_tick" in start_dict):
                tick = resolve_tick(parse_musical_position(start_dict), grid)
                item["position"] = format_tick_position(grid, tick)["formatted"]
            enriched_added.append(item)
        return {**res, "added": enriched_added, "middle_c_convention": "C3 = MIDI 60 (Cubase)"}

    def midi_compose(self, chords: list[str], **kwargs) -> dict:
        out = self._midi_compose_inner(chords, **kwargs)
        # Blind r30/r32: jazz/pop spellings ('Bb^7', 'C9sus') and register digits ('Bb1') are accepted; say how each
        # non-literal symbol was read and which notes it produced.
        read = _chord_readings(out.get("voicings") if isinstance(out, dict) else None)
        if read:
            out["chords_read_as"] = read
        # Blind r26: pop/guitar 'C2' is read as Csus2; say so (Cadd2 keeps the third).
        twos = sorted({c for c in chords if isinstance(c, str) and re.fullmatch(r"[A-Ga-g](#|b)?2(:[0-9.]+)?(/[A-Ga-g](#|b)?)?", c.strip())})
        if twos and isinstance(out, dict) and not octave_notation(chords):
            out["chord_interpretation"] = (f"{', '.join(twos)} read as sus2 (root, 2nd, 5th). Write e.g. 'Cadd2' for root, "
                                           "2nd, 3rd, 5th.")
        vel = kwargs.get("velocity")
        if isinstance(vel, (list, tuple)) and isinstance(out, dict):
            out["velocity_per_chord"] = (f"velocity list {list(vel)} applied one value per chord in order, repeating from the "
                                         "start when there are more chords; the velocity_contour/humanize still shape it.")
        return out

    def _part_target_track(self, project, rows, part: str | None, track: str | None) -> str | None:
        """The track to compose into when `part` (no such MIDI part) names a MIDI/Instrument track."""
        for cand in dict.fromkeys(c for c in (part, track) if c):
            try:
                tid = self._resolve_track_id(project, rows, cand,
                                             allowed_families=("native_midi_track_event", "native_instrument_track_event"))
            except (BridgeError, ValueError):
                continue
            if part and track and cand == track and part.strip().casefold() != track.strip().casefold():
                continue  # part names something else that does not exist: keep the original error
            return tid
        return None

    def _midi_compose_inner(
        self,
        chords: list[str],
        *,
        part: str | None = None,
        track: str | None = None,
        part_name: str | None = None,
        create_track_if_missing: bool = False,
        color_index: int | None = None,
        start: PositionSpec = "1:1",
        key: str = "C major",
        pattern: PatternKind = "block",
        beats_per_chord: float = 4.0,
        octave: int = 3,
        velocity: int = 92,
        velocity_contour: VelocityContour = "accent_downbeat",
        gate: float = 0.92,
        swing: float = 0.0,
        humanize_velocity: int = 6,
        humanize_timing_beats: float = 0.0,
        voice_lead: bool = True,
        channel: int = 1,
        seed: int = 42,
        dry_run: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Compose voice-led chord progressions, arpeggios, basslines, or drum grooves directly into a MIDI Part (optionally auto-creating track+part in 1 call, or previewing offline with dry_run=true)."""
        if dry_run:
            plan = compose_progression(
                chords,
                key=key,
                pattern=pattern,
                beats_per_chord=beats_per_chord,
                octave=octave,
                velocity=velocity,
                velocity_contour=velocity_contour,
                gate=gate,
                swing=swing,
                humanize_velocity=humanize_velocity,
                humanize_timing_beats=humanize_timing_beats,
                voice_lead=voice_lead,
                channel=channel,
                seed=seed,
            )
            return {
                "status": "preview",
                "dry_run": True,
                "key": plan["key"],
                "pattern": plan["pattern"],
                "total_beats": plan["total_beats"],
                "note_count": plan["note_count"],
                "voicings": plan["voicings"],
                "preview_notes": [
                    {
                        "pitch": midi_to_note_name(n.pitch),
                        "midi_pitch": n.pitch,
                        "start_beats": round(n.start_beats, 4),
                        "duration_beats": round(n.duration_beats, 4),
                        "velocity": n.velocity,
                        "channel": n.channel,
                    }
                    for n in plan["notes"][:16]
                ],
                "preview_truncated": plan["note_count"] > 16,
            }

        created_track_id: str | None = None
        created_part_id: str | None = None
        color_result: dict[str, Any] | None = None
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid = ScoreGrid.from_native(native_grid)
            start_tick = resolve_tick(parse_musical_position(start), grid)
            beats_per_bar = 4.0
            for meter in grid.meters:
                if meter.native_tick <= start_tick:
                    beats_per_bar = meter.beats * (4.0 / meter.beat_unit)
                else:
                    break

            plan = compose_progression(
                chords,
                key=key,
                pattern=pattern,
                beats_per_chord=beats_per_chord,
                beats_per_bar=beats_per_bar,
                octave=octave,
                velocity=velocity,
                velocity_contour=velocity_contour,
                gate=gate,
                swing=swing,
                humanize_velocity=humanize_velocity,
                humanize_timing_beats=humanize_timing_beats,
                voice_lead=voice_lead,
                channel=channel,
                seed=seed,
            )

            if part is None and track is not None:
                # One-shot workflow: locate (or optionally create) track, optionally color it, then create a right-sized MIDI Part!
                try:
                    track_id = self._resolve_track_id(
                        project,
                        rows,
                        track,
                        allowed_families=("native_midi_track_event", "native_instrument_track_event"),
                    )
                except BridgeError:
                    if not create_track_if_missing:
                        raise
                    tr_res = create_tracks(session, project, [TrackSpec(kind="midi", name=track)], checkpoint)
                    if tr_res.get("status") != "applied" or not tr_res.get("tracks"):
                        raise BridgeError(tr_res.get("error") or f"Failed to create MIDI track {track!r}.")
                    track_id = str(tr_res["tracks"][0]["id"])
                    created_track_id = track_id
                if color_index is not None and project.supports("set_project_track_color"):
                    # DeepSeek d3: a colour Cubase refuses must not fail the compose - write the notes, report the colour.
                    try:
                        color_result = set_track_color(
                            session, project, track_id.removeprefix(f"{project.id}."), color_index, checkpoint
                        )
                    except (BridgeError, ValueError) as exc:
                        color_result = {"status": "not_applied", "requested_color_index": color_index, "error": str(exc)}
                    if isinstance(color_result, dict) and color_result.get("status") not in ("applied", "no_change"):
                        color_result = {"status": "not_applied", "requested_color_index": color_index,
                                        **{k: v for k, v in color_result.items() if k != "status"}}
                        try:
                            palette = read_track_color_palette(session, project)
                            color_result["palette"] = [c for c in palette.get("choices") or []][:64]
                        except BridgeError:
                            pass
                        color_result["note"] = ("The notes were written; the track colour was not changed. Pick an "
                                                "index from palette with track_organize(action='set_color', palette_index=...), or leave it.")
                end_tick = int(round(float(start_tick) + max(beats_per_bar, float(plan["total_beats"])) * grid.ppq))
                p_name = (part_name or f"{self._track_name(project, rows, track_id, track)} Part").strip() or "Composed Part"
                p_res = create_midi_part(
                    session,
                    project,
                    track_id,
                    p_name,
                    ProjectTick(project_tick=int(round(float(start_tick)))),
                    ProjectTick(project_tick=end_tick),
                    True,
                    checkpoint,
                )
                if p_res.get("status") != "applied" or not p_res.get("part_id"):
                    raise BridgeError(p_res.get("error") or f"Failed to create MIDI Part {p_name!r} on track {track!r}.")
                target_part_id = str(p_res["part_id"])
                created_part_id = target_part_id
            else:
                parts_now = midi_parts(rows, project)
                try:
                    target_part_id = self._resolve_part(session, project, parts_now, part).id
                except (BridgeError, ValueError):
                    # Blind r36c: part= named the Instrument track (no part existed yet). When it names a MIDI or
                    # Instrument track, compose into a new part on it - the same as track=<that track>.
                    retry_track = self._part_target_track(project, rows, part, track)
                    if retry_track is None:
                        raise
                    target_part_id = None
        if target_part_id is None:  # outside the bridge session (sessions do not nest)
            return {**self._midi_compose_inner(
                chords, part=None, track=retry_track, part_name=part_name, color_index=color_index, start=start,
                key=key, pattern=pattern, beats_per_chord=beats_per_chord, octave=octave, velocity=velocity,
                velocity_contour=velocity_contour, gate=gate, swing=swing, humanize_velocity=humanize_velocity,
                humanize_timing_beats=humanize_timing_beats, voice_lead=voice_lead, channel=channel, seed=seed,
                checkpoint=checkpoint),
                "part_note": f"{part!r} is a track, not a MIDI part: composed into a new part on it."}

        core_notes: list[Note] = []
        for n in plan["notes"]:
            t_start = max(0, int(round(float(start_tick) + n.start_beats * grid.ppq)))
            dur_ticks = max(1, int(round(n.duration_beats * grid.ppq)))
            core_notes.append(
                Note(
                    pitch=n.pitch,
                    velocity=n.velocity,
                    channel=n.channel,
                    start=ProjectTick(project_tick=t_start),
                    duration_ticks=dur_ticks,
                )
            )
        write_res = dict(self.core.add_midi_notes(core_notes, target_part_id, checkpoint))
        raw_added = write_res.get("added") or []
        compact_added = [
            {
                "id": row["id"],
                "pitch": row["pitch"],
                "note_name": midi_to_note_name(row["pitch"]),
                "velocity": row["velocity"],
                "start": row["start"],
                "duration_ticks": row["duration_ticks"],
            }
            for row in raw_added[:12]
        ]
        out: dict[str, Any] = {
            **write_res,
            "added": compact_added,
            "added_count": len(raw_added),
            "added_truncated": len(raw_added) > 12,
            "key": plan["key"],
            "pattern": plan["pattern"],
            "total_beats": plan["total_beats"],
            "composed_note_count": plan["note_count"],
            "voicings": plan["voicings"],
            "middle_c_convention": "C3 = MIDI 60 (Cubase)",
        }
        if created_track_id is not None:
            out["created_track_id"] = created_track_id
        if created_part_id is not None:
            out["created_part_id"] = created_part_id
        if color_result is not None:
            out["track_color"] = color_result
        return out

    @_cooperation.direct_edit
    def midi_edit_notes(
        self,
        edits: list[AgentNoteEditInput],
        *,
        part: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Edit pitch, velocity, start position, duration/end, and/or mute on existing notes."""
        if not edits:
            raise ValueError("Provide at least one note edit.")
        if len({e.id for e in edits}) != len(edits):
            raise ValueError("Each note ID may appear at most once.")

        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid = ScoreGrid.from_native(native_grid)
            target_part = self._resolve_part(session, project, midi_parts(rows, project), part)

            # Read fresh notes to fill optional expected_* values and compute current timing.
            # Build 52: ONE read_midi_parts (rows + origin + bounds) instead of the family snapshot + endpoint frames.
            from .core import midi_fast
            snap = midi_fast.note_snapshot(session, target_part) or read_event_payload(session, target_part)
            current_notes = {
                row["event_id"]: row
                for row in snap["payload"]["events"]
                if row.get("kind") == 1 and isinstance(row.get("event_id"), str)
            }
            _cooperation.verify_notes(target_part.id, edits, current_notes)
            for edit in edits:
                row = current_notes.get(edit.id)
                if row is None:
                    raise BridgeError(f"Note {edit.id} was not found in part {target_part.id}. Refresh midi_read_notes.")
                if edit.expected_pitch is not None and row["note_pitch"] != edit.expected_pitch:
                    raise BridgeError(
                        f"Note {edit.id} pitch is {row['note_pitch']}, not expected {edit.expected_pitch}. Refresh midi_read_notes."
                    )
                if edit.expected_velocity is not None and row["note_velocity_projection"] != edit.expected_velocity:
                    raise BridgeError(
                        f"Note {edit.id} velocity is {row['note_velocity_projection']}, not expected {edit.expected_velocity}."
                    )

            has_time_change = any(
                e.start is not None or e.duration is not None or e.duration_beats is not None
                or e.duration_ticks is not None or e.end is not None
                for e in edits
            )
            has_value_change = any(e.pitch is not None or e.velocity is not None for e in edits)
            mute_edits = [e for e in edits if e.muted is not None]

            summary: dict[str, Any] = {"part_id": target_part.id, "status": "no_change", "operations": []}

            if has_value_change and not has_time_change:
                # Check if all changed notes share ONE uniform (pitch_delta, vel_delta).
                # If uniform -> verified journaled transform_notes (1 history step, supports undo_midi_edit).
                # If heterogeneous (e.g., chord velocity voicing!) -> 1 atomic edit_midi_notes_batch_native_planned!
                core_edits = []
                deltas: set[tuple[int, int]] = set()
                planned_val_changes: list[PlannedNoteChange] = []
                for edit in edits:
                    if edit.pitch is None and edit.velocity is None:
                        continue
                    row = current_notes[edit.id]
                    new_pitch = parse_pitch(edit.pitch) if edit.pitch is not None else None
                    eff_p = new_pitch if new_pitch is not None else row["note_pitch"]
                    eff_v = edit.velocity if edit.velocity is not None else row["note_velocity_projection"]
                    if (eff_p, eff_v) != (row["note_pitch"], row["note_velocity_projection"]):
                        deltas.add((eff_p - row["note_pitch"], eff_v - row["note_velocity_projection"]))
                        planned_val_changes.append(
                            PlannedNoteChange(
                                event_id=edit.id,
                                pitch=new_pitch if new_pitch != row["note_pitch"] else None,
                                velocity=edit.velocity if edit.velocity != row["note_velocity_projection"] else None,
                            )
                        )
                    core_edits.append(
                        NoteEdit(
                            id=edit.id,
                            expected_pitch=row["note_pitch"],
                            expected_velocity=row["note_velocity_projection"],
                            pitch=new_pitch,
                            velocity=edit.velocity,
                        )
                    )
                if len(deltas) > 1 and project.supports("edit_midi_notes_batch_native_planned"):
                    plan_res = edit_notes_planned(session, target_part, planned_val_changes, checkpoint)
                    for ch_row in plan_res.get("changed") or []:
                        ch_row["note_name"] = midi_to_note_name(ch_row["pitch"])
                    summary["planned_edit"] = plan_res
                    summary["operations"].append("planned_edit")
                    summary["status"] = plan_res["status"]
                    if plan_res["status"] == "incomplete":
                        return summary
                else:
                    val_res = edit_note_values(session, target_part, core_edits, checkpoint)
                    for ch_row in val_res.get("changed") or []:
                        ch_row["note_name"] = midi_to_note_name(ch_row["pitch"])
                    summary["value_edit"] = val_res
                    summary["operations"].append("value_edit")
                    summary["status"] = val_res["status"]
                    if val_res["status"] == "incomplete":
                        return summary

            elif has_time_change:
                # Need timeline origin + Cubase native tick->seconds mapping for accurate tempo-aware move/resize.
                from .core.timeline import read_part_timeline

                if snap.get("native_path") == "read_midi_parts":
                    origin = snap["content_origin_tick"]
                else:
                    timeline = read_part_timeline(session.call, project, target_part, snap)
                    origin = timeline.content_origin_tick if timeline is not None else None
                ticks_needed: set[Tick] = set()
                axis = TimeAxis(grid, _note_tempo(session, project, native_grid, edits))
                plan_specs: list[tuple[AgentNoteEditInput, int | None, int | None, Tick | None, Tick | None]] = []

                for edit in edits:
                    if all(x is None for x in (edit.pitch, edit.velocity, edit.start, edit.duration,
                                                edit.duration_beats, edit.duration_ticks, edit.end)):
                        continue
                    row = current_notes[edit.id]
                    new_pitch = parse_pitch(edit.pitch) if edit.pitch is not None else None
                    new_vel = edit.velocity

                    cur_proj_start: Tick | None = (
                        row["stored_start_native"] + origin if origin is not None else None
                    )
                    new_start_tick: Tick | None = None
                    if edit.start is not None:
                        new_start_tick = resolve_tick(parse_musical_position(edit.start), grid)
                        ticks_needed.add(new_start_tick)

                    eff_start_tick = new_start_tick if new_start_tick is not None else cur_proj_start
                    new_end_tick: Tick | None = None
                    if edit.end is not None:
                        new_end_tick = resolve_tick(parse_musical_position(edit.end), grid)
                    elif edit.duration is not None:
                        if eff_start_tick is None:
                            raise BridgeError("Cubase could not establish the part origin tick to compute duration.")
                        new_end_tick = eff_start_tick + _note_duration_ticks(edit.duration, eff_start_tick, axis)
                    elif edit.duration_beats is not None:
                        if eff_start_tick is None:
                            raise BridgeError("Cubase could not establish the part origin tick to compute duration_beats.")
                        new_end_tick = eff_start_tick + duration_beats_to_ticks(edit.duration_beats, grid)
                    elif edit.duration_ticks is not None:
                        if eff_start_tick is None:
                            raise BridgeError("Cubase could not establish the part origin tick to compute duration_ticks.")
                        new_end_tick = eff_start_tick + edit.duration_ticks
                    elif new_start_tick is not None:
                        # Native-planned batch requires explicit canonical duration whenever start moves.
                        new_end_tick = new_start_tick + row["stored_length_native"]

                    if new_end_tick is not None:
                        if eff_start_tick is None or new_end_tick <= eff_start_tick:
                            raise ValueError(f"Note {edit.id} end must be strictly after its start.")
                        ticks_needed.add(eff_start_tick)
                        ticks_needed.add(new_end_tick)

                    plan_specs.append((edit, new_pitch, new_vel, new_start_tick, new_end_tick))

                fast_plan = midi_fast.planned_note_ticks(session, target_part, [
                    (e.id, p, v, s, t, current_notes[e.id]["stored_start_native"] + origin if origin is not None else None)
                    for e, p, v, s, t in plan_specs], checkpoint) if plan_specs else None
                if fast_plan is not None:  # build 52: ONE engine request in ticks, no coordinate queries
                    summary["planned_edit"] = fast_plan
                    summary["operations"].append("planned_edit")
                    summary["status"] = fast_plan["status"]
                    if fast_plan["status"] == "incomplete":
                        return summary
                    plan_specs = []
                    ticks_needed = set()
                mapped = map_ticks(session, target_part, ticks_needed) if ticks_needed else {}
                planned_changes: list[PlannedNoteChange] = []
                for edit, new_pitch, new_vel, new_start_tick, new_end_tick in plan_specs:
                    row = current_notes[edit.id]
                    start_sec = mapped[new_start_tick].seconds if new_start_tick is not None else None
                    dur_sec: float | None = None
                    if new_end_tick is not None:
                        eff_start_tick = new_start_tick if new_start_tick is not None else (row["stored_start_native"] + origin)
                        dur_sec = mapped[new_end_tick].seconds - mapped[eff_start_tick].seconds
                        if dur_sec <= 0:
                            raise ValueError(f"Note {edit.id} resolved to non-positive duration.")
                    planned_changes.append(
                        PlannedNoteChange(
                            event_id=edit.id,
                            pitch=new_pitch,
                            velocity=new_vel,
                            start_seconds=start_sec,
                            duration_seconds=dur_sec,
                            start_tick=new_start_tick,
                            end_tick=new_end_tick,
                        )
                    )
                if planned_changes:
                    plan_res = edit_notes_planned(session, target_part, planned_changes, checkpoint)
                    for ch_row in plan_res.get("changed") or []:
                        ch_row["note_name"] = midi_to_note_name(ch_row["pitch"])
                    summary["planned_edit"] = plan_res
                    summary["operations"].append("planned_edit")
                    summary["status"] = plan_res["status"]
                    if plan_res["status"] == "incomplete":
                        return summary

            if mute_edits:
                to_mute = [e.id for e in mute_edits if e.muted is True]
                to_unmute = [e.id for e in mute_edits if e.muted is False]
                mute_results = []
                if to_mute:
                    m_res = set_note_mutes(session, target_part, to_mute, "mute", checkpoint)
                    mute_results.append(m_res)
                    if m_res["status"] == "incomplete":
                        summary["mute_edits"] = mute_results
                        summary["status"] = "incomplete"
                        return summary
                    if m_res["status"] == "applied":
                        summary["status"] = "applied"
                if to_unmute:
                    u_res = set_note_mutes(session, target_part, to_unmute, "unmute", checkpoint)
                    mute_results.append(u_res)
                    if u_res["status"] == "incomplete":
                        summary["mute_edits"] = mute_results
                        summary["status"] = "incomplete"
                        return summary
                    if u_res["status"] == "applied":
                        summary["status"] = "applied"
                summary["mute_edits"] = mute_results
                summary["operations"].append("mute_edit")

            return summary

    def midi_transform_notes(
        self,
        action: TransformKind,
        *,
        part: str | None = None,
        event_ids: list[str] | None = None,
        start: PositionSpec | None = None,
        end: PositionSpec | None = None,
        grid_division: str = "1/16",
        strength: float = 1.0,
        swing: float = 0.0,
        quantize_ends: bool = False,
        semitones: int = 0,
        scale: str | None = None,
        factor: float = 1.0,
        offset: int = 0,
        start_velocity: int | None = None,
        end_velocity: int | None = None,
        timing_ticks: int = 12,
        velocity_range: int = 8,
        seed: int = 42,
        gap_ticks: int = 1,
        duration_beats: float | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Background-safe musical transforms on MIDI notes (quantize, transpose+scale, velocity_scale/ramp, humanize, legato, fixed/scale length)."""
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid = ScoreGrid.from_native(native_grid)
            target_part = self._resolve_part(session, project, midi_parts(rows, project), part)
            st_tick = resolve_tick(parse_musical_position(start), grid) if start is not None else None
            en_tick = resolve_tick(parse_musical_position(end), grid) if end is not None else None
            params = NoteTransformParams(
                action=action,
                grid_division=grid_division,
                strength=strength,
                swing=swing,
                quantize_ends=quantize_ends,
                semitones=semitones,
                scale=scale,
                factor=factor,
                offset=offset,
                start_velocity=start_velocity,
                end_velocity=end_velocity,
                timing_ticks=timing_ticks,
                velocity_range=velocity_range,
                seed=seed,
                gap_ticks=gap_ticks,
                duration_beats=duration_beats,
            )
            out = dict(
                transform_midi_notes(
                    session,
                    target_part,
                    grid,
                    params,
                    event_ids=event_ids,
                    start_tick=st_tick,
                    end_tick=en_tick,
                    checkpoint=checkpoint,
                )
            )
            changed = out.get("changed") or []
            if len(changed) > 12:
                out["changed"] = changed[:12]
                out["changed_truncated"] = True
            return out

    def note_expression_read(
        self,
        *,
        part: str | None = None,
        channel: str | None = None,
        include_catalog: bool = False,
        bus_index: int = 0,
        midi_channel: int = 1,
    ) -> dict:
        """Read native per-note Note Expression points in a MIDI Part and/or VST3 Note Expression types on an Instrument channel."""
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=native_grid)
            out: dict[str, Any] = {"project_id": project.id}
            if part is not None or not include_catalog:
                target_part = self._resolve_part(session, project, midi_parts(rows, project), part)
                census = read_part_note_expression(session, target_part)
                enriched_pts = []
                for pt in census["points"]:
                    row = dict(pt)
                    sec = pt.get("formal_time_scalar")
                    if type(sec) in (int, float) and math.isfinite(sec):
                        self._annotate_seconds(row, float(sec), grid, tempo)
                    enriched_pts.append(row)
                out["part_expression"] = {**census, "points": enriched_pts}
            if include_catalog:
                if channel is None:
                    raise ValueError("include_catalog=true requires channel (Instrument Track ID, mixer channel ID, or unique name).")
                ch_id = self._resolve_channel_id(session, project, channel)
                out["instrument_catalog"] = read_instrument_note_expression_types(
                    session, project, ch_id, bus_index=bus_index, channel=midi_channel
                )
            return out

    def note_expression_edit(
        self,
        action: Literal["initialize", "add_parameter", "add_points", "delete_points", "edit_points"],
        *,
        part: str | None = None,
        note_id: str | None = None,
        parameter_id: int | None = None,
        points: list[AgentNoteExpressionPointInput] | None = None,
        delete_point_ids: list[str] | None = None,
        edits: list[AgentNoteExpressionEditInput] | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Initialize, add/delete, or edit Note Expression points using musical positions (background-safe, auto-retained)."""
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid = ScoreGrid.from_native(native_grid)
            target_part = self._resolve_part(session, project, midi_parts(rows, project), part)

            if action == "initialize":
                if not note_id or not points:
                    raise ValueError("action='initialize' requires note_id and 1..16 points (each with parameter_id, position, normalized).")
                ticks = [resolve_tick(parse_musical_position(p.position), grid) for p in points]
                mapped = map_ticks(session, target_part, set(ticks))
                specs = []
                for p, t in zip(points, ticks):
                    pid = p.parameter_id if p.parameter_id is not None else parameter_id
                    if pid is None:
                        raise ValueError("Each initialize point requires parameter_id (or pass top-level parameter_id).")
                    specs.append(NoteExpressionPointSpec(parameter_id=pid, seconds=mapped[t].seconds, normalized=p.normalized))
                return dict(initialize_note_expression(session, target_part, note_id, specs, checkpoint))

            if action in ("add_parameter", "add_points", "delete_points"):
                if not note_id or parameter_id is None:
                    raise ValueError(f"action={action!r} requires note_id and parameter_id.")
                add_pairs = None
                if points:
                    ticks = [resolve_tick(parse_musical_position(p.position), grid) for p in points]
                    mapped = map_ticks(session, target_part, set(ticks))
                    add_pairs = [(mapped[t].seconds, p.normalized) for p, t in zip(points, ticks)]
                return dict(
                    edit_note_expression_collection(
                        session,
                        target_part,
                        note_id,
                        parameter_id,
                        add_points=add_pairs,
                        delete_point_ids=delete_point_ids,
                        new_parameter_id=parameter_id if action == "add_parameter" else None,
                        checkpoint=checkpoint,
                    )
                )

            if action == "edit_points":
                if not edits:
                    raise ValueError("action='edit_points' requires edits.")
                has_time = any(e.position is not None for e in edits)
                if not has_time:
                    val_specs = [
                        NoteExpressionValueEditSpec(
                            note_id=e.note_id,
                            point_id=e.point_id,
                            parameter_id=e.parameter_id,
                            new_normalized=float(e.normalized),
                        )
                        for e in edits
                        if e.normalized is not None
                    ]
                    return dict(edit_note_expression_values(session, target_part, val_specs, checkpoint))
                pos_ticks: dict[int, Tick] = {}
                for i, e in enumerate(edits):
                    if e.position is not None:
                        pos_ticks[i] = resolve_tick(parse_musical_position(e.position), grid)
                mapped = map_ticks(session, target_part, set(pos_ticks.values())) if pos_ticks else {}
                field_specs = [
                    NoteExpressionFieldEditSpec(
                        note_id=e.note_id,
                        point_id=e.point_id,
                        parameter_id=e.parameter_id,
                        new_normalized=e.normalized,
                        new_seconds=mapped[pos_ticks[i]].seconds if i in pos_ticks else None,
                    )
                    for i, e in enumerate(edits)
                ]
                return dict(edit_note_expression_fields(session, target_part, field_specs, checkpoint))
            raise ValueError(f"Unsupported Note Expression action: {action!r}.")

    def midi_delete_events(
        self,
        event_ids: list[str],
        *,
        part: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        with self.mailbox.session() as session:
            project, all_parts = current_midi_parts(session)
            target_part = self._resolve_part(session, project, all_parts, part)
            return dict(delete_part_events(session, target_part, event_ids, checkpoint))

    def midi_set_event_channels(
        self,
        edits: list[MidiEventChannelEdit],
        *,
        part: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        with self.mailbox.session() as session:
            project, all_parts = current_midi_parts(session)
            target_part = self._resolve_part(session, project, all_parts, part)
            return dict(edit_midi_event_channels(session, target_part, edits, checkpoint))

    def midi_read_controls(
        self,
        part: str | None = None,
        *,
        controller: int | None = None,
        scope: Literal["part", "editor_selection"] = "part",
    ) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=native_grid)
            resolved_part_id = (
                self._resolve_part(session, project, midi_parts(rows, project), part).id if part is not None else None
            )
        raw = self.core.read_midi_controls(resolved_part_id, controller, scope)  # tempo: compact_position seconds
        enriched = []
        for pt in raw["controls"]:
            item = dict(pt)
            if name := cc_name(pt["controller"]):
                item["controller_name"] = name
            if grid is not None and "project_tick" in pt:
                pos = format_tick_position(grid, pt["project_tick"])
                item["position"] = pos["formatted"]
                if "bbt" in item:
                    item["bbt"] = pos["formatted"]
                item["bar"] = pos["bar"]
                item["beat"] = pos["beat"]
                item["tick"] = pos["tick"]
            if "project_tick" in pt and (at := compact_position(grid, tempo, tick=pt["project_tick"], seconds=pt.get("seconds"))):
                item["at"] = at
            enriched.append(item)
        return {**raw, "controls": enriched}

    @_cooperation.direct_edit
    def midi_add_controls(
        self,
        controls: list[AgentControlInput],
        *,
        part: str | None = None,
        default_channel: int = 1,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        if not 1 <= default_channel <= 16:
            raise ValueError("default_channel must be 1..16.")
        core_controls = [
            ControlPoint(
                controller=c.controller,
                value=c.value,
                channel=c.channel if c.channel is not None else default_channel,
                position=parse_musical_position(c.position),
            )
            for c in controls
        ]
        # Performance (deploy 23): the part is resolved inside the write's own session (one status/gate/rows round).
        return self.core.add_midi_controls(core_controls, None, checkpoint,
                                           resolve=lambda s, project, parts: self._resolve_part(s, project, parts, part))

    @_cooperation.direct_edit
    def midi_edit_controls(
        self,
        edits: list[AgentControlEditInput],
        *,
        part: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Edit value, position, and/or curve shape on existing MIDI CC points."""
        if not edits:
            raise ValueError("Provide at least one CC edit.")
        with self.mailbox.session() as session:
            project, all_parts = current_midi_parts(session)
            target_part = self._resolve_part(session, project, all_parts, part)
            target_part_id = target_part.id

        current = self.core.read_midi_controls(target_part_id)
        by_id = {pt["id"]: pt for pt in current["controls"]}
        for e in edits:
            row = by_id.get(e.id)
            if row is None:
                raise BridgeError(f"CC point {e.id} was not found in part {target_part_id}. Refresh midi_read_controls.")
            if e.expected_value is not None and row["value"] != e.expected_value:
                raise BridgeError(f"CC point {e.id} value is {row['value']}, not expected {e.expected_value}.")
            if e.expected_project_tick is not None and row.get("project_tick") != e.expected_project_tick:
                raise BridgeError(f"CC point {e.id} project_tick changed. Refresh midi_read_controls.")

        summary: dict[str, Any] = {"part_id": target_part_id, "status": "no_change"}
        value_edits = [
            ControlValueEdit(id=e.id, expected_value=by_id[e.id]["value"], value=e.value)
            for e in edits
            if e.value is not None
        ]
        if value_edits:
            val_res = self.core.edit_midi_controls(target_part_id, value_edits, checkpoint)
            summary["value_edit"] = val_res
            summary["status"] = val_res["status"]
            if val_res["status"] == "incomplete":
                return summary

        move_edits = []
        for e in edits:
            if e.position is not None:
                ptick = by_id[e.id].get("project_tick")
                if ptick is None:
                    raise BridgeError(f"CC point {e.id} has no verified project_tick for moving.")
                move_edits.append(
                    ControlMove(id=e.id, expected_project_tick=ptick, position=parse_musical_position(e.position))
                )
        if move_edits:
            mv_res = self.core.move_midi_controls(target_part_id, move_edits, checkpoint)
            summary["move_edit"] = mv_res
            if mv_res["status"] == "incomplete":
                summary["status"] = "incomplete"
                return summary
            if mv_res["status"] == "applied":
                summary["status"] = "applied"

        curve_edits = [e for e in edits if e.curve is not None]
        if curve_edits:
            curve_results = []
            with self.mailbox.session() as session:
                project, all_parts = current_midi_parts(session)
                target_part = choose_part(session, all_parts, target_part_id)
                for e in curve_edits:
                    c_res = edit_curve_shape(
                        session,
                        target_part,
                        e.id,
                        e.curve,
                        family="cc",
                        bezier_xyw=e.bezier_xyw,
                        checkpoint=checkpoint,
                    )
                    curve_results.append(c_res)
                    if c_res["status"] == "incomplete":
                        summary["curve_edits"] = curve_results
                        summary["status"] = "incomplete"
                        return summary
                    summary["status"] = "applied"
            summary["curve_edits"] = curve_results

        return summary

    def midi_read_lanes(
        self,
        part: str | None = None,
        *,
        kind: MidiLaneKind | None = None,
        scope: Literal["part", "editor_selection"] = "part",
    ) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=native_grid)
            resolved_part_id = (
                self._resolve_part(session, project, midi_parts(rows, project), part).id if part is not None else None
            )
        raw = self.core.read_midi_lanes(resolved_part_id, kind, scope)
        enriched = []
        for ev in raw["events"]:
            item = dict(ev)
            if item.get("kind") == "poly_pressure" and type(item.get("note_number")) is int:
                item["note_name"] = midi_to_note_name(item["note_number"])
            if grid is not None and "project_tick" in item:
                pos = format_tick_position(grid, item["project_tick"])
                item["position"] = pos["formatted"]
                if "bbt" in item:
                    item["bbt"] = pos["formatted"]
                item["bar"] = pos["bar"]
                item["beat"] = pos["beat"]
                item["tick"] = pos["tick"]
            if "project_tick" in item and (at := compact_position(grid, tempo, tick=item["project_tick"], seconds=item.get("seconds"))):
                item["at"] = at
            enriched.append(item)
        return {**raw, "events": enriched}

    def midi_add_lane_points(
        self,
        points: list[AgentLaneAddInput],
        *,
        part: str | None = None,
        default_channel: int = 1,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        if not 1 <= default_channel <= 16:
            raise ValueError("default_channel must be 1..16.")
        with self.mailbox.session() as session:
            project, all_parts = current_midi_parts(session)
            resolved_part = self._resolve_part(session, project, all_parts, part)
        core_points: list[MidiLanePoint] = []
        for pt in points:
            ch = pt.channel if pt.channel is not None else default_channel
            pos = parse_musical_position(pt.position)
            if pt.kind == "pitch_bend":
                if pt.value is not None and pt.signed_value is not None:
                    raise ValueError("Specify either value (0..16383) or signed_value (-8192..8191) for pitch_bend.")
                val = pt.value if pt.value is not None else (pt.signed_value + 8192 if pt.signed_value is not None else None)
                if val is None:
                    raise ValueError("pitch_bend requires value (0..16383) or signed_value (-8192..8191).")
                core_points.append(PitchBendPoint(kind="pitch_bend", channel=ch, position=pos, value=val))
            elif pt.kind == "program_change":
                if pt.program_number is None:
                    raise ValueError("program_change requires program_number (0..127).")
                core_points.append(ProgramChangePoint(kind="program_change", channel=ch, position=pos, program_number=pt.program_number))
            elif pt.kind == "channel_pressure":
                if pt.pressure is None:
                    raise ValueError("channel_pressure requires pressure (0..127).")
                core_points.append(ChannelPressurePoint(kind="channel_pressure", channel=ch, position=pos, pressure=pt.pressure))
            else:
                if pt.note_number is None or pt.pressure is None:
                    raise ValueError("poly_pressure requires note_number and pressure (0..127).")
                core_points.append(
                    PolyPressurePoint(
                        kind="poly_pressure",
                        channel=ch,
                        position=pos,
                        note_number=parse_pitch(pt.note_number),
                        pressure=pt.pressure,
                    )
                )
        return dict(self.core.add_midi_lane_points(core_points, resolved_part.id, checkpoint))

    def midi_edit_lane_points(
        self,
        edits: list[AgentLaneEditInput],
        *,
        part: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Edit values, positions, channels, poly keys, and/or curve shapes on existing non-CC MIDI lane events."""
        if not edits:
            raise ValueError("Provide at least one MIDI lane edit.")
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, native_grid = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
            grid = ScoreGrid.from_native(native_grid)
            target_part = self._resolve_part(session, project, midi_parts(rows, project), part)

            summary: dict[str, Any] = {"part_id": target_part.id, "status": "no_change"}

            # 1) Value edits
            val_specs: list[LaneValueEditSpec] = []
            for e in edits:
                if e.value is not None or e.signed_pitch_bend is not None or e.sysex_hex is not None:
                    new_val = e.value if e.value is not None else (e.signed_pitch_bend + 8192 if e.signed_pitch_bend is not None else None)
                    val_specs.append(LaneValueEditSpec(event_id=e.id, new_value=new_val, new_sysex_hex=e.sysex_hex))
            if val_specs:
                v_res = edit_lane_values(session, target_part, val_specs, checkpoint)
                summary["value_edit"] = v_res
                summary["status"] = v_res["status"]
                if v_res["status"] == "incomplete":
                    return summary

            stage = "field_edit"
            try:
                # 2) Field edits (channel, start time, poly key)
                field_candidates = [e for e in edits if e.position is not None or e.channel is not None or e.note_number is not None]
                if field_candidates:
                    ticks = {resolve_tick(parse_musical_position(e.position), grid) for e in field_candidates if e.position is not None}
                    mapped = map_ticks(session, target_part, ticks) if ticks else {}
                    f_specs: list[LaneFieldEditSpec] = []
                    for e in field_candidates:
                        sec = mapped[resolve_tick(parse_musical_position(e.position), grid)].seconds if e.position is not None else None
                        key = parse_pitch(e.note_number) if e.note_number is not None else None
                        f_specs.append(LaneFieldEditSpec(event_id=e.id, new_channel=e.channel, new_seconds=sec, new_note_number=key))
                    f_res = edit_lane_fields(session, target_part, f_specs, checkpoint)
                    summary["field_edit"] = f_res
                    if f_res["status"] == "incomplete":
                        summary["status"] = "incomplete"
                        return summary
                    if f_res["status"] == "applied":
                        summary["status"] = "applied"

                stage = "curve_edits"
                # 3) Curve shape edits
                curve_candidates = [e for e in edits if e.curve is not None]
                if curve_candidates:
                    lane_snap = read_midi_lanes(session, target_part)
                    kind_by_id = {ev["id"]: ev["kind"] for ev in lane_snap["events"]}
                    fam_map: dict[str, CurveFamily] = {
                        "channel_pressure": "channel_pressure",
                        "pitch_bend": "pitch_bend14",
                        "poly_pressure": "poly_pressure",
                    }
                    curve_results = []
                    summary["curve_edits"] = curve_results
                    for e in curve_candidates:
                        ev_kind = kind_by_id.get(e.id)
                        if ev_kind not in fam_map:
                            raise ValueError(f"Event {e.id} ({ev_kind}) does not support curve shape editing.")
                        c_res = edit_curve_shape(
                            session, target_part, e.id, e.curve, family=fam_map[ev_kind], bezier_xyw=e.bezier_xyw, checkpoint=checkpoint
                        )
                        curve_results.append(c_res)
                        if c_res["status"] == "incomplete":
                            summary["status"] = "incomplete"
                            return summary
                        summary["status"] = "applied"

                return summary
            except (BridgeError, ValueError, ModalDialogUp) as exc:
                # A later validation or read can fail after Cubase retained earlier edits.
                # Report those receipts so callers do not repeat a successful write.
                if summary["status"] != "applied":
                    raise
                summary.update(status="incomplete", failed_stage=stage, error=str(exc))
                if isinstance(exc, (BridgeError, ModalDialogUp)):
                    summary["stage_outcome"] = exc.outcome
                    if exc.request_id is not None:
                        summary["request_id"] = str(exc.request_id)
                    if exc.outcome == "unknown":
                        summary["result_unknown"] = True
                    if exc.pending_batch is not None:
                        summary["pending_batch"] = exc.pending_batch
                if isinstance(exc, ModalDialogUp):
                    summary.update(busy=True, reason="modal_dialog_open")
                return summary

    # ---- Mixer, Routing, Sends, Plugins, Strip & Automation --------------

    @_pressure.observed
    def mixer_read(self, channel: str | None = None, *, fields: list[str] | None = None) -> dict:
        from .core import mixer_temporary as temporary_mix
        from .core.mixer import MixerChannel
        if fields is not None:
            if not isinstance(fields, list) or any(not isinstance(k, str) or
                    (k != "pan" and k not in MixerChannel.__annotations__) for k in fields):
                raise ValueError("Use mixer channel fields: pan (=pan_normalized, 0 left, .5 center, 1 right), "
                                 + ", ".join(MixerChannel.__annotations__))
            keys = {k: ("pan_normalized" if k == "pan" else k) for k in ("id", "name", *fields)}
        if temporary_mix.pending(self):
            _batch_scope.forget("inspect_mixer_channel_state")
        with self.mailbox.session() as session:
            project = active_project(session)
            state = read_mixer_state(session, project, controls_only=True)
            temporary_mix.observe(self, project, state, mixer_raw_of(state))
            rows = state["channels"]
            if channel is not None:
                ch_id = self._resolve_channel_id(session, project, channel, mixer=state)
                rows = [ch for ch in rows if ch["id"] == ch_id]
            if fields is not None:
                rows = [{k: row[source] for k, source in keys.items()} for row in rows]
            return {**state, "channels": rows}

    @_pressure.observed
    def mixer_meters_read(
        self,
        scope: Literal["both", "channels", "master_loudness", "range_loudness"] = "both",
        *,
        channel: str | None = None,
        offset: int = 0,
        limit: int = 32,
        target_profile: LoudnessTargetProfile | None = None,
        samples: int = 1,
        sample_interval_ms: int = 250,
        compact: bool = False,
        play_from: ProjectPositionSpec | None = None,
        play_seconds: float | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Live channel meters and/or Main loudness; compact=True returns only peak/clip/loudness/moving (blind g2).

        play_from + play_seconds (deploy 29 D6, blind g2 "audition"): locate, play, sample the meters while it plays
        (spread over play_seconds), then ALWAYS stop; the stop is reported, and a failed stop is an error, not a note."""
        from .adapters.mix_coach import canonical_profile
        profile_asked = target_profile
        target_profile = canonical_profile(target_profile)
        if (play_from is None) != (play_seconds is None):
            raise ValueError("Give play_from and play_seconds together (e.g. play_from='9:1', play_seconds=4).")
        if scope == "range_loudness":
            if play_from is None:
                raise ValueError("scope='range_loudness' measures a range: give play_from (start) and play_seconds "
                                 "(length), e.g. play_from='9:1', play_seconds=8.")
            return self._range_loudness(play_from, float(play_seconds), channel, checkpoint)
        if play_from is not None:
            # Blind d6: 0.4 s and a 30 s ceiling were refused. There is no host limit on an audition's length (it just
            # plays and samples), so up to 600 s is taken; a shorter one is raised to 0.5 s (two snapshots) and said.
            asked_seconds = float(play_seconds)
            if not 0 < asked_seconds <= 600.0:
                raise ValueError("play_seconds is the audition length: 0.5..600 s (for a longer loudness measurement "
                                 "use scope='range_loudness', which renders the range offline).")
            play_seconds = max(0.5, asked_seconds)
            n = max(2, min(40, round(float(play_seconds) * 1000 / max(sample_interval_ms, 100))))
            interval = max(100, min(15000, round(float(play_seconds) * 1000 / n)))
            self.transport_control("set_position", position=play_from, checkpoint=checkpoint)
            started = self.transport_control("play", checkpoint=checkpoint)
            stop: dict | None = None
            loudness_stopped: str | None = None
            try:
                snaps = []
                t_end = time.monotonic() + float(play_seconds)
                snaps, loudness_stopped = self._audition_snapshots(scope, channel, offset, limit, n, interval, t_end,
                                                                   checkpoint)
                out = audition_summary(snaps)
                if target_profile is not None:
                    # Blind d6: target_profile with an audition was taken but not used; judge the audition's loudest
                    # peaks and its last Main loudness against the target.
                    out["mix_diagnosis"] = diagnose_mix_meters(
                        target_profile=target_profile, **audition_meters_for_diagnosis(out))
                    if profile_asked != target_profile:
                        out["target_profile_used"] = target_profile
                if loudness_stopped:
                    out["loudness_polling_stopped"] = (
                        f"Main loudness was not read again after Cubase reported it unavailable ({loudness_stopped}); "
                        "for an exact integrated LUFS / true peak of a range use mixer_meters_read(scope='range_loudness', "
                        "play_from=..., play_seconds=...) or audio_export_render + analysis.")
            finally:
                try:
                    stop = self.transport_control("stop")
                except Exception as exc:  # noqa: BLE001 - reported below; never hidden
                    stop = {"status": "failed", "error": str(exc)}
            playing_after = (stop or {}).get("playing")
            if (stop or {}).get("status") == "failed" or playing_after is True:
                raise BridgeError("The audition was measured but playback could not be confirmed stopped: "
                                  f"{(stop or {}).get('error') or 'Cubase still reports playing'}. "
                                  "Call transport_control(action='stop').")
            if isinstance(out.get("main"), dict) and "playing" in out["main"]:
                main_copy = dict(out["main"])
                main_copy["playing_during_audition"] = main_copy.pop("playing")
                out["main"] = main_copy
            aud = {"from": play_from, "seconds": float(play_seconds), "snapshots_taken": len(snaps),
                   "interval_ms": interval, "play_request_id": (started or {}).get("request_id"),
                   "stopped": True, "stop_request_id": (stop or {}).get("request_id")}
            if asked_seconds != float(play_seconds):
                aud["seconds_requested"] = asked_seconds
                aud["note_seconds"] = f"play_seconds={asked_seconds:g} was raised to {float(play_seconds):g} (the shortest audition)."
            if samples != 1:
                # Blind g4-b31: say why the count differs from samples=.
                aud["note"] = (f"samples={samples} applies to a single meter read; an audition takes one snapshot about "
                               f"every {interval} ms for play_seconds ({len(snaps)} taken).")
            return self._finish_meters({**out, "transport_after": "stopped", "audition": aud}, channel, play_from, float(play_seconds), checkpoint)
        out = self._mixer_meters_full(scope, channel=channel, offset=offset, limit=limit, target_profile=target_profile,
                                      samples=max(samples, 2) if compact else samples,
                                      sample_interval_ms=sample_interval_ms, checkpoint=checkpoint)
        if compact:
            out = compact_meters(out)
            if samples < 2:
                out = {**out, "samples_used": 2,
                       "note": "compact reads 2 samples so 'moving' can be judged (samples=1 was raised to 2)."}
            return self._finish_meters(out, channel, None, None, checkpoint)
        # Deploy 29 D5: the bridge's metering internals (big-meter binding walk, timestamp basis) are not results.
        for ml in (out, out.get("master_loudness")):
            if isinstance(ml, dict):
                for key in ("native_diagnostics", "timestamp_basis"):
                    ml.pop(key, None)
        return self._finish_meters(out, channel, None, None, checkpoint)

    def _finish_meters(self, out: dict, channel: str | None, play_from, play_seconds: float | None,
                       checkpoint: Callable[[], None] | None) -> dict:
        """Blind d6 (C4): name the meter rows (one MixConsole census, usually already cached in this call); a group/FX
        channel has no live meter, so an audition of THAT channel is measured offline over the same range."""
        rows = list(out.get("channels") or []) + list(((out.get("channel_meters") or {}) if isinstance(out.get("channel_meters"), dict) else {}).get("channels") or [])
        def unnamed(r: dict) -> bool:  # no name, or only the native id ('12137c386818-106'), or a group/FX row
            name = str(r.get("channel") or "")
            return (not name or name == str(r.get("track_id") or "") or re.fullmatch(r"[0-9a-f]{6,}-\d+", name) is not None
                    or "unqualified_channel" in (r.get("meter_unavailable"), r.get("availability_reason")))
        if not any(isinstance(r, dict) and (r.get("track_id") or r.get("channel")) and unnamed(r) for r in rows):
            return out  # every row already carries its name: no census exchange
        try:
            with self.mailbox.session() as session:
                project = active_project(session)
                prefix = f"{project.id}."
                names = {c["id"][len(prefix):]: c["name"] for c in read_mixer_state(session, project)["channels"]
                         if isinstance(c.get("id"), str) and c["id"].startswith(prefix) and c.get("name")}
        except (BridgeError, ValueError, KeyError, AttributeError, TypeError):
            return out  # naming is best-effort; the meter values are already in out
        unmetered = name_meter_rows(out, names)
        if channel is not None and play_from is not None and unmetered:
            try:
                out["offline_measurement"] = self._range_loudness(play_from, float(play_seconds), channel, checkpoint)
            except (BridgeError, ValueError) as exc:
                out["offline_measurement"] = {"status": "failed", "error": str(exc)[:300]}
        return out

    def _audition_snapshots(self, scope: str, channel: str | None, offset: int, limit: int, n: int, interval: int,
                            t_end: float, checkpoint: Callable[[], None] | None) -> tuple[list[dict], str | None]:
        """g7: the audition's meter snapshots, ONE exchange each (read_batch), in one bridge session. Main loudness is
        not polled again once Cubase reports it unavailable (returned as the reason)."""
        snaps: list[dict] = []
        loudness_stopped: str | None = None
        with self.mailbox.session() as session:
            project = active_project(session)
            ch_id = self._resolve_channel_id(session, project, channel) if channel is not None else None
            ch_wire = (channel_meters_wire(project, channel_id=ch_id, offset=offset, limit=limit)
                       if scope in ("channels", "both") else None)
            want_ml = scope in ("master_loudness", "both")
            prepared_tried = False
            for i in range(n):
                if checkpoint is not None:
                    checkpoint()
                # g7: one exchange per sample (read_batch): channel priming read only when samples are more
                # than ~450 ms apart (rows are live when the previous read is <= 500 ms old).
                ch, ch_err, ml, ml_err = read_meter_sample(
                    session, project, channels_wire=ch_wire, loudness=want_ml and loudness_stopped is None,
                    prime_channels=i == 0 or interval > 450)
                if want_ml and loudness_stopped is None:
                    reason = (ml or {}).get("availability_reason")
                    if ml_err:
                        loudness_stopped = f"loudness read failed: {ml_err}"
                    elif (ml or {}).get("availability") == "unavailable":
                        if reason == "main_big_meter_not_initialized" and not prepared_tried:
                            prepared_tried = True
                            if not self._prepare_main_meter(session, project).get("main_meter_created"):
                                loudness_stopped = reason
                        else:
                            loudness_stopped = reason or "unavailable"
                snap: dict[str, Any] = {}
                if ch is not None:
                    snap["channel_meters"] = ch
                if ch_err:
                    snap["channel_meters_error"] = ch_err
                if ml is not None:
                    snap["master_loudness"] = ml
                snaps.append(compact_meters(snap))
                if i == n - 1 or time.monotonic() >= t_end:
                    break
                time.sleep(max(0.0, min(interval / 1000.0, t_end - time.monotonic())))
        return snaps, loudness_stopped

    def _range_loudness(self, start: ProjectPositionSpec, seconds: float, channel: str | None,
                        checkpoint: Callable[[], None] | None) -> dict:
        """g7 (the model's top request): integrated LUFS + true peak of a range, measured exactly - Cubase renders the
        range offline (no playback) to a temporary 32-bit float WAV, Python measures it (BS.1770-4), the file is
        deleted. Deterministic: the same range gives the same numbers."""
        import shutil
        import tempfile
        from .core.loudness import analyze_wav

        if not 0.4 <= seconds <= 3600.0:
            raise ValueError("play_seconds must be 0.4..3600 for scope='range_loudness' (BS.1770 needs 400 ms blocks).")
        folder = Path(tempfile.mkdtemp(prefix="cubase-mcp-range-"))
        try:
            depth_note = None
            try:
                started = self.audio_export_render("mixdown_start", directory=str(folder), file_stem="range",
                                                   start=start, length_seconds=seconds, channel=channel,
                                                   bit_depth="32f", auto_verify=True, checkpoint=checkpoint)
            except (BridgeError, ValueError) as exc:
                if "bit" not in str(exc).casefold() and "depth" not in str(exc).casefold():
                    raise
                depth_note = "rendered as 24-bit PCM (32-bit float was refused): peaks above 0 dBFS read as 0 dBTP"
                started = self.audio_export_render("mixdown_start", directory=str(folder), file_stem="range",
                                                   start=start, length_seconds=seconds, channel=channel,
                                                   bit_depth="24", auto_verify=True, checkpoint=checkpoint)
            deadline = time.monotonic() + max(60.0, seconds * 4)
            while started.get("status") == "running" and time.monotonic() < deadline:
                if checkpoint is not None:
                    checkpoint()
                time.sleep(0.5)
                started = {**started, **self.audio_export_render("mixdown_poll", job_id=int(started["job_id"]))}
            path = started.get("target_path")
            if started.get("status") != "completed" or not isinstance(path, str) or not Path(path).is_file():
                return {"status": "failed", "scope": "range_loudness",
                        "error": started.get("failure") or started.get("error") or
                        f"Cubase did not finish rendering the range (status {started.get('status')!r}).",
                        **export_failure_context(started)}
            measured = analyze_wav(Path(path))
            out = {"status": "measured", "scope": "range_loudness", "from": start, "seconds": seconds,
                   "channel": channel or "Main (Stereo Out)", **measured,
                   "method": "offline render of the range (Cubase Audio Mixdown, 32-bit float, no playback) measured "
                             "in Python; the temporary file was deleted",
                   "render_request_id": started.get("request_id")}
            for k in ("warning", "incomplete_signal_path"):
                if started.get(k):
                    out[k] = started[k]
            if depth_note:
                out["bit_depth_note"] = depth_note
            return out
        finally:
            shutil.rmtree(folder, ignore_errors=True)

    def _mixer_meters_full(
        self,
        scope: Literal["both", "channels", "master_loudness"] = "both",
        *,
        channel: str | None = None,
        offset: int = 0,
        limit: int = 32,
        target_profile: LoudnessTargetProfile | None = None,
        samples: int = 1,
        sample_interval_ms: int = 250,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Read live mixer channel Peak/Hold/Clip meters and/or Main Mix LUFS / True Peak loudness, with optional multi-sample live witness & target-LUFS mix diagnosis."""
        if not 1 <= samples <= 3:
            raise ValueError("samples must be 1..3.")
        if not 50 <= sample_interval_ms <= 1000:
            raise ValueError("sample_interval_ms must be 50..1000.")
        with self.mailbox.session() as session:
            project = active_project(session)
            ch_id = self._resolve_channel_id(session, project, channel) if channel is not None else None

            # Channel meters are sampled at the caller's interval.
            # Native channel rows are "live" only when the previous read of the same scope is <= 500 ms old
            # (p1_channel_meter_native.inc maxIntervalMs), so each kept sample follows a discarded priming read.
            ch_snaps: list[tuple[dict[str, Any] | None, str | None]] = []
            if scope in ("channels", "both"):
                for idx in range(samples):
                    if idx > 0:
                        if checkpoint is not None:
                            checkpoint()
                        time.sleep(sample_interval_ms / 1000.0)
                    try:
                        if idx == 0 or sample_interval_ms > 300:
                            read_mixer_channel_meters(session, project, channel_id=ch_id, offset=offset, limit=limit)
                        got = read_mixer_channel_meters(session, project, channel_id=ch_id, offset=offset, limit=limit)
                        # Pass 4 (blind g6): rows are live only when the previous read is <= 500 ms old; a slow read
                        # (big project, right after a render or a project switch) leaves every row not live. The read
                        # just made primes the next one, so read again (at most twice) instead of returning no peaks.
                        for _ in range(2):
                            rows = [r for r in got.get("channels") or [] if isinstance(r, dict)]
                            if not rows or any(_measured(r) for r in rows):
                                break
                            got = read_mixer_channel_meters(session, project, channel_id=ch_id, offset=offset, limit=limit)
                            got["re_read_for_live"] = got.get("re_read_for_live", 0) + 1
                        ch_snaps.append((got, None))
                    except BridgeError as exc:
                        if scope == "channels":
                            raise
                        ch_snaps.append((None, str(exc)))
            # Native Main-loudness reports "live" only when the previous inspect_master_loudness read of the
            # same scope is <= 500 ms old (p1_master_loudness_core.hpp maxWitnessIntervalMs). One native read
            # costs ~0.15-0.4 s, so loudness reads run back to back (never interleaved with channel reads or
            # sleeps), preceded by one priming read whose result is discarded.
            ml_snaps: list[tuple[dict[str, Any] | None, str | None]] = []
            if scope in ("master_loudness", "both"):
                for idx in range(samples + 1):
                    if idx > 0 and checkpoint is not None:
                        checkpoint()
                    try:
                        ml_snaps.append((read_master_loudness(session, project), None))
                    except BridgeError as exc:
                        if scope == "master_loudness":
                            raise
                        ml_snaps.append((None, str(exc)))
                        break
                ml_snaps = ml_snaps[1:] or ml_snaps
                last = ml_snaps[-1][0] if ml_snaps else None
                if isinstance(last, dict) and last.get("availability_reason") == "main_big_meter_not_initialized":
                    prepared = self._prepare_main_meter(session, project)
                    if prepared.get("main_meter_created"):
                        ml_snaps = []
                        for idx in range(samples + 1):
                            try:
                                ml_snaps.append((read_master_loudness(session, project), None))
                            except BridgeError as exc:
                                if scope == "master_loudness":
                                    raise
                                ml_snaps.append((None, str(exc)))
                                break
                        ml_snaps = ml_snaps[1:] or ml_snaps
                    ml_snaps = [({**r, "main_meter_preparation": prepared} if isinstance(r, dict) else r, e) for r, e in ml_snaps]
            snapshots: list[tuple[dict[str, Any] | None, str | None, dict[str, Any] | None, str | None]] = []
            for idx in range(samples):
                ch_r, ch_e = ch_snaps[min(idx, len(ch_snaps) - 1)] if ch_snaps else (None, None)
                ml_r, ml_e = ml_snaps[min(idx, len(ml_snaps) - 1)] if ml_snaps else (None, None)
                snapshots.append((ch_r, ch_e, ml_r, ml_e))

            ch_res, ch_err, ml_res, ml_err = snapshots[-1]
            if isinstance(ml_res, dict) and ml_res.get("availability") == "stale":
                reason = str(ml_res.get("availability_reason") or "")
                ml_res = {**ml_res, "availability_note": (
                    "Transport is stopped, so Main loudness is not updating. Start playback and read again."
                    if reason.startswith("transport_stopped") else
                    "Main loudness did not change between two reads, so Cubase's bridge withholds the value: a steady "
                    "signal (held tone) or no signal at the Main output (silence, muted or empty section); not a tool failure. Channel "
                    "meters below still carry their measured values.")}

            witness: dict[str, Any] | None = None
            if samples >= 2:
                first_ch, _, first_ml, _ = snapshots[0]
                ch_moved = False
                if first_ch and ch_res:
                    prev_by_id = {
                        str(r.get("track_id") or r.get("channel")): r
                        for r in (first_ch.get("channels") or [])
                        if isinstance(r, dict)
                    }
                    merged_rows: list[dict[str, Any]] = []
                    for row in ch_res.get("channels") or []:
                        if not isinstance(row, dict):
                            continue
                        key = str(row.get("track_id") or row.get("channel"))
                        prev_row = prev_by_id.get(key)
                        merged = dict(row)
                        if prev_row and (prev_row.get("peak") != row.get("peak") or prev_row.get("level") != row.get("level")):
                            ch_moved = True
                        # Preserve highest observed peak & clip latch across samples for mix safety
                        peaks = [
                            s_row.get("peak_db")
                            for snap_ch, _, _, _ in snapshots
                            if snap_ch
                            for s_row in (snap_ch.get("channels") or [])
                            if isinstance(s_row, dict)
                            and str(s_row.get("track_id") or s_row.get("channel")) == key
                            and isinstance(s_row.get("peak_db"), (int, float))
                        ]
                        clips = [
                            bool(s_row.get("clip"))
                            for snap_ch, _, _, _ in snapshots
                            if snap_ch
                            for s_row in (snap_ch.get("channels") or [])
                            if isinstance(s_row, dict)
                            and str(s_row.get("track_id") or s_row.get("channel")) == key
                        ]
                        if peaks:
                            merged["peak_db"] = max(peaks)
                        if any(clips):
                            merged["clip"] = True
                        merged_rows.append(merged)
                    ch_res = {**ch_res, "channels": merged_rows}

                ml_moved = False
                lufs_delta: float | None = None
                if first_ml and ml_res and first_ml.get("availability") == "live" and ml_res.get("availability") == "live":
                    m0 = first_ml.get("momentary_lufs")
                    m1 = ml_res.get("momentary_lufs")
                    if isinstance(m0, (int, float)) and isinstance(m1, (int, float)):
                        lufs_delta = round(float(m1) - float(m0), 3)
                        if abs(lufs_delta) > 1e-4:
                            ml_moved = True
                    if first_ml.get("sample_timestamp_ms") != ml_res.get("sample_timestamp_ms"):
                        ml_moved = True
                witness = {
                    "sample_count": samples,
                    "sample_interval_ms": sample_interval_ms,
                    "live_movement_confirmed": ch_moved or ml_moved,
                    "channel_meter_moved": ch_moved,
                    "master_loudness_moved": ml_moved,
                    "momentary_lufs_delta": lufs_delta,
                }

            if scope == "channels":
                assert ch_res is not None
                out = dict(ch_res)
                if witness is not None:
                    out["witness"] = witness
                if target_profile is not None:
                    out["mix_diagnosis"] = diagnose_mix_meters(target_profile=target_profile, channel_meters=ch_res)
                return out
            if scope == "master_loudness":
                assert ml_res is not None
                out = dict(ml_res)
                if witness is not None:
                    out["witness"] = witness
                if target_profile is not None:
                    out["mix_diagnosis"] = diagnose_mix_meters(target_profile=target_profile, master_loudness=ml_res)
                return out
            out = {"project_id": project.id, "read_only": True}
            if ch_res is not None:
                out["channel_meters"] = ch_res
            elif ch_err is not None:
                out["channel_meters_error"] = ch_err
            if ml_res is not None:
                out["master_loudness"] = ml_res
            elif ml_err is not None:
                out["master_loudness_error"] = ml_err
            if "channel_meters" not in out and "master_loudness" not in out:
                raise BridgeError(
                    out.get("channel_meters_error") or out.get("master_loudness_error") or "Live metering unavailable."
                )
            if witness is not None:
                out["witness"] = witness
            if target_profile is not None:
                out["mix_diagnosis"] = diagnose_mix_meters(
                    target_profile=target_profile,
                    channel_meters=ch_res,
                    master_loudness=ml_res,
                )
            return out

    @_pressure.observed
    def mixer_edit(
        self,
        edits: list[AgentMixerEditInput] | None = None,
        *,
        action: Literal["unsolo_all", "unmute_all"] | None = None,
        temporary: bool = False,
        restore_token: str | None = None,
        preview: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Edit channels or use Cubase's global commands. Temporary listening edits return a Studio-local token."""
        from .core import mixer_temporary as tm
        if restore_token is not None:
            if edits or action or temporary:
                raise ValueError("Give restore_token separately from edits, temporary and global commands.")
            with tm.fresh():
                return tm.restore(self, restore_token, preview, checkpoint, active_project)
        if preview:
            raise ValueError("Use preview with restore_token to inspect the planned restoration.")
        if temporary:
            if action:
                raise ValueError("Global commands have no inverse. Run deliberate global commands separately.")
            with tm.fresh():
                return self._mixer_edit_static(edits or [], checkpoint=checkpoint, temporary=True)
        if action is None:
            return self._mixer_edit_static(edits or [], checkpoint=checkpoint)
        channel_edits = self._mixer_edit_static(edits, checkpoint=checkpoint) if edits else None
        command = {"unsolo_all": "Deactivate All Solo", "unmute_all": "Unmute All"}[action]
        wire = ui_ops.command_wire("Edit", command)
        with self.mailbox.session() as session:
            project = active_project(session)
            reply = session.call(f"dispatch_command:{wire}", writes=True, checkpoint=checkpoint)
        if reply.get("queued") is True:
            tm.invalidate(self, action)
        request_id = reply.get("id")
        result = {"status": "queued" if reply.get("queued") is True else "refused",
                  "project_id": project.id, "action": action, "command": command,
                  "request_id": str(request_id) if request_id is not None else None, "error": reply.get("error")}
        if channel_edits is None:
            return result
        return {"status": "queued" if result["status"] == "queued" and channel_edits["status"] in {"applied", "no_change"}
                else "incomplete", "channel_edits": channel_edits, "global_command": result,
                **({"collaboration": channel_edits["collaboration"]} if "collaboration" in channel_edits else {})}

    def _mixer_edit_static(
        self,
        edits: list[AgentMixerEditInput],
        *,
        checkpoint: Callable[[], None] | None,
        temporary: bool = False,
    ) -> dict:
        from .core import mixer_temporary as tm
        if not edits:
            raise ValueError("Provide at least one mixer channel edit.")
        ext_map: tuple[tuple[str, ExtendedMixerField], ...] = (
            ("record_enable", "recordEnable"),
            ("monitor", "monitor"),
            ("automation_read", "readEnable"),
            ("automation_write", "writeEnable"),
            ("phase_invert", "phaseInvert"),
            ("pre_gain", "preGain"),
            ("pre_low_cut", "preLowCut"),
            ("pre_high_cut", "preHighCut"),
            ("pre_low_cut_on", "preLowCutOn"),
            ("pre_high_cut_on", "preHighCutOn"),
        )
        if tm.pending(self):
            _batch_scope.forget("inspect_mixer_channel_state")
        with self.mailbox.session() as session:
            project = active_project(session)
            state = read_mixer_state(session, project, controls_only=True)
            mixer_raw = mixer_raw_of(state)  # reused as edit_mixer's 'before' frame (one mixer read less)
            tm.observe(self, project, state, mixer_raw)
            by_id = {ch["id"]: ch for ch in state["channels"]}
            core_edits: list[MixerEdit] = []
            ext_ops: list[tuple[str, ExtendedMixerField, bool | float | str]] = []
            clamps: list[dict] = []
            for item in edits:
                ch_id = self._resolve_channel_id(session, project, item.channel, mixer=state)
                ch = by_id[ch_id]
                if item.volume_db is not None:
                    if ch["volume_db"] is None:
                        raise BridgeError(f"Channel {ch['name'] or ch_id} does not expose an editable volume fader.")
                    # Constraint audit 2 (item 6, blind r32 asked for +6.5 dB): clamp to the fader range and report.
                    volume, clamp = clamp_level(item.volume_db, "volume_db")
                    if clamp:
                        clamps.append({"channel": ch["name"] or ch_id, **clamp})
                    core_edits.append(MixerVolumeEdit(channel_id=ch_id, field="volume_db", expected=ch["volume_db"], value=volume))
                if item.pan is not None:
                    if ch["pan_normalized"] is None:
                        raise BridgeError(f"Channel {ch['name'] or ch_id} does not expose an editable pan control.")
                    core_edits.append(MixerPanEdit(channel_id=ch_id, field="pan_normalized", expected=ch["pan_normalized"], value=item.pan))
                if item.mute is not None:
                    if ch["mute"] is None:
                        raise BridgeError(f"Channel {ch['name'] or ch_id} does not expose an editable mute switch.")
                    core_edits.append(MixerMuteEdit(channel_id=ch_id, field="mute", expected=ch["mute"], value=item.mute))
                if item.solo is not None:
                    if ch["solo"] is None:
                        raise BridgeError(f"Channel {ch['name'] or ch_id} does not expose an editable solo switch.")
                    core_edits.append(
                        MixerSoloEdit(
                            channel_id=ch_id,
                            field="solo",
                            expected=ch["solo"],
                            value=item.solo,
                            linked_effects=item.solo_linked_effects,
                        )
                    )
                for attr, native_field in ext_map:
                    val = getattr(item, attr)
                    if val is not None:
                        ext_ops.append((ch_id, native_field, val))

            if temporary and ext_ops:
                raise ValueError("temporary covers mute, solo, pan and volume_db. Edit other controls separately.")
            if ext_ops and not supports_extended_mixer_cas(project):
                raise BridgeError("Extended mixer controls (record/monitor/R/W/phase/preGain/filters) require an f994+ bridge.")

            # A static value on a control whose automation lane has points and plays (track Read on) would not hold:
            # Cubase gives the curve priority. User decision (d25): write nothing for the whole batch and hand the model
            # the lane facts so it asks the user how the curve should change (automation_edit). Only Read-on channels
            # cost one lane inspect per edited control.
            guard = dict.fromkeys(
                (e.channel_id, _GUARDED_MIXER_FIELDS[e.field]) for e in core_edits
                if e.field in _GUARDED_MIXER_FIELDS and by_id[e.channel_id].get("automation_read") is True)
            conflicts = self._automation_read_conflicts(
                session, project, [(ch_id, by_id[ch_id]["name"] or ch_id, key) for ch_id, key in guard])
            if conflicts:
                field_of = {v: k for k, v in _GUARDED_MIXER_FIELDS.items()}
                for c in conflicts:
                    c["value_at_cursor"] = by_id[c["channel_id"]].get(field_of[c["parameter_key"]])
                return _automation_priority_answer(conflicts)

            if project.supports("inspect_mixer_routing_destinations"):
                arm_audio_channels = dict.fromkeys(
                    ch_id for ch_id, field, value in ext_ops
                    if field == "recordEnable" and value is True and by_id[ch_id]["role"] == "AudioChannel"
                )
                for ch_id in arm_audio_channels:
                    try:
                        route = read_routing(session, project, ch_id, "input", prepare_choices=False, checkpoint=checkpoint)
                    except BridgeError:
                        # Unavailable routing evidence keeps the existing mixer CAS path.
                        continue
                    current = route["current"]
                    if current is not None and current["id"] == f"{ch_id}/input/inputBus/0":
                        # Constraint audit (live, deploy24-relax F.arm): kept. Cubase itself does not arm an Audio
                        # channel whose input is No Bus (the raw write reads back 0), so this is a host limit.
                        label = by_id[ch_id]["name"] or ch_id
                        raise BridgeError(
                            f"Audio channel {label!r} has no recording input (No Bus). "
                            "Assign an input with routing_set before enabling recording."
                        )

            out: dict[str, Any] = {"status": "no_change", "changed": [], "unchanged": []}
            if core_edits:
                if temporary:
                    out = tm.apply(self, session, project, core_edits, mixer_raw, checkpoint)
                else:
                    options = {"before_raw": mixer_raw} if mixer_raw is not None and state["complete"] else {}
                    if tm.pending(self):
                        options["observe"] = lambda frame: tm.observe_frame(self, project, frame)
                    out = dict(edit_mixer(session, project, core_edits, checkpoint, **options))
                if out.get("status") == "incomplete":
                    tm.pause(out, "mixer_edit_incomplete")
                    names = {cid: (row.get("name") or cid) for cid, row in by_id.items()}
                    for row in [*out.get("changed", []), *out.get("not_attempted", []),
                                *([out["failed_edit"]] if isinstance(out.get("failed_edit"), dict) else [])]:
                        row["channel"] = names.get(row.get("channel_id"), row.get("channel_id"))
                    if ext_ops:
                        out["extended_not_attempted"] = [{"channel": names.get(c, c), "field": f} for c, f, _ in ext_ops]
                    if clamps:
                        out["clamped"] = clamps
                    return out
            if clamps:
                out["clamped"] = clamps
            if ext_ops:
                ext_results = []
                for ch_id, native_field, val in ext_ops:
                    r = set_mixer_extended_field(session, project, ch_id, native_field, val, checkpoint=checkpoint)
                    ext_results.append(r)
                    if r["status"] == "incomplete":
                        out["extended_changes"] = ext_results
                        out["status"] = "incomplete"
                        out["error"] = r.get("error")
                        return out
                    if r["status"] == "applied":
                        out["status"] = "applied"
                out["extended_changes"] = ext_results
            return out

    def routing_read(
        self,
        target: str,
        route: Literal["input", "output", "send", "midi_track"],
        *,
        send_number: int | None = None,
        prepare_choices: bool = True,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Read input/output/send routing (auto-preparing choices by default) or MIDI track routing."""
        with self.mailbox.session() as session:
            project = active_project(session)
            if route == "midi_track":
                rows = checked(session, track_rows_wire(project, "tracks"))
                track_id = self._resolve_track_id(project, rows, target, allowed_families=("native_midi_track_event",))
                ref = track_id[len(project.id) + 1 :]
                if project.supports("inspect_midi_track_io"):
                    return read_midi_track_io(session, project, ref)
                return read_midi_track_routing(session, project, ref)
            ch_id = self._resolve_channel_id(session, project, target)
            # Complete describes the previous enumeration, never the age of the menu.
            try:
                state = read_routing(session, project, ch_id, route, send_number,
                                     prepare_choices=prepare_choices, checkpoint=checkpoint)
            except BridgeError as exc:
                if not prepare_choices or exc.outcome != "not_submitted":
                    raise
                # Unsupported/non-routable channels can still report their current destination.
                state = read_routing(session, project, ch_id, route, send_number,
                                     prepare_choices=False, checkpoint=checkpoint)
                state["preparation_error"] = str(exc)
                state["menu_prepared"] = False
            out = dict(state)
            if route == "send" and send_number is not None:
                try:
                    out["send_state"] = dict(mixer_send(session, project, ch_id, send_number))
                except BridgeError:
                    pass
            return out

    def routing_set(
        self,
        channel: str,
        route: RouteKind,
        destination: str,
        *,
        send_number: int | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Assign an input, output, or send destination by destination name OR choice_id (auto-prepares menu!)."""
        with self.mailbox.session() as session:
            project = active_project(session)
            ch_id = self._resolve_channel_id(session, project, channel)
            state = read_routing(session, project, ch_id, route, send_number, prepare_choices=True, checkpoint=checkpoint)
            if state["current"] is None:
                raise BridgeError("Cubase did not report a current destination for this route.")
            try:
                choice_id = self._match_routing_choice(state["choices"], destination)
            except ValueError as exc:
                if state["menu"] != "complete":
                    raise ValueError(f"Cubase returned a {state['menu']} routing menu. The destination "
                                     "could not be resolved from the available entries. Nothing was changed.") from exc
                raise
            result = dict(set_routing_destination(
                session, project, state["route_id"], state["current"]["id"], choice_id, checkpoint))
            result.update(menu_prepared=True, menu_request_id=state.get("menu_request_id"), choice_id=choice_id)
            return result

    def mixer_send_read(self, channel: str, send_number: int) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            ch_id = self._resolve_channel_id(session, project, channel)
            return dict(mixer_send(session, project, ch_id, send_number))

    def mixer_send_edit(
        self,
        channel: str,
        send_number: int,
        *,
        enabled: bool | None = None,
        level_db: float | None = None,
        pre_fader: bool | None = None,
        pan: float | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        if enabled is None and level_db is None and pre_fader is None and pan is None:
            raise ValueError("Specify at least one of enabled, level_db, pre_fader, or pan.")
        clamp = None
        if level_db is not None:  # constraint audit 2 (item 6): clamp to the send fader range and report
            level_db, clamp = clamp_level(level_db, "send_level_db")
        out = self._mixer_send_edit(channel, send_number, enabled=enabled, level_db=level_db, pre_fader=pre_fader,
                                    pan=pan, checkpoint=checkpoint)
        if clamp:
            out["clamped"] = clamp
        return out

    def _mixer_send_edit(self, channel: str, send_number: int, *, enabled: bool | None, level_db: float | None,
                         pre_fader: bool | None, pan: float | None, checkpoint: Callable[[], None] | None) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            ch_id = self._resolve_channel_id(session, project, channel)
            if level_db is not None and 1 <= send_number <= 8 and self._read_switch_on(session, project, ch_id):
                conflicts = self._automation_read_conflicts(
                    session, project, [(ch_id, channel, f"send{send_number - 1}_level")])
                if conflicts:
                    cur = mixer_send(session, project, ch_id, send_number)["controls"].get("level_db")
                    conflicts[0]["value_at_cursor"] = cur
                    return _automation_priority_answer(conflicts)
            out: dict[str, Any] = {"channel_id": ch_id, "send_number": send_number, "status": "no_change"}
            if enabled is not None or level_db is not None:
                out = dict(edit_mixer_send(session, project, ch_id, send_number, enabled, level_db, checkpoint))
                if out.get("status") == "incomplete":
                    return out
            slot_zero = send_number - 1
            if pre_fader is not None:
                res_pre = set_mixer_extended_field(
                    session, project, ch_id, "send_pre", pre_fader, send_slot=slot_zero, checkpoint=checkpoint
                )
                out["pre_fader_edit"] = res_pre
                if res_pre["status"] == "incomplete":
                    out["status"] = "incomplete"
                    out["error"] = res_pre.get("error")
                    return out
                if res_pre["status"] == "applied":
                    out["status"] = "applied"
            if pan is not None:
                res_pan = set_mixer_extended_field(
                    session, project, ch_id, "send_pan", pan, send_slot=slot_zero, checkpoint=checkpoint
                )
                out["pan_edit"] = res_pan
                if res_pan["status"] == "incomplete":
                    out["status"] = "incomplete"
                    out["error"] = res_pan.get("error")
                    return out
                if res_pan["status"] == "applied":
                    out["status"] = "applied"
            return out

    def plugins_search(
        self,
        kind: Literal["effect", "instrument"] = "effect",
        query: str = "",
        *,
        offset: int = 0,
        limit: int = 32,
    ) -> dict:
        if kind == "instrument":
            out = dict(search_instrument_catalog(query, offset, limit))
            rows = out.get("instruments")
            if isinstance(rows, list):
                annotated = []
                for row in rows:
                    nm = str((row or {}).get("name") or "").casefold()
                    if "halion" in nm or "groove agent" in nm:
                        row = dict(row)
                        row["loads_empty_program"] = True
                        row["note"] = ("Loads with an empty slot (silent until a kit/program is loaded); "
                                       "prefer Retrologue, Padshop, Vital, or Serum 2 for immediate default sound.")
                    annotated.append(row)
                out["instruments"] = annotated
            return out
        return dict(search_plugin_catalog(query, offset, limit))

    def plugins_read_slots(
        self,
        *,
        channel: str | None = None,
        kind: Literal["inserts", "instruments", "both"] = "both",
    ) -> dict:
        try:
            return self._read_plugin_slots(channel, kind)
        except ModalDialogUp as exc:
            # Keep the native busy exception. Returning empty slots here can
            # make a composite caller try to load an already loaded instrument.
            exc.args = (f"{exc} Slot state is unavailable. After the dialog closes, retry plugins_read_slots "
                        "to check the current instance. This read cannot establish that a load failed.",)
            raise

    def _read_plugin_slots(self, channel, kind):
        with self.mailbox.session() as session:
            project = active_project(session)
            with _batch_scope.fresh_reads():
                mix = self._slot_channel_state(session, project)
            ch_id = self._resolve_channel_id(session, project, channel, mixer=mix) if channel is not None else None
            out: dict[str, Any] = {"project_id": project.id}
            if kind in ("inserts", "both"):
                out["inserts"] = read_insert_slots(session, project, ch_id, initial_mixer=mix,
                                                   mixer_reader=self._slot_channel_state)
            if kind in ("instruments", "both"):
                try:
                    if ch_id is None and _removal.enabled(session):
                        out["instruments"] = read_instrument_slots(session, project, read_windows=_removal.instrument_windows,
                            initial_mixer=mix if kind == "instruments" else None, mixer_reader=self._slot_channel_state, include_power=True)
                    else:
                        out["instruments"] = read_instrument_slots(session, project, ch_id,
                            initial_mixer=mix if kind == "instruments" else None, mixer_reader=self._slot_channel_state, include_power=True)
                except BridgeError as exc:
                    if kind == "instruments":
                        raise
                    out["instruments_note"] = str(exc)
                else:
                    self._annotate_instrument_power(session, project, out["instruments"])
            for ch in ((out.get("inserts") or {}).get("channels") or []):
                ch_name = ch.get("channel_name") or ch.get("name")
                for s in ch.get("slots") or []:
                    if s.get("plugin_id"):
                        _remember_plugin(s["plugin_id"], name=s.get("name"), class_id=s.get("class_id"), track_name=ch_name)
            for s in ((out.get("instruments") or {}).get("slots") or []) if isinstance(out.get("instruments"), dict) else []:
                if isinstance(s, dict) and s.get("plugin_id"):
                    _remember_plugin(s["plugin_id"], name=s.get("name"), class_id=s.get("class_id"), track_name=s.get("channel_name"))
            return out

    @staticmethod
    def _annotate_instrument_power(session, project, instruments: Any) -> None:
        """Add slot_power_on to each loaded instrument slot; a switched-off instrument renders silence."""
        rows = instruments.get("slots") if isinstance(instruments, dict) else None
        off = []
        for row in rows or []:
            if not isinstance(row, dict) or row.get("state") != "loaded" or not row.get("channel_id"):
                continue
            try:
                if type(row.get("slot_power_on")) is not bool:
                    row["slot_power_on"] = read_slot_power(session, project, row["channel_id"], "instrument")
            except (BridgeError, ValueError):
                row["slot_power_on"] = None
            if row["slot_power_on"] is False:
                off.append(row.get("channel_name") or row["channel_id"])
        if off:
            instruments["power_note"] = (
                f"Switched-off instrument slot(s) {off} render silence. Switch one on with "
                "plugin_slot_control(action='set_power', section='Instrument', channel=..., slot_index=0, power=true)."
            )

    @staticmethod
    def _instrument_program_state(session, project, channel_id: str, *, after_load=False) -> dict | None:
        """Blind r29: a HALion instrument loads with an EMPTY slot 1 (no program) and plays nothing. Its Quick Control
        titles read 'S1 QC<n> not in use' until a program is loaded (measured on HALion 7). None = not HALion/unknown."""
        try:
            slots = read_instrument_slots(session, project, channel_id,
                                          mixer_reader=CubaseStudio._slot_channel_state).get("slots") or []
        except ModalDialogUp:
            if after_load:
                raise
            return None
        except Exception:  # best-effort diagnosis: an unreadable slot is 'unknown', never an error
            return None
        row = next((r for r in slots if isinstance(r, dict) and r.get("state") == "loaded" and r.get("plugin_id")), None)
        if row is None or "halion" not in str(row.get("name") or "").casefold():
            return None
        try:
            # d53c (live, HALion 7): slot 1's Quick Controls are rows 5..14 of 9,793 ('S1 Mute, Solo, Volume, Pan, Program
            # Change, S1 QC1..QC10'), so one 16-row page answers this (was a full search: 77 pages, ~8 s per load).
            with _batch_scope.fresh_reads():
                page = read_plugin_parameters(session, project, row["plugin_id"], 0, 16)
        except ModalDialogUp:
            if after_load:
                raise
            return None
        except Exception:  # best-effort diagnosis: an unreadable slot is 'unknown', never an error
            return None
        titles = [str(p.get("title") or "") for p in page.get("parameters") or []]
        return _halion_program_state(row, [x for x in titles if x.casefold().startswith("s1 qc")])

    @classmethod
    def _silent_instrument_diagnosis(cls, session, project, channel_id: str, channel_row: dict | None = None) -> dict:
        """Most likely reason an Instrument channel rendered all-zero samples, with one concrete next step.
        Checked in order: slot switched off, channel muted, HALion with no program; otherwise a measured-generic hint."""
        try:
            power = read_slot_power(session, project, channel_id, "instrument")
        except (BridgeError, ValueError):
            power = None
        program = cls._instrument_program_state(session, project, channel_id) if power is not False else None
        return _silent_instrument_cause(power, (channel_row or {}).get("mute"), program)

    @classmethod
    def _silent_instrument_hint(cls, session, project, channel_id: str, channel_row: dict | None = None) -> str:
        return cls._silent_instrument_diagnosis(session, project, channel_id, channel_row)["next_step"]

    @_pressure.observed
    def plugin_load(
        self,
        kind: Literal["effect", "instrument"],
        channel: str,
        plugin: str,
        *,
        slot_index: int | None = None,
        suppress_editor_window: bool = True,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """plugin_load plus blind-r29 guidance: an instrument aimed at a MIDI track gets the Instrument-track recipe, and
        a HALion loaded with an empty slot is reported as silent until a program is loaded."""
        from .core import plugins as _plugins
        if kind == "effect" and isinstance(plugin, str) and plugin.strip().upper() in (
                _plugins.STRIP_MODULE_CIDS | _plugins._INSERT_REFUSED):
            raise ValueError(_not_insert_message(plugin))
        if kind == "instrument":
            self._close_cached_browsers()
        try:
            result = self._plugin_load(kind, channel, plugin, slot_index=slot_index,
                                       suppress_editor_window=suppress_editor_window, checkpoint=checkpoint)
        except BridgeError as exc:
            if kind == "instrument" and "has no audio mixer channel" in str(exc):
                raise BridgeError(_instrument_on_midi_track_message(str(exc), channel)) from exc
            if kind == "effect" and "slot_compatible_registered_CID_required" in str(exc):
                # Live d53b: Cubase's registry refuses Channel Strip modules in an Insert slot; stop listing that id.
                from .core.plugins import note_insert_refused
                try:
                    note_insert_refused(self._resolve_plugin_class_id(plugin, "effect"))
                except (ValueError, BridgeError):
                    note_insert_refused(plugin)
                raise BridgeError(_not_insert_message(plugin), request_id=exc.request_id) from exc
            raise
        if isinstance(result, dict) and result.get("busy"):
            return result
        if kind == "instrument" and isinstance(result, dict) and result.get("status") == "applied" and result.get("channel_id"):
            after_name = str((result.get("after") or {}).get("plugin_name") or "")
            may_be_halion = "halion" in str(plugin or "").casefold() or "halion" in after_name.casefold()
            program = None
            if may_be_halion:
                try:
                    with self.mailbox.session() as session:
                        program = _load_progress.read_metadata(
                            session, self._instrument_program_state, active_project(session), result["channel_id"],
                            after_load=True)
                except ModalDialogUp as exc:
                    return _load_progress.blocked(result, exc)
                except BridgeError:
                    program = None
            if program is not None and program.get("program_loaded") is False:
                result["program_loaded"] = False
                name = program.get("plugin") or "HALion"
                # Blind d6 (C3): HALion stayed silent and its parameters empty; instrument_preset_load had nothing to
                # load. Count this machine's indexed programs for it so the next step is one that works here.
                try:
                    found = self.sounds.search("", sound_types=["preset"], plugin=name.split()[0], limit=1,
                                               loadable_only=True)
                    programs = int(found.get("matched") or found.get("total_matches") or len(found.get("results") or []))
                except Exception:  # noqa: BLE001 - only decides which advice is given
                    programs = None
                if programs:
                    result["warning"] = (f"{name} is loaded with an empty slot (no program), so it plays no sound yet. "
                                         f"Load one of its programs: media_search(plugin='{name.split()[0]}', "
                                         "sound_types=['preset']), then instrument_preset_load(track=..., sound_id=...).")
                else:
                    result["warning"] = (f"{name} is loaded with an empty slot (no program), so it plays no sound, and no "
                                         f"{name} program file is indexed on this computer (its factory sounds live in "
                                         ".vstsound libraries the bridge cannot open). For a sound that plays now, load "
                                         "an instrument that sounds from its default patch on this track, e.g. "
                                         "plugin_load(kind='instrument', plugin='Retrologue') (replaces it), "
                                         "or instrument_preset_load(track=..., sound_id=<an auto_loadable preset from "
                                         "media_search(sound_types=['preset'])>), which loads that preset's own instrument.")
                result["sound_note"] = result["warning"]
                result["next_step"] = result["warning"]
            elif "groove agent" in str(plugin or "").casefold() or "groove agent" in str((result.get("after") or {}).get("plugin_name") or "").casefold():
                ga_warn = ("Groove Agent loads with an empty drum kit slot by default and plays silence until a kit is "
                           "loaded; for immediate drum sound prefer WAV one-shots/loops via media_search + audio_import.")
                result.setdefault("warning", ga_warn)
                result["sound_note"] = ga_warn
        if isinstance(result, dict) and result.get("status") == "applied" and result.get("channel_id") and "plugin_id" not in result:
            # Blind r32: without a plugin_id in this reply the model assembled one from 'device' and a guessed last
            # part, and plugin_parameters_read refused it. Return the exact id (one metadata read).
            # When the load reply carries an `after` dict (suppress-editor / scoped load), require an explicit matching
            # `after.device` token so a replaced/swapped slot is never attributed to this load.
            has_after = isinstance(result.get("after"), dict)
            expected_device = result["after"].get("device") if has_after else None
            if not has_after or expected_device:
                try:
                    with self.mailbox.session() as session:
                        project = active_project(session)
                        section = "Instrument" if kind == "instrument" else "Inserts"
                        slot = 0 if kind == "instrument" else int(result.get("slot_index") or 0)
                        native = _channel_address(project, result["channel_id"])[0]
                        with _batch_scope.fresh_reads():
                            _, ctx = _load_progress.read_metadata(session, _parameter_page, project, native, slot, 0, 1,
                                                                  section=section)
                    node = ctx["node_identity_token"]
                    if not has_after or node == expected_device:
                        result["plugin_id"] = (f"{result['channel_id']}.{'instrument' if kind == 'instrument' else 'insert'}."
                                               f"{slot}.{node}.{ctx['controller_identity_token']}")
                except ModalDialogUp as exc:
                    return _load_progress.blocked(result, exc)
                except Exception as exc:  # Metadata unavailable. Preserve the verified load.
                    result["slot_readback"] = {"status": "unavailable", "error": str(exc)}
        if isinstance(result, dict) and result.get("status") == "applied" and result.get("channel_id"):
            slot = 0 if kind == "instrument" else (int(result["slot_index"]) if result.get("slot_index") is not None else None)
            _forget_slot_plugins(result["channel_id"], kind, slot, keep=result.get("plugin_id"))
        if isinstance(result, dict) and result.get("status") == "applied" and result.get("plugin_id"):
            loaded_name = (result.get("after") or {}).get("plugin_name") or (plugin if not _CLASS_ID_RE.fullmatch(str(plugin or "")) else None)
            _remember_plugin(result["plugin_id"], name=loaded_name, class_id=(result.get("after") or {}).get("class_id"))
        return result

    def _same_instance_plugin_id(self, session, project, plugin_id: str) -> tuple[str | None, str | None]:
        """(plugin_id to use instead, plugin_id the requested slot holds now) for an id that Cubase did not accept.

        The first is set only when the SAME instance is found elsewhere by its full (node, controller) pair on a
        channel proven to be the same one (_relocate_plugin_id). The occupant of the requested slot is never
        substituted: a slot whose node token equals the id's but whose controller differs is ambiguous (the D150
        records show node addresses reused by other plug-ins), so it is only reported, for an explicit choice."""
        try:
            native, section, slot, node, controller = _parameter_address(project, plugin_id)
            with _batch_scope.fresh_reads():
                _, ctx = _parameter_page(session, project, native, slot, 0, 1, section=section)
        except Exception:  # noqa: BLE001 - read-only lookup; the slot or channel is gone: look for the instance
            moved = self._relocate_plugin_id(session, project, plugin_id)
            return moved, moved
        cur_node, cur_ctrl = ctx["node_identity_token"], ctx["controller_identity_token"]
        current = plugin_id.rsplit(".", 2)[0] + f".{cur_node}.{cur_ctrl}"
        if (cur_node, cur_ctrl) == (node, controller):
            return None, current
        moved = self._relocate_plugin_id(session, project, plugin_id)
        return moved, (moved or current)

    def _follow_stale_plugin_id(self, session, project, plugin_id: str,
                                registered: bool = True) -> tuple[str | None, dict | None, str | None]:
        """After Cubase did not accept `plugin_id` (nothing written): (id of the SAME instance | None, note for the
        answer, plugin_id the requested slot holds now | None). One rule for every tool: the instance is followed
        only with the evidence of _current_plugin_id / _relocate_plugin_id; the occupant is only reported."""
        if registered:
            current_id, note = self._current_plugin_id(session, project, plugin_id)
            if current_id != plugin_id:
                return current_id, note, None
        same, occupant = self._same_instance_plugin_id(session, project, plugin_id)
        if same is None or same == plugin_id:
            return None, None, occupant
        return same, {"plugin_id_resolved": {"requested": plugin_id, "used": same,
                                             "reason": _SAME_INSTANCE_REASON}}, occupant

    @staticmethod
    def _stale_plugin_id_error(exc: Exception, plugin_id: str, current: str | None) -> BridgeError:
        """The refusal for a plugin_id that could not be followed: Cubase's own reason, plus what the slot holds now,
        ready to pass. Keeps the request id and outcome of the original refusal."""
        text = str(exc)
        if current and current != plugin_id:
            m = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
            text += (f" plugin_id {plugin_id!r} named another plug-in instance than the one in that slot now, so "
                     f"nothing was sent to it. The slot now holds plugin_id {current!r}"
                     + (f" ({_PLUGIN_NAMES[current]})" if current in _PLUGIN_NAMES else "")
                     + ": pass that id (or 'Channel/<slot>', 'Channel/instrument') to address the plug-in that is "
                       "there now.")
            if m and current.rsplit(".", 2)[0] == plugin_id.rsplit(".", 2)[0] and current.split(".")[-2] == m["node"]:
                text += (" (Its node token equals the old id's but its controller differs; address tokens are reused "
                         "by Cubase, so this is not taken as the same instance.)")
        err = BridgeError(text, outcome=getattr(exc, "outcome", "not_submitted") or "not_submitted",
                          request_id=getattr(exc, "request_id", None))
        err.no_rerun = True  # server: the same explicit id would only be refused again; never re-run the tool for it
        return err

    def _retry_with_relocated_plugin(self, plugin_id: str | None, call):
        """Deploy 33: run call(plugin_id); when it raises before this tool call wrote anything and the plug-in instance
        is found under another id (slot move, re-issued channel), run it once more with that id and say so."""
        from .core.prewrite_refusals import current_tool_writes
        before = len(current_tool_writes() or [])
        try:
            return call(plugin_id)
        except BridgeError as exc:
            if (not plugin_id or _RELOCATING.get() or len(current_tool_writes() or []) != before
                    or getattr(exc, "outcome", None) != "not_submitted" or getattr(exc, "pending_batch", None)):
                raise  # something was (or may have been) written: never sent again under another id
            try:
                with self.mailbox.session() as session:
                    new_id = self._relocate_plugin_id(session, active_project(session), plugin_id)
            except BridgeError:
                new_id = None
            if not new_id:
                raise
        token = _RELOCATING.set(True)
        try:
            out = call(new_id)
        finally:
            _RELOCATING.reset(token)
        if isinstance(out, dict):
            out = {**out, "plugin_id_resolved": {"requested": plugin_id, "used": new_id,
                                                 "reason": _SAME_INSTANCE_REASON}}
        return out

    def _relocate_plugin_id(self, session, project, plugin_id: str) -> str | None:
        """Deploy 33 (blind d2-b31): find the plug-in instance a plugin_id named - in another slot of its channel, or
        on the channel Cubase re-issued under a new ID. Read-only; only called after a plugin_id failed. Returns the
        instance's current plugin_id, or None.

        Evidence required (core/instance_identity, review 2026-12-17): the channel is the SAME channel (its ID is
        still listed, it was re-issued by this server's own activation cycle, or by a project re-activation this
        server observed), the slot shows the id's full (node, controller) pair, no known class conflict, and exactly
        one such slot. A node token alone, a same-named channel alone, or a same-named plug-in never qualifies."""
        m = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
        if not m:
            return None
        proj_id = getattr(project, "id", None)
        if isinstance(proj_id, str) and proj_id and not m["ch"].startswith(f"{proj_id}."):
            return None
        try:
            with _batch_scope.fresh_reads():
                channels = self._slot_channel_state(session, project)["channels"]
        except Exception:  # noqa: BLE001 - read-only best effort; no answer means no substitution
            return None
        new_ch = self._same_channel_now(project, m["ch"], channels, session)
        if new_ch is None:
            return None
        old_class = (_PLUGIN_REGISTRY.get(plugin_id) or {}).get("class_id")
        try:
            with _batch_scope.fresh_reads():
                if m["kind"] == "insert":
                    rows = [(r.get("plugin_id"), r.get("class_id")) for r in read_insert_slots(
                        session, project, new_ch, mixer_reader=self._slot_channel_state)["channels"][0]["slots"]]
                elif m["kind"] == "instrument":
                    rows = [(r.get("plugin_id"), r.get("class_id")) for r in read_instrument_slots(
                        session, project, new_ch, mixer_reader=self._slot_channel_state)["slots"]]
                else:
                    rows = [(strip_plugin_id(session, project, new_ch, int(m["slot"])), None)]
        except (BridgeError, KeyError, IndexError, TypeError, ValueError):
            return None
        hits = [i for i, cls in rows if isinstance(i, str) and (h := _PLUGIN_ID_RE.fullmatch(i))
                and _identity.instance_conflict(m["node"], m["ctrl"], h["node"], h["ctrl"],
                                                old_class=old_class, new_class=cls) is None]
        if len(hits) == 1 and hits[0] != plugin_id:
            _alias_plugin_id(plugin_id, hits[0])
            if plugin_id in _PLUGIN_NAMES:
                _PLUGIN_NAMES.setdefault(hits[0], _PLUGIN_NAMES[plugin_id])
            return hits[0]
        return None

    @staticmethod
    def _same_channel_now(project, old_ch: str, channels, session=None) -> str | None:
        """The current ID of the channel `old_ch` named, with evidence; None when the channel is gone or unproven.
        `channels` is the mixer listing the caller just read. Only for plug-in INSTANCE relocation (the caller
        matches the full node/controller pair on the result). With `session`, a gone ID that has a remembered
        project track costs one native join. A name candidate is a hint for an explicit new selection only.
        Even the full pair of addresses can belong to a different track after reactivation."""
        current = {c["id"] for c in channels}
        if old_ch in current:
            return old_ch                                  # channel tokens are never reused in a Cubase session
        proj_id = getattr(project, "id", None)
        remapped = _proven_remap(old_ch)                   # proven earlier by a native track join
        if remapped and remapped in current and (not proj_id or remapped.startswith(f"{proj_id}.")):
            return remapped
        try:
            # The final selector must establish track continuity before comparing plugin identities.
            new_ch, _why, _name = _gone_channel_successor(project, old_ch, channels, session)
        except ModalDialogUp:
            raise
        except Exception:  # noqa: BLE001 - bookkeeping; no evidence means no translation
            return None
        return new_ch

    def _plugin_load(
        self,
        kind: Literal["effect", "instrument"],
        channel: str,
        plugin: str,
        *,
        slot_index: int | None = None,
        suppress_editor_window: bool = True,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Load a VST3 effect (into insert slot 0..15) or instrument (into primary slot) by class_id or unique name.

        With `suppress_editor_window=True`, the loaded bridge must support the scoped background loading operation.
        """
        class_id = self._resolve_plugin_class_id(plugin, kind)
        with self.mailbox.session() as session:
            project = active_project(session)
            if suppress_editor_window and not supports_background_plugin_load(project, kind):
                raise BridgeError(f"The loaded bridge does not support silent {kind} loading.")
            if kind == "instrument" and suppress_editor_window:
                _batch_scope.prefetch(session, track_rows_wire(project, "tracks"))  # build 52: with the mixer census
            with _batch_scope.fresh_reads():
                mix = read_mixer_state(session, project, controls_only=True)
            ch_id = self._resolve_channel_id(session, project, channel, mixer=mix)
            if kind == "instrument":
                if suppress_editor_window:
                    t_ref, rows = self._instrument_track_ref(session, project, channel, ch_id)
                    name_before = next((n.get("name") for n in rows.get("tree") or [] if n.get("event_ref") == t_ref), None)
                    # Deploy 33 (build 33): an occupied Instrument slot is replaced in place by Cubase (no clear first,
                    # no slot read before; the reply says what was replaced; MixConsole Undo brings it back).
                    result = dict(load_plugin_suppress_editor(
                        session, project, "instrument", ch_id, class_id, track_ref=t_ref, checkpoint=checkpoint
                    ))
                    if result.get("status") != "applied" or _load_progress.check_plugin_window(
                            session, project, result, checkpoint):
                        return result
                    # Fetch track name and instance identity together. HALion's optional slot check
                    # takes its own fresh observation and cannot use a prefetched mixer or slot.
                    native_ch, _ = _channel_address(project, ch_id)
                    page_wire = _page_wire(native_ch, 0, 0, 1, "Instrument")
                    prefetch_wires = [track_rows_wire(project, "tracks"), page_wire]
                    try:
                        _batch_scope.prefetch(session, *prefetch_wires)
                        after_rows = _load_progress.read_metadata(session, checked, track_rows_wire(project, "tracks"))
                        name_after = next((n.get("name") for n in after_rows.get("tree") or [] if n.get("event_ref") == t_ref), None)
                    except ModalDialogUp as exc:
                        return _load_progress.blocked(result, exc)
                    except BridgeError as exc:
                        name_after = None
                        result["track_name_read_error"] = str(exc)
                    if result.get("status") == "applied" and "plugin_id" not in result:
                        device = (result.get("after") or {}).get("device") if isinstance(result.get("after"), dict) else None
                        if device:
                            try:
                                _, ctx = _load_progress.read_metadata(session, _parameter_page, project, native_ch, 0, 0, 1,
                                                                      section="Instrument")
                                node = ctx["node_identity_token"]
                                if node == device:
                                    result["plugin_id"] = f"{ch_id}.instrument.0.{node}.{ctx['controller_identity_token']}"
                                    _remember_plugin(result["plugin_id"],
                                                     name=(result.get("after") or {}).get("plugin_name") or name_after,
                                                     class_id=class_id, track_name=name_before or name_after)
                            except ModalDialogUp as exc:
                                return _load_progress.blocked(result, exc)
                            except Exception as exc:
                                result["parameter_page_error"] = str(exc)
                    track_id = f"{project.id}.{t_ref}"
                    result["track"] = {"track_id": track_id, "name_before_load": name_before, "name_after_load": name_after,
                                       "renamed_by_cubase": bool(name_before and name_after and name_before != name_after)}
                    if not result["track"]["renamed_by_cubase"] or result.get("status") != "applied":
                        return result
                    restore = (track_id, name_before, name_after, project.id)
                else:
                    slot_id = f"{ch_id}.instrument"
                    return self._with_slot_power(
                        session, project, ch_id, "instrument", None, dict(load_instrument(session, project, slot_id, class_id, checkpoint)), checkpoint
                    )
            else:
                guard_empty = slot_index is None and suppress_editor_window and project.supports("empty_insert_load_v1")
                if slot_index is None:
                    if guard_empty:
                        # One selector vector, with native pre-submit checks protecting the actual destination.
                        from .core.plugins import _slot_selectors
                        with _batch_scope.fresh_reads():
                            _, serial = _channel_address(project, ch_id)
                            values = _slot_selectors(session, serial, range(16))
                        empty = next((i for i in range(16) if values.get(i, {}).get("raw") == 0), None)
                    else:
                        slots_info = read_insert_slots(session, project, ch_id, initial_mixer=mix,
                                                      mixer_reader=self._slot_channel_state)
                        empty = next((s["slot_index"] for s in slots_info["channels"][0]["slots"] if s["state"] == "empty"), None)
                    if empty is None:
                        raise BridgeError("No empty insert slot is available on this channel.")
                    slot_index = empty
                if suppress_editor_window:
                    loaded = dict(load_plugin_suppress_editor(
                        session, project, "effect", ch_id, class_id, slot_index=slot_index, checkpoint=checkpoint,
                        require_empty=guard_empty
                    ))
                    if _load_progress.check_plugin_window(session, project, loaded, checkpoint):
                        return loaded
                    # Blind r26: the model built a plugin_id by hand after a load (wrong controller part). Return the
                    # real one so the next call can use it directly.
                    if loaded.get("status") == "applied":
                        # d42 step 5: the load reply already names the instance (after.device); ONE metadata read gives
                        # its controller token (was: the whole slot census, 4 reads). Same node required, else census.
                        device = (loaded.get("after") or {}).get("device") if isinstance(loaded.get("after"), dict) else None
                        try:
                            native = _channel_address(project, ch_id)[0]
                            with _batch_scope.fresh_reads():
                                _, ctx = _load_progress.read_metadata(session, _parameter_page, project, native, slot_index,
                                                                      0, 1, section="Inserts")
                            if device and ctx["node_identity_token"] == device:
                                loaded["plugin_id"] = (f"{ch_id}.insert.{slot_index}.{ctx['node_identity_token']}."
                                                       f"{ctx['controller_identity_token']}")
                                _remember_plugin(loaded["plugin_id"],
                                                 name=(loaded.get("after") or {}).get("plugin_name") or (plugin if not _CLASS_ID_RE.fullmatch(str(plugin or "")) else None),
                                                 class_id=class_id)
                                return loaded
                        except ModalDialogUp as exc:
                            return _load_progress.blocked(loaded, exc)
                        except (BridgeError, KeyError, ValueError) as exc:
                            loaded["parameter_page_error"] = str(exc)
                        try:
                            row = _load_progress.read_metadata(session, read_insert_slots, project, ch_id)["channels"][0]
                            slot = next(s for s in row["slots"] if s["slot_index"] == slot_index)
                            if slot.get("state") == "occupied" and slot.get("plugin_id"):
                                if not device or slot["plugin_id"].split(".")[-2] != device:
                                    loaded["slot_census_error"] = "Cannot attribute the current instance to this load."
                                    return loaded
                                loaded["plugin_id"] = slot["plugin_id"]
                                _remember_plugin(loaded["plugin_id"], name=slot.get("name"), class_id=class_id)
                        except ModalDialogUp as exc:
                            return _load_progress.blocked(loaded, exc)
                        except (BridgeError, KeyError, IndexError, StopIteration) as exc:
                            loaded["slot_census_error"] = str(exc) or "The requested insert slot was not listed."
                    return loaded
                return self._with_slot_power(
                    session, project, ch_id, "effect", slot_index, dict(insert_plugin(session, project, ch_id, slot_index, class_id, checkpoint)), checkpoint
                )
        # Rename back in a fresh session, after the load's own session has closed.
        return self._restore_instrument_track_name(result, *restore, checkpoint)

    @staticmethod
    def _with_slot_power(session, project, ch_id: str, kind: Literal["effect", "instrument"], slot_index: int | None,
                         result: dict, checkpoint: Callable[[], None] | None) -> dict:
        """Foreground loads: make sure the loaded slot is switched on and say whether it processes."""
        if result.get("status") != "applied":
            return result
        if _load_progress.check_plugin_window(session, project, result, checkpoint):
            return result
        try:
            power = ensure_slot_power_on(session, project, ch_id, kind, slot_index, checkpoint=checkpoint)
        except ModalDialogUp as exc:
            return _load_progress.blocked(result, exc)
        except (BridgeError, ValueError) as exc:
            power = {"slot_power_on": None, "processor_active": None, "error": str(exc)}
        result["power"] = power
        result.update(slot_power_summary(kind, power))
        return result

    def _restore_instrument_track_name(self, result: dict, track_id: str, name_before: str, name_after: str,
                                       project_id: str, checkpoint: Callable[[], None] | None) -> dict:
        """Cubase names an Instrument track after its newly loaded plug-in; keep the producer's own track name."""
        try:
            renamed = self.track_rename(track_id, name_before, checkpoint=checkpoint)
            ok = isinstance(renamed, dict) and renamed.get("status") == "applied" and renamed.get("after_name") == name_before
        except Exception as exc:  # the instrument load itself succeeded; report, never undo it
            renamed, ok = {"error": str(exc)}, False
        result["track"]["name_restored"] = ok
        if ok:
            result["track"]["rename_request_id"] = renamed.get("request_id")
            _CUBASE_RENAMED_TRACKS.pop((project_id, name_before.casefold()), None)
        else:
            result["track"]["restore_error"] = renamed.get("error") if isinstance(renamed, dict) else None
            _CUBASE_RENAMED_TRACKS[(project_id, name_before.casefold())] = (track_id, name_after)
            result["track"]["note"] = (f"Cubase renamed this track to {name_after!r} (track_id {track_id} unchanged). "
                                       "Use the track_id, or rename it with track_rename.")
        return result

    def plugin_remove(
        self,
        channel: str,
        slot_index: int | None = None,
        *,
        kind: Literal["effect", "instrument"] = "effect",
        allow_foreground_ui: bool = False,
        expected_plugin_id: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Clear an occupied VST3 insert slot (0..15) or (on f994+) an Instrument Track's Synth slot."""
        self._close_cached_browsers()
        with self.mailbox.session() as session:
            project = active_project(session)
            with _batch_scope.fresh_reads():
                mix = read_mixer_state(session, project, controls_only=True)
            ch_id = self._resolve_channel_id(session, project, channel, mixer=mix)
            if expected_plugin_id is not None:
                from .core import target_guard
                native, section, index, _, _ = _parameter_address(project, expected_plugin_id)
                if not (supports_scoped_clear(project) and target_guard.supported(project)):
                    raise ValueError("This bridge cannot check a specific instance at removal. Nothing was removed.")
                target = ("Instrument", 0) if kind == "instrument" else ("Inserts", slot_index)
                if f"{project.id}.{native}" != ch_id or (section, index) != target:
                    raise ValueError("The expected_plugin_id does not name this channel and slot. Nothing was removed.")
                with _batch_scope.fresh_reads():
                    return self._scoped_remove(session, project, channel, ch_id, kind, slot_index, checkpoint,
                                               initial_mixer=mix, expected_plugin_id=expected_plugin_id)
            if supports_scoped_clear(project):
                return self._scoped_remove(session, project, channel, ch_id, kind, slot_index, checkpoint, initial_mixer=mix)
            if kind == "instrument":
                if not allow_foreground_ui:
                    # Blind r23 (50faf9d4): clearing a LOADED Instrument slot without Cubase's own dialog is a stop-loss
                    # item; the native op refuses it (submitted=false) after a write-class request. Refuse before any
                    # request and give the replacement recipe measured live in the r23 sandbox (r23fix/r23_swap*.jsonl).
                    try:
                        slot = read_instrument_slots(session, project, ch_id)["slots"][0]
                    except (BridgeError, IndexError, KeyError):
                        slot = {}
                    if slot.get("state") == "loaded":
                        raise ValueError(
                            f"Nothing was written: {channel!r} holds the instrument {slot.get('name')!r}, and an occupied "
                            "Instrument slot cannot be cleared or replaced in the background (plugin_load also needs an "
                            "empty slot). To change the instrument: tracks_create a new instrument track, plugin_load the new "
                            "instrument on it, part_duplicate(source_part=<each MIDI part>, start=<its start>, "
                            "target_track=<new track>), then tracks_delete([old track], content_policy='include_contents').")
                out = clear_instrument_slot_native(
                    session, project, ch_id, allow_foreground_ui=allow_foreground_ui, checkpoint=checkpoint
                )
                if isinstance(out, dict) and out.get("status") in ("cleared", "already_empty"):
                    _forget_slot_plugins(ch_id, "instrument", 0)
                if isinstance(out, dict) and out.get("submitted") is not False:
                    _UNDO_BLOCKED_BY_REMOVAL[project.id] = f"instrument on {channel!r}"
                    out["project_undo_blocked"] = True
                return out
            if slot_index is None:
                raise ValueError("kind='effect' requires slot_index (0..15).")
            return self._clear_insert_answering_discard(session, project, ch_id, slot_index, checkpoint)

    def _instrument_track_ref(self, session, project, channel: str, ch_id: str) -> tuple[str, dict]:
        """The unique Instrument track bound to mixer channel ch_id, and the track rows read."""
        rows = checked(session, track_rows_wire(project, "tracks"))
        tree = rows.get("tree") or []
        if channel.startswith(f"{project.id}.") and HEX_HANDLE.fullmatch(channel[len(project.id) + 1:]):
            cand = channel[len(project.id) + 1:]
            if any(n.get("event_ref") == cand and n.get("native_class_family") == "native_instrument_track_event" for n in tree):
                return cand, rows
        inst_refs = [n["event_ref"] for n in tree
                     if n.get("native_class_family") == "native_instrument_track_event" and isinstance(n.get("event_ref"), str)]
        # A mixer ID can be bound to multiple differently named project tracks.
        # Only a name the caller explicitly supplied can disambiguate a track.
        # Never infer a requested track name from the mixer or its name cache.
        named = channel != ch_id and not _MIXER_CHANNEL_ID.fullmatch(channel) and _proven_remap(channel) is None
        with _batch_scope.fresh_reads():
            if named:
                candidates = [n["event_ref"] for n in tree
                              if n.get("native_class_family") == "native_instrument_track_event"
                              and isinstance(n.get("event_ref"), str) and n.get("name") == channel]
                if len(candidates) == 1 and resolve_track_mixer_channel_id(session, project, candidates[0]) == ch_id:
                    return candidates[0], rows
            resolved = _removal.channel_ids(session, project, inst_refs)
        matching = [ref for ref in inst_refs if resolved.get(ref) == ch_id]
        if len(matching) != 1:
            raise BridgeError("Cubase could not verify a unique Instrument track bound to this mixer channel for silent loading.")
        return matching[0], rows

    @staticmethod
    def _note_removal(session, project, what: str) -> None:
        try:
            top = read_history_tops(session).get("undo_entry")
        except BridgeError:
            top = None
        _REMOVAL_UNDO_TOP[project.id] = (top, what)

    @staticmethod
    def _clear_failure(out: dict, what: str) -> dict:
        code = out.get("error")
        hint = _CLEAR_REFUSAL_HINTS.get(code) if isinstance(code, str) else None
        if out.get("status") == "refused":
            out["error"] = f"Nothing was written: Cubase refused to remove {what} ({code}). " + (hint or "")
        elif out.get("result_unknown"):
            out["warning"] = ("The removal outcome is unknown: read plugins_read_slots, and save the project as a copy "
                              "before further structural edits.")
        return out

    @staticmethod
    def _slot_channel_state(session, project):
        return read_mixer_state(session, project, controls_only=True)

    def _scoped_remove(self, session, project, channel: str, ch_id: str, kind: str, slot_index: int | None,
                       checkpoint, *, initial_mixer=None, expected_plugin_id: str | None = None) -> dict:
        """A request naming one object must not be retargeted to whatever occupies that slot."""
        def expected(slot):
            if expected_plugin_id is None:
                return {}
            actual = slot.get("plugin_id")
            if actual is None and kind == "instrument":
                native, section, index, _, _ = _parameter_address(project, expected_plugin_id)
                _, ctx = _parameter_page(session, project, native, index, 0, 1, section=section)
                actual = f"{ch_id}.instrument.0.{ctx['node_identity_token']}.{ctx['controller_identity_token']}"
            if actual != expected_plugin_id:
                error = BridgeError("The expected plugin instance no longer occupies this slot. Nothing was removed. "
                                    "Read plugins_read_slots for the current selection.", outcome="not_submitted")
                error.no_rerun = True
                raise error
            return {"expected_instance": expected_plugin_id.rsplit(".", 2)[-2]}
        if kind == "instrument":
            slot = read_instrument_slots(session, project, ch_id, initial_mixer=initial_mixer,
                                         mixer_reader=self._slot_channel_state)["slots"][0]
            if slot.get("state") == "empty":
                return {"channel_id": ch_id, "section": "Synth", "status": "already_empty"}
            if slot.get("state") != "loaded" or not slot.get("class_id"):
                raise BridgeError("Cubase could not verify which instrument is in this slot; nothing was written. "
                                  "Read plugins_read_slots and retry.")
            guard = expected(slot)
            t_ref, _ = self._instrument_track_ref(session, project, channel, ch_id)
            out = clear_scoped_plugin_slot(session, project, ch_id, slot["class_id"], track_ref=t_ref, checkpoint=checkpoint, **guard)
            name = slot.get("name")
            what = f"the instrument {name or slot['class_id']} on {channel!r}"
        else:
            if slot_index is None:
                raise ValueError("kind='effect' requires slot_index (0..15).")
            row = next(c for c in read_insert_slots(session, project, ch_id, initial_mixer=initial_mixer,
                                                    mixer_reader=self._slot_channel_state)["channels"] if c.get("channel_id") == ch_id)
            slot = next((s for s in row["slots"] if s.get("slot_index") == slot_index), {})
            if slot.get("state") == "empty":
                return {"channel_id": ch_id, "slot_index": slot_index, "section": "Inserts", "status": "already_empty"}
            guard = expected(slot)
            cid = inspect_slot_controls(session, project, ch_id, slot_index).get("plugin_class_id")
            out = clear_scoped_plugin_slot(session, project, ch_id, cid, slot_index=slot_index, checkpoint=checkpoint, **guard)
            name = slot.get("name")
            what = f"{name or 'the insert'} from slot {slot_index}"
            if out.get("status") == "cleared" and slot.get("plugin_id") in _EDITED_PLUGINS:
                out["edited_settings_discarded"] = True
        if out.get("status") == "cleared" and name:
            out["removed_plugin"] = name
        if out.get("status") in ("cleared", "already_empty"):
            _forget_slot_plugins(ch_id, kind, 0 if kind == "instrument" else slot_index)
        if out.get("status") != "cleared":
            return self._clear_failure(out, what)
        self._note_removal(session, project, what)
        out.update(applied_via="slot selector 'No connection' (未连接), no discard prompt", settings_kept=False,
                   undo_restores_plugin=False,
                   note=("Removed. Its settings are not kept, and this is not a Cubase undo step: project_undo right "
                         "after it would revert the step before it, so that undo is refused. To bring the plug-in back, "
                         "plugin_load it again."))
        return out

    def _clear_insert_answering_discard(self, session, project, ch_id: str, slot_index: int, checkpoint) -> dict:
        """Blind r25 (1294b253): clearing an insert whose plugin was edited makes Cubase ask '放弃所有对 "<channel> -
        <plugin>" 的更改吗？' on its UI thread while the bridge waits inside clear_insert_plugin. A watch answers 放弃
        (= finish the requested removal) only for this exact request, channel and plugin (ui_ops.answer_plugin_discard);
        anything else is reported, and a still-open prompt is returned honestly instead of hanging the caller."""
        wire = clear_insert_wire(project, ch_id, slot_index)
        channel_name = plugin_name = None
        try:
            row = next(c for c in read_insert_slots(session, project, ch_id)["channels"] if c.get("channel_id") == ch_id)
            slot = next(s for s in row["slots"] if s.get("slot_index") == slot_index)
            channel_name, plugin_name = row.get("channel_name"), slot.get("name")
            edited = slot.get("plugin_id") in _EDITED_PLUGINS
        except (BridgeError, KeyError, StopIteration, TypeError):
            edited = False
        watch = None
        if channel_name and plugin_name and self._ui_status_quiet() is not None:
            watch = ui_ops.PluginDiscardWatch(self._ui_lane(5.0), wire, channel_name, plugin_name)
        try:
            result = dict(clear_insert_slot(session, project, ch_id, slot_index, checkpoint))
        finally:
            answers = watch.stop() if watch is not None else []
        if plugin_name:
            result["removed_plugin"] = plugin_name
        if result.get("status") != "already_empty":
            # A clear (or an unknown outcome) is not a Cubase history step: block Edit|Undo/Redo here (see undo_edit).
            _UNDO_BLOCKED_BY_REMOVAL[project.id] = f"{plugin_name or 'insert'} from slot {slot_index}"
            result["project_undo_blocked"] = True
        if edited:
            # Known before the write: this server set the plugin's parameters, so Cubase asks to discard them.
            result["expected_discard_prompt"] = True
        if answers:
            result["discard_prompt"] = answers[-1]
        if result.get("status") in ("cleared", "already_empty"):
            _forget_slot_plugins(ch_id, "effect", slot_index)
        if result.get("status") == "cleared":
            # Measured v21_remove / v21_corrupt (1294b253): Edit|Undo after a removal leaves the slot empty and corrupts
            # the project for its next structural edit, so undo_edit(project_undo/redo) is refused in this project.
            result["undo_restores_plugin"] = False
            result["note"] = ("Removed. This is not a Cubase undo step: Edit|Undo is blocked in this project (it would "
                              "corrupt it). To bring the plugin back, plugin_load it again.")
            if answers:
                result["settings_lost"] = True
                result["note"] = ("Cubase asked to discard this plugin's edited settings and the removal was confirmed "
                                  "(放弃): those parameter changes are lost. This is not a Cubase undo step: Edit|Undo is "
                                  "blocked in this project (it would corrupt it). To keep settings next time, bypass instead "
                                  "(plugin_slot_control action='set_bypass').")
        if result.get("status") == "incomplete":
            open_prompt = [d for d in self._modal_dialogs(project.pid) if d.get("rule") == "plugin_discard_changes"]
            if open_prompt:
                result["waiting_for_cubase"] = (
                    "Cubase is showing '放弃所有对 ... 的更改吗？' and this removal waits for it; it could not be confirmed "
                    "automatically (the prompt text did not name exactly this channel and plugin). Answer it in Cubase, then "
                    "plugins_read_slots shows whether the slot is empty.")
        return result

    def plugin_slot_control(
        self,
        action: Literal[
            "inspect_controls",
            "set_bypass",
            "inspect_power",
            "set_power",
            "inspect_preset",
            "apply_preset",
            "move",
            "move_to_empty",
            "reorder",
        ],
        channel: str,
        slot_index: int,
        *,
        section: Literal["Inserts", "Strips", "Instrument"] = "Inserts",
        target_slot_index: int | None = None,
        bypassed: bool | None = None,
        power: bool | None = None,
        preset_path: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Control slot bypass, processor power, presets, and Insert order."""
        if section == "Strips" and action in ("move", "move_to_empty", "reorder"):
            raise ValueError(f"action={action!r} is only supported on section='Inserts'.")
        if section == "Instrument" and action == "apply_preset":
            # Blind d2-b31: route to the instrument preset loader instead of refusing.
            if not preset_path:
                raise ValueError("action='apply_preset' requires preset_path (absolute .vstpreset path).")
            out = self.instrument_preset_load(channel, preset_path=preset_path, checkpoint=checkpoint)
            return {**out, "routed_to": "instrument_preset_load"}
        if section == "Instrument" and action in ("inspect_preset", "inspect_controls"):
            # Regress d2b: a read of the instrument slot is answered (was refused with a pointer to another tool).
            slots = self.plugins_read_slots(channel=channel, kind="instruments")
            inst = slots.get("instruments") or {}
            if hasattr(inst, "model_dump"):
                inst = inst.model_dump()
            rows = inst.get("slots") if isinstance(inst, dict) else None
            return {"status": "read", "action": action, "section": "Instrument", "channel": channel,
                    "instrument": (rows or [None])[0] if rows else inst, "routed_to": "plugins_read_slots",
                    "note": ("An Instrument slot has no insert preset state; this is the loaded instrument. Its "
                             "parameters: plugin_parameters_read; save its sound: instrument_preset_load("
                             "action='save_snapshot', track=...).")}
        if section == "Instrument" and action not in ("inspect_power", "set_power"):
            what = {
                "set_bypass": ("Cubase has no bypass switch for an Instrument slot; switch it off with "
                               "action='set_power', power=false (silent) or mute the channel with mixer_edit"),
                "inspect_controls": "read the instrument with plugins_read_slots(kind='instruments') and its parameters with plugin_parameters_read",
                "inspect_preset": ("read the instrument with plugins_read_slots(kind='instruments'); save its sound with "
                                   "instrument_preset_load(action='save_snapshot', track=...)"),
            }.get(action, "an Instrument track has one instrument slot, so there is no slot order to change")
            raise ValueError(f"Nothing was written: section='Instrument' does not take action={action!r}: {what}. "
                             "Instrument slots take action='inspect_power', 'set_power' or 'apply_preset'.")
        with self.mailbox.session() as session:
            project = active_project(session)
            with _batch_scope.fresh_reads():
                mix = self._slot_channel_state(session, project)
            ch_id = self._resolve_channel_id(session, project, channel, mixer=mix)
            if section == "Instrument":
                return self._instrument_slot_power(session, project, ch_id, action, power, checkpoint)
            if action in ("move", "move_to_empty", "reorder"):
                if target_slot_index is None:
                    raise ValueError(f"action={action!r} requires target_slot_index (0..15).")
                moved = move_insert_slot(
                    session, project, ch_id, slot_index, target_slot_index, action, checkpoint=checkpoint
                )
                # Pass 4 (blind g6) + Build 59 (blind g16): read back the full slot order AND immediately alias every
                # moved plugin_id by its node token so existing plugin_id references survive insert reordering!
                try:
                    with _batch_scope.fresh_reads():
                        ch_row = read_insert_slots(
                            session, project, ch_id, mixer_reader=self._slot_channel_state
                        )["channels"][0]
                    rows = ch_row["slots"]
                    ch_name = ch_row.get("channel_name") or ch_row.get("name")
                    # This server just moved the slot itself (a controlled move record). Even so an id is followed
                    # only by its full (node, controller) pair and without a known class conflict: registry rows of
                    # instances that died earlier on this channel can share a node token with a live one.
                    prior_by_node: dict[tuple[str, str], list[str]] = {}
                    for old_pid, rec in list(_PLUGIN_REGISTRY.items()):
                        if (rec.get("ch_id") == ch_id and rec.get("section") == "insert" and rec.get("node")
                                and rec.get("controller")):
                            prior_by_node.setdefault((rec["node"], rec["controller"]), []).append(old_pid)
                    aliased: list[dict[str, str]] = []
                    for r in rows:
                        new_pid = r.get("plugin_id")
                        if not isinstance(new_pid, str) or r.get("state") not in ("occupied", "loaded"):
                            continue
                        m_new = _PLUGIN_ID_RE.fullmatch(new_pid)
                        if m_new:
                            for old_pid in prior_by_node.get((m_new["node"], m_new["ctrl"]), ()):
                                if old_pid != new_pid and _identity.instance_conflict(
                                        m_new["node"], m_new["ctrl"], m_new["node"], m_new["ctrl"],
                                        old_class=(_PLUGIN_REGISTRY.get(old_pid) or {}).get("class_id"),
                                        new_class=r.get("class_id")) is None:
                                    _alias_plugin_id(old_pid, new_pid)
                                    aliased.append({"from": old_pid, "to": new_pid})
                        _remember_plugin(new_pid, name=r.get("name"), class_id=r.get("class_id"), track_name=ch_name)
                    moved["slots_after"] = [{"slot": r.get("slot_index"), "name": r.get("name"),
                                             "plugin_id": r.get("plugin_id")} for r in rows
                                            if r.get("state") in ("occupied", "loaded") or r.get("name")]
                    # g7 feedback: the final insert chain in signal order (names), read back from Cubase.
                    moved["insert_chain"] = [r["name"] for r in moved["slots_after"] if r.get("name")]
                    if aliased:
                        moved["plugin_ids_updated"] = aliased
                except Exception as exc:  # noqa: BLE001 - informational read; the move result stands
                    moved["slots_after_error"] = str(exc)[:300]
                return moved
            if action == "inspect_controls":
                return inspect_slot_controls(session, project, ch_id, slot_index, section=section)
            if action == "set_bypass":
                if bypassed is None:
                    raise ValueError("action='set_bypass' requires bypassed (true/false).")
                return set_slot_bypass(session, project, ch_id, slot_index, bypassed, checkpoint, section=section)
            if action == "inspect_power":
                return inspect_slot_power(session, project, ch_id, slot_index, section=section)
            if action == "set_power":
                if power is None:
                    raise ValueError("action='set_power' requires power (true/false).")
                return set_slot_power(session, project, ch_id, slot_index, power, checkpoint, section=section)
            if action == "inspect_preset":
                return inspect_slot_preset_state(session, project, ch_id, section, slot_index)
            if not preset_path:
                raise ValueError("action='apply_preset' requires preset_path (absolute .vstpreset path).")
            archive_root = system_folder("LOCALAPPDATA") / "Cubase MCP" / "preset-archives"
            out = apply_slot_preset(session, project, ch_id, section, slot_index, preset_path, archive_root, checkpoint)
            if isinstance(out, dict) and out.get("status") == "applied":
                _forget_slot_parameter_caches(ch_id, section, slot_index)
            return out

    @staticmethod
    def _instrument_slot_power(session, project, ch_id: str, action: str, power: bool | None,
                               checkpoint: Callable[[], None] | None) -> dict:
        """Read or set an Instrument track's Synth slot On switch (a switched-off instrument is silent)."""
        before = read_slot_power(session, project, ch_id, "instrument")
        out: dict[str, Any] = {"channel_id": ch_id, "section": "Instrument", "before_slot_power_on": before}
        if action == "inspect_power":
            out["slot_power_on"] = before
            out.update(slot_power_summary("instrument", {"slot_power_on": before}))
            return out
        if power is None:
            raise ValueError("action='set_power' requires power (true/false).")
        if before is None:
            raise BridgeError("Cubase could not read this channel's instrument slot On switch (no instrument slot, or bridge too old).")
        if before is power:
            out.update(status="no_change", slot_power_on=before, **slot_power_summary("instrument", {"slot_power_on": before}))
            return out
        native, _ = _channel_address(project, ch_id)
        reply = session.call(
            f"set_channel_parameter:{native}|r:{1 if power else 0}:{slot_power_key('instrument', None)}", writes=True, checkpoint=checkpoint
        )
        after = read_slot_power(session, project, ch_id, "instrument")
        out.update(request_id=str(reply.get("id")), slot_power_on=after,
                   status="applied" if after is power else "incomplete",
                   undo_with=f"plugin_slot_control(action='set_power', section='Instrument', channel={ch_id!r}, slot_index=0, power={str(before).lower()})")
        if after is not power:
            out["error"] = reply.get("error") or "Cubase did not confirm the instrument slot switch."
        out.update(slot_power_summary("instrument", {"slot_power_on": after}))
        return out

    def plugin_parameters_read(
        self,
        plugin_id: str,
        *,
        query: str = "",
        automatable_only: bool = False,
        include_hidden: bool = False,
        offset: int = 0,
        limit: int = 40,
        display: bool = True,
    ) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            # Each page checks project, channel, slot, node AND controller. For
            # an exact registered ID that is stronger evidence than first asking
            # for every mixer channel. Keep the original repair path on failure.
            parsed = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
            direct = (parsed and plugin_id in _PLUGIN_REGISTRY and plugin_id not in _PLUGIN_ID_ALIAS
                      and _proven_remap(parsed["ch"]) is None and parsed["ch"].startswith(f"{project.id}."))
            plugin_id, refreshed = (plugin_id, None) if direct else self._current_plugin_id(session, project, plugin_id)
            sample = []

            def search():
                sample.clear()
                return dict(search_plugin_parameters(session, project, plugin_id, query=query,
                            automatable_only=automatable_only, include_hidden=include_hidden,
                            offset=offset, limit=limit, title_sample=sample))

            try:
                try:
                    out = search()
                except BridgeError:
                    if not direct:
                        raise
                    current_id, refreshed = self._current_plugin_id(session, project, plugin_id)
                    if current_id == plugin_id:
                        raise
                    plugin_id = current_id
                    out = search()
            except BridgeError as exc:
                # Blind r32: a plugin_id whose last part was guessed. Same instance in that slot -> answer for it.
                # Deploy 33: any failure - the same instance is also looked for in other slots / a re-issued channel.
                same, current = self._same_instance_plugin_id(session, project, plugin_id)
                if same is None:
                    raise self._stale_plugin_id_error(exc, plugin_id, current) from exc
                refreshed = {**(refreshed or {}), "plugin_id_resolved": {
                    "requested": plugin_id, "used": same, "reason": _SAME_INSTANCE_REASON}}
                plugin_id = same
                out = search()
            titles = [str(p.get("title") or "") for p in out.get("parameters") or []] or sample
            if not titles:
                try:
                    peek = search_plugin_parameters(session, project, plugin_id, query="", automatable_only=False,
                                                    include_hidden=include_hidden, offset=0, limit=6)
                    titles = [str(p.get("title") or "") for p in peek.get("parameters") or []]
                except (BridgeError, ValueError):
                    titles = []
            if any(_HALION_SLOT_TITLE.match(t) for t in titles):
                out["note"] = _HALION_PARAMETER_NOTE
            if display and out.get("parameters") and (project.supports("inspect_plugin_parameter_values")
                                                       or project.supports("inspect_mixer_parameter_plain_values")):
                # Deploy 29 (blind g1/g2): what the plug-in shows (Hz, ms, mode names) next to each normalized value.
                from .core.param_display import add_display
                out.update(add_display(session, project, plugin_id, out["parameters"]))
            return {**out, **(refreshed or {})}

    def plugin_parameters_set(
        self,
        plugin_id: str,
        parameters: list[AgentPluginParamInput],
        *,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            # Same direct fast path as plugin_parameters_read: instruments verify (node, controller)
            # natively and inserts run a 1-row fresh identity check before writing, so an exact
            # registered unaliased ID needs no preflight full mixer scan. Fall back on error.
            parsed = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
            direct = (parsed and plugin_id in _PLUGIN_REGISTRY and plugin_id not in _PLUGIN_ID_ALIAS
                      and _proven_remap(parsed["ch"]) is None and parsed["ch"].startswith(f"{project.id}."))
            plugin_id, refreshed = (plugin_id, None) if direct else self._current_plugin_id(session, project, plugin_id)
            from .adapters.plugin_ops import _published_parameters
            listing = None
            if any(isinstance(_parameter_ref(p.parameter_id), str) for p in parameters):
                # Deploy 28 (blind r36c): parameters may be named; the full listing resolves names to ids.
                listing_error: Exception | None = None
                try:
                    listing = _published_parameters(session, project, plugin_id, None)
                except BridgeError as exc:
                    listing, listing_error = None, exc
                if not listing and _PLUGIN_ID_RE.fullmatch(plugin_id or ""):
                    # The listing is unreadable under this id (_published_parameters answers None for that, it does
                    # not raise). Before a name is called unknown: is the instance in another slot / under a
                    # re-issued channel ID (review 2026-12-17: after a real slot move a numeric id followed, a name
                    # did not)? Failure path only - a readable listing costs nothing extra.
                    followed, note, occupant = self._follow_stale_plugin_id(session, project, plugin_id, direct)
                    if followed:
                        plugin_id, refreshed = followed, {**(refreshed or {}), **(note or {})}
                        direct = False
                        listing = _published_parameters(session, project, plugin_id, None)
                    elif occupant and occupant != plugin_id:
                        raise self._stale_plugin_id_error(
                            listing_error or BridgeError("Nothing was written: Cubase did not list this plug-in's "
                                                         "parameters under that plugin_id."), plugin_id, occupant)
                    elif listing_error is not None:
                        raise listing_error
                parameters, by_name = _resolve_parameter_refs(parameters, listing)
                refreshed = {**(refreshed or {}), "parameter_names_resolved": by_name}
            else:
                parameters = [p if _parameter_ref(p.parameter_id) == p.parameter_id
                              else p.model_copy(update={"parameter_id": _parameter_ref(p.parameter_id)}) for p in parameters]
            if any(getattr(p, k, None) is not None for p in parameters
                   for k in ("display", "delta", "steps", "factor", "to")):
                # d55 B: typed intents (display / delta / steps / factor / to), resolved from the plug-in's own formatter
                # before any write and verified by read-back (core/param_intent.py).
                return self._intent_set(session, project, plugin_id, parameters, refreshed or {}, checkpoint,
                                        published=listing)
            writes, merged = _merge_duplicate_parameter_writes(parameters)
            if merged:
                refreshed = {**(refreshed or {}), "duplicates_merged": merged}
            wanted = [w.parameter_id for w in writes]
            # Deploy 33 (sweep): no parameter listing before the write - Cubase refuses an unknown or read-only id
            # itself before writing it. Kept (owner decision): a parameter whose lane has points while Read is on is not
            # written statically ("automation curve has priority, ask the user").
            conflicts = self._plugin_automation_conflicts(session, project, plugin_id, wanted, listing)
            if conflicts:
                return {**_automation_priority_answer(conflicts), **(refreshed or {})}
            try:
                out = dict(set_plugin_parameters(session, project, plugin_id, writes, checkpoint))
            except (BridgeError, ValueError) as exc:
                if not isinstance(exc, BridgeError) and "instance" not in str(exc):
                    raise
                if isinstance(exc, BridgeError) and (getattr(exc, "outcome", None) != "not_submitted"
                                                     or getattr(exc, "pending_batch", None)):
                    raise  # applied / unknown / pending: never sent again, to this or any other id
                # Cubase (or the insert identity check) refused this id before anything was written. The write is
                # sent once more ONLY to the same instance, found by its full (node, controller) pair in another slot
                # or under its channel's re-issued ID (blind d2-b31, deploy 33). The plug-in that occupies the slot
                # now is never written through the old id - not even when it reuses the old node address (review
                # 2026-12-17, P0-1): it is named in the refusal so the caller can choose it.
                followed, note, occupant = self._follow_stale_plugin_id(session, project, plugin_id, direct)
                if not followed:
                    if isinstance(exc, BridgeError) and occupant and occupant != plugin_id:
                        raise self._stale_plugin_id_error(exc, plugin_id, occupant) from exc
                    raise
                refreshed = {**(refreshed or {}), **(note or {})}
                plugin_id = followed
                conflicts = self._plugin_automation_conflicts(session, project, plugin_id, wanted, None)
                if conflicts:
                    return {**_automation_priority_answer(conflicts), **(refreshed or {})}
                out = dict(set_plugin_parameters(session, project, plugin_id, writes, checkpoint))
            if out.get("changes"):
                _EDITED_PLUGINS.add(plugin_id)  # A write may have reached the plug-in even without confirmation.
            from .core.param_display import refresh_current_text
            refresh_current_text(session, project, plugin_id, out)
            after_by_id = out.get("_after_by_id", {})
            details_by_id = out.pop("_details_by_id", {})
            self._add_display_after(session, project, plugin_id, out)
            self._display_write_guard(session, project, plugin_id, out, (refreshed or {}).get("display_resolved") or [],
                                      checkpoint)
            # d55 g12 (script KeyError 'parameters'): the same per-parameter rows as the display/delta/steps route
            changed = {c.get("parameter_id"): c for c in out.get("changes") or [] if isinstance(c, dict)}
            same = set(out.get("unchanged_parameter_ids") or [])
            rows = []
            for write in writes:
                pid = write.parameter_id
                change = changed.get(pid)
                status, confirmed, value, display = "refused", False, None, None
                if change is not None:
                    confirmed = change.get("confirmed") is not False
                    status = "exact" if confirmed else "unconfirmed"
                    value, display = change.get("after_normalized"), change.get("display_after")
                elif pid in same:
                    status, confirmed = "exact", True
                    display, value = after_by_id.get(pid, (None, None))
                elif pid in (out.get("not_attempted_parameter_ids") or []):
                    status = "not_submitted"
                elif out.get("result_unknown") or out.get("pending_batch") or out.get("receipt_pending"):
                    if pid != out.get("refused_parameter_id"):
                        status = "unconfirmed"
                if confirmed and value is not None and abs(value-write.normalized) > 1e-6:
                    status = "nearest"
                rows.append({"parameter_id": pid, "requested": f"normalized={write.normalized:g}",
                             "requested_normalized": write.normalized, "status": status, "confirmed": confirmed,
                             "normalized": value, "display_after": display, **details_by_id.get(pid, {})})
            out["parameters"] = rows
            return {**out, **(refreshed or {})}

    @staticmethod
    def _intent_of(p) -> "Any":
        from .core import param_intent as PI
        if getattr(p, "to", None):
            it = PI.Intent("to", p.to, requested=f"to={p.to}")
        elif getattr(p, "steps", None) is not None:
            it = PI.Intent("steps", int(p.steps), requested=f"steps={p.steps:+d}")
        elif getattr(p, "delta", None) is not None:
            d = str(p.delta).strip()
            it = PI.Intent("delta", d if d[:1] in "+-−" else "+" + d, requested=f"delta={d}")
        elif getattr(p, "factor", None) is not None:
            it = PI.Intent("factor", float(p.factor), requested=f"factor={p.factor:g}")
        elif getattr(p, "display", None) is not None:
            it = PI.parse_shorthand(str(p.display))
        else:
            it = PI.Intent("normalized", float(p.normalized), requested=f"normalized={p.normalized:g}")
        it.match = getattr(p, "match", None) or "exact"
        it.strict = getattr(p, "match", None) == "exact"
        if getattr(p, "max_error", None) is not None:
            it.max_error = PI.quantity(str(p.max_error))
            it.match = "nearest" if getattr(p, "match", None) is None else it.match
        return it

    def _intent_set(self, session: MailboxSession, project: Project, plugin_id: str, parameters: list,
                    refreshed: dict, checkpoint, *, published=None) -> dict:
        """d55 B: one call, many parameters. Each request is resolved from the plug-in's formatter before any write
        (its text->value is only a candidate it must confirm), written in one pass, read back, and judged per parameter:
        exact | nearest | refused (a refused one is put back to its previous value; the others stay)."""
        from .core import param_intent as PI
        from .core.param_display import (NEEDS_PROBE, VALUES_OP, ProbeRefused, _formats, _formats_many, _probe_answer,
                                          parameter_values, parse_many, has_text, usable_labels)
        intents: dict[int, Any] = {}
        for p in parameters:
            if p.parameter_id in intents:
                raise ValueError(f"Parameter {p.parameter_id} is given twice; give each parameter once.")
            intents[p.parameter_id] = self._intent_of(p)
        parse = {pid: str(it.value) for pid, it in intents.items()
                 if it.mode == "display" and PI.quantity(str(it.value)) is not None and len(str(it.value)) <= 63}
        first_err: BridgeError | None = None
        try:
            info_reply = parameter_values(session, project, plugin_id, sorted(intents), steps=True, parse=parse or None)
        except BridgeError as exc:
            first_err = exc
            info_reply = None
        if not info_reply or info_reply.get("ok") is not True:
            # Build 59: if the slot moved or channel re-issued, try unambiguous same-instance relocation before failing.
            current_id, current_note = self._current_plugin_id(session, project, plugin_id)
            if current_id != plugin_id:
                refreshed = {**refreshed, **(current_note or {})}
                plugin_id = current_id
                published = None
                first_err = None
                try:
                    info_reply = parameter_values(session, project, plugin_id, sorted(intents), steps=True, parse=parse or None)
                except BridgeError as exc:
                    first_err = exc
                    info_reply = None
        occupant: str | None = None
        if not info_reply or info_reply.get("ok") is not True:
            same, occupant = self._same_instance_plugin_id(session, project, plugin_id)
            if same and same != plugin_id:
                refreshed = {**refreshed, "plugin_id_resolved": {
                    "requested": plugin_id, "used": same, "reason": _SAME_INSTANCE_REASON}}
                plugin_id = same
                published = None
                first_err = None
                occupant = None
                info_reply = parameter_values(session, project, plugin_id, sorted(intents), steps=True, parse=parse or None)
        if not info_reply or info_reply.get("ok") is not True:
            if first_err is not None:
                if occupant and occupant != plugin_id:
                    raise self._stale_plugin_id_error(first_err, plugin_id, occupant) from first_err
                raise first_err
            raise BridgeError("Nothing was written: this bridge cannot read the plug-in's parameter values, so a value "
                              "can only be given as normalized (0..1).")
        info = {r.get("id"): r for r in info_reply.get("parameters") or [] if isinstance(r, dict) and r.get("known")}
        parses = {r.get("id"): r for r in info_reply.get("parses") or [] if isinstance(r, dict)}

        def shown(row: dict) -> str | None:
            # d55 d9: the units string joins a bare number only ('1800' + 'ms'); never a label ('Off' + 'On/Off')
            d = row.get("display")
            return PI.with_units(d, row.get("units")) if has_text(d) else None

        grid_pts = [i / PI.SAMPLES for i in range(PI.SAMPLES + 1)]
        cont_pids = [pid for pid, it in intents.items()
                     if pid in info and int(info[pid].get("step_count") or 0) == 0
                     and it.mode not in ("normalized", "to", "steps")]
        pre_grids: dict[int, list[tuple[float, str]]] = {}
        if (len(cont_pids) >= 2 and hasattr(session, "call") and callable(getattr(project, "supports", None))
                and project.supports(VALUES_OP)):
            try:
                pre_grids = _formats_many(session, project, plugin_id, [(pid, grid_pts) for pid in cont_pids])
            except (BridgeError, ValueError):
                pre_grids = {}

        results: dict[int, dict] = {}
        plans: dict[int, Any] = {}
        for pid, it in intents.items():
            res = {"parameter_id": pid, "requested": it.requested}
            results[pid] = res
            row = info.get(pid)
            if row is None:
                res.update(status="refused", reason="this plug-in publishes no readable parameter with that id")
                continue
            cur_n, cur_t, units = row.get("normalized"), shown(row), row.get("units")
            sc = int(row.get("step_count") or 0)
            try:
                if it.mode == "normalized":
                    plan = PI.Plan(float(it.value), ("normalized", float(it.value)), "normalized")
                elif it.mode == "to":
                    n = {"min": 0.0, "max": 1.0}.get(it.value, row.get("default_normalized"))
                    if not isinstance(n, (int, float)):
                        raise ValueError("the plug-in publishes no default value for this parameter")
                    plan = PI.Plan(float(n), ("normalized", float(n)), f"to_{it.value}")
                elif sc > 0 and it.mode == "steps":
                    labels = row.get("step_labels")
                    plan = PI.resolve_steps(it, sc, cur_n, labels if usable_labels(labels, sc) else None, units)
                elif sc > 0:
                    labels = row.get("step_labels")
                    if not usable_labels(labels, sc):
                        if sc > 4096:
                            raise ValueError(f"the parameter has {sc + 1} steps; give normalized")
                        rows_ = []
                        for k in range(0, sc + 1, 256):
                            rows_ += _formats(session, project, plugin_id, pid, [i / sc for i in range(k, min(sc + 1, k + 256))])
                        labels = [d for _, d in rows_]
                        if not usable_labels(labels, sc):
                            raise ValueError("the plug-in did not show a text for every step")
                    it = PI.bind_shorthand(it, row, labels)
                    target = PI.target_of(it, cur_t, units)
                    plan = target if isinstance(target, PI.Refusal) else PI.resolve_stepped(
                        it, labels, float(cur_n or 0.0), target, cur_t, units)
                else:
                    if it.mode == "steps":
                        raise ValueError("a continuous parameter has no steps; use delta ('+3 dB') or display")
                    it = PI.bind_shorthand(it, row)
                    target = PI.target_of(it, cur_t, units)
                    pr = parses.get(pid) or {}
                    cand = ((float(pr["normalized"]), pr["display_of_parsed"])
                            if pr.get("parse_result") == 0 and isinstance(pr.get("normalized"), (int, float))
                            and 0 <= pr["normalized"] <= 1 and has_text(pr.get("display_of_parsed")) else None)
                    plan = target if isinstance(target, PI.Refusal) else PI.resolve_continuous(
                        it,
                        lambda vals, _pid=pid: (pre_grids.pop(_pid) if _pid in pre_grids and vals == grid_pts
                                                else _formats(session, project, plugin_id, _pid, vals)),
                        target, units, cand, cur_t)
                    if isinstance(plan, PI.Refusal) and plan.reason == "formatter_current_only":
                        if (target is None and it.mode == "display" and isinstance(cur_n, (int, float))
                                and isinstance(cur_t, str) and PI.alias_key(cur_t) == PI.alias_key(str(it.value))):
                            plan = PI.Plan(float(cur_n), ("label", cur_t), "already_shown", display=cur_t)
                        elif (target is not None and it.mode == "display" and isinstance(cur_n, (int, float))
                                and isinstance(cur_t, str)
                                and (q_cur := PI.quantity(cur_t)) is not None
                                and PI.comparable(q_cur, PI.Qty(target[0], target[1], None, 0))
                                and PI.same_quantity(q_cur, target[0])):
                            plan = PI.Plan(float(cur_n), ("qty", target[0], target[1]), "already_shown", display=cur_t)
                        else:
                            plan = self._intent_probe(session, project, plugin_id, pid, PI.probe_intent(it, target),
                                                      target, res, units)
            except (ValueError, BridgeError) as exc:
                # Only a request Cubase verifiably did not run becomes an ordinary per-parameter refusal. A probe
                # that set a value (applied) or whose write outcome is unknown is never re-labelled "not written".
                if isinstance(exc, BridgeError) and (getattr(exc, "outcome", None) != "not_submitted"
                                                     or getattr(exc, "pending_batch", None)):
                    raise
                plan = PI.Refusal(str(exc))
            if isinstance(plan, PI.Refusal) and len(plan.alternatives) < 2 and isinstance(cur_n, (int, float))                     and not str(plan.reason).startswith(("formatter_current_only", "this plug-in shows the same text")):
                # d55 owner: every refusal carries two achievable values, ready to send (here: around the current one)
                try:
                    if sc > 0:
                        k = round(float(cur_n) * sc)
                        near = [i for i in (k - 1, k + 1, k) if 0 <= i <= sc][:2]
                        labs = row.get("step_labels") if isinstance(row.get("step_labels"), list) else None
                        got = [(i / sc, labs[i]) for i in near] if labs and len(labs) == sc + 1 else                             _formats(session, project, plugin_id, pid, [i / sc for i in near])
                    else:
                        got = [(v, PI.with_units(d, units)) for v, d in _formats(
                            session, project, plugin_id, pid, [max(0.0, float(cur_n) - 0.05),
                                                               min(1.0, float(cur_n) + 0.05)])]
                    have = {a.get("display") for a in plan.alternatives}
                    plan.alternatives = (plan.alternatives + [a for a in PI._alt(got) if a["display"] not in have])[:2]
                except (BridgeError, ValueError):
                    pass
            if isinstance(plan, PI.Refusal):
                res.update(status="refused", reason=plan.reason, current=cur_t,
                           **({"alternatives": plan.alternatives} if plan.alternatives else {}),
                           accepted_forms=plan.accepted_forms)
                continue
            plans[pid] = plan
            res.update(normalized=plan.normalized, requested_normalized=plan.normalized,
                       display_target=plan.display, before_normalized=cur_n, via=plan.via, before=cur_t,
                       **({"note": plan.note} if plan.note else {}))
        out: dict = {"plugin_id": plugin_id}
        changes: dict = {}
        if plans:
            # Resolve a known discrete target before the float32 wire can move
            # a midpoint across an index boundary. Keep the original in the plan.
            writes = []
            for pid, pl in plans.items():
                normalized = min(1.0, max(0.0, pl.normalized))
                steps = int(info[pid].get("step_count") or 0)
                if steps > 0:
                    normalized = math.floor(normalized * steps + .5) / steps
                writes.append(PluginParamWrite(parameter_id=pid, normalized=normalized))
            conflicts = self._plugin_automation_conflicts(session, project, plugin_id, list(plans), published)
            if conflicts:
                return {**_automation_priority_answer(conflicts), **refreshed}
            wrote = dict(set_plugin_parameters(session, project, plugin_id, writes, checkpoint))
            from .core.param_display import refresh_current_text
            refresh_current_text(session, project, plugin_id, wrote)
            after_by_id = wrote.pop("_after_by_id", None) or {}
            details_by_id = wrote.pop("_details_by_id", None) or {}
            changes = {c.get("parameter_id"): c for c in wrote.get("changes") or [] if isinstance(c, dict)}
            # A lost write receipt is not a failed conversion. Preserve the actual
            # envelope, including earlier successes and rows not submitted.
            unsettled = bool(wrote.get("result_unknown") or wrote.get("receipt_pending")
                             or wrote.get("pending_batch") or wrote.get("outcome") == "unknown")
            if unsettled or wrote.get("busy") or wrote.get("status") == "incomplete":
                for key in ("error", "request_id", "request_outcome", "edit_request_id", "not_attempted_parameter_ids", "refused_parameter_id",
                            "receipt_id", "receipt_pending", "pending_batch", "outcome", "result_unknown",
                            "busy", "reason", "dialogs", "post_read_request_id", "retryable", "written"):
                    if key in wrote:
                        out[key] = wrote[key]
                if unsettled or wrote.get("busy"):
                    out.update(automatic_retry_allowed=False, retryable=False)
            unchanged_ids = set(wrote.get("unchanged_parameter_ids") or [])
            written_pids = [pid for pid in plans if pid in changes or pid in unchanged_ids]
            now: dict[int, dict] = {}
            missing_after: list[int] = []
            for pid in written_pids:
                pair = after_by_id.get(pid)
                disp_a, norm_a = pair if isinstance(pair, tuple) and len(pair) == 2 else (None, None)
                have_ok = (isinstance(norm_a, (int, float)) if plans[pid].expect[0] == "normalized"
                           else has_text(disp_a) and isinstance(norm_a, (int, float)))
                if have_ok or details_by_id.get(pid, {}).get("display_source") == "unavailable":
                    now[pid] = {"id": pid, "known": True, "display": disp_a, "normalized": norm_a,
                                "units": (info.get(pid) or {}).get("units")}
                else:
                    missing_after.append(pid)
            if missing_after and not (unsettled or wrote.get("busy")):
                after = parameter_values(session, project, plugin_id, sorted(missing_after), steps=False) or {}
                for r in after.get("parameters") or []:
                    if isinstance(r, dict) and r.get("known"):
                        now[r.get("id")] = r
            back = []
            for pid, plan in plans.items():
                res, row = results[pid], now.get(pid) or {}
                written = pid in changes or pid in (wrote.get("unchanged_parameter_ids") or [])
                if not written:
                    if (unsettled and pid != wrote.get("refused_parameter_id")
                            and pid not in (wrote.get("not_attempted_parameter_ids") or [])):
                        res.update(status="unconfirmed", normalized=None, written=None, confirmed=False,
                                   reason="No conclusive write receipt. Do not repeat this write.")
                        continue
                    res.update(status="refused", normalized=None, reason=out.get("error") or "not written")
                    continue
                txt, norm = shown(row), row.get("normalized")
                change = changes.get(pid) or {}
                details = details_by_id.get(pid, {})
                if details.get("display_target") is None and res.get("display_target"):
                    details = {k:v for k,v in details.items() if k != "display_target"}
                res.update(details)
                res["normalized"] = res["after_normalized"] = norm if norm is not None else change.get("after_normalized")
                res["display_after"] = txt
                if change.get("confirmed") is False or not isinstance(norm, (int, float)):
                    res.update(
                        status="unconfirmed", confirmed=False, written=True,
                        normalized=norm if norm is not None else change.get("after_normalized"),
                        reason="The plug-in did not confirm the requested value.",
                    )
                    continue
                late_label = details.get("target_formatter") == "current_only" or details.get("display_source") == "unavailable"
                count = int(info[pid].get("step_count") or 0)
                wrong_index = count and math.floor(norm * count + .5) != math.floor(plan.normalized * count + .5)
                if ((late_label and plan.expect[0] != "normalized") or
                        (plan.via == "steps" and (late_label or wrong_index))):
                    # For an explicit step request the actual index is authoritative.
                    # A current-only text read may still describe the previous block.
                    landed = not wrong_index if count else abs(norm - plan.normalized) <= 1e-6
                    text_ok = has_text(txt) and PI.verify(plan, txt, norm, intents[pid])["status"] != "refused"
                    if txt and not text_ok and landed:
                        res.update(display_mismatch=True, observed_display=txt, display_after=None,
                                   normalized_only=True)
                    if plan.via == "steps" and landed:
                        res.update(status="nearest" if plan.nearest_ok else "exact", confirmed=True)
                        if not has_text(txt):
                            res["normalized_only"] = True
                        continue
                    if not landed or not text_ok:
                        if not landed and txt and text_ok:
                            res.update(display_mismatch=True, observed_display=txt, display_after=None)
                        res.update(status="unconfirmed", confirmed=False, written=True,
                                   normalized_confirmed=landed, retryable=False,
                                   reason="The controller and display did not jointly confirm the target. The observed value was kept.")
                        continue
                if plan.expect[0] != "normalized" and not has_text(txt):
                    # A missing display is not evidence that the value is wrong.
                    # Direct step offsets can still be checked by index alone.
                    if plan.via == "steps" and abs(norm - plan.normalized) <= 1e-6:
                        res.update(status="nearest" if plan.nearest_ok else "exact",
                                   confirmed=True, normalized_only=True)
                    else:
                        res.update(status="unconfirmed", confirmed=False, written=True,
                                   reason="The plug-in did not return a display after the write.")
                    continue
                if (plan.expect[0] == "normalized" and isinstance(norm,(float,int))
                        and (info.get(pid) or {}).get("step_count", 0) > 0
                        and abs(norm-plan.normalized) > 1e-6):
                    steps = info[pid]["step_count"]
                    if abs(norm - math.floor(plan.normalized * steps + .5) / steps) <= 1e-6:
                        res.update(status="nearest", confirmed=True)
                        continue
                v = PI.verify(plan, txt, norm, intents[pid])
                res["status"] = v["status"]
                if v.get("error"):
                    res["error"] = v["error"]
                if v["status"] == "refused":
                    if unsettled or wrote.get("busy") or details.get("target_formatter") == "current_only":
                        res.update(status="unconfirmed", confirmed=False, written=True, retryable=False,
                                   reason="Value not confirmed. The observed value was kept.")
                        continue
                    before = (changes.get(pid) or {}).get("before_normalized")
                    res.update(reason=f"the plug-in showed {txt!r} after the write, not {intents[pid].requested!r}"
                               + (f" ({v['why']})" if v.get("why") else ""),
                               alternatives=[a for a in ({"display": txt, "normalized": norm},
                                                         {"display": plan.display, "normalized": round(plan.normalized, 7)})
                                             if a["display"]],
                               accepted_forms=PI.Refusal("").accepted_forms)
                    if isinstance(before, (int, float)) and pid in changes:
                        back.append(PluginParamWrite(parameter_id=pid, normalized=float(before)))
            if back:
                # The refused rows WERE written. If putting them back is itself refused (the slot's plug-in changed
                # in between) or its outcome is unknown, each row keeps written=True, restored=False and the reason;
                # the exception is not allowed to turn the whole call into "nothing was written".
                put_back_error = None
                try:
                    again = dict(set_plugin_parameters(session, project, plugin_id, back, checkpoint))
                    ok = again.get("status") in ("applied", "no_change")
                    if not ok:
                        put_back_error = str(again.get("error") or "put-back not confirmed")
                except (BridgeError, ValueError) as exc:
                    ok = False
                    put_back_error = str(exc)
                    out.update(restore_request_outcome=getattr(exc, "outcome", "not_submitted"),
                               **({"restore_request_id": str(exc.request_id)}
                                  if getattr(exc, "request_id", None) is not None else {}))
                for w in back:
                    results[w.parameter_id]["restored"] = ok
                    if put_back_error:
                        results[w.parameter_id]["restore_error"] = put_back_error
                if put_back_error:
                    out.update(automatic_retry_allowed=False, retryable=False)
        rows = list(results.values())
        good = [r for r in rows if r.get("status") in ("exact", "nearest")]
        bad = [r for r in rows if r.get("status") == "refused"]
        for r in bad:   # d55 blind d8: say per refused row whether it was written and whether it is back as before
            pid = r["parameter_id"]
            if "restored" in r:                       # written, then put back (or the put-back failed)
                r["written"] = True
            elif pid in changes:                      # written, no previous value to put back
                r.update(written=True, restored=False)
            elif str(r.get("probe") or "").startswith("used"):
                r.update(written=True, restored=r["probe"] == "used, restored")
            elif pid in (out.get("not_attempted_parameter_ids") or []) or pid == out.get("refused_parameter_id"):
                r.update(written=False)
            elif pid in plans and out.get("error"):   # the bridge stopped before confirming this one
                r.update(written=None, restored=False)
            else:
                r.update(written=False, restored=True)
        unconfirmed = [r for r in rows if r.get("status") == "unconfirmed"]
        out["status"] = (
            "partial" if good and (bad or unconfirmed) else "applied" if good
            else "incomplete" if unconfirmed else "refused"
        )
        out["applied_count"], out["refused_count"] = len(good), len(bad)
        if unconfirmed:
            out["unconfirmed_parameter_ids"] = [r["parameter_id"] for r in unconfirmed]
            if wrote.get("result_unknown") or any(not r.get("normalized_confirmed") for r in unconfirmed):
                out["result_unknown"] = True
            else:
                out.update(retryable=False, written=True, normalized_confirmed=True)
        if plans and (unsettled or wrote.get("busy")):
            out["status"] = "partial" if good or wrote.get("busy") else "incomplete"
        if bad and not unconfirmed and not (plans and (unsettled or wrote.get("busy"))):
            out["recoverable"] = all(r.get("restored") is True for r in bad)
        if changes:
            _EDITED_PLUGINS.add(plugin_id)
        out["parameters"] = rows
        if bad and not good and not unconfirmed and out.get("recoverable"):
            out["note"] = "Nothing was changed: " + "; ".join(f"{r['parameter_id']}: {r.get('reason')}" for r in bad)[:600]
        return {**out, **refreshed}

    def _intent_probe(self, session, project, plugin_id, pid, it, target, res, units: str | None = None):
        """A legacy formatter that shows only the current value: inside this WRITE call the guarded probe (set briefly,
        read the text, restore; refused while playing) maps a display text. Its answer must still equal the request."""
        from .core import param_intent as PI
        from .core.param_display import ProbeRefused, _probe_answer, parse_many
        if it.mode != "display":
            return PI.Refusal("this plug-in shows only its current value, so a relative request cannot be searched; "
                              "give the value as display text or normalized")
        text = str(it.value)
        try:
            pre = parse_many(session, project, plugin_id, {pid: text})
            got = next((r for r in (pre or {}).get("parses") or [] if r.get("id") == pid), {})
            ans = _probe_answer(got, pid, text)
        except ProbeRefused as exc:
            return PI.Refusal(str(exc).replace("Nothing was written: ", ""))
        probe = (pre or {}).get("display_probe") or {}
        if probe:
            res["probe"] = "used, restored" if probe.get("restored") else "used, restore not confirmed"
        if not ans:
            return PI.Refusal(f"the plug-in did not map {text!r} to a value while probed")
        disp = PI.with_units(ans.get("display"), units)
        shown_q = PI.quantity(disp)
        if target is None:
            return PI.Plan(ans["normalized"], ("label", text), "display_probe", display=disp)
        want, dim = target
        nearest = it.match == "nearest"
        if (shown_q is None or (dim and shown_q.dim and shown_q.dim != dim)
                or (not nearest and not PI.same_quantity(shown_q, want))):
            return PI.Refusal(f"while probed the plug-in mapped {text!r} to {disp!r}, not equal",
                              [{"display": disp, "normalized": round(ans["normalized"], 7)}])
        return PI.Plan(ans["normalized"], ("qty", want, dim), "display_probe", nearest_ok=nearest, display=disp)

    _MAPPED_VIA = ("option_labels", "switch_number", "option_index", "formatter_names", "range_end")

    @classmethod
    def _display_write_guard(cls, session: MailboxSession, project: Project, plugin_id: str, out: dict,
                             resolved: list[dict], checkpoint) -> None:
        """d54.1 blind d7: '1.4 s' was written as '1.40514e-12 secs' and '1/1' as '1/64', reported applied. A value
        given as display text must read back as that text (or the nearest value the conversion said it would use);
        otherwise the previous values are put back and the call is refused."""
        from .core.param_display import _same_text
        changes = {c.get("parameter_id"): c for c in out.get("changes") or [] if isinstance(c, dict)}
        wrong = []
        for row in resolved:
            if row.get("used") == "normalized" or "requested" not in row:
                continue
            change = changes.get(row.get("parameter_id"))
            after = (change or {}).get("display_after")
            if not change or not isinstance(after, str):
                continue
            expected = (row.get("applied_display") if row.get("clamped_or_quantized")
                        else row.get("display") if row.get("via") in cls._MAPPED_VIA else row["requested"])
            if not (_same_text(after.strip(), str(expected).strip()) or _same_text(after.strip(), str(row["requested"]))):
                wrong.append({"parameter_id": row["parameter_id"], "requested": row["requested"],
                              "read_back": after.strip(), "before_normalized": change.get("before_normalized")})
        if not wrong:
            return
        back = [PluginParamWrite(parameter_id=w["parameter_id"], normalized=float(w["before_normalized"]))
                for w in wrong if isinstance(w["before_normalized"], (int, float))]
        restored = False
        restore_error: dict | None = None
        if back:
            # The first write happened. A put-back that Cubase refuses (e.g. the slot's plug-in was swapped in
            # between) must not replace that fact by an exception that reads as "nothing was written".
            try:
                again = dict(set_plugin_parameters(session, project, plugin_id, back, checkpoint))
                restored = again.get("status") in ("applied", "no_change")
                if not restored:
                    restore_error = {"error": again.get("error"), "request_id": again.get("request_id"),
                                     "result_unknown": bool(again.get("result_unknown"))}
            except (BridgeError, ValueError) as exc:
                restore_error = {"error": str(exc), "request_outcome": getattr(exc, "outcome", "not_submitted"),
                                 "request_id": (str(exc.request_id) if getattr(exc, "request_id", None) is not None
                                                else None)}
        detail = "; ".join(f"parameter {w['parameter_id']}: asked {w['requested']!r}, the plug-in then showed "
                           f"{w['read_back']!r}" for w in wrong)
        if restore_error is not None:
            out["display_restore_failed"] = {**restore_error, "values_now": [
                {"parameter_id": w["parameter_id"], "before_normalized": w["before_normalized"],
                 "read_back": w["read_back"]} for w in wrong]}
            out.update(automatic_retry_allowed=False, retryable=False)
        message = (f"Display text did not land: {detail}. "
                   + ("Those parameters were put back to their previous values. " if restored
                      else "Putting them back could not be verified. ")
                   + "Pass the text exactly as plugin_parameters_read shows it for this parameter (number with its "
                     "unit, e.g. '1.40 secs', or an option name from its options), or normalized (0..1).")
        others = [c for pid, c in changes.items() if c.get("changed") and pid not in {w["parameter_id"] for w in wrong}]
        if not others and restored:
            raise ValueError("Nothing was changed in the end. " + message)
        out["status"] = "partial"
        out["display_not_applied"] = [{**w, "restored": restored} for w in wrong]
        out["note"] = message

    @staticmethod
    def _add_display_after(session: MailboxSession, project: Project, plugin_id: str, out: dict) -> None:
        """g7: each written parameter's value as the plug-in shows it now (normalized <-> display), one read."""
        out.pop("_after_by_id", None)
        changes = [c for c in out.get("changes") or [] if isinstance(c, dict) and type(c.get("parameter_id")) is int]
        if not changes:
            return
        from .adapters.plugin_ops import _PUBLISHED_CACHE, observed_normalized
        from .core.param_display import has_text, write_text
        cached_pub = _PUBLISHED_CACHE.get(plugin_id) or {}
        need: list[dict] = []
        for c in changes:
            if has_text(c.get("display_after")):
                u = c.get("units") or (cached_pub.get(c["parameter_id"]) or {}).get("units")
                c["display_after"] = write_text(c["display_after"], u)
            elif c.get("display_source") == "unavailable":
                continue
            elif c.get("display_status") == "no_text" and c.get("confirmed") is True:
                continue
            else:
                need.append(c)
        if not need or out.get("busy") or out.get("result_unknown") or out.get("receipt_pending"):
            return
        from .core.param_display import parameter_values
        try:
            reply = parameter_values(session, project, plugin_id, [c["parameter_id"] for c in need], steps=False)
        except (BridgeError, ValueError):
            return
        if not reply or reply.get("ok") is not True:
            return
        by_id = {p.get("id"): p for p in reply.get("parameters") or [] if isinstance(p, dict) and p.get("known")}
        for c in need:
            row = by_id.get(c["parameter_id"])
            if not row:
                continue
            value = observed_normalized(row.get("normalized"))
            if value is None:
                continue
            after = c.get("after_normalized")
            if c.get("confirmed") is False:
                before = c.get("before_normalized")
                c["after_normalized"] = value
                c["changed"] = abs(value - before) > 1e-7 if before is not None else None
            elif after is not None and abs(value - after) > 1e-6:
                # The newer value cannot supply the display text for the earlier sample.
                continue
            c["display_after"] = write_text(row.get("display"), row.get("units"))
            if not c["display_after"]:
                c["normalized_only"] = True
            if row.get("plain") is not None:
                c["plain_after"] = row["plain"]

    def _plugin_automation_conflicts(self, session: MailboxSession, project: Project, plugin_id: str,
                                     parameter_ids: list[int], published: dict | None = None) -> list[dict]:
        """Requested parameters whose plugin lane holds points while the plugin's track has Read on.

        With Read on, query the requested SDK indices in adjacent runs when known,
        else fall back to the paged lane inventory of this plugin."""
        if not project.supports("inspect_plugin_automation_lanes"):
            return []
        try:
            channel_id = f"{project.id}.{_parameter_address(project, plugin_id)[0]}"
        except (BridgeError, ValueError):
            return []
        if not self._read_switch_on(session, project, channel_id):
            return []
        # Read is on (the rare, protective path): the lane facts that decide the refusal are observed now as well,
        # so points drawn by hand since an earlier step of the same batch count.
        with _batch_scope.fresh_reads():
            return self._plugin_lane_conflicts(session, project, plugin_id, channel_id, parameter_ids, published)

    def _plugin_lane_conflicts(self, session: MailboxSession, project: Project, plugin_id: str, channel_id: str,
                               parameter_ids: list[int], published: dict | None = None) -> list[dict]:
        wanted = set(parameter_ids)
        if published is None and len(wanted) <= 8:
            # Live x1 (deploy 33): without SDK indices the lane inventory pages the whole plug-in (9 pages for 2,083
            # parameters); the published list stops at the first page holding the requested ids (only with Read on).
            from .adapters.plugin_ops import _published_parameters
            published = _published_parameters(session, project, plugin_id, sorted(wanted))
        rows = None
        indices = {pid: (published or {}).get(pid, {}).get("index") for pid in wanted}
        # A contiguous window already resolved by this call can use one targeted
        # native lane read even for >8 controls. Never scan sparse long runs.
        # read_plugin_automation_rows checks node/controller and each ID/index,
        # returning None on mismatch so the full inventory still applies.
        positions = list(indices.values())
        if published and positions and all(type(index) is int for index in positions) and (
                len(wanted) <= 8 or (len(wanted) <= 256 and len(set(positions)) == len(wanted)
                                     and max(positions) - min(positions) + 1 == len(wanted))):
            try:
                rows = read_plugin_automation_rows(session, project, plugin_id, indices)
            except BridgeError:
                rows = None
        if rows is None:
            try:
                rows = read_plugin_automation_lanes(session, project, plugin_id)["automated_parameters"]
            except BridgeError:
                return []
        conflicts = [{"channel": plugin_id, "channel_id": channel_id, "parameter_id": row["parameter_id"],
                      "title": row.get("title"), "point_count": row.get("point_count")}
                     for row in rows
                     if row["parameter_id"] in wanted and (row.get("point_count") or 0) > 0]
        for c in conflicts[:8]:  # lane facts for the answer (best effort: the refusal itself does not depend on them)
            try:
                lane = read_plugin_automation_points(session, project, plugin_id, c["parameter_id"])
                c["lane"] = _lane_summary(lane.get("points") or [], None)
            except Exception:  # noqa: BLE001 - best-effort facts for the answer
                pass
            try:
                index = (published or {}).get(c["parameter_id"], {}).get("index")
                if type(index) is int:
                    page = read_plugin_parameters(session, project, plugin_id, index, 1)["parameters"]
                    if page and page[0]["parameter_id"] == c["parameter_id"]:
                        c["value_at_cursor"] = page[0]["normalized"]
            except Exception:  # noqa: BLE001 - best-effort facts for the answer
                pass
        return conflicts

    def sidechain_read(self, plugin_id: str) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            parsed = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
            direct = (parsed and plugin_id in _PLUGIN_REGISTRY and plugin_id not in _PLUGIN_ID_ALIAS
                      and _proven_remap(parsed["ch"]) is None and parsed["ch"].startswith(f"{project.id}."))
            plugin_id, refreshed = (plugin_id, None) if direct else self._current_plugin_id(session, project, plugin_id)
            try:
                try:
                    out = dict(read_plugin_sidechain(session, project, plugin_id))
                except BridgeError:
                    if not direct:
                        raise
                    current_id, refreshed = self._current_plugin_id(session, project, plugin_id)
                    if current_id == plugin_id:
                        raise
                    plugin_id = current_id
                    out = dict(read_plugin_sidechain(session, project, plugin_id))
            except BridgeError as exc:
                # Blind r33: same rule as plugin_parameters_read - substitute only the same plug-in instance.
                same, current = self._same_instance_plugin_id(session, project, plugin_id)
                if same is None:
                    raise self._stale_plugin_id_error(exc, plugin_id, current) from exc
                refreshed = {**(refreshed or {}), "plugin_id_resolved": {
                    "requested": plugin_id, "used": same, "reason": _SAME_INSTANCE_REASON}}
                out = dict(read_plugin_sidechain(session, project, same))
            return {**out, **(refreshed or {})}

    def sidechain_connect(
        self,
        plugin_id: str,
        source_channel: str,
        send_number: int,
        *,
        input_number: int = 1,
        level_db: float | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Connect a source channel's send (1..8) to a plugin's sidechain input and enable both ends."""
        clamp = None
        if level_db is not None:  # constraint audit 2 (item 6): same send fader range as mixer_send_edit
            level_db, clamp = clamp_level(level_db, "send_level_db")
        with self.mailbox.session() as session:
            project = active_project(session)
            with _batch_scope.fresh_reads():
                mix = self._slot_channel_state(session, project)
            src_ch_id = self._resolve_channel_id(session, project, source_channel, mixer=mix)
            parsed = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
            direct = (parsed and plugin_id in _PLUGIN_REGISTRY and plugin_id not in _PLUGIN_ID_ALIAS
                      and _proven_remap(parsed["ch"]) is None and parsed["ch"].startswith(f"{project.id}."))
            plugin_id, refreshed = (plugin_id, None) if direct else self._current_plugin_id(session, project, plugin_id)
            route = read_routing(session, project, src_ch_id, "send", send_number, prepare_choices=False, checkpoint=checkpoint)
            if route["current"] is None:
                raise BridgeError("Could not read current destination of the source send.")
            out = dict(
                connect_sidechain(
                    session,
                    project,
                    plugin_id,
                    input_number,
                    route["route_id"],
                    route["current"]["id"],
                    level_db,
                    checkpoint,
                )
            )
            if clamp:
                out["clamped"] = clamp
            return {**out, **(refreshed or {})}

    def channel_strip_read(
        self,
        channel: str,
        *,
        slot_index: int | None = None,
        include_parameters: bool = False,
        include_options: bool = False,
        param_query: str = "",
        max_parameters: int = 32,
    ) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            with _batch_scope.fresh_reads():
                mix = self._slot_channel_state(session, project)
            ch_id = self._resolve_channel_id(session, project, channel, mixer=mix)
            out = dict(
                read_channel_strip(
                    session,
                    project,
                    ch_id,
                    slot_index=slot_index,
                    include_parameters=include_parameters,
                    include_options=include_options,
                    param_query=param_query,
                    max_parameters=max_parameters,
                )
            )
            # Deploy 19: a loaded module's plugin_id addresses its continuous parameters in automation_read/edit
            # (target='plugin_parameter'), on the same lane engine as Insert and Instrument plug-ins.
            for module in out.get("modules") or []:
                if isinstance(module, dict) and module.get("class_id") and type(module.get("slot_index")) is int:
                    module["plugin_id"] = strip_plugin_id(session, project, ch_id, module["slot_index"])
                    rows = module.get("parameters")
                    if (module["plugin_id"] and isinstance(rows, list) and rows
                            and (project.supports("inspect_plugin_parameter_values")
                                 or project.supports("inspect_mixer_parameter_plain_values"))):
                        # Blind g9 (C2): written in Hz/dB, read back only as 0..1. Each row now also shows the
                        # module's own text ('155 Hz', '-4.0 dB') next to normalized, one read per module.
                        from .core.param_display import add_display
                        try:
                            note = add_display(session, project, module["plugin_id"], rows)
                        except (BridgeError, ValueError):
                            note = {"display_note": "the module's display text could not be read"}
                        if note.get("display_note"):
                            module["display_note"] = note["display_note"]
            return out

    def channel_strip_edit(
        self,
        channel: str,
        slot_index: int,
        action: Literal["load_empty_module", "set_parameters", "clear_module"],
        *,
        module: int | str | None = None,
        parameters: list[AgentStripParamInput] | None = None,
        allow_foreground_ui: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Load a Channel Strip module into an EMPTY slot, edit parameters (chunks of 16), or clear a slot (f994+)."""
        with self.mailbox.session() as session:
            project = active_project(session)
            with _batch_scope.fresh_reads():
                mix = self._slot_channel_state(session, project)
            ch_id = self._resolve_channel_id(session, project, channel, mixer=mix)
            if action == "clear_module":
                out = clear_strip_slot(
                    session, project, ch_id, slot_index, allow_foreground_ui=allow_foreground_ui, checkpoint=checkpoint
                )
                if isinstance(out, dict) and out.get("status") in ("cleared", "already_empty"):
                    _forget_slot_plugins(ch_id, "strip", slot_index)
                return out
            if action == "load_empty_module":
                if module is None:
                    raise ValueError("action='load_empty_module' requires module (native item_id int or unique module label).")
                if isinstance(module, int):
                    item_id = module
                else:
                    opts = read_strip_module_options(session, project, ch_id, slot_index, prepare=True)
                    needle = module.strip().casefold()
                    exact = [o for o in opts if isinstance(o.get("label"), str) and o["label"].casefold() == needle]
                    partial = [o for o in opts if isinstance(o.get("label"), str) and needle in o["label"].casefold()]
                    matches = exact or partial
                    if len(matches) == 1:
                        item_id = matches[0]["item_id"]
                    elif len(matches) > 1:
                        names = ", ".join(f"{m['label']!r} (item_id={m['item_id']})" for m in matches[:8])
                        raise ValueError(f"Strip module {module!r} is ambiguous: {names}")
                    else:
                        avail = ", ".join(f"{o['label']!r}" for o in opts[:10] if o.get("label"))
                        raise ValueError(f"No Channel Strip module matched {module!r} in slot {slot_index}. Available: {avail}")
                out = dict(load_empty_strip_slot(session, project, ch_id, slot_index, item_id, checkpoint))
                if out.get("status") == "applied":
                    _forget_slot_plugins(ch_id, "strip", slot_index)
                return out
            if not parameters:
                raise ValueError("action='set_parameters' requires at least one parameter.")
            # Same rule as mixer_edit: a strip parameter whose lane has points while Read is on is pulled back to the
            # curve, so the whole request is refused before any write (one Read-switch read when Read is off).
            if self._read_switch_on(session, project, ch_id):
                pid = strip_plugin_id(session, project, ch_id, slot_index)
                conflicts = (self._plugin_automation_conflicts(session, project, pid, [p.parameter_id for p in parameters])
                             if pid else [])
                if conflicts:
                    return _automation_priority_answer(conflicts)
            changes = [StripParamChange(parameter_id=p.parameter_id, value=p.value, mode=p.mode) for p in parameters]
            # d54.1 (g10): a built-in EQ write goes through the in-project native EQ write, which re-activates the
            # module so the value is audible (build 51+). The old project activation cycle (switch projects, or
            # create a temporary project when none other was open) is gone: no EQ write opens or creates a project.
            try:
                state = read_channel_strip(session, project, ch_id, slot_index=slot_index)
                class_id = next((m.get("class_id") for m in state["modules"] if m.get("slot_index") == slot_index), None)
            except (BridgeError, KeyError, ValueError):
                class_id = None
            is_eq = str(class_id or "").upper() == _STRIP_EQ_CLASS_ID
            native_eq = is_eq and eq_alias_route(project)
            out = dict(edit_strip_parameters(session, project, ch_id, slot_index, changes, checkpoint, eq_alias=native_eq))
            observed_ids = set(out.get("changed_parameter_ids") or []) | set(out.get("skipped_no_op_parameter_ids") or [])
            if observed_ids and project.supports("inspect_plugin_parameter_values"):
                from .core.param_display import parameter_values, decorate
                try:
                    ident = strip_plugin_id(session, project, ch_id, slot_index)
                    observed = parameter_values(session, project, ident, sorted(observed_ids),
                                                steps=False) if ident else None
                    if observed and observed.get("ok") is True:
                        by_id = {p["id"]: p for p in observed.get("parameters", []) if p.get("known")}
                        out["parameters"] = []
                        for c in changes:
                            if c.parameter_id in by_id:
                                row = {"parameter_id": c.parameter_id, "requested_mode": c.mode, "requested": c.value}
                                decorate(row, by_id[c.parameter_id])
                                out["parameters"].append(row)
                except (BridgeError, ValueError):
                    out["display_note"] = "Current strip values unavailable. See the original per-step receipts."
        if out.get("status") not in ("applied", "partial") or not is_eq:
            return out
        react = out.get("eq_reactivation")
        # d55 g12 / R106: explicit audible flag + fact up front - written and read back is not the same as active in DSP
        audible = native_eq and bool(react) and react.get("reactivated_module") is True
        reason = str((react or {}).get("reactivation_error") or "the module was not re-activated")
        tainted_err = "session_tainted" in reason
        if audible:
            fact = "EQ value written and read back; the EQ module was re-activated, so it is audible in the audio path."
        elif tainted_err:
            fact = f"EQ value written, but resync hit a host exception and tainted the session ({reason}); restart Cubase before more writes."
        else:
            fact = ("EQ value written and read back, but the EQ module was NOT re-activated and may need re-activation "
                    "to be audible: switch the EQ module off and on in the Channel Strip before export.")
        out = {"fact": fact, "audible": audible, **out}
        if not native_eq:
            out["warning"] = _STRIP_EQ_UNSYNCED_WARNING
        elif not audible:
            if tainted_err:
                out["warning"] = (f"EQ resync hit a guarded host fault ({reason}); the bridge is tainted and refuses "
                                  "further writes until Cubase restarts.")
            else:
                out["warning"] = (f"The EQ value is set (it reads back) but may not be audible yet: Cubase did not re-activate "
                                  f"the EQ module after the write ({reason}). "
                                  + ("Switch the EQ module on, then repeat the edit." if reason == "module_was_off_left_unchanged"
                                     else "Switch the EQ module off and on in the Channel Strip (by hand), then export."))
        return out

    def _refresh_plugin_id_outside(self, plugin_id: str | None) -> tuple[str | None, dict | None]:
        """_current_plugin_id in its own session (for tools whose body opens their own sessions)."""
        if not plugin_id or not (_CHANNEL_ID_REMAP or _PLUGIN_ID_ALIAS):
            return plugin_id, None
        try:
            with self.mailbox.session() as session:
                return self._current_plugin_id(session, active_project(session), plugin_id)
        except BridgeError:
            return plugin_id, None

    def _mixer_ids_by_name(self) -> dict[str, str]:
        try:
            with self.mailbox.session() as session:
                project = active_project(session)
                rows = read_mixer_state(session, project)["channels"]
        except Exception:  # noqa: BLE001 - only a best-effort ID map; the cycle itself must not depend on it
            return {}
        names = Counter(r.get("name") for r in rows)
        return {r["name"]: r["id"] for r in rows if r.get("name") and names[r["name"]] == 1}

    def _project_activation_cycle(self, project_id: str) -> dict:
        """Deactivate and re-activate the project, recording how Cubase re-issued the mixer channel IDs
        (blind r28: plugin_ids taken before the cycle went stale -> exact_Mixer_Instrument_channel_unavailable)."""
        # Cross-project review 2026-12-17: NO old->new table is built here any more. Pairing the channel names
        # before and after the cycle mapped an old ID onto a track that was deleted and re-created under the name
        # (or onto a new track that took the name of a renamed one) while the other project was active. An old
        # channel ID or plugin_id is instead proven when it is next used: _gone_channel_successor asks Cubase which
        # channel the ID's own project track has now (one read for that ID, then kept in _CHANNEL_ID_REMAP).
        # The two full mixer reads this method made for the name pairing are gone with it.
        out = self._project_activation_cycle_inner(project_id)
        if out.get("status") == "applied":
            out["channel_ids_reissued"] = {
                "note": "Cubase re-issues mixer channel IDs on re-activation. An older channel ID or plugin_id is "
                        "followed to the same project track's channel when it is used; one whose track cannot be "
                        "confirmed is refused with how to choose explicitly (name, current ID or track ID)."}
        return out

    def _plugin_id_by_name(self, session, project, text: str) -> str | None:
        """g7 feedback ("accept names everywhere an id is accepted"): 'Channel/Plugin', 'Channel/<slot>',
        'Channel/instrument', or a plug-in name loaded exactly once in the project -> its current plugin_id."""
        raw = (text or "").strip()
        if not raw:
            return None
        channel, _, what = raw.rpartition("/") if "/" in raw else ("", "", raw)
        want = what.strip()
        key = want.casefold()
        if not want:
            return None
        ch_id: str | None = None

        def instruments() -> list[dict]:
            # The instrument slot(s) are read only when the insert rows did not settle the name exactly.
            try:
                got = read_instrument_slots(session, project, ch_id, initial_mixer=mix,
                                            mixer_reader=self._slot_channel_state)["slots"]
            except (BridgeError, KeyError, IndexError, TypeError, ValueError):
                return []                      # not an Instrument channel / unreadable: it offers no candidate
            return [{**r, "kind": "instrument"} for r in got if isinstance(r, dict) and r.get("plugin_id")]

        try:
            with _batch_scope.fresh_reads():
                mix = self._slot_channel_state(session, project)
                if channel:
                    ch_id = self._resolve_channel_id(session, project, channel.strip(), mixer=mix)
                    if key in ("instrument", "inst"):
                        hit = instruments()
                        return hit[0]["plugin_id"] if len(hit) == 1 else None
                    rows = read_insert_slots(
                        session, project, ch_id, initial_mixer=mix, mixer_reader=self._slot_channel_state
                    )["channels"][0]["slots"]
                else:
                    rows = [s for c in read_insert_slots(
                        session, project, initial_mixer=mix, mixer_reader=self._slot_channel_state
                    )["channels"] for s in c["slots"]]
                rows = [{**r, "kind": "insert"} for r in rows if isinstance(r, dict) and r.get("plugin_id")]
                if channel and want.isdigit():
                    hit = [r for r in rows if r.get("slot_index") == int(want)]
                    return hit[0]["plugin_id"] if len(hit) == 1 else None

                def named(pool: list[dict], exact: bool) -> list[dict]:
                    return [r for r in pool if (str(r.get("name") or "").casefold() == key if exact
                                                else key in str(r.get("name") or "").casefold())]

                # Review 2026-12-17: an exact name wins over a partial one ACROSS inserts and the instrument
                # ('Keys/Retrologue' is the instrument, not an insert 'Retrologue FX'); several candidates at the
                # same level are listed, never picked from.
                hit = named(rows, True)
                if len(hit) != 1:
                    rows = rows + instruments()
                    hit = named(rows, True) or named(rows, False)
        except BridgeError:
            if channel and _MIXER_CHANNEL_ID.fullmatch(channel.strip()):
                raise  # '<old channel ID>/<slot>': the refusal says the channel is gone and how to reach the new one
            return None
        except Exception:  # noqa: BLE001 - a name that cannot be resolved stays as given (the caller reports it)
            return None
        if len(hit) > 1:
            shown = "; ".join(
                f"{r.get('name')!r} ({'instrument' if r['kind'] == 'instrument' else 'insert slot ' + str(r.get('slot_index'))}"
                + (f" on {r.get('channel_name')!r}" if not channel and r.get("channel_name") else "")
                + f", plugin_id={r['plugin_id']})" for r in hit[:8])
            raise ValueError(f"{raw!r} names {len(hit)} plug-ins, so none was chosen (nothing was sent to Cubase): "
                             f"{shown}{' ...' if len(hit) > 8 else ''}. Pass one of these plugin_ids, "
                             "'Channel/<slot>' or 'Channel/instrument'.")
        return hit[0]["plugin_id"] if len(hit) == 1 else None

    def _current_plugin_id(self, session, project, plugin_id: str) -> tuple[str, dict | None]:
        """Translate a plugin_id whose channel part was re-issued by an activation cycle / project switch, or whose
        insert slot moved, to the same plugin instance (strictly within the same project root). Returns (plugin_id, note)."""
        proj_id = getattr(project, "id", None)
        if plugin_id in _PLUGIN_ID_ALIAS:
            new_id = _PLUGIN_ID_ALIAS[plugin_id]
            if new_id == plugin_id:
                _PLUGIN_ID_ALIAS.pop(plugin_id, None)
            # Project-scope guard (Build 59): only follow alias when target belongs to the currently active project.
            elif not isinstance(proj_id, str) or not proj_id or new_id.startswith(f"{proj_id}."):
                return new_id, {"plugin_id_refreshed": {"from": plugin_id, "to": new_id,
                                                        "reason": "same plug-in instance; Cubase re-issued its channel ID or it moved slot"}}
        m = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
        if not m:
            named = self._plugin_id_by_name(session, project, plugin_id)
            if named is not None:
                return named, {"plugin_id_resolved": {"requested": plugin_id, "used": named,
                                                      "reason": "named plug-in, resolved from Cubase now"}}
            return plugin_id, None
        # Project-scope guard: NEVER silently translate a plugin_id from another open project onto this project!
        if isinstance(proj_id, str) and proj_id and not m["ch"].startswith(f"{proj_id}."):
            return plugin_id, None
        in_remap = _proven_remap(m["ch"]) is not None
        reg = _PLUGIN_REGISTRY.get(plugin_id)
        if not in_remap and reg is None:
            return plugin_id, None
        try:
            with _batch_scope.fresh_reads():
                mix = self._slot_channel_state(session, project)
                channels = mix["channels"]
        except (BridgeError, KeyError, TypeError):
            return plugin_id, None
        current = {c["id"] for c in channels}
        if m["ch"] in current:
            return plugin_id, None
        # The channel ID is gone. It is translated only with evidence that Cubase RE-ISSUED it (this server's own
        # activation cycle, or an observed project re-activation); a channel deleted and re-created under the same
        # name is a different channel, and the old plugin_id stays as given (Cubase then refuses it).
        new_ch = self._same_channel_now(project, m["ch"], channels, session)
        if not new_ch:
            return plugin_id, None
        # Only a natively proven channel translation counts as "in the table" (a same-name candidate does not).
        in_remap = _proven_remap(m["ch"]) == new_ch
        slot = int(m["slot"])
        old_class = (reg or {}).get("class_id")
        if m["kind"] == "strip":
            try:
                with _batch_scope.fresh_reads():
                    new_id = strip_plugin_id(session, project, new_ch, slot)
            except (BridgeError, KeyError, ValueError, TypeError):
                new_id = None
            h_strip = _PLUGIN_ID_RE.fullmatch(new_id or "")
            if not h_strip or _identity.instance_conflict(m["node"], m["ctrl"], h_strip["node"], h_strip["ctrl"]):
                return plugin_id, None
            if not in_remap:
                _alias_plugin_id(plugin_id, new_id)
                _remember_plugin(new_id, name=(reg or {}).get("name"), class_id=(reg or {}).get("class_id"),
                                 track_name=(reg or {}).get("track_name"))
            return new_id, {"plugin_id_refreshed": {"from": plugin_id, "to": new_id,
                                                    "reason": "Cubase re-issued this channel's ID (project re-activation)"}}
        rows: list[dict] = []
        try:
            with _batch_scope.fresh_reads():
                if m["kind"] == "insert":
                    rows = read_insert_slots(
                        session, project, new_ch, initial_mixer=mix, mixer_reader=self._slot_channel_state
                    )["channels"][0]["slots"]
                elif m["kind"] == "instrument":
                    rows = read_instrument_slots(
                        session, project, new_ch, initial_mixer=mix, mixer_reader=self._slot_channel_state
                    )["slots"]
        except (BridgeError, KeyError, IndexError, TypeError, ValueError):
            return plugin_id, None
        occupied = [r for r in rows if r.get("plugin_id") and r.get("state") in ("occupied", "loaded")]
        # Full (node, controller) pair and no class conflict ONLY: never rebind a targeted plugin_id to a replaced
        # same-name/same-class instance, to a slot that merely reuses the node address, or to a re-created track.
        node_hits = [r for r in occupied if (h := _PLUGIN_ID_RE.fullmatch(str(r["plugin_id"])))
                     and _identity.instance_conflict(m["node"], m["ctrl"], h["node"], h["ctrl"],
                                                     old_class=old_class, new_class=r.get("class_id")) is None]
        chosen = node_hits[0] if len(node_hits) == 1 else None
        if chosen is None:
            return plugin_id, None
        new_id = chosen["plugin_id"]
        if not in_remap:
            _alias_plugin_id(plugin_id, new_id)
        _remember_plugin(new_id, name=chosen.get("name") or _PLUGIN_NAMES.get(plugin_id),
                         class_id=chosen.get("class_id") or (reg or {}).get("class_id"),
                         track_name=(reg or {}).get("track_name"))
        return new_id, {"plugin_id_refreshed": {"from": plugin_id, "to": new_id,
                                                "reason": "Cubase re-issued this channel's ID (project re-activation)"}}

    def _project_activation_cycle_inner(self, project_id: str) -> dict:
        """Deactivate and re-activate the project by switching to another OPEN project and back. Never creates or
        opens a project (d54.1); skipped when no other project is open. No save. Callers make sure the transport is stopped."""
        root = project_id.rsplit(".", 1)[1]
        steps: list[dict] = []
        try:
            status = self.status()
            others = [p["root"] for p in status.get("open_projects") or [] if p.get("root") != root]
            if not others:
                # d54.1 (g10): never create a (temporary) project to re-activate this one; without another open
                # project the cycle does not run and the caller reports what to do.
                return {"status": "skipped", "method": "project_activation_cycle",
                        "reason": "no other open project to switch to (no project is created for this)"}
            steps.append({"switch_to": others[0], "status": self.project_switch(target_root=others[0]).get("status")})
            back = self.project_switch(target_root=root)
            steps.append({"switch_back": root, "status": back.get("status")})
            after = self.status()
            active = any(p.get("active") and p.get("root") == root for p in after.get("open_projects") or [])
            ok = active and after.get("pending_receipts") == 0
            return {"status": "applied" if ok else "incomplete", "method": "project_activation_cycle", "steps": steps,
                    "original_active": active, "pending_receipts": after.get("pending_receipts")}
        except (BridgeError, ValueError, OSError) as exc:
            return {"status": "incomplete", "method": "project_activation_cycle", "steps": steps, "error": str(exc)}

    def _midi_routing_targets(self, session, project, track, operation, *, write=False):
        """Resolve the full request once. Each action still has its own native routing snapshot and receipt."""
        batch = isinstance(track, list)
        names = track if batch else [track]
        if not names or any(not isinstance(name, str) or not name.strip() for name in names):
            raise ValueError("Choose a MIDI track name or ID, or a list of them.")
        rows = checked(session, track_rows_wire(project, "tracks"))
        ids = list(dict.fromkeys(self._resolve_track_id(
            project, rows, name, allowed_families=("native_midi_track_event",)) for name in names))
        if not batch:
            return operation(ids[0].removeprefix(f"{project.id}."))
        results = []
        status = "no_change" if write else "complete"
        for tid in ids:
            try:
                item = operation(tid.removeprefix(f"{project.id}."))
            except (BridgeError, ValueError, ModalDialogUp) as exc:
                item = {"track_id": tid, "status": "incomplete", "error": str(exc)}
                if getattr(exc, "request_id", None) is not None:
                    item["request_id"] = str(exc.request_id)
                if getattr(exc, "outcome", None) == "unknown":
                    item["result_unknown"] = True
                if getattr(exc, "pending_batch", None) is not None:
                    item["pending_batch"] = exc.pending_batch
                if isinstance(exc, ModalDialogUp):
                    item.update(busy=True, reason="modal_dialog_open", dialogs=exc.names)
            results.append(item)
            if item.get("status") == "incomplete" or (write and item.get("status") not in ("applied", "no_change")):
                status = "incomplete"
                break
            if write and item["status"] == "applied":
                status = "applied"
            if not write and item.get("track_io_issue"):
                status = "incomplete"
        summary = {"status": status, "project_id": project.id, "track_count": len(ids),
                   "results": results, "not_attempted": ids[len(results):]}
        # The outer tools use these flags to yield to a dialog or an unresolved write,
        # including when earlier tracks in this batch already have verified receipts.
        if status == "incomplete":
            summary.update({key: results[-1][key] for key in
                            ("result_unknown", "pending_batch", "busy", "reason", "dialogs", "request_id")
                            if key in results[-1]})
        return summary

    def midi_routing_read(
        self,
        track: str | list[str],
        *,
        mode: Literal["vst_instrument", "mme"] = "vst_instrument",
    ) -> dict:
        """Read each requested MIDI track's own routing and choices in one session."""
        with self.mailbox.session() as session:
            project = active_project(session)
            labels = {}

            def read(track_ref):
                snapshot = dict(self._midi_output_catalog(session, project, track_ref, mode, labels))
                if project.supports("inspect_midi_track_io"):
                    try:
                        snapshot.update(read_midi_track_io(session, project, track_ref))
                    except BridgeError as exc:
                        snapshot["track_io_issue"] = str(exc)
                return snapshot

            return self._midi_routing_targets(session, project, track, read)

    @staticmethod
    def _midi_output_catalog(session, project, track_ref, mode, labels=None):
        snapshot = read_midi_output_routing(session, project, track_ref, mode=mode)
        effects = [row for row in snapshot["available_destinations"]
                   if row.get("destination_kind") == "insert_effect_midi_input"]
        if not effects:
            if labels is not None:
                labels.clear()
            return snapshot
        # Only share labels inside this read, and only for an identical live insert catalog.
        # Never cache ports, assignments, I/O, or the single-track native compare-and-set token.
        key = tuple((r.get("plugin_instance_ref"), r.get("channel_device_ref"), r.get("insert_slot_index"),
                     r.get("port_ref"), r.get("native_input_bus_index")) for r in effects)
        if labels and labels["key"] == key:
            by_instance = labels["by_instance"]
        else:
            if labels is not None:
                labels.clear()
            try:
                slots = midi_insert_labels(session, project, effects)
                if slots is None:
                    slots = read_insert_slots(session, project, None)
            except BridgeError as exc:
                if exc.outcome == "unknown":
                    raise
                return snapshot
            by_instance = {}
            for channel in slots.get("channels", []):
                for slot in channel.get("slots", []):
                    plugin_id = slot.get("plugin_id")
                    if not plugin_id or not slot.get("name"):
                        continue
                    fields = plugin_id.rsplit(".", 2)
                    if len(fields) == 3:
                        by_instance[fields[1]] = (channel, slot)
            if labels is not None and all(instance in by_instance and by_instance[instance][1].get("slot_index") == idx
                                          for instance, _, idx, _, _ in key):
                labels.update(key=key, by_instance=by_instance)
        counts = Counter(row.get("plugin_instance_ref") for row in effects)
        for row in effects:
            instance = row.get("plugin_instance_ref")
            match = by_instance.get(instance)
            if match is None:
                continue
            channel, slot = match
            name, track_name = slot["name"], channel.get("channel_name")
            index = row["insert_slot_index"]
            if slot.get("slot_index") != index:
                continue
            port = row.get("port", {}).get("native_stored_name", {}).get("label")
            label = "MIDI Input" if counts[instance] == 1 else (port or f"MIDI Input {row['native_input_bus_index'] + 1}")
            row.update(plugin_id=slot["plugin_id"], plugin_name=name, track_name=track_name,
                       channel_id=channel.get("channel_id"), display_name=f"{track_name}: Ins. {index + 1}. {name} - {label}")
        return snapshot

    def midi_routing_set(
        self,
        track: str | list[str],
        destinations: list[str] | None = None,
        *,
        mode: Literal["vst_instrument", "mme"] = "vst_instrument",
        input_port: str | None = None,
        output_channel: int | Literal["any", "Any"] | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Change explicitly requested MIDI input, output destinations and track output channel."""
        set_io = input_port is not None or output_channel is not None
        if destinations is None and not set_io:
            raise ValueError("Provide destinations, input_port or output_channel.")
        with self.mailbox.session() as session:
            project = active_project(session)
            if set_io and not project.supports("set_midi_track_io"):
                raise BridgeError("This Cubase bridge supports MIDI output destinations only. MIDI input and track channel require the MIDI track I/O build.")

            def route(track_ref, input_port=input_port):
                if input_port is not None:
                    input_port = input_port.strip()
                    if input_port.casefold() in ("none", "not connected", "未连接"):
                        input_port = "none"
                    elif not HEX_HANDLE.fullmatch(input_port):
                        inputs = read_midi_track_io(session, project, track_ref)["available_input_ports"]
                        possible = _match_midi_destination(inputs, input_port)
                        if len(possible) != 1:
                            raise ValueError(f"Select a unique input port from midi_routing_read. Available: {_midi_destination_names(inputs)}.")
                        input_port = possible[0][0]
                resolved_refs: list[str] = []
                snap = None
                for d in destinations or ():
                    clean = d.strip()
                    if HEX_HANDLE.fullmatch(clean):
                        resolved_refs.append(clean)
                        continue
                    if snap is None:
                        snap = self._midi_output_catalog(session, project, track_ref, mode)
                    avail = snap["available_destinations"]
                    chosen = _match_midi_destination(avail, clean)
                    if len(chosen) == 1:
                        resolved_refs.append(chosen[0][0])
                    elif len(chosen) > 1:
                        opts = ", ".join(f"{m[1]!r} ({m[0]})" for m in chosen[:6])
                        raise ValueError(f"MIDI destination {d!r} is ambiguous: {opts}")
                    else:
                        names = ", ".join(repr(n) for n in _midi_destination_names(avail)[:12]) or "(none)"
                        raise ValueError(f"No {mode} destination matched {d!r}. Nothing was written. Available: {names}.")
                output = None
                if destinations is not None:
                    # For explicit refs (including clear), the adapter takes the same fresh CAS
                    # snapshot without an unrelated project-wide scan for optional display names.
                    output = dict(set_midi_output_routing(
                        session, project, track_ref, resolved_refs, mode=mode, checkpoint=checkpoint, snapshot=snap))
                    if not set_io or output["status"] not in ("applied", "no_change"):
                        return output
                try:
                    io = set_midi_track_io(session, project, track_ref, input_port=input_port,
                                           output_channel=output_channel, checkpoint=checkpoint)
                except (BridgeError, ModalDialogUp) as exc:
                    if output is None:
                        raise
                    io = {"track_id": output["track_id"], "status": "incomplete", "error": str(exc),
                          "request_id": str(exc.request_id) if exc.request_id is not None else None}
                    if exc.outcome == "unknown":
                        io["result_unknown"] = True
                    if exc.pending_batch is not None:
                        io["pending_batch"] = exc.pending_batch
                    if isinstance(exc, ModalDialogUp):
                        io.update(busy=True, reason="modal_dialog_open", dialogs=exc.names)
                if output is not None:
                    io["output"] = output
                    if output["status"] == "applied" and io["status"] == "no_change":
                        io["status"] = "applied"
                return io

            return self._midi_routing_targets(session, project, track, route, write=True)

    # ---- "use this sound": one index over samples / presets / patches, one load action (deploy 27) ----------------
    @property
    def sounds(self) -> SoundLibrary:
        if self._sound_library is None:
            roots = list(self._sound_roots) or list(default_sound_roots())
            roots += [Path(r) for r in getattr(self.media, "_roots", ())] + [snapshot_dir()]
            classes: dict[str, str] | None = {}
            try:  # Cubase's VST3 scan cache, paged (the catalog serves at most 200 rows per call)
                offset: int | None = 0
                while offset is not None and offset < 5000:
                    page = search_instrument_catalog("", offset, 200)
                    classes.update({r["class_id"].upper(): r["name"] for r in page.get("instruments") or [] if r.get("class_id")})
                    offset = page.get("next_offset")
            except (OSError, ValueError):
                classes = None  # unknown: presets of unproven plug-ins stay not auto-loadable either way
            self._sound_library = SoundLibrary(sound_index_path(), list(dict.fromkeys(roots)), instrument_classes=classes or None,
                                               sample_check=_wav_import_why_not)
        return self._sound_library

    def media_search(
        self,
        query: str = "",
        *,
        kind: str | None = None,
        min_bpm: float | None = None,
        max_bpm: float | None = None,
        limit: int = 20,
        cursor: str | None = None,
        sound_types: list[str] | None = None,
        plugin: str | None = None,
        key: str | None = None,
        refresh: bool = False,
        offset: int | None = None,
        folder: str | None = None,
    ) -> dict:
        """One search over samples, presets, patches and kits (cached index).

        Paging (deploy 28, blind r36c: 'offset' was refused, cursor '0'/'next' errored): offset is accepted; a cursor
        this search returned continues it; any other cursor (stale, another query, made up) restarts at the first page
        and says so instead of failing. A legacy WAV-only 'page-...' cursor still pages the old search."""
        if isinstance(cursor, str) and cursor.startswith("page-") and cursor in getattr(self.media, "_cursors", {}):
            return dict(self.media.search(query, kind=kind, min_bpm=min_bpm, max_bpm=max_bpm, limit=limit, cursor=cursor))
        built = None
        scope = None
        if folder is not None and str(folder).strip():
            # Deploy 29 (blind g1/g2/d1): search only one folder; it is scanned now, so files that were never
            # indexed (a test folder, the project's Audio folder) are found too. 'project' = the open project's folder.
            raw = str(folder).strip()
            scope = self._project_folder() if raw.casefold() == "project" else Path(raw).expanduser()
            if scope is None or not scope.is_absolute() or not scope.is_dir():
                raise ValueError(f"folder must be an existing absolute folder path, or 'project' for the open "
                                 f"project's folder (got {raw!r}).")
            scope = scope.resolve()
        if refresh and scope is None:
            built = self.sounds.refresh()   # the whole library; with a folder, only that folder is re-read (below)
        form = {"loop": "loop", "one_shot": "oneshot"}.get(kind or "")
        limit = max(1, min(int(limit), 20))
        key_text = json.dumps([query, kind, min_bpm, max_bpm, sound_types, plugin, key, str(scope or "")], default=str)
        search_key = hashlib.sha1(key_text.encode("utf-8")).hexdigest()[:8]
        start, cursor_note = _search_start(offset, cursor, search_key)
        scanned = self.sounds.index_folder(scope, replace=bool(refresh)) if scope is not None else None
        out = self.sounds.search(query, sound_types=sound_types, plugin=plugin, key=key, min_bpm=min_bpm,
                                 max_bpm=max_bpm, form=form, limit=limit, offset=start, folder=scope)
        if scanned is not None:
            out["folder_scope"] = scanned
        if built:
            out["index_built"] = built
        if cursor_note:
            out["cursor_note"] = cursor_note
        for r in out["results"]:
            if r.get("auto_loadable"):
                r["use"] = "audio_import" if r.get("sound_type") == "sample" else "instrument_preset_load"
        if out["results"]:
            out["ids"] = ("sound_id works as audio_import(media_id=...) and media_preview(media_id=...) for samples, "
                          "and as instrument_preset_load(sound_id=...) for every loadable sound")
        if out.get("next_offset") is not None:
            out["next_cursor"] = f"snd:{out['next_offset']}:{search_key}"
        # DeepSeek d3: remember what this search showed, so a plain file name from it works as media_id.
        recent = getattr(self, "_recent_media", [])
        for r in out["results"]:
            if isinstance(r, dict) and r.get("sound_id"):
                recent = [x for x in recent if x.get("sound_id") != r["sound_id"]] + [r]
        self._recent_media = recent[-400:]
        return out

    def _media_by_name(self, text: str) -> str | None:
        """sound_id of the one recent media_search result whose file name (with or without extension) or name is
        `text`; None when none or several match."""
        want = Path(text.replace("\\", "/")).name.casefold().strip()
        if not want:
            return None
        squash = lambda v: re.sub(r"[^0-9a-z]+", "", v.casefold())  # noqa: E731 - 'Loop-112_bpm' == 'loop 112 BPM'
        hits = []
        for r in getattr(self, "_recent_media", []):
            path = Path(str(r.get("path") or ""))
            names = {path.name.casefold(), path.stem.casefold(), str(r.get("name") or "").casefold().strip()}
            if (want in names or Path(want).stem in names
                    or squash(Path(want).stem) in {squash(n) for n in names if n} - {""}):
                hits.append(r["sound_id"])
        hits = list(dict.fromkeys(hits))
        return hits[0] if len(hits) == 1 else None

    def _media_path(self, media_id: str) -> Path:
        """Path of a WAV named by any media_search id: 'snd-...' (sound index) or legacy 'wav-...'."""
        mid = (media_id or "").strip()
        if not mid.startswith(("snd-", "wav-")):
            # Regress d3e: an absolute .wav path given as media_id is that file (what source_path takes), not a
            # name to look up among recent search results (which may list the same name twice).
            as_path = Path(mid.strip('"'))
            if as_path.is_absolute() and as_path.suffix.casefold() == ".wav" and as_path.is_file():
                return as_path
        if (not mid.startswith(("snd-", "wav-")) or (mid.startswith("snd-") and self.sounds.get(mid) is None)):
            named = self._media_by_name(mid)
            if named is not None:
                mid = named
            elif not mid.startswith(("snd-", "wav-")):
                # Blind d5 (52.1): media_id='2026.12.03:audio-delivery-loop-112-bpm' is neither an id, a path nor the
                # name of a recent result: say what IS accepted and list the real ids (was: a 'wav-' hex hint).
                recent = [f"{r['sound_id']} ({r.get('name')})" for r in getattr(self, "_recent_media", [])[:8]
                          if r.get("sound_id")]
                raise ValueError(
                    f"Unknown media_id {mid!r}: pass a sound_id from media_search (e.g. 'snd-...'), the file name of "
                    "one recent result, or the WAV's absolute path (media_id or source_path). "
                    + (f"Recent results: {'; '.join(recent)}." if recent else "Run media_search first."))
        if mid.startswith("snd-"):
            sound = self.sounds.get(mid)
            if sound is None:
                raise ValueError(f"Unknown media id {mid!r}: copy a sound_id from media_search results (a file name "
                                 "that exactly one recent result has works too).")
            if sound.get("sound_type") != "sample" or sound.get("format") != "wav":
                raise ValueError(
                    f"{mid!r} is a {sound.get('sound_type')} ({sound.get('format')}), not a WAV sample: "
                    f"load it with instrument_preset_load(sound_id={mid!r}), then audition audibly via "
                    f"Cubase transport playback or render a short clip with audio_export_render (which returns timbre metrics)."
                )
            path = Path(sound["path"])
            if not path.is_file():
                raise ValueError("That file is no longer on disk; search again (media_search refresh=true).")
            return path
        return self.media.resolve(mid)

    def media_preview(self, action: Literal["start", "stop"], media_id: str | None = None) -> dict:
        if action == "stop":
            return dict(self.media.stop())
        if not media_id:
            raise ValueError("action='start' requires media_id from media_search.")
        mid = media_id.strip()
        if mid.startswith("snd-"):
            wav_path = self._media_path(mid)
            out = dict(self.media.preview_file(wav_path, mid))
        else:
            wav_path = self.media.resolve(mid)
            out = dict(self.media.preview(mid))
        from .core.wav_timbre import analyze_wav_timbre
        timbre = analyze_wav_timbre(wav_path)
        if timbre is not None:
            out["timbre"] = timbre
        out["audition_note"] = (
            "Played via Windows MME audio (winsound). If Cubase holds an exclusive ASIO driver, Windows MME may be "
            "unheard on studio monitors; use `timbre` above to evaluate sound character, or play through Cubase "
            "transport on the visible Cubase window for ASIO monitoring."
        )
        return out

    def _close_cached_browsers(self, *, keep_key: tuple[str, ...] | None = None) -> int:
        """Close any parked off-screen plug-in browser editors held for consecutive preset switches."""
        cache = getattr(self, "_browser_contexts", None)
        if not cache:
            return 0
        from .adapters.plugin_browser import close_browser_context
        to_close = [(k, v) for k, v in list(cache.items()) if k != keep_key]
        if not to_close:
            return 0
        closed_n = 0
        try:
            with self.mailbox.session() as session:
                project = active_project(session)
                for k, ctx in to_close:
                    cache.pop(k, None)
                    if ctx.project_id == project.id and close_browser_context(session, project, ctx):
                        closed_n += 1
        except (BridgeError, OSError, ValueError, AttributeError):
            for k, _ in to_close:
                cache.pop(k, None)
        return closed_n

    def synth_patch(self, jobs: dict | list[dict], *, checkpoint=None) -> dict:
        from .synth_patch import run
        return run(self, jobs, checkpoint)

    @_pressure.observed
    def instrument_preset_load(
        self,
        track: str | None = None,
        preset_path: str | None = None,
        *,
        sound_id: str | None = None,
        action: Literal["load", "save_snapshot", "finish_load", "close_browser"] = "load",
        name: str | None = None,
        position: ProjectPositionSpec = "1:1",
        foreground: Literal["auto", "allow", "refuse"] = "auto",
        keep_browser_open: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Load a sound (sound_id from media_search, or preset_path: .vstpreset/.vital/.SerumPreset/.fxp/.nki) or save an
        instrument's sound as a snapshot. track + name: search the instrument's own preset browser. keep_browser_open=True
        reuses the parked off-screen browser across consecutive preset switches on the same track/plug-in."""
        if foreground not in ("auto", "allow", "refuse"):
            raise ValueError("foreground must be 'auto', 'allow' or 'refuse'.")
        if action == "close_browser":
            n = self._close_cached_browsers()
            return {"status": "applied", "closed_browsers": n}
        batch = _batch_scope.current()
        if action == "load" and keep_browser_open and (batch is None or batch.per_call):
            # Build 59 native `editorOwned()` is process-wide and never auto-resets if a project closes between turns.
            # Only hold the off-screen browser open inside a bounded `try...finally` batch scope (`cubase_batch`).
            keep_browser_open = False
        if action == "finish_load":
            if not track:
                raise ValueError("finish_load needs the track named in the needs_user result.")
            return self._finish_sound_drop(track, checkpoint=checkpoint)
        if action == "save_snapshot":
            if not track:
                raise ValueError("save_snapshot needs the Instrument track whose sound to save.")
            self._close_cached_browsers()
            return self._save_sound_snapshot(track, name, checkpoint=checkpoint)
        if sound_id is not None:
            return self._load_sound(sound_id, track, position, checkpoint=checkpoint, foreground=foreground,
                                    keep_browser_open=keep_browser_open)
        if not preset_path and track and name:
            from .kontakt_loader import is_kontakt_class, is_kontakt_path, load_kontakt_file_unified
            slot = None
            use_kontakt = is_kontakt_path(name)
            if not use_kontakt:
                try:
                    slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
                    use_kontakt = slot.get("state") == "loaded" and is_kontakt_class(slot.get("class_id"))
                except ModalDialogUp:
                    raise
                except Exception:
                    slot = None
                    use_kontakt = False
            if use_kontakt:
                return load_kontakt_file_unified(self, track=track, name=name, checkpoint=checkpoint)
            # No call or edit between classification and dispatch. Keep the same
            # target snapshot as the preset_path route; _drop_target and the
            # editor still validate project, track and current plug-in class.
            return self._load_by_browser(track, name, foreground=foreground, checkpoint=checkpoint,
                                         keep_browser_open=keep_browser_open, slot=slot or None)
        if not preset_path or not track:
            raise ValueError("Pass sound_id (from media_search), track + preset_path (.vstpreset/.vital/.SerumPreset/.nki/.nksn/.nkm), "
                             "or track + name (searched in the instrument's own preset browser / Kontakt index).")
        return self._instrument_preset_file_load(track, preset_path, foreground=foreground,
                                                 keep_browser_open=keep_browser_open, checkpoint=checkpoint)

    @_pressure.observed
    def _kontakt_apply_routes(self, project_id, tinfo, specs, *, checkpoint=None):
        from .kontakt_routes import apply_routes
        return apply_routes(self, project_id, tinfo, specs, checkpoint=checkpoint)

    def kontakt_rack(
        self,
        action: Literal[
            "inspect", "controls", "load_slot", "load_snapshot", "load_multi",
            "map_control", "unmap_control", "set_routing",
        ] = "inspect",
        *,
        track: str | list[str] | None = None,
        tracks: list[str] | None = None,
        slot: int | str = 1,
        mode: str | None = None,
        sound_id: str | None = None,
        preset_path: str | None = None,
        name: str | None = None,
        library: str | None = None,
        midi_channel: int | str | None = None,
        output: str | None = None,
        key_range: dict[str, int] | None = None,
        routes: list[dict] | None = None,
        control_name: str | None = None,
        host_automation_id: int | None = None,
        midi_cc: int | None = None,
        query: str | None = None,
        control_kind: Literal["all", "host", "midi_cc", "keyswitch"] = "all",
        param_limit: int = 64,
        param_offset: int = 0,
        include_unbound: bool = False,
        read_state: bool = False,
        read_panel: bool = False,
        replace_existing: bool = False,
        record_observed: bool = False,
        auto_load_parent: bool = False,
        configure_track_channel: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Inspect or control a Kontakt 8 Rack (performance inventory, slots, snapshots, multis, controls, routing)."""
        from .kontakt_rack import run_kontakt_rack
        return run_kontakt_rack(
            self,
            action,
            track=track,
            tracks=tracks,
            slot=slot,
            mode=mode,
            sound_id=sound_id,
            preset_path=preset_path,
            name=name,
            library=library,
            midi_channel=midi_channel,
            output=output,
            key_range=key_range,
            routes=routes,
            control_name=control_name,
            host_automation_id=host_automation_id,
            midi_cc=midi_cc,
            query=query,
            control_kind=control_kind,
            param_limit=param_limit,
            param_offset=param_offset,
            include_unbound=include_unbound,
            read_state=read_state,
            read_panel=read_panel,
            replace_existing=replace_existing,
            record_observed=record_observed,
            auto_load_parent=auto_load_parent,
            configure_track_channel=configure_track_channel,
            checkpoint=checkpoint,
        )

    def _instrument_preset_file_load(
        self,
        track: str,
        preset_path: str,
        *,
        expected_state: dict | None = None,
        foreground: str = "auto",
        keep_browser_open: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Load a preset file by format: .vstpreset (VST3 state), .vital (direct state), or native browser preset (.SerumPreset/.fxp/.nki)."""
        if preset_path.strip().casefold().startswith("vstsound://"):
            raise ValueError(
                "The MediaBay vstsound:// entry is a virtual preset. Save or export it as a local .vstpreset file in Cubase, then pass the file path."
            )
        src_path = Path(preset_path)
        ext = src_path.suffix.lower()
        # Unified Kontakt path (.nki/.nksn/.nkm): exact parity with sound_id and name (never blocked by plugin_browser).
        from .kontakt_loader import is_kontakt_ext, load_kontakt_file_unified
        if is_kontakt_ext(ext):
            return load_kontakt_file_unified(self, track=track, preset_path=preset_path, checkpoint=checkpoint)
        # Dispatch native plug-in presets (.SerumPreset / .fxp) through the proven plug-in browser route.
        if ext not in (".vstpreset", ".vital"):
            from .adapters.plugin_browser import in_library, profile_for_ext, query_for
            prof = profile_for_ext(ext)
            if prof is not None:
                if not src_path.is_file():
                    raise ValueError(
                        f"Preset file not found on disk: {src_path}. Search available local presets with "
                        f"media_search(plugin={prof.get('plugin')!r}, sound_types=['preset'])."
                    )
                plugin_name = str(prof.get("plugin") or ext)
                if not in_library(prof, str(src_path)):
                    markers = ", ".join(prof.get("library_markers") or []) or "the plug-in's preset folder"
                    return {
                        "status": "not_loadable",
                        "written": False,
                        "route": "plugin_browser",
                        "plugin": plugin_name,
                        "preset_path": str(src_path.resolve()),
                        "error": (
                            f"Cannot locate {src_path.name!r} inside {plugin_name}'s preset library: "
                            f"{plugin_name} {ext} files cannot be loaded via raw VST3 setState (signed native format), "
                            f"and {plugin_name}'s browser only searches files inside its configured library paths ({markers})."
                        ),
                        "next_steps": [
                            f"Copy or move the {ext} file into {plugin_name}'s preset library folder, then retry preset_path.",
                            f"Or pick an indexed library preset via media_search(plugin={plugin_name!r}, sound_types=['preset'], loadable_only=true).",
                            f"Or save a .vstpreset snapshot via instrument_preset_load(action='save_snapshot', track={track!r}).",
                        ],
                    }
                cid = next(iter(prof.get("class_ids") or []), "")
                slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
                current = str(slot.get("class_id") or "").upper()
                if slot.get("state") != "loaded":
                    loaded = self.plugin_load("instrument", track, cid, checkpoint=checkpoint)
                    if loaded.get("status") != "applied":
                        return {
                            "status": "failed",
                            "written": False,
                            "route": "plugin_browser",
                            "plugin": plugin_name,
                            "preset_path": str(src_path.resolve()),
                            "error": loaded.get("error") or f"Could not load {plugin_name} onto track {track!r}.",
                        }
                elif cid and current != cid.upper():
                    return {
                        "status": "not_loadable",
                        "written": False,
                        "route": "plugin_browser",
                        "plugin": plugin_name,
                        "preset_path": str(src_path.resolve()),
                        "error": (
                            f"Track {track!r} currently holds {slot.get('name')!r}, not {plugin_name!r}. "
                            f"Load {plugin_name} on that track first (plugin_load) or pass a {plugin_name} track."
                        ),
                    }
                out = self._load_by_browser(
                    track,
                    query_for(prof, src_path.stem),
                    foreground=foreground,
                    checkpoint=checkpoint,
                    profile=prof,
                    keep_browser_open=keep_browser_open,
                    slot=slot if slot.get("state") == "loaded" else None,
                )
                out["preset_path"] = str(src_path.resolve())
                out["preset_name"] = src_path.stem
                return out
        self._close_cached_browsers()
        is_vital = ext == ".vital"
        if not is_vital:
            blocked = STATE_APPLY_UNSUPPORTED.get(vstpreset_class(preset_path) or "")
            if blocked:
                raise ValueError(
                    f"Nothing was written: {blocked} cannot take a .vstpreset through the VST3 state interface (its controller "
                    "does not implement setComponentState; measured, it leaves the instrument half-changed). Load the sound "
                    f"inside {blocked} itself, or pick a sound with auto_loadable=true in media_search.")
        archive_root = system_folder("LOCALAPPDATA") / "Cubase MCP" / "preset-archives"
        tmp_wrap_dir: Path | None = None
        load_path = src_path
        if is_vital:
            if not src_path.is_file():
                raise ValueError(f"Preset path must be an existing .vital file: {src_path}")
            import shutil
            import uuid
            from .core.state_snapshot import vital_file_to_vstpreset
            tmp_wrap_dir = (archive_root / f"vital-wrap-{uuid.uuid4().hex[:12]}").resolve()
            load_path = tmp_wrap_dir / f"{src_path.stem}.vstpreset"
            vital_file_to_vstpreset(src_path, load_path)
        try:
            with self.mailbox.session() as session:
                project = active_project(session)
                with _batch_scope.fresh_reads():
                    rows = checked(session, track_rows_wire(project, "tracks"))
                tid = self._resolve_track_id(project, rows, track, allowed_families=("native_instrument_track_event",))
                track_ref = tid.removeprefix(f"{project.id}.")
                extra = {"expected_state": expected_state} if expected_state else {}
                res = dict(load_instrument_preset(session, project, track_ref, load_path, archive_root,
                                                  checkpoint=checkpoint, **extra))
                if res.get("status") == "applied":
                    ch_id = _TRACK_CHANNEL_JOIN.get((project.id, track_ref))
                    if ch_id:
                        _forget_slot_parameter_caches(ch_id, "instrument", 0)
                    else:
                        from .adapters.plugin_ops import forget_published
                        from .core.param_display import forget_unit_names
                        forget_published(prefix=f"{project.id}.")
                        forget_unit_names(prefix=f"{project.id}.")
        finally:
            if tmp_wrap_dir is not None:
                import shutil
                shutil.rmtree(tmp_wrap_dir, ignore_errors=True)
        if is_vital:
            res["route"] = "vital_direct_state"
            res["source_vital_path"] = str(src_path.resolve())
            res["preset_name"] = src_path.stem
        return res

    def _track_names(self) -> set[str]:
        with self.mailbox.session() as session:
            project = active_project(session)
            rows = checked(session, track_rows_wire(project, "tracks"))
        return {str(n.get("name")) for n in rows.get("tree") or [] if n.get("name")}

    def _new_track_for(self, kind: str, base: str, checkpoint) -> dict:
        names = self._track_names()
        stem = re.sub(r"\s+", " ", base).strip()[:40] or ("Sound" if kind == "audio" else "Instrument")
        name, n = stem, 2
        while name in names:
            name, n = f"{stem} {n}", n + 1
        from .core.track_create import TrackSpec
        made = self.tracks_create([TrackSpec(kind=kind, name=name)], checkpoint=checkpoint)
        row = (made.get("tracks") or [{}])[0]
        if made.get("status") != "applied" or not row.get("id"):
            raise BridgeError(f"Could not create the {kind} track for this sound: {made.get('error') or made}")
        return {"id": row["id"], "name": row.get("name") or name}

    def _drop_created_track(self, created: dict | None, out: dict) -> None:
        if not created:
            return
        try:
            gone = self.tracks_delete([created["id"]], content_policy="include_contents")
            out["created_track_removed"] = gone.get("status") == "applied"
        except (BridgeError, ValueError) as exc:
            out["created_track_removed"] = False
            out["cleanup_error"] = str(exc)

    def _load_by_browser(self, track: str, name: str, *, foreground: str = "auto", checkpoint=None,
                         profile: dict | None = None, keep_browser_open: bool = False,
                         slot: dict | None = None) -> dict:
        """Deploy 30: type name into the track instrument's own preset browser and load the first result."""
        from .adapters.plugin_browser import load_by_browser, profile_for, why_not_profiled
        # One snapshot per target resolution. A preceding instrument load
        # invalidates it and the caller passes None to obtain a new one.
        if slot is None:
            slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
        project, native, track_ref, cid = self._drop_target(track, slot=slot)
        if slot.get("state") != "loaded":
            return {"status": "not_loadable", "written": False, "route": "plugin_browser", "track": track,
                    "why_not": "The track has no instrument loaded; load one with plugin_load first."}
        profile = profile or profile_for(cid, slot.get("name"))
        if profile is None:
            return {"status": "not_loadable", "written": False, "route": "plugin_browser", "track": track,
                    "plugin": slot.get("name"), "why_not": why_not_profiled(slot.get("name"))}
        archive_root = system_folder("LOCALAPPDATA") / "Cubase MCP" / "preset-archives"
        cache = getattr(self, "_browser_contexts", None)
        if cache is None:
            cache = {}
            self._browser_contexts = cache
        slot_pid = str(slot.get("plugin_id") or "")
        key = (project.id, track_ref, cid.upper(), slot_pid)
        # Close any parked browser belonging to another track/plug-in instance before driving this one.
        self._close_cached_browsers(keep_key=key)
        reuse_ctx = cache.pop(key, None)
        with self.mailbox.session() as session:
            out = load_by_browser(session, project, native_track=native, track_ref=track_ref, cid=cid, query=name,
                                  profile=profile, archive_root=archive_root, foreground=foreground, cubase_pid=project.pid,
                                  checkpoint=checkpoint,
                                  capture_window=lambda handle: self.window_capture(window=handle, max_side=1200)[1],
                                  reuse_context=reuse_ctx, keep_open=keep_browser_open,
                                  plugin_id=slot_pid or None)
        if out.get("status") in ("loaded", "loaded_other") and slot.get("channel_id"):
            _forget_slot_parameter_caches(slot["channel_id"], "instrument", 0)
        kept = out.pop("_browser_context", None)
        if kept is not None:
            cache[key] = kept
        out["track"] = track
        return out

    def _load_sound_by_browser(self, sound: dict, public: dict, track: str | None, checkpoint, foreground: str,
                               *, keep_browser_open: bool = False) -> dict:
        """A media_search sound whose plug-in lists it in its own browser: load the plug-in, then search it by name."""
        from .adapters.plugin_browser import profile_for, query_for
        profile = profile_for(sound.get("_class_id"), sound.get("plugin"))
        out: dict = {"sound": public, "route": "plugin_browser", "status": "failed"}
        cid = next(iter(profile.get("class_ids") or []), "") if profile else ""
        created = previous = None
        if track is None:
            created = self._new_track_for("instrument", sound["name"], checkpoint)
            track = created["name"]
            out["created_track"] = created
        try:
            slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
            current = str(slot.get("class_id") or "").upper()
            if slot.get("state") != "loaded" or current != cid:
                if slot.get("state") == "loaded":
                    previous = {"class_id": current, "name": slot.get("name")}
                loaded = self.plugin_load("instrument", track, cid, checkpoint=checkpoint)
                out["plugin_load"] = {k: loaded.get(k) for k in ("status", "class_id", "replaced", "error") if k in loaded}
                if loaded.get("status") != "applied":
                    out["error"] = loaded.get("error") or f"Could not load {sound.get('plugin')} for this sound."
                    self._drop_created_track(created, out)
                    return out
                if previous:
                    out["replaced_instrument"] = previous | {"settings_kept": False}
            res = self._load_by_browser(track, query_for(profile, sound["name"]), foreground=foreground,
                                        checkpoint=checkpoint, profile=profile, keep_browser_open=keep_browser_open,
                                        slot=slot if slot.get("state") == "loaded" and current == cid else None)
        except (BridgeError, ValueError, OSError) as exc:
            res = {"status": "failed", "error": str(exc)}
            if isinstance(exc, BridgeError) and getattr(exc, "outcome", None) == "unknown":
                res["result_unknown"] = True
        out.update({k: v for k, v in res.items() if k not in ("route",)})
        out["track"] = track
        if res.get("status") in ("loaded", "loaded_other"):
            return out
        if res.get("result_unknown") is True:
            out["cleanup_skipped"] = "skipped destructive cleanup because the preset load result is unknown"
            return out
        if created:
            self._drop_created_track(created, out)
        elif previous:
            back = self.plugin_load("instrument", track, previous["class_id"], checkpoint=checkpoint)
            out["previous_instrument_reloaded"] = back.get("status") == "applied"
        return out

    def _load_sound_vital_direct(
        self, sound: dict, public: dict, track: str | None, checkpoint, foreground: str
    ) -> dict:
        """Load a native `.vital` file headlessly via VST3 component state (~3-4s, zero UI clicks; proven live).

        Falls back to Vital's off-screen browser route only if direct state apply fails and the file is inside
        Vital's browser library.
        """
        from .adapters.plugin_browser import profile_for, query_for
        from .core.state_snapshot import VITAL_CLASS_ID

        t0 = time.perf_counter()
        out: dict = {"sound": public, "route": "vital_direct_state", "status": "failed"}
        created = previous = None
        if track is None:
            created = self._new_track_for("instrument", sound["name"], checkpoint)
            track = created["name"]
            out["created_track"] = created
        try:
            slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
            current = str(slot.get("class_id") or "").upper()
            if slot.get("state") != "loaded" or current != VITAL_CLASS_ID:
                if slot.get("state") == "loaded":
                    previous = {"class_id": current, "name": slot.get("name")}
                loaded = self.plugin_load("instrument", track, VITAL_CLASS_ID, checkpoint=checkpoint)
                out["plugin_load"] = {k: loaded.get(k) for k in ("status", "class_id", "replaced", "error") if k in loaded}
                if loaded.get("status") != "applied":
                    out["error"] = loaded.get("error") or "Could not load Vital for this sound."
                    self._drop_created_track(created, out)
                    return out
                if previous:
                    out["replaced_instrument"] = previous | {"settings_kept": False}
            res = self._instrument_preset_file_load(track, sound["path"], checkpoint=checkpoint)
        except (BridgeError, ValueError, OSError) as exc:
            res = {"status": "failed", "error": str(exc)}
            if isinstance(exc, BridgeError) and getattr(exc, "outcome", None) == "unknown":
                res["result_unknown"] = True
        if res.get("status") == "applied":
            out.update(
                status="loaded",
                written=True,
                track=track,
                preset_name=sound["name"],
                elapsed_ms=round((time.perf_counter() - t0) * 1000.0, 1),
                host_dirty_accepted=res.get("host_dirty_accepted"),
                request_id=res.get("request_id"),
            )
            return out
        # Safe fallback to off-screen browser search if direct state apply was refused cleanly on an in-library preset.
        if res.get("result_unknown") is not True and sound.get("_route") == "plugin_browser":
            profile = profile_for(VITAL_CLASS_ID, "Vital")
            if profile is not None:
                try:
                    fb = self._load_by_browser(track, query_for(profile, sound["name"]), foreground=foreground,
                                               checkpoint=checkpoint, profile=profile)
                except (BridgeError, ValueError, OSError) as exc:
                    fb = {"status": "failed", "error": str(exc)}
                    if isinstance(exc, BridgeError) and getattr(exc, "outcome", None) == "unknown":
                        fb["result_unknown"] = True
                out["route"] = "plugin_browser"
                out["direct_fallback_reason"] = res.get("error") or "direct state apply did not succeed"
                out.update({k: v for k, v in fb.items() if k not in ("route",)})
                out["track"] = track
                if fb.get("status") in ("loaded", "loaded_other"):
                    return out
                res = fb
        out.update({k: v for k, v in res.items() if k not in ("route",)})
        out["track"] = track
        if res.get("result_unknown") is True:
            out["cleanup_skipped"] = "skipped destructive cleanup because the preset load result is unknown"
            return out
        if created:
            self._drop_created_track(created, out)
        elif previous:
            back = self.plugin_load("instrument", track, previous["class_id"], checkpoint=checkpoint)
            out["previous_instrument_reloaded"] = back.get("status") == "applied"
        return out

    def _load_sound(self, sound_id: str, track: str | None, position, *, checkpoint=None, foreground: str = "auto",
                    keep_browser_open: bool = False) -> dict:
        if isinstance(sound_id, str) and sound_id.strip().startswith("wav-"):
            # Deploy 28: every media_search id is accepted everywhere (a legacy WAV id names a file; index it).
            path = self.media.resolve(sound_id.strip())
            sound_id = sound_id_for(path)
            if self.sounds.get(sound_id) is None:
                self.sounds.add_file(path)
        sound = self.sounds.get(sound_id.strip()) if isinstance(sound_id, str) else None
        if sound is None:
            raise ValueError(f"Unknown sound_id {sound_id!r}: copy one from media_search results (search again after a refresh).")
        public = {k: sound[k] for k in ("sound_id", "name", "sound_type", "format", "plugin", "path")}
        route = sound["_route"]
        if not Path(sound["path"]).is_file():
            return {"status": "not_loadable", "sound": public, "written": False,
                    "why_not": "The file is no longer on disk; refresh the search (media_search refresh=true)."}
        if route is None:
            return {"status": "not_loadable", "sound": public, "written": False, "why_not": sound.get("why_not"),
                    "alternatives": self.sounds.alternatives(sound)}
        if route == "audio_import":
            return self._load_sound_sample(sound, public, track, position, checkpoint)
        if route in ("plugin_file_drop", "kontakt_rack_multi", "kontakt_rack_snapshot"):
            from .kontakt_loader import is_kontakt_path, load_kontakt_file_unified
            if is_kontakt_path(sound.get("path")):
                return load_kontakt_file_unified(self, track=track, sound_id=sound["sound_id"], checkpoint=checkpoint)
            return self._load_sound_by_drop(sound, public, track, checkpoint)
        if route == "plugin_browser":
            if sound.get("format") == "vital" and sound.get("plugin") == "Vital":
                return self._load_sound_vital_direct(sound, public, track, checkpoint, foreground)
            return self._load_sound_by_browser(sound, public, track, checkpoint, foreground,
                                               keep_browser_open=keep_browser_open)
        return self._load_sound_preset(sound, public, track, checkpoint)

    def _drop_target(self, track: str, *, slot: dict | None = None) -> tuple[Project, str, str, str]:
        """(project, native track id, track_ref, instrument class) of an Instrument track's Synth slot."""
        if slot is None:
            slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
        with self.mailbox.session() as session:
            project = active_project(session)
            with _batch_scope.fresh_reads():
                rows = checked(session, track_rows_wire(project, "tracks"))
            tid = self._resolve_track_id(project, rows, track, allowed_families=("native_instrument_track_event",))
        from .core.plugins import _channel_address
        native, _ = _channel_address(project, slot.get("channel_id"))
        return project, native, tid.removeprefix(f"{project.id}."), str(slot.get("class_id") or "").upper()

    def _load_sound_by_drop(self, sound: dict, public: dict, track: str | None, checkpoint) -> dict:
        """Drop a plug-in's own file and remember only our submitted gesture for explicit finish_load."""
        from .adapters.plugin_file_drop import drop_plugin_file
        from .adapters import drop_recovery
        from .core.sound_library import DROP_PLUGIN_CLASS
        cid = DROP_PLUGIN_CLASS.get(sound.get("plugin") or "", "")
        out: dict = {"sound": public, "route": "plugin_file_drop", "status": "failed"}
        submitted = None
        saved = False

        def on_queued(pend):
            nonlocal submitted, saved
            submitted = pend
            if sound.get("_kontakt_before"):
                pend.control_witness = (sound["_kontakt_target"]["plugin_id"], sound["_kontakt_before"])
            self._cache_pending_drop(pend)
            if pend.receipt:
                try:
                    drop_recovery.remember(self._drop_recovery_root(), pend)
                    saved = True
                except (OSError, ValueError):
                    pass  # In-memory finish_load still works. Never undo a submitted load on a disk error.

        created = previous = None
        if track is None:
            created = self._new_track_for("instrument", sound["name"], checkpoint)
            track = created["name"]
            out["created_track"] = created
        try:
            expected = sound.get("_kontakt_target")
            with _batch_scope.fresh_reads():
                slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
            current = str(slot.get("class_id") or "").upper()
            expected_id = (expected or {}).get("plugin_id")
            if expected and (slot.get("state") != expected["state"]
                             or current != str(expected.get("class_id") or "").upper()
                             or expected.get("state") not in ("empty", "loaded")
                             or expected["state"] == "loaded" and (
                                 current != cid or not expected_id or expected_id != slot.get("plugin_id"))):
                return dict(out, status="incomplete", written=False, outcome="not_submitted",
                            error="The targeted Kontakt instance changed before file drop.")
            if slot.get("state") != "loaded" or current != cid:
                if slot.get("state") == "loaded":
                    previous = {"class_id": current, "name": slot.get("name")}
                loaded = self.plugin_load("instrument", track, cid, checkpoint=checkpoint)
                out["plugin_load"] = {k: loaded.get(k) for k in (
                    "status", "class_id", "channel_id", "plugin_id", "load_request_id", "replaced", "error",
                    "outcome", "receipt_pending", "result_unknown", "busy", "needs_user",
                    "slot_readback", "automatic_retry_allowed") if k in loaded}
                if (loaded.get("after") or {}).get("device"):
                    out["plugin_load"]["device"] = loaded["after"]["device"]
                if expected:
                    from .kontakt_rack import _requires_pause
                    if _requires_pause(loaded):
                        return dict(out, status="incomplete", written=None, automatic_retry_allowed=False,
                                    file_submitted=False)
                    expected_id = loaded.get("plugin_id")
                if loaded.get("status") != "applied":
                    out["error"] = loaded.get("error") or f"Could not load {sound.get('plugin')} for this sound."
                    self._drop_created_track(created, out)
                    return out
                if previous:
                    out["replaced_instrument"] = previous | {"settings_kept": False}
            with _batch_scope.fresh_reads():
                if expected:
                    # Bind the gesture to the same fresh slot used for its address.
                    final = ((self.plugins_read_slots(channel=track,kind="instruments").get("instruments")
                              or {}).get("slots") or [{}])[0]
                    same_id = bool(expected_id and final.get("plugin_id") == expected_id)
                    if not expected_id and out.get("plugin_load"):
                        # The load may have a native Synth node but no controller ID yet.
                        # Accept the first controller only on that exact node and channel.
                        device = (loaded.get("after") or {}).get("device")
                        channel = loaded.get("channel_id")
                        prefix = f"{channel}.instrument.0.{device}."
                        current_id = final.get("plugin_id") or ""
                        same_id = bool(device and channel and current_id.startswith(prefix)
                                       and current_id[len(prefix):] and "." not in current_id[len(prefix):])
                    if (final.get("state") != "loaded" or not same_id
                            or str(final.get("class_id") or "").upper() != cid):
                        return dict(out, status="incomplete", written=bool(out.get("plugin_load")),
                                    file_submitted=False, automatic_retry_allowed=False,
                                    error="Kontakt changed before file drop. No file was submitted.")
                    out["target_plugin_id"] = final["plugin_id"]
                    project, native, track_ref, actual = self._drop_target(track, slot=final)
                else:
                    project, native, track_ref, actual = self._drop_target(track)
            if actual != cid:
                raise ValueError("The instrument changed before the drop. No file was submitted.")
            with _batch_scope.fresh_reads(), self.mailbox.session() as session:
                res, pend = drop_plugin_file(session, project, native_track=native, track_ref=track_ref, cid=cid,
                                             path=Path(sound["path"]), archive_root=self._drop_recovery_root().parent,
                                             checkpoint=checkpoint, on_queued=on_queued,
                                             **({"exact_target": sound["_kontakt_panel"]} if sound.get("_kontakt_panel") else {}))
                if pend is not None:
                    self._cache_pending_drop(pend)
                if submitted is not None and (pend is None or pend.editor_closed):
                    self._retire_drop(submitted, res, keep_session=pend is not None)
        except ModalDialogUp as exc:
            return dict(out, status="busy", busy=True, dialog=exc.dialogs, reason="modal_dialog_open",
                        written=None if submitted else bool(out.get("plugin_load")), automatic_retry_allowed=False,
                        error=str(exc))
        except (BridgeError, ValueError, OSError) as exc:
            if submitted is not None:
                pend = submitted
                res = {"status": "needs_user", "ok": False, "error": str(exc), "written": True,
                       "needs_user": "A file was queued. Check Cubase and use finish_load. Do not repeat the drop."}
            elif getattr(exc, "outcome", None) == "unknown":
                out.update(status="needs_user", ok=False, outcome="unknown", written=None, track=track,
                           request_id=str(exc.request_id or ""), error=str(exc),
                           needs_user="Check the previous operation in Cubase. Do not repeat the load.")
                return out
            else:
                res, pend = {"status": "failed", "error": str(exc)}, None
        out.update({k: v for k, v in res.items() if k != "route"})
        out["track"] = track
        if pend is not None:
            out["finish_load_recovery"] = ("saved_for_verification" if saved and not pend.editor_closed
                                            else "unverified" if pend.submission_unconfirmed else "same_session")
            return out
        if res.get("status") == "ui_required" and not created and not previous:
            return out
        if submitted is not None and res.get("status") != "not_loaded":
            return out  # A cleanup failure cannot authorize removing this track or replacing its instrument.
        if res.get("status") == "loaded":
            _forget_slot_parameter_caches(f"{project.id}.{native}", "instrument", 0)
            return out
        out["status"] = res.get("status") or "failed"
        if created:
            self._drop_created_track(created, out)
        elif previous:
            back = self.plugin_load("instrument", track, previous["class_id"], checkpoint=checkpoint)
            out["previous_instrument_reloaded"] = back.get("status") == "applied"
        return out

    @staticmethod
    def _drop_recovery_root() -> Path:
        return system_folder("LOCALAPPDATA") / "Cubase MCP" / "preset-archives" / "pending-drops"

    def _cache_pending_drop(self, pend) -> None:
        if not hasattr(self, "_pending_drops"):
            self._pending_drops = {}
        self._pending_drops[(pend.project_id, pend.track_ref)] = pend

    def _retire_drop(self, pend, out, *, keep_session=False) -> None:
        from .adapters import drop_recovery
        if not keep_session:
            getattr(self, "_pending_drops", {}).pop((pend.project_id, pend.track_ref), None)
        if pend.queued and pend.receipt:
            try:
                drop_recovery.forget(self._drop_recovery_root(), pend)
            except (ValueError, OSError):
                out["recovery_warning"] = "The pending marker could not be cleared. Do not resubmit this load."

    def _finish_sound_drop(self, track: str, *, checkpoint=None) -> dict:
        from .adapters import drop_recovery
        from .adapters.plugin_file_drop import finish_drop
        with _batch_scope.fresh_reads():
            project, native, track_ref, cid = self._drop_target(track)
            with self.mailbox.session() as session:
                if active_project(session).id != project.id:
                    raise ValueError("The active project changed before finish_load.")
                pend = getattr(self, "_pending_drops", {}).get((project.id, track_ref))
                recovered = pend is None or pend.submission_unconfirmed
                if recovered:
                    expected = pend
                    pend = drop_recovery.recover(self._drop_recovery_root(), session, project, native, track_ref, cid)
                    if pend is None:
                        raise ValueError("No recorded load is waiting on this track. Check Cubase before reloading.")
                    if expected is not None and expected.drop_id != pend.drop_id:
                        raise ValueError("A different drop is now pending on this track. Check Cubase before continuing.")
                if pend.native_track != native or pend.cid.upper() != cid.upper():
                    raise ValueError("This pending load belongs to a different instrument. Check Cubase.")
                out = finish_drop(session, project, pend, checkpoint=checkpoint)
                if out.get("status") == "loaded":
                    _forget_slot_parameter_caches(f"{project.id}.{native}", "instrument", 0)
                if out.get("status") not in ("needs_user", "pending", "busy", "incomplete") and not out.get("receipt_pending"):
                    self._retire_drop(pend, out)
                elif pend.editor_closed:
                    self._cache_pending_drop(pend)
                    self._retire_drop(pend, out, keep_session=True)
                    out["finish_load_recovery"] = "same_session"
                if recovered:
                    out["recovered_drop_request_id"] = str(pend.drop_id)
                from .kontakt_loader import classify_dialog_titles, classify_drop_phase, is_kontakt_class
                if is_kontakt_class(cid):
                    if out.get("dialog"):
                        dk = classify_dialog_titles(out.get("dialog"))
                        if dk:
                            out["dialog_kind"] = dk
                    out["drop_phase"] = classify_drop_phase(out)
        out["track"] = track
        return out

    def _load_sound_sample(self, sound: dict, public: dict, track: str | None, position, checkpoint) -> dict:
        out: dict = {"sound": public, "route": "wav_import", "status": "failed"}
        created = None
        if track is None:
            created = self._new_track_for("audio", sound["name"], checkpoint)
            track = created["id"]
            out["created_track"] = created
        try:
            # audio_import converts a file in another rate/encoding into the project's Audio folder (deploy 28).
            res = self.audio_import(None, position, source_path=sound["path"], track=track, checkpoint=checkpoint)
            if res.get("converted"):
                out["converted"] = res["converted"]
        except (BridgeError, ValueError, OSError) as exc:
            res = {"status": "failed", "error": str(exc)}
        out["import"] = res
        if res.get("status") == "imported":
            out.update(status="loaded", track=track, event_id=res.get("event_id"),
                       start_seconds=res.get("start_seconds"), end_seconds=res.get("end_seconds"))
            for mk in ("start_position", "end_position", "duration_seconds", "duration_beats", "duration_bars", "musical_mode"):
                if mk in res:
                    out[mk] = res[mk]
        else:
            out["error"] = res.get("error") or "Cubase did not verify the sample import."
            self._drop_created_track(created, out)
        return out

    def _load_sound_preset(self, sound: dict, public: dict, track: str | None, checkpoint) -> dict:
        cid = (sound.get("_class_id") or "").upper()
        out: dict = {"sound": public, "route": "vstpreset_state", "status": "failed"}
        if not cid:
            out.update(status="not_loadable", written=False, why_not="The preset file does not name its plug-in class.")
            return out
        created = previous = None
        if track is None:
            created = self._new_track_for("instrument", sound["name"], checkpoint)
            track = created["name"]
            out["created_track"] = created
        try:
            slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
            current = str(slot.get("class_id") or "").upper()
            if slot.get("state") != "loaded" or current != cid:
                if slot.get("state") == "loaded":
                    previous = {"class_id": current, "name": slot.get("name")}
                loaded = self.plugin_load("instrument", track, cid, checkpoint=checkpoint)
                out["plugin_load"] = {k: loaded.get(k) for k in ("status", "class_id", "replaced", "error") if k in loaded}
                if loaded.get("status") != "applied":
                    out["error"] = loaded.get("error") or f"Could not load {sound.get('plugin') or cid} for this sound."
                    self._drop_created_track(created, out)
                    return out
                if previous:
                    out["replaced_instrument"] = previous | {"settings_kept": False}
            res = self._instrument_preset_file_load(track, sound["path"], checkpoint=checkpoint)
        except (BridgeError, ValueError, OSError) as exc:
            res = {"status": "failed", "error": str(exc)}
        out["preset_load"] = res
        if res.get("status") == "applied":
            out.update(status="loaded", track=track, verification=res.get("verification"))
            found = self._track_name_and_family(track)
            if found:
                # Blind r36c: after a replace the model looked the channel up by a stale name. Say the name now.
                out["channel"] = found[0]
                if previous and previous.get("name") and str(previous["name"]).casefold() in found[0].casefold():
                    out["name_note"] = (f"The track/mixer channel is still named {found[0]!r} but now plays "
                                        f"{sound.get('plugin') or 'the new instrument'}; rename it with track_rename "
                                        "if wanted (the old name keeps resolving to it).")
            return out
        out["error"] = res.get("error") or "Cubase did not verify the preset load."
        if created:
            self._drop_created_track(created, out)
        elif previous:
            back = self.plugin_load("instrument", track, previous["class_id"], checkpoint=checkpoint)
            out["previous_instrument_reloaded"] = back.get("status") == "applied"
            out["note"] = "The previous instrument was reloaded with its default sound (its earlier settings were not kept)."
        return out

    def _save_sound_snapshot(self, track: str, name: str | None, *, checkpoint=None) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            rows = checked(session, track_rows_wire(project, "tracks"))
            tid = self._resolve_track_id(project, rows, track, allowed_families=("native_instrument_track_event",))
            track_ref = tid.removeprefix(f"{project.id}.")
            node = next((n for n in rows.get("tree") or [] if n.get("event_ref") == track_ref), {})
            label = re.sub(r'[\\/:*?"<>|]+', "_", (name or node.get("name") or "Snapshot")).strip()[:60] or "Snapshot"
            out_file = snapshot_dir() / f"{label} {time.strftime('%Y%m%d-%H%M%S')}.vstpreset"
            archive_root = system_folder("LOCALAPPDATA") / "Cubase MCP" / "preset-archives"
            res = capture_instrument_snapshot(session, project, track_ref, archive_root, out_file, checkpoint=checkpoint)
        if res.get("status") == "saved":
            sid = self.sounds.add_file(Path(res["snapshot"]["path"]))
            got = self.sounds.get(sid) or {}
            res.update(sound_id=sid, name=got.get("name"), plugin=got.get("plugin"), auto_loadable=got.get("auto_loadable"))
            if got.get("why_not"):
                res["why_not"] = got["why_not"]
        return res

    def automation_read(
        self,
        target: Literal["channel_volume", "plugin_parameter", "channel_keys", "channel_lane"] = "channel_lane",
        *,
        channel: str | None = None,
        parameter_key: ChannelAutoKey | None = None,
        plugin_id: str | None = None,
        parameter_id: int | None = None,
        send_number: int | None = None,
    ) -> dict:
        """Read a channel lane (send_number=1..8 for sends), plugin automation or channel keys."""
        parameter_key = _automation_lane_key(target, parameter_key, send_number)
        plugin_id, refreshed = self._refresh_plugin_id_outside(plugin_id)
        out = self._retry_with_relocated_plugin(
            plugin_id if target == "plugin_parameter" else None,
            lambda pid: CubaseStudio._automation_read(self, target, channel=channel, parameter_key=parameter_key,
                                                      plugin_id=pid if target == "plugin_parameter" else plugin_id,
                                                      parameter_id=parameter_id))
        if refreshed and isinstance(out, dict):
            out.update(refreshed)
        if target != "channel_keys" and isinstance(out, dict):
            out["value_convention"] = automation_value_convention(target, parameter_key)
        return _send_receipt(out, parameter_key)

    def _automation_read(
        self,
        target: Literal["channel_volume", "plugin_parameter", "channel_keys", "channel_lane"],
        *,
        channel: str | None = None,
        parameter_key: ChannelAutoKey | None = None,
        plugin_id: str | None = None,
        parameter_id: int | None = None,
    ) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            if getattr(project, "wire", None) and target in ("channel_volume", "channel_lane", "channel_keys"):
                from .core.batch_scope import prefetch
                prefetch(session, "inspect_time_grid", "inspect_mixer_channel_state")
            grid, tempo = read_grid_and_tempo(session, project)
            if target == "channel_keys":
                if channel is None:
                    raise ValueError("target='channel_keys' requires channel (ID, track ID, or name).")
                ch_id = self._resolve_channel_id(session, project, channel)
                return dict(read_channel_automation_keys(session, project, ch_id))
            if target == "channel_lane":
                if channel is None or parameter_key is None:
                    raise ValueError("target='channel_lane' requires channel and parameter_key (volume, pan, mute, send0_level..send7_level).")
                ch_id = self._resolve_channel_id(session, project, channel)
                lane_info = read_channel_automation_lane(session, project, ch_id, parameter_key, include_preview=True)
                enriched = []
                for pt in lane_info.get("points") or []:
                    row: dict[str, Any] = dict(pt)
                    if type(pt.get("linear_gain")) in (int, float):
                        row["db"] = linear_to_db(float(pt["linear_gain"]))
                    sec = pt.get("project_seconds")
                    if sec is None and lane_info.get("time_unit") in ("project_canonical_seconds", "project_seconds"):
                        sec = pt.get("context_scalar_time")
                    if type(sec) in (int, float):
                        self._annotate_automation_time(row, float(sec), grid, tempo)
                    enriched.append(row)
                if parameter_key not in ("pan", "mute") and enriched and any("db" not in r for r in enriched):
                    lane_info["values_note"] = ("Cubase gave no stable point frame this time (usually during playback): dB "
                                                "values are missing; read again (edits handle this themselves).")
                return {**lane_info, "points": enriched}
            if target == "channel_volume":
                if channel is None:
                    raise ValueError("target='channel_volume' requires channel (ID, track ID, or name).")
                ch_id = self._resolve_channel_id(session, project, channel)
                lane = read_automation_points(session, project, ch_id)
                enriched_pts = []
                for pt in lane["points"]:
                    row = dict(pt)
                    if pt.get("linear_gain") is not None:
                        row["db"] = linear_to_db(pt["linear_gain"])
                    if pt.get("project_seconds") is not None:
                        self._annotate_automation_time(row, pt["project_seconds"], grid, tempo)
                    enriched_pts.append(row)
                return {**lane, "points": enriched_pts}
            if plugin_id is None:
                raise ValueError("target='plugin_parameter' requires plugin_id (Insert or instrument id from "
                                 "plugins_read_slots); add parameter_id to read one lane.")
            if parameter_id is None:
                # Which parameters of this Insert/Instrument plugin already carry automation (read only).
                inventory = dict(read_plugin_automation_lanes(session, project, plugin_id))
                inventory["automation_read_write"] = self._plugin_automation_rw(session, project, plugin_id)
                return inventory
            try:
                lane = read_plugin_automation_points(session, project, plugin_id, parameter_id)
            except BridgeError as exc:
                if self._plugin_lane_missing(session, project, plugin_id, parameter_id, exc):
                    # Constraint audit: "no lane yet" is an answer (no points), not an error.
                    return {"plugin_id": plugin_id, "parameter_id": parameter_id, "lane_exists": False, "points": [],
                            "note": "This parameter has no automation lane yet, so it has no points. "
                                    "automation_edit(action='add_points') creates the lane itself."}
                better = self._plugin_lane_error(session, project, plugin_id, parameter_id, exc)
                if better is exc:
                    raise
                raise better from exc
            enriched_pts = []
            for pt in lane["points"]:
                row = dict(pt)
                if pt["project_seconds"] is not None:
                    self._annotate_automation_time(row, pt["project_seconds"], grid, tempo)
                enriched_pts.append(row)
            from .core.param_display import automation_displays
            displays = automation_displays(session, project, plugin_id, parameter_id, enriched_pts)
            return {**lane, "points": enriched_pts, **displays,
                    "automation_read_write": self._plugin_automation_rw(session, project, plugin_id)}

    @staticmethod
    def _annotate_automation_time(row, seconds, grid, tempo):
        # Cubase's native inverse is more accurate than reconstructing a tick from a tempo snapshot.
        row["project_seconds"] = seconds
        row["at"] = at = {"seconds": seconds}
        from decimal import Decimal
        # BBT is the Cubase display projection. Keep exact reusable input even below a display tick.
        row["exact_position"] = f"{Decimal(str(seconds)):f}s"
        tick = row.get("project_tick")
        if type(tick) not in (int, float) or not math.isfinite(tick):
            if tempo is None:
                return
            try:
                tick = tempo.seconds_to_tick(seconds)
            except (ValueError, ArithmeticError):
                return
            if not math.isfinite(tick):
                return
        row["project_tick"] = at["tick"] = tick
        if tick >= 0:
            at["tick_position"] = tick_literal(tick)
        if grid is not None and tick >= 0:
            p = format_tick_position(grid, tick)
            at["bbt"] = p["formatted"]
            row.update(position=p["formatted"], bar=p["bar"], beat=p["beat"], tick=p["tick"])
        if tempo is not None and tick >= 0:
            row["bpm"] = tempo.bpm_at_tick(tick)

    # ---- Plugin (Insert / Instrument) automation helpers ----------------------------------------------

    # Native codes that mean "this parameter cannot carry a lane here" or "no lane yet" (pre-write, read side).
    _PLUGIN_PARAMETER_CODES = ("SDK_owner_key_join_required", "SDK_native_key_join_required", "unique_SDK_parameter")
    _PLUGIN_NO_LANE_CODES = ("existing_typed_lane_required_no_implicit_create",)

    def _plugin_parameter_problem(self, session: MailboxSession, project: Project, plugin_id: str,
                                  parameter_id: int) -> str | None:
        """Why parameter_id cannot carry plugin automation, from the plugin's own published list (None if fine)."""
        from .adapters.plugin_ops import _published_parameters, parameter_ids_error

        known = _published_parameters(session, project, plugin_id)
        problem = parameter_ids_error([parameter_id], known)
        if problem or not known:
            return problem
        row = known[parameter_id]
        # Deploy 33 (build 32): stepped parameters carry lanes too (paired points give steps); no continuous-only filter.
        why = ("it is hidden" if row.get("hidden") else "the plugin does not mark it automatable" if not row.get("can_automate")
               else "it is read-only" if row.get("read_only") else None)
        if why is None:
            return None
        return (f"Nothing was written: parameter id {parameter_id} ({row.get('title') or 'untitled'}) cannot carry "
                f"automation here: {why}. Pick another with plugin_parameters_read(plugin_id=..., query=...).")

    def _plugin_lane_missing(self, session: MailboxSession, project: Project, plugin_id: str, parameter_id: int,
                             exc: Exception) -> bool:
        """True when the native refusal only says 'no lane yet' for a parameter that can carry one."""
        return (any(code in str(exc) for code in self._PLUGIN_NO_LANE_CODES)
                and self._plugin_parameter_problem(session, project, plugin_id, parameter_id) is None)

    def _plugin_lane_error(self, session: MailboxSession, project: Project, plugin_id: str, parameter_id: int,
                           exc: Exception) -> Exception:
        """Turn a native 'wrong parameter' / 'no lane yet' refusal into an actionable message (same exception type)."""
        text = str(exc)
        if any(code in text for code in self._PLUGIN_PARAMETER_CODES + self._PLUGIN_NO_LANE_CODES):
            problem = self._plugin_parameter_problem(session, project, plugin_id, parameter_id)
            if problem:
                return ValueError(problem)
            if any(code in text for code in self._PLUGIN_NO_LANE_CODES):
                return ValueError(
                    f"No automation lane exists yet for parameter id {parameter_id} on this plugin. Call "
                    f"automation_edit(target='plugin_parameter', action='ensure_lane', plugin_id=..., parameter_id="
                    f"{parameter_id}) first, then add points. ({text})")
        return exc

    def _plugin_automation_rw(self, session: MailboxSession, project: Project, plugin_id: str, *,
                              enable_read: bool = False, checkpoint: Callable[[], None] | None = None) -> dict:
        """Automation Read/Write of the plugin's channel (= its track); optionally switch Read on so the lane plays."""
        native = _parameter_address(project, plugin_id)[0]
        return self._channel_automation_rw(session, project, f"{project.id}.{native}", enable_read=enable_read,
                                           checkpoint=checkpoint)

    def _automation_read_conflicts(self, session: MailboxSession, project: Project,
                                   wanted: list[tuple[str, str, str]]) -> list[dict]:
        """(channel_id, label, parameter_key) of Read-on channels -> those whose lane holds points (one inspect each).

        An absent or empty lane does not override the control; an unreadable lane is left to the write's own
        independent read-back (unchanged behaviour)."""
        conflicts: list[dict] = []
        if not wanted or not project.supports("inspect_channel_automation_lane"):
            return conflicts
        for view, (ch_id, label, key) in _removal.channel_lane_reads(session, project, wanted):
            try:
                lane = read_channel_automation_lane(view, project, ch_id, key, include_preview=False)
            except BridgeError:
                continue
            points = lane.get("points") or []
            if lane.get("lane_present") is True and (points or not lane.get("points_complete")):
                if (key == "volume" or key.endswith("_level")) and points and "linear_gain" not in points[0]:
                    try:  # refusal path only: the preview carries linear_gain for the dB range in the answer
                        points = read_channel_automation_lane(session, project, ch_id, key).get("points") or points
                    except BridgeError:
                        pass
                conflicts.append({"channel": label, "channel_id": ch_id, "parameter_key": key,
                                  "point_count": len(points) if lane.get("points_complete") else None,
                                  "lane": _lane_summary(points, key) if lane.get("points_complete") else None})
        return conflicts

    _UNVERIFIABLE_LANE_CREATION_ROLES = {"SamplerChannel": "Sampler track", "Synth": "Instrument track"}

    def _refuse_sampler_lane_creation(self, session: MailboxSession, project: Project, channel_id: str,
                                      parameter_key: str) -> None:
        """Measured live on deploy 19 (Sampler pan and mute, Instrument-track pan): Cubase creates a missing lane on these
        channels, but the bridge can neither verify nor compensate it, and the unreleased receipt blocks every later
        automation write until Cubase restarts. Lanes the channel already has (volume, sends) work. Refuse pre-write.

        Bridges with the deploy-20 settle contract (they advertise inspect_channel_automation_lane_receipt) verify a
        display-only difference as created and always settle an unverified creation of our own empty lane, so no
        receipt can outlive the call: the refusal applies only to older bridges.

        VCA channels: their owner is not qualified natively (re-evaluated for deploy 20: the VCA fader's lane drives the
        linked channels' effective gain and no read-only proof qualifies it), so refuse before any native request."""
        role = self._channel_role(session, project, channel_id) or ""
        if role == "VCAChannel":
            raise ValueError("Nothing was written: VCA fader automation lanes are not supported (the VCA owner is not "
                             "qualified natively; its lane drives the linked channels' gain). Automate the linked channels "
                             "or a Group channel instead.")
        if project.supports("inspect_channel_automation_lane_receipt"):
            return
        kind = self._UNVERIFIABLE_LANE_CREATION_ROLES.get(role)
        if kind is None:
            return
        try:
            present = read_channel_automation_lane(session, project, channel_id, parameter_key,
                                                   include_preview=False).get("lane_present")
        except BridgeError:
            present = None
        if present is True:
            return
        raise ValueError(f"Nothing was written: a new {parameter_key} automation lane on an {kind} channel cannot be "
                         "created verifiably yet. Lanes it already has (volume, sends) can be edited; for pan or mute "
                         f"automation, route the {kind} to a Group channel and automate the Group, or automate a plug-in "
                         "parameter (e.g. the instrument's pan) with target='plugin_parameter'.")

    @staticmethod
    def _channel_role(session: MailboxSession, project: Project, channel_id: str) -> str | None:
        """Mixer role of one channel (AudioChannel, Synth, GroupChannel, FxChannel, VCAChannel, SamplerChannel, ...)."""
        try:
            rows = read_mixer_state(session, project)["channels"]
        except (BridgeError, KeyError, TypeError):
            return None
        return next((row.get("role") for row in rows if row.get("id") == channel_id), None)

    def _read_switch_on(self, session: MailboxSession, project: Project, channel_id: str) -> bool:
        """True only when the channel's automation Read switch reads as on (one raw field read).

        Every caller is the "curve has priority" gate right before a static write, so the switch is observed from
        Cubase now and never from the batch cache (review 2026-12-17: the user toggling R by hand between two steps of
        one cubase_batch let a write through over a playing curve, or kept refusing after R was switched off). Only
        this one field is read fresh; nothing else in the batch cache is dropped. A successful write already dropped
        the cached field, so this adds a request only where the cached answer would have been wrong."""
        if not project.supports("inspect_mixer_field_raw"):
            return False
        try:
            with _batch_scope.fresh_reads():
                raw = inspect_mixer_field(session, project, channel_id, "readEnable")["current"].get("raw")
        except (BridgeError, ValueError, KeyError, TypeError):
            return False
        return raw in (1, 1.0, True)

    def _channel_automation_rw(self, session: MailboxSession, project: Project, channel_id: str, *,
                               enable_read: bool = False, checkpoint: Callable[[], None] | None = None) -> dict:
        """Automation Read/Write switches of one mixer channel (= its track); optionally switch Read on.

        Measured live on deploy 18: no automation write through the bridge (plugin lane, Volume, channel lanes)
        switches the track's Read on, and with Read off Cubase does not play the lane."""
        out: dict[str, Any] = {"channel_id": channel_id, "read": None, "write": None}
        if not project.supports("inspect_mixer_field_raw"):
            out["note"] = "This bridge cannot read the channel's automation Read/Write switches."
            return out

        def switches() -> dict:
            # d40: both switches in one read-only transaction
            fields = ["readEnable", "writeEnable"]
            caps = getattr(session, "capabilities", None)
            if isinstance(caps, (set, frozenset, list, tuple)) and "transaction" in caps:
                cur = inspect_mixer_fields(session, project, channel_id, fields)
            else:
                cur = {f: inspect_mixer_field(session, project, channel_id, f)["current"] for f in fields}
            for key, field in (("read", "readEnable"), ("write", "writeEnable")):
                raw = cur[field].get("raw")
                out[key] = bool(raw) if raw in (0, 1, 0.0, 1.0) else None
            return cur

        try:
            cur = switches()
            if enable_read and out["read"] is False:
                res = set_mixer_extended_field(session, project, channel_id, "readEnable", True, checkpoint=checkpoint,
                                               before=cur["readEnable"])
                out["read_enabled_by_this_call"] = res.get("status") == "applied"
                out["read_enable_request_id"] = res.get("request_id")
                if res.get("status") != "applied":
                    out["read_enable_error"] = res.get("error") or "Cubase did not verify switching automation Read on."
                    switches()
                else:
                    # d42 step 5: the compare-and-set reply verified the switch (effect_verified, after raw 1); no
                    # second read of both switches. Write was read just before and this call does not touch it.
                    out["read"] = True
        except (BridgeError, ValueError) as exc:
            out["error"] = str(exc)
        if enable_read and out["read"] is not True:
            out["playback_note"] = ("Automation Read is off on this track, so Cubase will not play the curve; switch it on "
                                    "with mixer_edit(edits=[{'channel': ..., 'automation_read': true}]).")
        return out

    def automation_edit(
        self,
        target: Literal["channel_volume", "plugin_parameter", "channel_lane"] = "channel_lane",
        action: Literal["ensure_lane", "add_points", "edit_point", "edit_points", "delete_points", "set_curve", "offset_points"] | None = None,
        *,
        channel: str | None = None,
        parameter_key: ChannelAutoKey | None = None,
        send_number: int | None = None,
        plugin_id: str | None = None,
        parameter_id: int | None = None,
        points: list[AgentAutomationPointInput] | None = None,
        edits: list[AutomationValueEdit] | None = None,
        point_id: str | None = None,
        point_ids: list[str] | None = None,
        position: AutomationPositionSpec | None = None,
        normalized: float | None = None,
        db: float | Literal["negative_infinity"] | None = None,
        linear_gain: float | None = None,
        curve_shape: ChannelAutoCurveShape | None = None,
        bezier_xyw: tuple[float, float, float] | None = None,
        expected_revision: str | None = None,
        delta: float | None = None,
        scale: float | None = None,
        end: AutomationPositionSpec | None = None,
        repeat: Repeat | dict | None = None,
        follow: Follow | dict | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Edit automation. For sends use channel and send_number=1..8, as in MixConsole."""
        if action is None:
            raise ValueError("Specify an automation action such as 'add_points' or 'edit_points'.")
        parameter_key = _automation_lane_key(target, parameter_key, send_number)
        if action == "edit_points":
            if any(v is not None for v in (points, point_id, point_ids, position, normalized, db, linear_gain,
                                            curve_shape, bezier_xyw, delta, scale, end, repeat, follow)):
                raise ValueError("Use edits=[{point_id, value field}, ...] alone for edit_points. "
                                 "Use edit_point for moves or set_curve for shapes.")
        elif edits is not None:
            raise ValueError("Use action='edit_points' with edits.")
        if isinstance(repeat, dict):
            repeat = AutomationRepeat.model_validate(repeat)
        if isinstance(follow, dict):
            follow = Follow.model_validate(follow)
        if repeat is not None or follow is not None:
            if action != "add_points":
                raise ValueError("repeat and follow are only used by action='add_points'.")
            result = self._automation_pattern(target, channel=channel, parameter_key=parameter_key, plugin_id=plugin_id,
                                              parameter_id=parameter_id, points=points or [], start=position, end=end,
                                              repeat=repeat, follow=follow, checkpoint=checkpoint)
            return _send_receipt(result, parameter_key)
        if action == "add_points" and points:
            if any(pt.offset is not None for pt in points):
                raise ValueError("offset is relative to repeat/follow starts; without them give each point a position.")
            if any(pt.position is None for pt in points):
                raise ValueError("Each point needs a position (or use offset together with repeat/follow).")
            # Channel writers already parse every point before lane creation. A plug-in may ensure its lane first.
            if target == "plugin_parameter":
                points = [pt.model_copy(update={"position": _automation_write_position(pt.position)}) for pt in points]
        points, curve_shape, bezier_xyw, bezier_default = _default_bezier(points, curve_shape, bezier_xyw)
        if bezier_default:
            result = self.automation_edit(target, action, channel=channel, parameter_key=parameter_key, plugin_id=plugin_id,
                                          parameter_id=parameter_id, points=points, edits=edits, point_id=point_id, point_ids=point_ids,
                                          position=position, normalized=normalized, db=db, linear_gain=linear_gain,
                                          curve_shape=curve_shape, bezier_xyw=bezier_xyw,
                                          expected_revision=expected_revision, delta=delta, scale=scale, end=end,
                                          checkpoint=checkpoint)
            if isinstance(result, dict):
                result["bezier_default_used"] = bezier_default
            return result
        if target == "plugin_parameter":
            plugin_id, refreshed = self._refresh_plugin_id_outside(plugin_id)
            if refreshed:
                inner = self.automation_edit(target, action, channel=None, parameter_key=parameter_key, plugin_id=plugin_id,
                                             parameter_id=parameter_id, points=points, edits=edits, point_id=point_id,
                                             point_ids=point_ids, position=position, normalized=normalized, db=db,
                                             linear_gain=linear_gain, curve_shape=curve_shape, bezier_xyw=bezier_xyw,
                                             expected_revision=expected_revision, delta=delta, scale=scale, end=end,
                                             checkpoint=checkpoint)
                return {**inner, **refreshed} if isinstance(inner, dict) else inner
            if plugin_id and not _AUTO_EDIT_WRAPPED.get():
                token = _AUTO_EDIT_WRAPPED.set(True)
                try:
                    return self._retry_with_relocated_plugin(plugin_id, lambda pid: self.automation_edit(
                        target, action, channel=None, parameter_key=parameter_key, plugin_id=pid,
                        parameter_id=parameter_id, points=points, edits=edits, point_id=point_id, point_ids=point_ids,
                        position=position, normalized=normalized, db=db, linear_gain=linear_gain,
                        curve_shape=curve_shape, bezier_xyw=bezier_xyw, expected_revision=expected_revision,
                        delta=delta, scale=scale, end=end, checkpoint=checkpoint))
                finally:
                    _AUTO_EDIT_WRAPPED.reset(token)
        if action == "edit_points":
            result = self._automation_values(
                target, channel=channel, parameter_key=parameter_key, plugin_id=plugin_id,
                parameter_id=parameter_id, edits=edits, expected_revision=expected_revision, checkpoint=checkpoint)
            return _send_receipt(result, parameter_key)
        if action == "offset_points":
            result = self._automation_offset(
                target, channel=channel, parameter_key=parameter_key, plugin_id=plugin_id, parameter_id=parameter_id,
                delta=delta, scale=scale, start=position, end=end, point_ids=point_ids,
                expected_revision=expected_revision, checkpoint=checkpoint)
            result["value_convention"] = automation_value_convention(target, parameter_key)
            return _send_receipt(result, parameter_key)
        if delta is not None or scale is not None or end is not None:
            raise ValueError("delta, scale and end are only used by action='offset_points'.")
        result = CubaseStudio._automation_edit(
            self, target, action, channel=channel, parameter_key=parameter_key, plugin_id=plugin_id, parameter_id=parameter_id,
            points=points, point_id=point_id, point_ids=point_ids, position=position, normalized=normalized, db=db,
            linear_gain=linear_gain, curve_shape=curve_shape, bezier_xyw=bezier_xyw, expected_revision=expected_revision,
            checkpoint=checkpoint)
        if (target in ("channel_volume", "channel_lane") and channel is not None and isinstance(result, dict)
                and "automation_read_write" not in result):
            # Same playback rule as plugin lanes: points only play while the track's automation Read is on.
            wrote = action in ("add_points", "edit_point", "set_curve") and result.get("status") == "applied"
            with self.mailbox.session() as session:
                project = active_project(session)
                try:
                    ch_id = self._resolve_channel_id(session, project, channel)
                except (BridgeError, ValueError) as exc:
                    result["automation_read_write"] = {"error": str(exc)}
                else:
                    result["automation_read_write"] = self._channel_automation_rw(
                        session, project, ch_id, enable_read=wrote, checkpoint=checkpoint)
        if isinstance(result, dict):
            result["value_convention"] = automation_value_convention(target, parameter_key)
        return _send_receipt(result, parameter_key)

    def _automation_values(self, target, *, channel, parameter_key, plugin_id, parameter_id, edits,
                           expected_revision, checkpoint):
        """One lane, one value per existing ID. The writer owns the fresh frame and native history."""
        if target == "plugin_parameter":
            if plugin_id is None or parameter_id is None:
                raise ValueError("Plugin automation requires plugin_id and parameter_id.")
            kind = "plugin_parameter"
        elif target in ("channel_volume", "channel_lane"):
            if channel is None or (target == "channel_lane" and parameter_key is None):
                raise ValueError("Specify channel and, for channel_lane, parameter_key.")
            if target == "channel_volume" and parameter_key not in (None, "volume"):
                raise ValueError("Use channel_lane with parameter_key for non-volume points.")
            kind = "volume" if target == "channel_volume" else parameter_key
        else:
            raise ValueError("Use channel_volume, channel_lane or plugin_parameter.")
        requested = value_edits(edits, kind, self._resolve_volume_gain, validate_channel_automation_normalized)
        with _batch_scope.fresh_reads(), self.mailbox.session() as session:
            project = active_project(session)
            if target == "plugin_parameter":
                names = list(dict.fromkeys(v for v in requested.values() if isinstance(v, str)))
                mapped = self._option_values(session, project, plugin_id, parameter_id, names) if names else {}
                plan = {pid: mapped[v] if isinstance(v, str) else v for pid, v in requested.items()}
                result = set_plugin_automation_values(session, project, plugin_id, parameter_id, plan,
                                                       expected_revision=expected_revision, checkpoint=checkpoint)
            else:
                ch_id = self._resolve_channel_id(session, project, channel)
                # The classic channel_volume read has a SHA-256 revision. A general lane read has
                # an owner-bound frame token. They represent different snapshots, never interchangeable.
                classic = kind == "volume" and expected_revision is not None and len(expected_revision) == 64
                result = set_channel_automation_values(
                    session, project, ch_id, kind, requested,
                    expected_frame=None if classic else expected_revision,
                    expected_revision=expected_revision if classic else None, checkpoint=checkpoint)
            out = point_receipt(result, requested, kind)
            out["value_convention"] = automation_value_convention(target, kind)
            if out.get("status") in ("applied", "no_change"):
                enable = out["status"] == "applied"
                if target == "plugin_parameter":
                    rw = self._plugin_automation_rw(session, project, plugin_id, enable_read=enable, checkpoint=checkpoint)
                else:
                    rw = self._channel_automation_rw(session, project, ch_id, enable_read=enable, checkpoint=checkpoint)
                out["automation_read_write"] = rw
            return out

    _PATTERN_MAX_POINTS = 2048

    def _automation_pattern(self, target, *, channel, parameter_key, plugin_id, parameter_id,
                            points: list[AgentAutomationPointInput], start, end, repeat: Repeat | None,
                            follow: Follow | None, checkpoint: Callable[[], None] | None) -> dict:
        """add_points with a pattern: the points carry offsets; the pattern is placed at every repeat start, or at the
        start of every audio event / MIDI part / note of follow.track (inside position..end). One add_points write
        (same verification as a hand-written list), then an independent automation_read of the lane."""
        if repeat is not None and follow is not None:
            raise ValueError("Use either repeat or follow, not both.")
        if not points:
            raise ValueError("add_points with repeat/follow needs the pattern in points (each with offset).")
        if any(pt.position is not None or pt.offset is None for pt in points):
            raise ValueError("With repeat/follow, give each point an offset from the start (e.g. 0, '240 ticks', "
                             "'0.5 beats', '0.1s') instead of a position.")
        offsets = [parse_length(pt.offset) for pt in points]
        begin = _automation_position(start) if start is not None else None
        stop = _automation_position(end) if end is not None else None
        limit = _automation_position(repeat.until) if repeat and repeat.until is not None else None
        if repeat and begin is None:
            raise ValueError("add_points with repeat needs position (the first group's start).")
        step = parse_length(repeat.every) if repeat else None
        seconds_only = (isinstance(begin, ProjectSeconds) and step is not None and step.unit == "s"
                        and (limit is None or isinstance(limit, ProjectSeconds))
                        and all(off.unit == "s" or off.amount == 0 for off in offsets))
        source = None
        exact_seconds: dict[float, float] = {}
        if seconds_only:
            # Pure elapsed time should work without a meter/tempo map and without a tick round trip.
            from decimal import Decimal
            axis = TimeAxis(None)
            anchors = placements_seconds(begin.project_seconds, step.amount, repeat.count,
                                         limit.project_seconds if limit is not None else None)
            # Generate decimal steps from the origin, so e.g. 3 x 0.1s coincides with a 0.3s offset.
            origin, interval = Decimal(str(begin.project_seconds)), Decimal(str(step.amount))
            anchors = [origin + i * interval for i in range(len(anchors))]
        else:
            with self.mailbox.session() as session:
                project = active_project(session)
                axis = TimeAxis(*read_grid_and_tempo(session, project))
            lo = _automation_tick(begin, axis) if begin is not None else None
            if repeat is not None:
                until = _automation_tick(limit, axis) if limit is not None else None
                anchors = placements(axis, lo, repeat.every, repeat.count, until)
                if isinstance(begin, ProjectSeconds):
                    exact_seconds[anchors[0]] = begin.project_seconds
                    if step.unit == "s":
                        exact_seconds.update((t, begin.project_seconds + i * step.amount) for i, t in enumerate(anchors))
            else:
                hi = _automation_tick(stop, axis) if stop is not None else None
                anchors, source = self._follow_anchors(follow, axis.tempo, lo, hi, exact_seconds)
        if not anchors:
            what = "notes" if follow.notes else "audio events or MIDI parts"
            raise ValueError(f"Nothing was written: track {follow.track!r} has no {what} starting in that range.")
        if len(anchors) > MAX_PLACEMENTS or len(anchors) * len(points) > self._PATTERN_MAX_POINTS:
            raise ValueError(f"Nothing was written: {len(anchors)} groups x {len(points)} points is more than one call "
                             f"takes ({MAX_PLACEMENTS} groups / {self._PATTERN_MAX_POINTS} points); narrow position..end.")
        expanded, ticks = self._expand_pattern(points, offsets, anchors, axis, seconds_only=seconds_only,
                                               exact_seconds=exact_seconds)
        overlaps = sum(1 for x, y in zip(ticks, ticks[1:]) if y < x)
        if len(set(ticks)) != len(ticks) and any(pt.curve_shape is not None for pt in points):
            raise ValueError("Nothing was written: groups overlap (two points at one position), which curved points "
                             "cannot share; use a shorter pattern or fewer groups.")
        positions = [p.position for p in expanded]
        if all(isinstance(p, ProjectSeconds) for p in positions):
            want = [p.project_seconds for p in positions]
        else:
            with self.mailbox.session() as session:
                want = map_musical_positions_to_seconds(session, active_project(session), positions)
        result = self.automation_edit(target, "add_points", channel=channel, parameter_key=parameter_key,
                                      plugin_id=plugin_id, parameter_id=parameter_id, points=expanded,
                                      checkpoint=checkpoint)
        out = dict(result) if isinstance(result, dict) else {"result": result}
        # Independent read-back of the lane.
        try:
            lane = self.automation_read(target, channel=channel, parameter_key=parameter_key, plugin_id=plugin_id,
                                        parameter_id=parameter_id)
        except (BridgeError, ValueError) as exc:
            lane, out["read_back_error"] = {}, str(exc)
        # The public reader only exposes project_seconds for a qualified time frame.
        from .core.automation import pattern_time_hits
        def project_times(seconds):
            from .core.project_time import map_automation_seconds
            try:
                with self.mailbox.session() as session:
                    project = active_project(session)
                    owner = out.get("channel_id") or out.get("plugin_id")
                    if owner and not owner.startswith(project.id + "."):
                        raise BridgeError("The project changed before automation readback.")
                    return map_automation_seconds(session, project, seconds)
            except (BridgeError, OSError) as exc:
                out["read_back_error"] = str(exc)
                return {}
        hits = pattern_time_hits(want, expanded, out, lane.get("points") or [], project_times)
        def fmt(t):
            if seconds_only or t in exact_seconds:
                from decimal import Decimal
                return f"{Decimal(str(exact_seconds.get(t, t))):f}s"
            return format_tick_position(axis.grid, t)["formatted"] if axis.grid is not None else tick_literal(t)
        out["pattern"] = {
            "groups": len(anchors), "points_per_group": len(points), "points_requested": len(expanded),
            "points_written": len(expanded) if out.get("status") == "applied" else None,
            "points_read_back": hits, "first": fmt(ticks[0]), "last": fmt(ticks[-1]),
            "group_starts": [fmt(a) for a in anchors[:64]] + (["..."] if len(anchors) > 64 else []),
        }
        if source:
            out["pattern"]["followed"] = source
        if overlaps:
            out["pattern"]["note"] = f"{overlaps} group(s) start before the previous group ends; their points interleave."
        if out.get("status") == "applied" and hits != len(expanded):
            out["status"] = "incomplete"
            out["error"] = f"Cubase reported the points written, but only {hits} of {len(expanded)} read back at their positions."
        return out

    @staticmethod
    def _expand_pattern(points: list[AgentAutomationPointInput], offsets, anchors: list[float],
                        axis: TimeAxis, *, seconds_only=False, exact_seconds=None
                        ) -> tuple[list[AgentAutomationPointInput], list[float]]:
        """Keep seconds for explicit time anchors. The ordering axis is ticks unless all times are seconds."""
        expanded: list[AgentAutomationPointInput] = []
        ticks: list[float] = []
        for a in anchors:
            for pt, off in zip(points, offsets):
                sec = a if seconds_only else (exact_seconds or {}).get(a)
                if sec is not None and (off.unit == "s" or off.amount == 0):
                    from decimal import Decimal
                    position = ProjectSeconds(project_seconds=float(Decimal(str(sec)) + Decimal(str(off.amount))))
                    t = position.project_seconds if seconds_only else (
                        a if off.amount == 0 else _automation_tick(position, axis))
                else:
                    t = axis.shift(a, off)
                    position = None
                if t < 0:
                    raise ValueError("Nothing was written: an offset places a point before the project start.")
                ticks.append(t)
                if position is None:
                    position = ProjectTick(project_tick=int(t) if float(t).is_integer() else t)
                expanded.append(pt.model_copy(update={"offset": None, "position": position}))
        return expanded, ticks

    def _follow_anchors(self, follow: Follow, tempo, lo: float | None, hi: float | None,
                        exact_seconds: dict[float, float] | None = None) -> tuple[list[float], dict]:
        """Start ticks of follow.track's audio events / MIDI parts (or notes) inside lo..hi."""
        with self.mailbox.session() as session:
            project = active_project(session)
            with _batch_scope.fresh_reads():
                # One current tree supplies both the track name and every direct child.
                # Native endpoint/geometry requests remain bounded independently of the page.
                rows = checked(session, track_rows_wire(project, "all"))
                track_id = self._resolve_track_id(project, rows, follow.track)
                page = read_arrangement(session, project, [track_id], limit=max(1, len(rows.get("tree") or [])),
                                        track_rows=rows)
                if not page["track_tree_complete"] or page["next_offset"] is not None:
                    raise BridgeError("The arrangement changed while reading the source for automation.")
                items = page["items"]
        starts: list[float] = []
        kinds = set()
        if follow.notes:
            pitch = parse_pitch(follow.pitch) if follow.pitch is not None else None
            parts = [i for i in items if i.get("kind") == "midi_part"]
            if not parts:
                raise ValueError(f"Nothing was written: track {follow.track!r} has no MIDI parts, so it has no notes to follow.")
            for part in parts:
                notes = self.core.read_midi_notes(part["id"], "part")
                for n in notes.get("notes") or []:
                    if n.get("project_start_tick") is not None and (pitch is None or n.get("pitch") == pitch):
                        starts.append(float(n["project_start_tick"]))
            kinds.add("note")
        else:
            for i in items:
                if i.get("kind") == "midi_part" and type(i.get("project_start_tick")) in (int, float):
                    starts.append(float(i["project_start_tick"])); kinds.add("midi_part")
                elif i.get("kind") == "audio_event" and type(i.get("project_start_seconds")) in (int, float):
                    if tempo is None:
                        raise ValueError("Cubase did not report a tempo map, so audio event starts cannot be placed.")
                    sec = float(i["project_start_seconds"])
                    t = float(tempo.seconds_to_tick(sec))
                    if exact_seconds is not None:
                        exact_seconds[t] = sec
                    starts.append(t)
                    kinds.add("audio_event")
        starts = sorted({t for t in starts if (lo is None or t >= lo - 1e-6) and (hi is None or t < hi - 1e-6)})
        return starts, {"track_id": track_id, "kinds": sorted(kinds), "anchors": len(starts)}

    _OFFSET_MAX_DB = 6.0  # top of the Volume fader and of every send level

    _offset_resume_playback = False

    def _automation_offset(self, target, **kwargs) -> dict:
        """Run offset_points; if the edit had to stop playback for a stable automation frame, resume it afterwards
        (also when the edit raised) and say so in the result."""
        self._offset_resume_playback = False
        resumed = None
        try:
            result = self._automation_offset_inner(target, **kwargs)
        finally:
            if self._offset_resume_playback:
                self._offset_resume_playback = False
                with self.mailbox.session() as session:
                    project = active_project(session)
                    resumed = extended_transport(session, "play", expected_root=project.root, project=project).get("playing") is True
        if resumed is not None and isinstance(result, dict):
            result["stopped_to_edit_and_resumed_playback"] = resumed
        return result

    def _automation_offset_inner(
        self,
        target: Literal["channel_volume", "plugin_parameter", "channel_lane"],
        *,
        channel: str | None,
        parameter_key: ChannelAutoKey | None,
        plugin_id: str | None,
        parameter_id: int | None,
        delta: float | None,
        scale: float | None,
        start: AutomationPositionSpec | None,
        end: AutomationPositionSpec | None,
        point_ids: list[str] | None,
        expected_revision: str | None,
        checkpoint: Callable[[], None] | None,
    ) -> dict:
        """Shift and/or scale existing points (new = old * scale + delta), positions and curve shapes kept.

        Units: dB for Volume/send lanes (-inf points stay -inf; top +6 dB), 0..1 for pan and plugin parameters.
        Out-of-range results are clamped and reported. Channel lanes: one native batch per 32 points; plugin lanes:
        the same. Several batches are rolled back (old values written back) when a later batch fails."""
        if delta is None and scale is None:
            raise ValueError("action='offset_points' needs delta and/or scale (new = old * scale + delta).")
        for label, value in (("delta", delta), ("scale", scale)):
            if value is not None and (type(value) not in (int, float) or not math.isfinite(value)):
                raise ValueError(f"{label} must be a finite number.")
        mult, add = float(1.0 if scale is None else scale), float(0.0 if delta is None else delta)
        if target == "channel_volume":
            target, parameter_key = "channel_lane", "volume"
        gain = target == "channel_lane" and parameter_key not in ("pan", "mute")
        if target == "channel_lane" and parameter_key == "mute":
            raise ValueError("Mute points are on/off; change them with edit_point instead of offset_points.")
        with self.mailbox.session() as session:
            project = active_project(session)
            lo = hi = None
            if start is not None or end is not None:
                spec = [p for p in (start, end) if p is not None]
                secs = map_musical_positions_to_seconds(session, project, [_automation_position(p) for p in spec])
                lo = secs[0] if start is not None else None
                hi = secs[-1] if end is not None else None
            if target == "channel_lane":
                if channel is None or parameter_key is None:
                    raise ValueError("target='channel_lane' requires channel and parameter_key.")
                ch_id = self._resolve_channel_id(session, project, channel)
                lane, self._offset_resume_playback = self._stable_channel_lane(session, project, ch_id, parameter_key,
                                                                               gain, checkpoint)
                if not lane.get("lane_present"):
                    raise ValueError(f"No {parameter_key} automation lane on this channel yet; add points first.")
                rows = [(str(p["point_id"]), float(p["context_scalar_time"]),
                         float(p["linear_gain"] if gain else p["native_float_value"])) for p in lane.get("points") or []]
            else:
                if plugin_id is None or parameter_id is None:
                    raise ValueError("target='plugin_parameter' requires plugin_id and parameter_id.")
                lane = read_plugin_automation_points(session, project, plugin_id, parameter_id)
                if expected_revision is not None and lane["revision"] != expected_revision:
                    raise BridgeError("The plugin automation lane changed. Read it again before offset_points.")
                rows = [(p["id"], float(p["project_seconds"]), float(p["normalized"])) for p in lane["points"]]
            chosen = [r for r in rows if (lo is None or r[1] >= lo - 1e-9) and (hi is None or r[1] <= hi + 1e-9)
                      and (not point_ids or r[0] in point_ids)]
            if not chosen:
                raise ValueError("No automation points in the requested range.")
            plan: dict[str, float] = {}
            old: dict[str, float] = {}
            clamped: list[str] = []
            kept_inf: list[str] = []
            for pid, _, value in chosen:
                if gain:
                    if value <= 0.0:
                        kept_inf.append(pid)
                        continue
                    want = linear_to_db(value) * mult + add
                    if want > self._OFFSET_MAX_DB:
                        want, _ = self._OFFSET_MAX_DB, clamped.append(pid)
                    new = db_to_linear(want)
                else:
                    want = value * mult + add
                    if not 0.0 <= want <= 1.0:
                        want, _ = min(1.0, max(0.0, want)), clamped.append(pid)
                    new = want
                plan[pid], old[pid] = new, value
            summary = {"points_in_range": len(chosen), "clamped_point_ids": clamped, "clamped_count": len(clamped),
                       "negative_infinity_kept": kept_inf, "formula": f"new = old * {mult:g} + {add:g}",
                       "unit": "db" if gain else "normalized"}
            if not plan:
                return {"status": "no_change", **summary}
            if target == "channel_lane":
                result = self._offset_channel_batches(session, project, ch_id, parameter_key, plan, old, gain, checkpoint,
                                                      first_preview=lane.get("_preview"))
            else:
                result = self._offset_plugin_batches(session, project, plugin_id, parameter_id, plan, old,
                                                       checkpoint, expected_revision=lane["revision"])
            result.update(summary)
            return result

    @staticmethod
    def _stable_channel_lane(session, project, ch_id: str, key: str, gain: bool, checkpoint) -> tuple[dict, bool]:
        """Read a channel lane with its complete point frame. Blind r27: during playback Cubase may not give a stable
        frame (two captures differ); the inspect rows then lack linear_gain (KeyError). Retry briefly; if playback keeps
        it unstable, stop, read, and let the caller resume playback after the edit. Returns (lane, resume_playback)."""
        def complete(lane: dict) -> bool:
            pts = lane.get("points") or []
            return not lane.get("lane_present") or all(("linear_gain" in p) if gain else ("native_float_value" in p)
                                                       for p in pts)
        # Performance: one preview answers it when the lane exists with a stable frame; its tokens are reused by the
        # first edit batch (lane['_preview']), so the edit does not preview the same lane again.
        prev = preview_channel_lane(session, project, ch_id, key)
        if prev is not None:
            lane = lane_from_preview(ch_id, key, prev)
            if complete(lane):
                return {**lane, "_preview": prev}, False
        for attempt in range(4):
            lane = read_channel_automation_lane(session, project, ch_id, key, include_preview=True)
            if complete(lane):
                return lane, False
            time.sleep(0.15)
        try:
            playing = bool(read_native_transport(session).get("playing"))
        except (BridgeError, KeyError, TypeError):
            playing = False
        if playing:
            extended_transport(session, "stop", checkpoint=checkpoint, expected_root=project.root, project=project)
            lane = read_channel_automation_lane(session, project, ch_id, key, include_preview=True)
            if complete(lane):
                return lane, True
            extended_transport(session, "play", checkpoint=checkpoint, expected_root=project.root, project=project)
        raise BridgeError(f"Nothing was written: Cubase did not return a stable {key} automation frame for this channel "
                          "(read it again with automation_read, then retry).")

    @staticmethod
    def _offset_channel_batches(session: MailboxSession, project: Project, ch_id: str, key: ChannelAutoKey,
                                plan: dict[str, float], old: dict[str, float], gain: bool,
                                checkpoint: Callable[[], None] | None, first_preview: dict | None = None) -> dict:
        def ops(values: dict[str, float], ids: Sequence[str]) -> list[ChannelAutoPointOp]:
            return [ChannelAutoPointOp(action="set_value", point_id=pid,
                                       **({"linear_gain": values[pid]} if gain else {"normalized": values[pid]}))
                    for pid in ids]

        done: list[tuple[str, ...]] = []
        steps: list[dict] = []
        for batch in batched(list(plan), 32):
            res = mutate_channel_automation_points(session, project, ch_id, key, ops(plan, batch), checkpoint=checkpoint,
                                                   **({"first_preview": first_preview} if first_preview else {}))
            first_preview = None
            steps.append({k: res.get(k) for k in ("status", "request_id", "error")})
            if res.get("status") != "applied":
                rolled = [mutate_channel_automation_points(session, project, ch_id, key, ops(old, b), checkpoint=checkpoint)
                          for b in reversed(done)]
                return {"status": "incomplete", "error": res.get("error") or "Cubase did not verify the new point values.",
                        "batches": steps, "rolled_back": all(r.get("status") == "applied" for r in rolled),
                        "rollback_request_ids": [r.get("request_id") for r in rolled]}
            done.append(batch)
        return {"status": "applied", "changed_point_ids": list(plan), "batches": steps, "undo_steps": len(done)}

    @staticmethod
    def _offset_plugin_batches(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int,
                               plan: dict[str, float], old: dict[str, float],
                               checkpoint: Callable[[], None] | None, *, expected_revision: str | None = None) -> dict:
        res = set_plugin_automation_values(session, project, plugin_id, parameter_id, plan, checkpoint=checkpoint,
                                           expected_revision=expected_revision)
        applied = [b for b in res.get("batches", []) if b.get("status") == "applied"]
        out = {"status": res["status"], "changed_point_ids": res.get("changed_point_ids", []),
               "batches": [{k: b.get(k) for k in ("status", "request_id", "error")} for b in res.get("batches", [])],
               "undo_steps": res.get("undo_steps", len(applied)), "points": res.get("points"), "revision": res.get("revision")}
        if res["status"] != "applied" and res["status"] != "no_change":
            out["error"] = res.get("error")
            for field in ("failed_batch_outcome", "not_attempted_point_ids", "unconfirmed_point_ids", "result_unknown"):
                if field in res:
                    out[field] = res[field]
            if applied:
                # Preserve the legacy offset rollback only if the exact last confirmed
                # revision is still current. Never overwrite manual or uncertain edits.
                revision = applied[-1].get("revision")
                out["rolled_back"] = False
                if revision and res.get("failed_batch_outcome") == "not_submitted" and not res.get("result_unknown"):
                    undo = {pid: old[pid] for pid in res.get("changed_point_ids", [])}
                    try:
                        back = set_plugin_automation_values(session, project, plugin_id, parameter_id, undo,
                                                            expected_revision=revision, checkpoint=checkpoint)
                        out["rolled_back"] = back["status"] == "applied"
                    except (BridgeError, ValueError) as exc:
                        out["rollback_error"] = str(exc)
        return out

    def _automation_edit(
        self,
        target: Literal["channel_volume", "plugin_parameter", "channel_lane"],
        action: Literal["ensure_lane", "add_points", "edit_point", "delete_points", "set_curve"],
        *,
        channel: str | None = None,
        parameter_key: ChannelAutoKey | None = None,
        plugin_id: str | None = None,
        parameter_id: int | None = None,
        points: list[AgentAutomationPointInput] | None = None,
        point_id: str | None = None,
        point_ids: list[str] | None = None,
        position: AutomationPositionSpec | None = None,
        normalized: float | None = None,
        db: float | Literal["negative_infinity"] | None = None,
        linear_gain: float | None = None,
        curve_shape: ChannelAutoCurveShape | None = None,
        bezier_xyw: tuple[float, float, float] | None = None,
        expected_revision: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        if target == "channel_volume" and (
            action == "set_curve" or (
                action == "add_points" and any(
                    point.curve_shape is not None or point.bezier_xyw is not None for point in (points or [])
                )
            )
        ):
            target, parameter_key = "channel_lane", "volume"
        with self.mailbox.session() as session:
            project = active_project(session)

            if target == "channel_lane":
                if channel is None or parameter_key is None:
                    raise ValueError("target='channel_lane' requires channel and parameter_key (volume, pan, mute, send0_level..send7_level).")
                ch_id = self._resolve_channel_id(session, project, channel)
                if action == "set_curve":
                    if not point_id or curve_shape is None:
                        raise ValueError("action='set_curve' requires point_id and curve_shape ('step'|'hold'|'linear'|'ramp'|'bezier').")
                    return edit_channel_automation_curve(
                        session,
                        project,
                        ch_id,
                        parameter_key,
                        point_id,
                        curve_shape,
                        bezier_xyw=bezier_xyw,
                        checkpoint=checkpoint,
                    )
                if action == "ensure_lane":
                    self._refuse_sampler_lane_creation(session, project, ch_id, parameter_key)
                    if project.supports("ensure_channel_automation_lane"):
                        return ensure_channel_automation_lane(session, project, ch_id, parameter_key, checkpoint)
                    if parameter_key == "volume":
                        return dict(ensure_volume_automation_lane(session, project, ch_id, checkpoint))
                    raise BridgeError(
                        f"Creating a missing {parameter_key!r} automation lane requires ensure_channel_automation_lane (1c8a+ build)."
                    )
                if action == "add_points":
                    if not points:
                        raise ValueError("action='add_points' requires a non-empty points list.")
                    stock_value = parameter_key in ("pan", "mute")
                    values = []
                    for pt in points:
                        if stock_value:
                            if pt.normalized is None or pt.db is not None or pt.linear_gain is not None:
                                raise ValueError("Pan/Mute automation requires normalized, without db or linear_gain.")
                            validate_channel_automation_normalized(parameter_key, pt.normalized)
                            values.append(pt.normalized)
                        else:
                            if pt.normalized is not None:
                                raise ValueError("Volume and send automation use db or linear_gain.")
                            gain = self._resolve_volume_gain(pt.db, pt.linear_gain)
                            validate_channel_automation_gain(parameter_key, gain)
                            values.append(gain)
                        if pt.curve_shape is not None or pt.bezier_xyw is not None:
                            validate_channel_automation_curve(pt.curve_shape, pt.bezier_xyw)
                    if any(pt.curve_shape is not None for pt in points) and not supports_channel_automation_curve_edit(project):
                        raise BridgeError("The loaded Cubase bridge does not support edit_channel_automation_curve (requires 10c8+ Ticket 1 build).")
                    parsed_pos_list = [_automation_write_position(pt.position) for pt in points]
                    grid = (ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
                            if any(isinstance(p, Position) for p in parsed_pos_list) else None)
                    want_curves: list[tuple[AgentAutomationPointInput, float]] = []
                    ticks_used: list[int | None] | None = None
                    if not any(pt.curve_shape is not None for pt in points):
                        from .core.midi_caps import engine53
                        if engine53(project):
                            # B8 translates just the individual fields ending in "t".
                            raw_ticks = [None if isinstance(p, ProjectSeconds) else resolve_tick(p, grid)
                                         for p in parsed_pos_list]
                            if all(tk is None or (type(tk) is int and 0 <= tk <= 4_000_000_000_000) for tk in raw_ticks):
                                ticks_used = raw_ticks
                    if ticks_used is not None:
                        ops = [
                            ChannelAutoPointOp(action="add", tick=tk,
                                               seconds=p.project_seconds if isinstance(p, ProjectSeconds) else None,
                                               normalized=value if stock_value else None,
                                               linear_gain=None if stock_value else value)
                            for tk, p, value in zip(ticks_used, parsed_pos_list, values, strict=True)
                        ]
                    else:
                        secs = map_musical_positions_to_seconds(session, project, parsed_pos_list, grid=grid)
                        want_curves = [(pt, sec) for pt, sec in zip(points, secs, strict=True) if pt.curve_shape is not None]
                        if want_curves:
                            counts = Counter(secs)
                            if any(counts[sec] != 1 for _, sec in want_curves):
                                raise ValueError("Each curved automation point requires a unique requested position.")
                        ops = [
                            ChannelAutoPointOp(action="add", seconds=sec,
                                               normalized=value if stock_value else None,
                                               linear_gain=None if stock_value else value)
                            for sec, value in zip(secs, values, strict=True)
                        ]
                    # Performance: one preview proves an existing lane and its tokens serve the edit (no inspect, no
                    # second preview); only when it does not, the inspect decides whether the lane is missing.
                    preview = preview_channel_lane(session, project, ch_id, parameter_key)
                    lane_info = ({"lane_present": True} if preview is not None else
                                 read_channel_automation_lane(session, project, ch_id, parameter_key, include_preview=False))
                    lane_auto_created = False
                    if not lane_info["lane_present"]:
                        # Blind r27 rule 'do what was meant': a missing Pan/Mute lane is created like a volume lane.
                        if stock_value and not supports_channel_automation_lane_create(project):
                            raise ValueError("Pan/Mute automation requires an existing lane; use ensure_lane first.")
                        self._refuse_sampler_lane_creation(session, project, ch_id, parameter_key)
                        if not stock_value:
                            verify_channel_automation_add_gains(session, project, values)
                        if supports_channel_automation_lane_create(project):
                            ensured = ensure_channel_automation_lane(session, project, ch_id, parameter_key, checkpoint)
                        elif parameter_key == "volume" and project.supports("ensure_channel_volume_automation_lane"):
                            ensured = dict(ensure_volume_automation_lane(session, project, ch_id, checkpoint))
                        else:
                            raise BridgeError(f"The loaded bridge cannot create the missing {parameter_key!r} automation lane.")
                        if ensured.get("status") not in ("created", "already_present"):
                            return ensured
                        lane_auto_created = ensured["status"] == "created"
                    res = mutate_channel_automation_points(
                        session, project, ch_id, parameter_key, ops,
                        capture_additions=bool(want_curves), checkpoint=checkpoint,
                        **({"first_preview": preview} if preview else {}),
                    )
                    if lane_auto_created:
                        res["lane_auto_created"] = True

                    added = res.pop("added_points", {})
                    proven = res.pop("addition_provenance", False)
                    if want_curves and res.get("status") != "incomplete":
                        from .adapters.automation_ops import bind_added_curves
                        try:
                            bindings = bind_added_curves(session, project, ops, res, added, proven)
                        except (BridgeError, OSError) as exc:
                            res.update(status="incomplete", error=f"Points added, but the project time map was not confirmed: {exc}")
                            return res
                        shape_plan: list[tuple[AgentAutomationPointInput, str]] = []
                        for pt, sec in want_curves:
                            pid = bindings.get(sec) if bindings else None
                            if pid is None:
                                res.update(status="incomplete",
                                           error="Cubase did not bind a newly added automation point at its exact requested position.")
                                return res
                            row = added[pid]
                            actual = row["context_scalar_time"]
                            if actual != sec:
                                res.setdefault("canonical_times", []).append({
                                    "point_id": pid, "requested_project_seconds": sec,
                                    "project_seconds": actual, "project_tick": row.get("project_tick"),
                                    "exact_requested_seconds": False})
                            shape_plan.append((pt, pid))

                        frame = res.get("frame")
                        curves_applied: list[dict] = []
                        res["curves_applied"] = curves_applied
                        observed_frame = {}
                        for pt, pid in shape_plan:
                            # Never reuse an earlier receipt when this operation omits its observed frame.
                            observed_frame.clear()
                            if not isinstance(frame, str) or not frame:
                                res.update(status="incomplete", error="The new automation lane frame could not be verified.")
                                break
                            assert pt.curve_shape is not None
                            try:
                                cres = edit_channel_automation_curve(
                                    session,
                                    project,
                                    ch_id,
                                    parameter_key,
                                    pid,
                                    pt.curve_shape,
                                    bezier_xyw=pt.bezier_xyw,
                                    expected_frame=frame,
                                    observed_frame=observed_frame,
                                    checkpoint=checkpoint,
                                )
                            except BridgeError as exc:
                                res.update(status="incomplete", error=str(exc))
                                break
                            curves_applied.append(cres)
                            if cres.get("status") not in ("applied", "no_change"):
                                res["status"] = "incomplete"
                                res["error"] = cres.get("error") or f"Added points, but curve shape failed on point {pid}."
                                break
                            frame = cres.get("frame")
                        # The point insertion frame predates every shape operation. Reuse the
                        # last independently captured native rows, including linear no-ops.
                        res["curve_frame_confirmed"] = False
                        if (res.get("status") == "applied" and observed_frame and frame
                                and observed_frame.get("frame") == frame):
                            from .adapters.automation_ops import final_channel_curve_rows
                            refreshed = final_channel_curve_rows(res.get("points", []), observed_frame["points"])
                            if refreshed is not None:
                                res.update(frame=frame, points=refreshed, curve_frame_confirmed=True)
                            else:
                                res.update(status="incomplete", error="The final curve frame changed point identity or values.")
                        if not res["curve_frame_confirmed"]:
                            # A legacy receipt can still verify an individual setter without a new full lane.
                            res["points_scope"] = "before_curve_edits"
                    # Performance: report (and switch on) the track's automation Read in this same session instead
                    # of a second session that re-reads status, project and mixer (automation_edit skips it then).
                    res["automation_read_write"] = self._channel_automation_rw(
                        session, project, ch_id, enable_read=res.get("status") == "applied", checkpoint=checkpoint)
                    from .core.automation_receipt import annotate_positions
                    return annotate_positions(res, grid)
                if action == "delete_points":
                    if not point_ids:
                        raise ValueError("action='delete_points' requires point_ids.")
                    ops = [ChannelAutoPointOp(action="delete", point_id=pid) for pid in point_ids]
                    return mutate_channel_automation_points(session, project, ch_id, parameter_key, ops, checkpoint=checkpoint)
                if action == "edit_point":
                    if not point_id:
                        raise ValueError("action='edit_point' requires point_id.")
                    sec_val: float | None = None
                    tick_val: int | None = None
                    if position is not None:
                        parsed_pos = _automation_write_position(position)
                        from .core.midi_caps import engine53
                        if engine53(project) and not isinstance(parsed_pos, ProjectSeconds):
                            grid = (ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
                                    if isinstance(parsed_pos, Position) else None)
                            tk = resolve_tick(parsed_pos, grid)
                            if type(tk) is int and 0 <= tk <= 4_000_000_000_000:
                                tick_val = int(tk)
                        if tick_val is None:
                            sec_val = map_musical_positions_to_seconds(session, project, [parsed_pos])[0]
                    stock_value = parameter_key in ("pan", "mute")
                    if stock_value:
                        if db is not None or linear_gain is not None:
                            raise ValueError("Pan/Mute automation uses normalized, not db or linear_gain.")
                        if normalized is not None:
                            validate_channel_automation_normalized(parameter_key, normalized)
                        value_args = {"normalized": normalized} if normalized is not None else {}
                    else:
                        if normalized is not None:
                            raise ValueError("Volume and send automation use db or linear_gain, not normalized.")
                        value_args = ({"linear_gain": self._resolve_volume_gain(db, linear_gain)}
                                      if db is not None or linear_gain is not None else {})
                    pos_args = {"tick": tick_val} if tick_val is not None else ({"seconds": sec_val} if sec_val is not None else {})
                    if pos_args and value_args:
                        op = ChannelAutoPointOp(action="move_and_set", point_id=point_id, **pos_args, **value_args)
                    elif pos_args:
                        op = ChannelAutoPointOp(action="move", point_id=point_id, **pos_args)
                    elif value_args:
                        op = ChannelAutoPointOp(action="set_value", point_id=point_id, **value_args)
                    else:
                        raise ValueError("action='edit_point' requires position and/or a lane value.")
                    return mutate_channel_automation_points(session, project, ch_id, parameter_key, [op], checkpoint=checkpoint)
                raise ValueError(f"Unsupported automation action: {action!r}.")

            if target == "channel_volume":
                if channel is None:
                    raise ValueError("target='channel_volume' requires channel (ID, track ID, or name).")
                ch_id = self._resolve_channel_id(session, project, channel)
                if action == "ensure_lane":
                    # Blind d2-b31: the Volume-only lane op takes Audio channels only (exact_live_Audio_owner_required_
                    # no_name_join on an Instrument/Group/FX channel). The general channel lane op covers every kind.
                    if supports_channel_automation_lane_create(project):
                        return ensure_channel_automation_lane(session, project, ch_id, "volume", checkpoint)
                    return dict(ensure_volume_automation_lane(session, project, ch_id, checkpoint))
                if action == "add_points":
                    if not points:
                        raise ValueError("action='add_points' requires a non-empty points list.")
                    inserts = []
                    for pt in points:
                        gain = self._resolve_volume_gain(pt.db, pt.linear_gain)
                        inserts.append(VolumePointInsert(position=_automation_write_position(pt.position), linear_gain=gain))
                    return dict(add_volume_automation_points(session, project, ch_id, inserts, checkpoint=checkpoint))
                if action == "delete_points":
                    if not point_ids:
                        raise ValueError("action='delete_points' requires point_ids.")
                    return dict(delete_volume_automation_points(session, project, ch_id, point_ids, checkpoint=checkpoint))
                if action == "edit_point":
                    if not point_id:
                        raise ValueError("action='edit_point' requires point_id.")
                    rev = expected_revision or read_automation_points(session, project, ch_id)["revision"]
                    parsed_pos = _automation_write_position(position) if position is not None else None
                    gain = self._resolve_volume_gain(db, linear_gain) if (db is not None or linear_gain is not None) else None
                    grid = (
                        ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
                        if isinstance(parsed_pos, Position)
                        else None
                    )
                    edit = AutomationPointEdit(id=point_id, expected_revision=rev, position=parsed_pos, linear_gain=gain)
                    return dict(edit_automation_point(session, project, ch_id, edit, grid, checkpoint))

            # Plugin parameter automation: Insert (<channel>.insert.<slot>...) or Instrument (<channel>.instrument.0...)
            if plugin_id is None or parameter_id is None:
                raise ValueError("target='plugin_parameter' requires plugin_id and parameter_id.")
            try:
                result = self._plugin_automation_edit(
                    session, project, action, plugin_id, parameter_id, points=points, point_id=point_id,
                    point_ids=point_ids, position=position, normalized=normalized, curve_shape=curve_shape,
                    bezier_xyw=bezier_xyw, expected_revision=expected_revision, checkpoint=checkpoint)
            except (PreWriteRefusal, BridgeError) as exc:
                better = self._plugin_lane_error(session, project, plugin_id, parameter_id, exc)
                if better is exc:
                    raise
                raise better from exc
            if action == "ensure_lane" and result.get("status") == "incomplete" and result.get("outcome") == "not_submitted":
                if ".strip." in plugin_id and "Insert_or_Instrument" in str(result.get("error")):
                    result["error"] = ("Nothing was written: Channel Strip automation needs the deploy-19 bridge "
                                       f"(build 4a386bd95e21367e or later). (native: {result.get('error')})")
                    return result
                problem = self._plugin_parameter_problem(session, project, plugin_id, parameter_id)
                if problem:
                    result["error"] = f"{problem} (native: {result.get('error')})"
            # Points only play back while the track's automation Read is on (Cubase's own mouse edits switch it on).
            wrote_points = action in ("add_points", "edit_point", "set_curve") and result.get("status") == "applied"
            result["automation_read_write"] = self._plugin_automation_rw(
                session, project, plugin_id, enable_read=wrote_points, checkpoint=checkpoint)
            return result

    def _plugin_automation_edit(
        self, session: MailboxSession, project: Project,
        action: Literal["ensure_lane", "add_points", "edit_point", "delete_points", "set_curve"],
        plugin_id: str, parameter_id: int, *, points: list[AgentAutomationPointInput] | None, point_id: str | None,
        point_ids: list[str] | None, position: AutomationPositionSpec | None, normalized: float | None,
        curve_shape: ChannelAutoCurveShape | None, bezier_xyw: tuple[float, float, float] | None,
        expected_revision: str | None, checkpoint: Callable[[], None] | None,
    ) -> dict:
        """One plugin-parameter automation action through core.automation (same engines for Insert and Instrument)."""
        # Measured live on deploy 18: a 'step'/'hold' shape on a plugin lane reads back but is neither played (the
        # segment ramps linearly) nor saved (it reopens as 'linear'). Refuse it before any write.
        if action == "set_curve" and curve_shape in ("step", "hold"):
            # Deploy 33: plugin lanes do not keep a 'step'/'hold' shape (measured deploy 18: played and saved as a ramp),
            # so do what was meant - hold this point's value until just before the next point - with a paired point.
            if not point_id:
                raise ValueError("action='set_curve' requires point_id and curve_shape.")
            lane = read_plugin_automation_points(session, project, plugin_id, parameter_id)
            pts = sorted((pt for pt in lane["points"] if type(pt.get("project_seconds")) in (int, float)),
                         key=lambda pt: pt["project_seconds"])
            idx = next((i for i, pt in enumerate(pts) if pt.get("id") == point_id), None)
            if idx is None:
                raise ValueError(f"No point {point_id!r} on this lane; read it with automation_read(target='plugin_parameter', ...).")
            if idx == len(pts) - 1:
                return {"status": "no_change", "plugin_id": plugin_id, "parameter_id": parameter_id, "point_id": point_id,
                        "note": "This is the last point: its value already holds to the end, so a step changes nothing."}
            here, nxt = pts[idx], pts[idx + 1]
            _, tempo = read_grid_and_tempo(session, project)
            if tempo is None:
                raise BridgeError("Cubase did not report a tempo map, so the hold point cannot be placed.")
            t_here = tempo.seconds_to_tick(float(here["project_seconds"]))
            t_next = tempo.seconds_to_tick(float(nxt["project_seconds"]))
            hold = round(max(t_here + 1, t_next - 10))
            if hold >= t_next:
                return {"status": "no_change", "plugin_id": plugin_id, "parameter_id": parameter_id, "point_id": point_id,
                        "note": "The next point is less than a tick away: the change is already a jump."}
            out = dict(add_plugin_automation_points(
                session, project, plugin_id, parameter_id, lane["revision"],
                [PluginAutomationPointInsert(position=ProjectTick(project_tick=hold), normalized=float(here["normalized"]))],
                checkpoint=checkpoint))
            out["shape_emulation"] = {"requested": curve_shape, "point_id": point_id, "hold_point_tick": hold,
                                      "note": ("Plugin lanes keep no step shape, so a point with this point's value was "
                                               "added 10 ticks before the next point: the value holds, then jumps.")}
            return out
        if action == "set_curve":
            if not point_id or curve_shape is None:
                raise ValueError("action='set_curve' requires point_id and curve_shape.")
            return dict(edit_plugin_automation_curve(
                session, project, plugin_id, parameter_id, point_id, curve_shape,
                bezier_xyw=bezier_xyw, expected_revision=expected_revision, checkpoint=checkpoint,
            ))
        if action == "ensure_lane":
            return dict(ensure_plugin_automation_lane(session, project, plugin_id, parameter_id, checkpoint))
        if action == "delete_points":
            if not point_ids:
                raise ValueError("action='delete_points' requires point_ids.")
            return dict(delete_plugin_automation_points(
                session, project, plugin_id, parameter_id, point_ids,
                expected_revision=expected_revision, checkpoint=checkpoint,
            ))
        if action == "add_points":
            if not points:
                raise ValueError("action='add_points' requires points with position and normalized (0..1).")
            inserts_p = []
            by_option = self._option_values(session, project, plugin_id, parameter_id,
                                            list(dict.fromkeys(pt.option for pt in points if pt.option is not None)))
            for pt in points:
                value = by_option[pt.option] if pt.option is not None else pt.normalized
                if value is None:
                    raise ValueError("Plugin automation points require normalized value (0.0..1.0) or, on a "
                                     "switch/choice parameter, option (its name).")
                inserts_p.append(
                    PluginAutomationPointInsert(
                        position=_automation_write_position(pt.position), normalized=value,
                        curve_shape=pt.curve_shape, bezier_xyw=pt.bezier_xyw,
                    )
                )
            emulation = None
            if any(pt.curve_shape in ("step", "hold") for pt in inserts_p):
                # Constraint audit (user feedback after r29): plugin lanes do not keep step/hold (measured deploy 18),
                # so do what the model meant - a jump - with a hold point just before the next point, and say so.
                grid = tempo = None
                if any(isinstance(pt.position, ProjectSeconds) for pt in inserts_p):
                    grid, tempo = read_grid_and_tempo(session, project)
                elif any(isinstance(pt.position, Position) for pt in inserts_p):
                    grid = ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
                axis = TimeAxis(grid, tempo)
                rows = [(_automation_tick(pt.position, axis), pt.normalized, pt.curve_shape, pt.bezier_xyw, pt.position)
                        for pt in inserts_p]
                rows, emulation = _emulate_plugin_steps(rows)
                inserts_p = [PluginAutomationPointInsert(position=source[0] if source else ProjectTick(project_tick=t),
                                                         normalized=v, curve_shape=shape, bezier_xyw=bez)
                             for t, v, shape, bez, *source in rows]
            lane_created = None
            if expected_revision:
                rev = expected_revision
            else:
                try:
                    rev = read_plugin_automation_points(session, project, plugin_id, parameter_id)["revision"]
                except (PreWriteRefusal, BridgeError) as exc:
                    if "range_not_observed" in str(exc):
                        raise BridgeError(_STEPPED_POINTS_TEXT) from exc
                    if not self._plugin_lane_missing(session, project, plugin_id, parameter_id, exc):
                        raise
                    from .core.midi_caps import engine53
                    steps = None if engine53(project) else self._plugin_step_count(session, project, plugin_id, parameter_id)
                    if steps:  # d54.1 A1: build 53+ writes stepped points (lane reader/write check know steps)
                        # Blind d5 (52.1): the lane of a stepped parameter can be created, but no point can be written
                        # to it on this bridge (native build 53 adds that). Refuse before creating anything.
                        raise ValueError(
                            f"Nothing was written: parameter {parameter_id} is a stepped (switch/choice) parameter "
                            f"({steps + 1} positions). This Cubase bridge writes automation points only on continuous "
                            "parameters, so no lane was created. Set its value with plugin_parameters_set, draw the "
                            "points in Cubase, or automate a continuous parameter.")
                    # A new lane is itself an edit. Resolve competing curved points before creating it.
                    if len(inserts_p) > 1 and any(p.curve_shape is not None for p in inserts_p):
                        keys = map_musical_positions_to_seconds(session, project, [p.position for p in inserts_p])
                        counts = Counter(keys)
                        if any(p.curve_shape is not None and counts[t] != 1
                               for p, t in zip(inserts_p, keys, strict=True)):
                            raise ValueError("Each curved automation point requires a unique requested position.")
                    # Constraint audit: adding points to a parameter without a lane means "create it" - do it
                    # (verified by ensure_lane's own readback) and report it, instead of refusing.
                    lane_created = dict(ensure_plugin_automation_lane(session, project, plugin_id, parameter_id, checkpoint))
                    if lane_created.get("status") not in ("created", "already_present"):
                        err = str(lane_created.get("error") or "")
                        if "range_not_observed" in err and lane_created.get("creation_observation_id"):
                            # Live d33 (kHs Gain 'Bypass', step_count 1): build 32 creates the lane of a stepped
                            # parameter, but Cubase's point reader/writer path still takes only continuous values.
                            return self._lane_only(lane_created, (
                                "No points were added: Cubase created the automation lane for this parameter (request "
                                f"{lane_created.get('creation_observation_id')}), but this is a stepped (switch/choice) "
                                "parameter and the point reader of this Cubase bridge reads only continuous parameters "
                                f"({err}). Draw these points in Cubase, or automate a continuous parameter."))
                        return {**lane_created, "error": "Nothing was added: creating the missing automation lane "
                                f"failed ({err})."}
                    try:
                        rev = read_plugin_automation_points(session, project, plugin_id, parameter_id)["revision"]
                    except BridgeError as exc:
                        if "range_not_observed" not in str(exc):
                            raise
                        return self._lane_only(lane_created, "No points were added. " + _STEPPED_POINTS_TEXT)
            out = dict(
                add_plugin_automation_points(session, project, plugin_id, parameter_id, rev, inserts_p, checkpoint=checkpoint)
            )
            # Constraint audit 2 (item 8): core.automation writes in batches of 32 (one history entry each, each
            # read back); report the counts so a stopped later batch is never presented as the whole call.
            out.update(plugin_add_summary(out, len(inserts_p)))
            if by_option:
                out["resolved_options"] = by_option
            if emulation:
                out["shape_emulation"] = emulation
            if lane_created:
                out["lane_created"] = {k: lane_created[k] for k in ("status", "request_id", "lane_id") if k in lane_created}
            return out
        if action == "edit_point":
            if not point_id:
                raise ValueError("action='edit_point' requires point_id.")
            rev = expected_revision or read_plugin_automation_points(session, project, plugin_id, parameter_id)["revision"]
            parsed_pos = _automation_write_position(position) if position is not None else None
            grid = (
                ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
                if isinstance(parsed_pos, Position)
                else None
            )
            edit_p = PluginAutomationPointEdit(
                id=point_id, expected_revision=rev, position=parsed_pos, normalized=normalized
            )
            return dict(edit_plugin_automation_point(session, project, plugin_id, parameter_id, edit_p, grid, checkpoint))
        raise ValueError(f"Unsupported automation action: {action!r}.")

    # ---- Media, SMF File I/O, WAV Verification & Audio Import ------------

    def track_preset(self, action: str = "search", *, preset=None, roots=None, query="", preview=False,
                     offset=0, limit=20, track_ids=None, channel_ids=None, job_id=None,
                     timeout=15., checkpoint=None) -> dict:
        """Search local files or load one or more new track sets via Cubase MediaBay."""
        from .adapters.track_preset_ops import exchange
        return exchange(self, action, preset=preset, roots=roots, query=query, preview=preview, offset=offset,
                        limit=limit, track_ids=track_ids, channel_ids=channel_ids, job_id=job_id,
                        timeout=timeout, checkpoint=checkpoint)

    def expression_map(
        self, action: str = "read", *, file_path: str | None = None,
        slots=None, edits=None, output_path: str | None = None, in_place: bool = False,
        source_sha256: str | None = None, track_delay_ms: float | None = None,
        note_shift_ms: float | None = None, checkpoint=None,
    ) -> dict:
        """File readback and setup-window observation are separate from an active track binding."""
        if action in ("setup_state", "open_setup"):
            if (in_place or any(v is not None for v in (file_path, slots, edits, output_path, source_sha256,
                                                        track_delay_ms, note_shift_ms))):
                raise ValueError("Use read/preview/edit for a map file. setup_state/open_setup take no file or slot options.")
            from .adapters.expression_setup import setup
            return setup(self, open_window=action == "open_setup", checkpoint=checkpoint)
        from .core.expression_map import exchange
        return exchange(action=action, file_path=file_path, slots=slots, edits=edits,
                        output_path=output_path, in_place=in_place, source_sha256=source_sha256,
                        track_delay_ms=track_delay_ms, note_shift_ms=note_shift_ms, checkpoint=checkpoint)

    def midi_file_io(
        self,
        action: Literal["export_part", "import_into_part"],
        file_path: str,
        *,
        part: str | None = None,
        position: PositionSpec | None = None,
        source_track: int = 0,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Headless single-part SMF export (Type 0 480 PPQN) or single-track SMF import into an unshared MIDI Part (f994+)."""
        with self.mailbox.session() as session:
            project = active_project(session)
            if action == "export_part":
                _, all_parts = current_midi_parts(session)
                target_part = self._resolve_part(session, project, all_parts, part)
                return export_midi_part_smf(session, target_part, file_path, checkpoint)
            if position is None:
                raise ValueError("action='import_into_part' requires position, where the file's first beat lands "
                             "(musical 'bar:beat' such as '5:1', or 'tick:960'); the part must already "
                             "exist (part ID from arrangement_read or part_create).")
            parsed_pos = parse_musical_position(position)
            rows, grid = project_track_grid(session, project, isinstance(parsed_pos, Position), view="midi")
            target_part = self._resolve_part(session, project, midi_parts(rows, project), part)
            tick = resolve_tick(parsed_pos, grid)
            return import_smf_into_part(
                session, target_part, file_path, int(tick), source_track=source_track, checkpoint=checkpoint
            )

    def smf_file_exchange(
        self,
        action: Literal["inspect", "split", "bundle"],
        *,
        source_path: str | None = None,
        target_dir: str | None = None,
        conductor_path: str | None = None,
        part_paths: list[str] | None = None,
        dest_path: str | None = None,
    ) -> dict:
        """Offline multi-track SMF inspection and Type 1 <-> Type 0 lossless split/bundle (no Cubase connection required)."""
        if action == "inspect":
            if not source_path:
                raise ValueError("action='inspect' requires source_path.")
            return inspect_smf_file(source_path)
        if action == "split":
            if not source_path or not target_dir:
                raise ValueError("action='split' requires source_path and a new target_dir.")
            return split_type1_smf(source_path, target_dir)
        if not conductor_path or not part_paths or not dest_path:
            raise ValueError("action='bundle' requires conductor_path, part_paths, and a new dest_path.")
        return bundle_type1_smf(conductor_path, part_paths, dest_path)

    def wav_export_verify(
        self,
        action: Literal["baseline", "verify", "inspect"],
        *,
        path: str | None = None,
        baseline_id: str | None = None,
        owner: str | None = None,
        attempt: str | None = None,
        terminal: TerminalSignal = "UNKNOWN",
    ) -> dict:
        """Detached WAV output verification: capture pre-export absence baseline, verify new export, or inspect a WAV file."""
        if action == "baseline":
            if not path:
                raise ValueError("action='baseline' requires path (.wav in an existing directory).")
            return self.wav_baselines.capture(path, owner=owner, attempt=attempt)
        if action == "verify":
            if not baseline_id:
                raise ValueError("action='verify' requires baseline_id returned by action='baseline'.")
            return self.wav_baselines.verify(baseline_id, owner=owner, attempt=attempt, terminal=terminal)
        if not path:
            raise ValueError("action='inspect' requires path (.wav).")
        return inspect_wav_file(path)

    def mediabay_cache_search(
        self,
        query: str = "",
        *,
        media_type: str | None = None,
        plugin_name: str | None = None,
        category: str | None = None,
        style: str | None = None,
        min_bpm: float | None = None,
        max_bpm: float | None = None,
        offset: int = 0,
        limit: int = 25,
    ) -> dict:
        """Strictly read-only search over Steinberg's local MediaBay SQLite cache (offline snapshot; no live F5 dependency)."""
        return search_mediabay_cache(
            query=query,
            media_type=media_type,
            plugin_name=plugin_name,
            category=category,
            style=style,
            min_bpm=min_bpm,
            max_bpm=max_bpm,
            offset=offset,
            limit=limit,
        )

    @_pressure.observed
    def audio_import(
        self,
        media_id: str | None = None,
        position: ProjectPositionSpec = "1:1",
        *,
        source_path: str | None = None,
        track: str | None = None,
        copy_to_project_audio: bool = False,
        convert_sample_rate: bool = False,
        convert_bit_depth: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Import a WAV onto an Audio track. media_id: any id media_search returned ('snd-...' or legacy 'wav-...').

        Deploy 28 (blind r36c): Cubase's headless import never converts (it refuses the convert flags and any rate but
        the project's, before writing). A file in another rate or encoding is converted here into the project's Audio
        folder (24-bit PCM, project rate) and that copy is imported; the result says so. No track -> a new Audio track
        named after the file is created (and removed again on a confirmed pre-import refusal)."""
        if media_id is None and source_path is None:
            raise ValueError("Provide either media_id (from media_search) or source_path (absolute local .wav path).")
        if source_path is None and isinstance(media_id, str) and not media_id.strip().startswith("wav-"):
            source_path, media_id = str(self._media_path(media_id)), None
        created = None
        if track is None and source_path is not None:
            created = self._new_track_for("audio", Path(source_path).stem, checkpoint)
            track = created["id"]
        out: dict = {}
        try:
            out = self._audio_import_converting(media_id, position, source_path=source_path, track=track,
                                                copy_to_project_audio=copy_to_project_audio,
                                                asked_to_convert=convert_sample_rate or convert_bit_depth,
                                                checkpoint=checkpoint)
        finally:
            if created:
                if out.get("status") == "imported" or not self._wav_refused_before_attach(out):
                    out["created_track"] = created
                else:
                    self._drop_created_track(created, out)
        return out

    @staticmethod
    def _wav_refused_before_attach(result: dict) -> bool:
        # Preserve a converted Pool dependency and the track even when only the retain reply was lost.
        if any(result.get(k) for k in ("event_id", "submitted", "pool_attachment_attempted",
                                      "project_audio_copy_created", "pending_batch", "result_unknown",
                                      "pool_clip_retained", "reconcile_operation", "effect_verified")):
            return False
        if result.get("receipt_id") and not result.get("receipt_released"):
            return False
        if result.get("outcome") == "unknown":
            return False
        return ((result.get("submitted") is False and result.get("pool_attachment_attempted") is False)
                or result.get("error") == "WAV_sample_rate_differs_from_active_project_and_conversion_not_supported")

    _CONVERTIBLE = re.compile(r"(?i)(-bit samples|format code|WAVE_FORMAT_EXTENSIBLE|non-16-byte fmt)")

    def _audio_import_converting(self, media_id, position, *, source_path, track, copy_to_project_audio: bool,
                                 asked_to_convert: bool, checkpoint) -> dict:
        def once(path: str | None, copy: bool) -> dict:
            return self._audio_import_raw(media_id if path is None else None, position, source_path=path, track=track,
                                          copy_to_project_audio=copy, checkpoint=checkpoint)

        if source_path is None:  # legacy wav- id on a bridge without headless import
            return once(None, copy_to_project_audio)
        reason = None
        try:
            res = once(source_path, copy_to_project_audio)
        except ValueError as exc:
            if not self._CONVERTIBLE.search(str(exc)):
                raise
            res, reason = {"status": "incomplete", "error": str(exc)}, "encoding"
        if res.get("status") == "imported":
            if asked_to_convert:
                res["conversion"] = "not needed: the file already has the project's sample rate and a 16/24-bit PCM encoding"
            return res
        err = str(res.get("error") or "")
        if reason is None and "sample_rate_differs" in err and self._wav_refused_before_attach(res):
            reason = "sample_rate"
        if reason is None:
            return res
        return self._import_converted_copy(source_path, reason, res, once)

    def _import_converted_copy(self, source_path: str, reason: str, first: dict, once) -> dict:
        from .core.wav_convert import WavFormatError, convert_wav, read_wav_header

        folder = self._project_folder()
        if folder is None:
            return {**first, "error": f"{first.get('error')} The file needs converting, and converted files go into the "
                                      "project's Audio folder: save the project first (project_save), then retry."}
        try:
            src_rate = read_wav_header(source_path)["sample_rate"]
        except (OSError, WavFormatError) as exc:
            return {**first, "error": f"{first.get('error')} It cannot be converted either: {exc}."}
        pool = self._project_audio_folder_rate()
        if reason == "encoding":
            rates = [pool or src_rate] + [r for r in (48000, 44100, 96000, 88200) if r not in (pool or src_rate,)]
        else:
            rates = [r for r in ([pool] if pool else []) + [48000, 44100, 96000, 88200] if r and r != src_rate]
        trials: list[dict] = []
        for rate in list(dict.fromkeys(rates)):
            try:
                conv = convert_wav(source_path, folder / "Audio", rate=rate)
            except (OSError, WavFormatError, ImportError, ValueError) as exc:
                return {**first, "error": f"{first.get('error')} Converting it failed: {exc}. Nothing was imported."}
            try:
                res = once(conv["file"], False)
            except (ValueError, BridgeError, ModalDialogUp) as exc:
                res = {"status": "incomplete", "error": str(exc), "result_unknown": True,
                       "request_id": getattr(exc, "request_id", None), "pending_batch": getattr(exc, "pending_batch", None)}
            if res.get("status") == "imported":
                res["converted"] = {"reason": "the file's sample rate differs from the project's" if reason == "sample_rate"
                                    else "Cubase imports only 16/24-bit PCM WAVs", **conv,
                                    "source_file_unchanged": True, "rates_tried": [t["rate"] for t in trials] + [rate]}
                res["note"] = (f"Imported a converted copy ({conv['from']['sample_rate']} Hz {conv['from']['bits']}-bit "
                               f"{conv['from']['format']} -> {rate} Hz 24-bit PCM) saved in the project's Audio folder.")
                return res
            refused = "sample_rate_differs" in str(res.get("error"))
            trials.append({"rate": rate, "error": res.get("error")})
            if not self._wav_refused_before_attach(res):
                return {**res, "status": "incomplete", "converted": conv, "conversion_trials": trials,
                        "conversion_file_preserved": True, "automatic_retry_allowed": False}
            Path(conv["file"]).unlink(missing_ok=True)
            if not refused:
                return {**res, "status": "incomplete", "conversion_trials": trials}
        return {**first, "status": "incomplete", "conversion_trials": trials,
                "error": f"{first.get('error')} Converted copies were refused too; nothing was imported."}

    def _audio_import_raw(
        self,
        media_id: str | None = None,
        position: ProjectPositionSpec = "1:1",
        *,
        source_path: str | None = None,
        track: str | None = None,
        copy_to_project_audio: bool = False,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        convert_sample_rate = convert_bit_depth = False  # the native import refuses both flags (never converts)
        parsed_pos = parse_position(position, allow_seconds=True)
        with self.mailbox.session() as session:
            project = active_project(session)
            if supports_headless_wav_import(project) and (source_path is not None or track is not None):
                if track is None:
                    raise ValueError("Headless WAV import requires an explicit Audio track ID or unique name (no selected-track fallback).")
                resolved_path = source_path if source_path is not None else str(self._media_path(media_id))
                # An exact current-project ID already names the native Add owner. The importer
                # checks current root, attached Audio type and owner before any Pool/file write.
                prefix = project.id + "."
                direct = (track.startswith(prefix) and HEX_HANDLE.fullmatch(track[len(prefix):]) is not None
                          and "audio_import_track_ref" in (getattr(project, "capabilities", ()) or ()))
                if direct:
                    track_ref, grid = track[len(prefix):], None
                else:
                    rows, grid = project_track_grid(session, project, isinstance(parsed_pos, Position))
                    track_id = self._resolve_track_id(project, rows, track, allowed_families=("native_audio_track_event",))
                    track_ref = track_id[len(prefix):]
                snapped = None
                if isinstance(parsed_pos, ProjectSeconds):
                    pos_sec = parsed_pos.project_seconds
                    # The native import verifies the staged event start against the request; at tempos
                    # whose seconds-per-beat is not exact in float32 (live 88320ebe: 114 BPM, 19.0 s) a raw
                    # value is refused before the timeline submit. Use Cubase's own seconds for the tick.
                    _, tempo_map = read_grid_and_tempo(session, project) if pos_sec != 0 else (None, None)
                    if tempo_map is not None:
                        pos_sec, snapped = snap_seconds_to_native_tick(
                            pos_sec, tempo_map, lambda tick: map_project_ticks(session, project, (tick,))[0])
                elif direct:
                    pos_sec = self._position_seconds(session, project, parsed_pos, None)
                else:
                    pos_sec = map_project_ticks(session, project, (resolve_tick(parsed_pos, grid),))[0]
                imported = import_wav_headless(
                    session,
                    project,
                    resolved_path,
                    track_ref,
                    pos_sec,
                    copy_to_project_audio=copy_to_project_audio,
                    convert_sample_rate=convert_sample_rate,
                    convert_bit_depth=convert_bit_depth,
                    checkpoint=checkpoint,
                )
                if snapped is not None:
                    imported["position_seconds_snapped_to_native_tick"] = snapped
                if imported.get("status") == "imported":
                    from .core.channel_configuration import describe_import
                    s0, s1 = imported.get("start_seconds"), imported.get("end_seconds")
                    timed = (type(s0) in (int, float) and type(s1) in (int, float)
                             and math.isfinite(s0) and math.isfinite(s1))
                    grid_frame = describe_import(session, project, imported, track_ref, resolved_path, include_grid=timed)
                    if timed:
                        imported["duration_seconds"] = round(float(s1) - float(s0), 6)
                        try:
                            g_imp, t_imp = read_grid_and_tempo(session, project, time_grid_frame=grid_frame)
                            t0 = t_imp.seconds_to_tick(float(s0))
                            t1 = t_imp.seconds_to_tick(float(s1))
                            dt = max(0, int(round(t1 - t0)))
                            beats = round(dt / float(g_imp.ppq), 4)
                            active_m = max((m for m in getattr(g_imp, "meters", ()) if m.native_tick <= t0), key=lambda m: m.native_tick, default=None)
                            meter_beats = (active_m.beats * 4.0 / active_m.beat_unit) if active_m and active_m.beat_unit else 4.0
                            imported["start_position"] = format_tick_position(g_imp, t0)["formatted"]
                            imported["end_position"] = format_tick_position(g_imp, t1)["formatted"]
                            imported["duration_ticks"] = dt
                            imported["duration_beats"] = beats
                            if meter_beats:
                                imported["duration_bars"] = round(beats / float(meter_beats), 4)
                            imported["project_bpm"] = round(float(t_imp.bpm_at_tick(t0)), 4)
                            imported["musical_mode"] = False
                            if imported.get("event_id"):
                                imported.setdefault(
                                    "note",
                                    f"Imported as a fixed-duration sample ({imported['duration_seconds']:.3f} s, "
                                    f"{imported['start_position']} .. {imported['end_position']}, ~{beats} beats; "
                                    "musical_mode=false). To repeat/loop it across bars, use "
                                    f"audio_event_edit(event={imported['event_id']!r}, action='duplicate', "
                                    "repeat={'every': ..., 'count': ...}).",
                                )
                        except Exception:  # noqa: BLE001
                            pass
                return imported
            if media_id is None:
                raise BridgeError(
                    "Direct source_path headless WAV import requires Ticket 3 (6638+) bridge support; pass media_id on older builds."
                )
            if isinstance(parsed_pos, ProjectSeconds):
                raise ValueError("Legacy UI audio_import requires a musical position ('2:1'), not project_seconds.")
            source = self.media.resolve(media_id)
            rows, grid = project_track_grid(session, project, isinstance(parsed_pos, Position))
            track_id = (
                self._resolve_track_id(project, rows, track, allowed_families=("native_audio_track_event",))
                if track is not None
                else None
            )
            chosen = choose_audio_track(rows, project, track_id)
            result = dict(import_local_wav(session, project, chosen, source, parsed_pos, grid, checkpoint))
            if result.get("status") == "applied":
                from .core.channel_configuration import describe_import
                describe_import(session, project, result, chosen.get("event_ref"), source)
            return result

    def _ensure_export_directory(self, session, project, directory: str, what: str = "export") -> str | None:
        """Blind r27: create a missing export folder when it lies inside an open project's folder, the configured
        media/output roots; at most two new levels. Returns the created folder (None when it existed)."""
        target = Path(directory).expanduser()
        if not target.is_absolute():
            raise ValueError("directory must be an absolute folder path.")
        if target.is_dir():
            return None
        allowed: list[Path] = [Path(r) for r in getattr(self.media, "_roots", ())]
        if self.project_output_root:
            allowed.append(Path(self.project_output_root))
        try:
            doc = session.call(f"inspect_native_project_path:expected_pid={project.pid}:expected_root={project.root}")
            if doc.get("ok") is True and doc.get("native_path_verified") is True and doc.get("path"):
                allowed.append(Path(doc["path"]).parent)  # the active project's folder
        except (BridgeError, KeyError, TypeError, ValueError):
            pass
        missing = [p for p in [target, *target.parents] if not p.exists()]
        inside = any(target.resolve().is_relative_to(a.resolve()) for a in allowed if a.exists())
        if not inside or len(missing) > 2 or any(p.exists() and not p.is_dir() for p in target.parents):
            raise ValueError(f"Nothing was written: the {what} folder {directory!r} does not exist. Create it, or pass an "
                             "existing folder (folders inside the project folder are created automatically).")
        target.mkdir(parents=True, exist_ok=True)
        return str(target)

    def _track_name_and_family(self, track: str) -> tuple[str, str | None] | None:
        try:
            with self.mailbox.session() as session:
                project = active_project(session)
                rows = checked(session, track_rows_wire(project, "tracks"))
                ref = self._resolve_track_id(project, rows, track)[len(project.id) + 1:]
        except (BridgeError, ValueError):
            return None
        node = next((n for n in rows.get("tree") or [] if n.get("event_ref") == ref), None)
        return (node.get("name"), node.get("native_class_family")) if node and node.get("name") else None

    # Render in Place render types -> stock export signal path (job+0xb4): dry = no channel processing, channel_settings =
    # the channel's inserts/strip/fader (wet), complete* = through the routing to the output.
    _RENDER_TYPE_SIGNAL_PATH = {"dry": "dry", "channel_settings": "wet", "complete_signal_path": "complete",
                                "complete_signal_path_master_fx": "complete_master_fx"}

    def _midi_track_sound_channel(self, name: str) -> str:
        """The mixer channel a MIDI track sounds through: the Instrument track of its current output destination."""
        return self._one_midi_instrument(name, self.midi_routing_read(name))

    @staticmethod
    def _one_midi_instrument(name, routing):
        avail = {(r.get("port_ref") or r.get("destination_ref") or r.get("ref")): r
                 for r in routing.get("available_destinations") or [] if isinstance(r, dict)}
        tracks = []
        for cur in routing.get("current_destinations") or []:
            row = avail.get(cur.get("port_ref") or cur.get("destination_ref") or cur.get("ref")) or cur
            if row.get("instrument_track_name") and row["instrument_track_name"] not in tracks:
                tracks.append(row["instrument_track_name"])
        if len(tracks) != 1:
            raise ValueError(f"Nothing was written: MIDI track {name!r} plays " + (
                "no instrument (its output is not routed to a VST instrument), so there is no sound to render. "
                "Route it with midi_routing_set first." if not tracks else
                f"{len(tracks)} instruments ({', '.join(tracks)}); render each instrument track instead."))
        return tracks[0]

    def _dry_print_prepare(self, channel: str, checkpoint) -> dict:
        """Pass 4 (blind g6): render_type='dry' for a printed (non-Audio) track really is dry - every active insert
        and Channel Strip module is bypassed and the fader set to 0 dB for the export, and put back afterwards
        (_dry_print_restore). Each change is recorded so exactly those are undone."""
        made: dict[str, Any] = {"channel": channel, "bypassed": [], "fader_from_db": None, "errors": []}
        with self.mailbox.session() as session:
            project = active_project(session)
            ch_id = self._resolve_channel_id(session, project, channel)
            made["channel_id"] = ch_id
            try:
                rows = read_insert_slots(session, project, ch_id)["channels"][0]["slots"]
            except Exception as exc:  # noqa: BLE001 - reported; the print still runs
                rows, _ = [], made["errors"].append(f"insert read: {exc}")
            slots = [("Inserts", r.get("slot_index")) for r in rows if r.get("state") in ("occupied", "loaded")]
            slots += [("Strips", i) for i in range(6)]
            for section, idx in slots:
                try:
                    st = inspect_slot_controls(session, project, ch_id, idx, section=section)
                except Exception:  # noqa: BLE001 - an empty strip slot has nothing to bypass
                    continue
                if st.get("bypassed") is False:
                    res = set_slot_bypass(session, project, ch_id, idx, True, checkpoint, section=section)
                    if res.get("status") == "applied":
                        made["bypassed"].append({"section": section, "slot_index": idx})
                    else:
                        made["errors"].append(f"{section} {idx}: {res.get('error')}")
            try:
                row = next((c for c in read_mixer_state(session, project)["channels"] if c.get("id") == ch_id), None)
                made["fader_from_db"] = (row or {}).get("volume_db")
            except Exception as exc:  # noqa: BLE001
                made["errors"].append(f"fader read: {exc}")
        if isinstance(made["fader_from_db"], (int, float)) and abs(made["fader_from_db"]) > 1e-3:
            res = self.mixer_edit([AgentMixerEditInput(channel=ch_id, volume_db=0.0)], checkpoint=checkpoint)
            if res.get("status") not in ("applied", "no_change"):
                made["errors"].append(f"fader to 0 dB: {res.get('error')}")
                made["fader_from_db"] = None
        else:
            made["fader_from_db"] = None
        return made

    def _dry_print_restore(self, made: dict, checkpoint) -> dict:
        back: dict[str, Any] = {"restored": True, "errors": []}
        with self.mailbox.session() as session:
            project = active_project(session)
            for item in reversed(made.get("bypassed") or []):
                res = set_slot_bypass(session, project, made["channel_id"], item["slot_index"], False, checkpoint,
                                      section=item["section"])
                if res.get("status") != "applied":
                    back["restored"] = False
                    back["errors"].append(f"{item['section']} {item['slot_index']}: {res.get('error')}")
        if made.get("fader_from_db") is not None:
            res = self.mixer_edit([AgentMixerEditInput(channel=made["channel_id"], volume_db=float(made["fader_from_db"]))],
                                  checkpoint=checkpoint)
            if res.get("status") not in ("applied", "no_change"):
                back["restored"] = False
                back["errors"].append(f"fader back to {made['fader_from_db']} dB: {res.get('error')}")
        return back

    def _print_instrument_track(self, name: str, *, directory: str, start, end, sample_rate: int, bit_depth,
                                mute_source: bool, checkpoint, render_type: str = "channel_settings",
                                channel: str | None = None, family: str | None = None) -> dict:
        """Non-Audio track 'render in place': export the channel it sounds through (its own; for a MIDI track the
        instrument it plays) for start..end, import the WAV at start onto a new Audio track '<name> (rendered)', and
        (mute_source) mute the source track. Each step is reported."""
        channel = channel or name
        derived = None
        if start is None or end is None:
            # Constraint audit: no range means "the whole track" - take the span of its MIDI parts.
            span = self._midi_parts_span(name)
            if span is None:
                raise ValueError(f"Nothing was written: rendering track {name!r} needs start and end (e.g. "
                                 "start='9:1', end='17:1'); it has no MIDI parts to choose them from.")
            derived = {"start": start or span[0], "end": end or span[1]}
            start, end = derived["start"], derived["end"]
        steps: dict[str, Any] = {}
        out: dict[str, Any] = {"action": "render_in_place", "method": "instrument_channel_export_then_import",
                               "note": "Cubase renders audio events in place; a non-Audio track is printed by exporting "
                                       "the channel it sounds through and importing the WAV onto a new Audio track.",
                               "steps": steps, "source_track": name, "exported_channel": channel,
                               **({"source_family": family} if family else {})}
        if derived:
            out["range_from_parts"] = derived
        existing = {n.casefold() for n in (self._track_names() or [])}
        new_name, n = f"{name} (rendered)", 2
        while new_name.casefold() in existing:
            new_name, n = f"{name} (rendered {n})", n + 1
        made: dict = {}
        # The import needs the project's sample rate (no native read of it). Blind r28: take it from the project's own
        # Audio folder (files the headless import accepted have the project rate); else try the requested rate first and,
        # on Cubase's pre-submit 'sample rate differs' refusal (nothing imported), the other standard rates.
        pool_rate = self._project_audio_folder_rate()
        rates = list(dict.fromkeys([r for r in (pool_rate, sample_rate, 44100, 48000, 96000, 88200) if r]))
        out["sample_rate_source"] = "project Audio folder" if pool_rate else "trial (no audio in the project yet)"
        imported: dict = {}
        exported: dict = {}
        for rate in rates:
            stem = re.sub(r'[\\/:*?"<>|]+', "_", f"{name} rendered {start}-{end} {rate}").strip()
            n_try = 2
            while (Path(directory) / f"{stem}.wav").exists():  # never overwrite an earlier print (export refuses that)
                stem = re.sub(r'[\\/:*?"<>|]+', "_", f"{name} rendered {start}-{end} {rate} ({n_try})").strip()
                n_try += 1
            dry = self._dry_print_prepare(channel, checkpoint) if render_type == "dry" else None
            try:
                exported = self.audio_export_render("mixdown_start", directory=directory, file_stem=stem, sample_rate=rate,
                                                    bit_depth=bit_depth, channel=channel, start=start, end=end,
                                                    auto_verify=False, checkpoint=checkpoint,
                                                    _signal_path=self._RENDER_TYPE_SIGNAL_PATH.get(render_type))
            finally:
                if dry is not None:
                    steps["dry_print"] = {"bypassed_for_print": dry["bypassed"], "fader_from_db": dry["fader_from_db"],
                                          **({"prepare_errors": dry["errors"]} if dry["errors"] else {}),
                                          **self._dry_print_restore(dry, checkpoint)}
            if exported.get("status") != "completed" or not exported.get("target_path"):
                steps.setdefault("rate_trials", []).append({"rate": rate, "export_status": exported.get("status")})
                return {**out, "status": "incomplete", "error": "The channel export did not complete. Nothing was imported.",
                        **export_failure_context(exported)}
            if not made:
                made = self.tracks_create([TrackSpec(kind="audio", name=new_name)], checkpoint=checkpoint)
                steps["track"] = {"status": made.get("status"), "name": new_name}
                if made.get("status") != "applied":
                    return {**out, "status": "incomplete", "error": "The new Audio track was not created; the WAV is at "
                                                                    f"{exported['target_path']}."}
            imported = self.audio_import(position=start, source_path=exported["target_path"], track=new_name,
                                         copy_to_project_audio=True, checkpoint=checkpoint)
            # Trials are reported without a 'status' key: a rate Cubase refused before importing is not a failed edit.
            accepted = imported.get("status") in ("imported", "applied")
            conv = imported.get("converted") if accepted and isinstance(imported.get("converted"), dict) else None
            imported_file = conv.get("file") if conv and isinstance(conv.get("file"), str) else exported["target_path"]
            conv_rate = (conv.get("to") or {}).get("sample_rate") if conv and isinstance(conv.get("to"), dict) else None
            imported_rate = conv_rate if isinstance(conv_rate, int) and conv_rate > 0 else rate
            steps.setdefault("rate_trials", []).append({
                "rate": imported_rate, "file": imported_file, "silent": (exported.get("signal") or {}).get("silent"),
                "imported": accepted, "event_id": imported.get("event_id"),
                **({"converted_from": exported["target_path"], "exported_rate": rate} if conv else {}),
                "refusal": None if accepted else imported.get("error")})
            if "sample_rate_differs" not in str(imported.get("error")):
                break
        if imported.get("status") not in ("imported", "applied"):
            return {**out, "status": "incomplete", "error": "The import onto the new track did not complete."}
        if mute_source:
            # d54.1: like Cubase's own Render in Place, mute the source EVENTS (here: the MIDI notes that start in the
            # rendered range), so the channel and everything outside the range keep playing. Only when that is not
            # possible (no notes found, a shared part, a refusal) is the source channel muted instead, and said so.
            notes = self._mute_source_notes(name, start, end, checkpoint)
            steps["mute_source_notes"] = notes
            if notes.get("range_unavailable"):
                out.update(error=notes["error"], render_completed=True)
            elif notes.get("status") != "applied":
                muted = self.mixer_edit([AgentMixerEditInput(channel=name, mute=True)], checkpoint=checkpoint)
                steps["mute_source_channel"] = {"status": muted.get("status"), "channel": name,
                                                "meaning": "the source notes could not be muted "
                                                           f"({notes.get('reason') or notes.get('error')}); "
                                                           "the source channel was muted instead"}
        imp = (steps.get("rate_trials") or [{}])[-1]
        if render_type == "dry":
            out["render_type_note"] = ("dry: the channel's inserts and strip were bypassed and its fader set to 0 dB for "
                                       "the print, then restored (steps.dry_print).")
        elif render_type != "channel_settings":
            # Measured r28_print (1294b253): channel_settings / complete_signal_path give the identical file.
            out["render_type_note"] = (f"render_type={render_type!r} renders the same as 'channel_settings' for a "
                                       "printed track: the channel's output including its inserts, strip and fader.")
        silence = _silence_note(name, start, end, exported)
        if silence and silence["cause"] in ("instrument_on_but_silent", "unknown") and self._midi_parts_in_range(name, start, end) is False:
            silence.update(cause="no_midi_in_range",
                           next_step=f"No MIDI part of {name!r} overlaps {start}..{end}. Render the range where its parts are "
                                     "(arrangement_read lists them) or move/duplicate a part into this range, then render again.")
        if silence:
            out["silent"], out["silence"], out["warning"] = True, silence, f"{silence['summary']} {silence['next_step']}"
        # Blind g9 (C1) & d10: sample_rate=48000 was asked, the print came out at the project's 44.1 kHz (either via
        # native re-export or audio_import conversion). Report the actual imported file and project sample rate honestly.
        actual_rate = imp.get("rate")
        actual_file = imp.get("file") or exported["target_path"]
        out["sample_rate"] = {"requested": sample_rate, "actual": actual_rate,
                              **({"why": f"a print is imported into the project, which runs at {actual_rate} Hz; Cubase "
                                         "imports only that rate (for a file at another rate use action='mixdown_start')"}
                                 if actual_rate != sample_rate else {})}
        if actual_file != exported["target_path"]:
            out["exported_file"] = exported["target_path"]
        return {**out, "status": "incomplete" if out.get("error") else "applied", "rendered_track": new_name, "file": actual_file,
                "render_type": render_type, "signal_path": self._RENDER_TYPE_SIGNAL_PATH.get(render_type),
                "rendered_event_id": imp.get("event_id"), "start": start, "end": end,
                "source_muted": ("notes" if (steps.get("mute_source_notes") or {}).get("status") == "applied"
                                 else "channel" if mute_source and (steps.get("mute_source_channel") or {}).get("status")
                                 in ("applied", "no_change") else False)}

    def _render_part_pages(self, track: str, *, with_grid: bool):
        """Do not derive a whole-track range from an incomplete or changed set of pages."""
        offset, baseline, seen = 0, None, set()
        while offset is not None:
            try:
                if with_grid:
                    page, grid = self._arrangement_page([track], offset, 64)
                else:
                    page, grid = self.arrangement_read(tracks=[track], offset=offset, limit=64), None
            except (BridgeError, ValueError) as exc:
                if offset:
                    raise _RenderRangeChanged("Could not read the remaining render range.") from exc
                raise
            total = page.get("total_items")
            rows = page.get("items") or []
            identity = (page.get("project_id"), total, grid)
            if baseline is None:
                baseline = identity
            next_offset = page.get("next_offset")
            if (page.get("track_tree_complete") is False or identity != baseline
                    or (next_offset is not None and (next_offset <= offset or next_offset != offset + len(rows)))
                    or (next_offset is None and total is not None and total != offset + len(rows))):
                raise _RenderRangeChanged("Cubase returned incomplete or changed pages for the render range.")
            for row in rows:
                if (ref := row.get("id")) is not None:
                    if ref in seen:
                        raise _RenderRangeChanged("The arrangement changed while reading the render range.")
                    seen.add(ref)
            yield [row for row in rows if row.get("kind") in ("midi_part", "part")], grid
            offset = next_offset

    def _parts_overlapping(self, track: str, start, end) -> list[tuple[dict, bool | None]]:
        """Compare absolute Part ticks, never rounded labels. An unknown span still warrants a note read."""
        out = []
        for parts, grid in self._render_part_pages(track, with_grid=True):
            try:
                lo = resolve_tick(parse_musical_position(start), grid)
                hi = resolve_tick(parse_musical_position(end), grid)
            except ValueError:
                lo = hi = None
            for item in parts:
                a, b = item.get("project_start_tick"), item.get("project_end_tick")
                overlap = None if None in (a, b, lo, hi) else a < hi and b > lo
                out.append((item, overlap))
        return out

    def _mute_source_notes(self, track: str, start, end, checkpoint) -> dict:
        """Mute the MIDI notes of `track` that start in start..end (Render in Place's 'mute source events')."""
        try:
            parts = [i for i, overlap in self._parts_overlapping(track, start, end) if overlap is not False]
            out: dict[str, Any] = {"status": "no_change", "muted_notes": 0, "parts": []}
            for item in parts:
                pid = item.get("id") or item.get("part_id")
                ids, offset = [], 0
                while offset is not None:
                    page = self.midi_read_notes(pid, start=start, end=end, include_mute=True, offset=offset, limit=500)
                    ids += [n["id"] for n in page.get("notes") or [] if n.get("id") and n.get("muted") is not True]
                    offset = page.get("next_offset")
                if not ids:
                    continue
                done = self.midi_edit_notes([AgentNoteEditInput(id=i, muted=True) for i in ids], part=pid,
                                            checkpoint=checkpoint)
                out["parts"].append({"part_id": pid, "muted_notes": len(ids), "status": done.get("status")})
                if done.get("status") not in ("applied", "no_change"):
                    return {**out, "status": "incomplete", "error": done.get("error") or "note mute not verified"}
                out["muted_notes"] += len(ids)
            if not out["muted_notes"]:
                return {**out, "reason": "no unmuted note starts in the rendered range"}
            out["status"] = "applied"
            out["undo_with"] = "midi_edit_notes(edits=[{id, muted:false}, ...]) on the listed parts"
            return out
        except _RenderRangeChanged as exc:
            return {"status": "incomplete", "range_unavailable": True, "error": str(exc), "muted_notes": 0}
        except (BridgeError, ValueError, KeyError) as exc:
            return {"status": "incomplete", "error": str(exc)[:300]}

    def _midi_parts_in_range(self, track: str, start, end) -> bool | None:
        """Does any MIDI Part of this track overlap start..end (musical positions)? None when it cannot be told."""
        try:
            flags = [overlap for _, overlap in self._parts_overlapping(track, start, end)]
        except (BridgeError, ValueError):
            return None
        return True if any(flags) else None if None in flags else False

    def _midi_parts_span(self, track: str) -> tuple[str, str] | None:
        """(first part start, last part end) of this track's MIDI parts as musical positions; None when unknown/empty."""
        try:
            items = [part for page, _ in self._render_part_pages(track, with_grid=False) for part in page]
        except (BridgeError, ValueError):
            return None
        if items and all(i.get("project_start_tick") is not None and i.get("project_end_tick") is not None for i in items):
            return (tick_literal(min(i["project_start_tick"] for i in items)),
                    tick_literal(max(i["project_end_tick"] for i in items)))
        spans = [(i.get("start_position"), i.get("end_position")) for i in items]
        if not spans or any(_bar_beat_key(a) is None or _bar_beat_key(b) is None for a, b in spans):
            return None
        return min((a for a, _ in spans), key=_bar_beat_key), max((b for _, b in spans), key=_bar_beat_key)

    def _project_audio_folder_rate(self) -> int | None:
        """Sample rate shared by the WAV files in the active project's Audio folder (None when none / mixed)."""
        try:
            with self.mailbox.session() as session:
                project = active_project(session)
                doc = session.call(f"inspect_native_project_path:expected_pid={project.pid}:expected_root={project.root}")
        except BridgeError:
            return None
        if doc.get("ok") is not True or not doc.get("path"):
            return None
        folder = Path(doc["path"]).parent / "Audio"
        rates: set[int] = set()
        try:
            for wav in sorted(folder.glob("*.wav"))[:40]:
                with wav.open("rb") as fh:
                    head = fh.read(64)
                if head[:4] == b"RIFF" and head[8:12] == b"WAVE" and head[12:16] == b"fmt ":
                    rates.add(int.from_bytes(head[24:28], "little"))
        except OSError:
            return None
        return rates.pop() if len(rates) == 1 else None

    def _project_folder(self, binding: dict | None = None) -> Path | None:
        """Folder of the active project's .cpr (None when unsaved/unknown)."""
        try:
            with self.mailbox.session() as session:
                project = active_project(session)
                doc = session.call(f"inspect_native_project_path:expected_pid={project.pid}:expected_root={project.root}")
        except BridgeError:
            return None
        if doc.get("ok") is not True or doc.get("native_path_verified") is not True or not doc.get("path"):
            return None
        if binding is not None:
            binding["project_id"] = project.id
        return Path(doc["path"]).parent

    def _track_names(self) -> list[str]:
        with self.mailbox.session() as session:
            project = active_project(session)
            rows = checked(session, track_rows_wire(project, "tracks"))
        return [n.get("name") for n in rows.get("tree") or [] if isinstance(n.get("name"), str)]

    @_pressure.observed
    def audio_export_render(
        self,
        action: Literal["mixdown_start", "mixdown_status", "mixdown_poll", "mixdown_cancel", "render_in_place", "render_in_place_undo"],
        *,
        directory: str | None = None,
        file_stem: str | None = None,
        sample_rate: int = 48000,
        bit_depth: ExportBitDepth = "24",
        channel: str | None = None,
        channels: list[str] | str | None = None,
        start: ProjectPositionSpec | None = None,
        end: ProjectPositionSpec | None = None,
        start_seconds: float | None = None,
        length_seconds: float | None = None,
        auto_verify: bool = True,
        job_id: int | None = None,
        status_token: str | None = None,
        project_id: str | None = None,
        expect_sound: bool | None = None,
        track: str | None = None,
        render_type: RenderInPlaceType | None = None,
        mute_source_events: bool = True,
        auto_retain: bool = True,
        receipt: int | None = None,
        checkpoint: Callable[[], None] | None = None,
        _signal_path: str | None = None,
    ) -> dict:
        """Run Ticket 4 (f95e+) windowless Audio Mixdown (accepts musical start/end OR seconds OR active locators, with optional 1-call auto_verify) or Render in Place."""
        from .adapters.export_guard import ExportGuard, signal_report
        from .adapters.mixdown_status import observing_export, studio_observation

        from .adapters import mixdown_channels as stems
        batch_deadline = stems.deadline() if channels is not None else None
        if channels is not None and action != "mixdown_start":
            raise ValueError("Use channels with action='mixdown_start'.")
        if action == "mixdown_start":
            if sum(x is not None for x in (channels, channel, track)) > 1:
                raise ValueError("Choose channel, track or channels=[names or IDs, ...] for this mixdown.")
            if render_type is not None:
                if render_type not in self._RENDER_TYPE_SIGNAL_PATH:
                    raise ValueError("Choose a render_type from " + ", ".join(self._RENDER_TYPE_SIGNAL_PATH))
                _signal_path = self._RENDER_TYPE_SIGNAL_PATH[render_type]
        elif action == "render_in_place" and render_type is None:
            render_type = "dry"
        if action == "mixdown_status":
            return studio_observation(self, project_id, status_token)
        if action in ("mixdown_start", "render_in_place"):
            self._close_cached_browsers()
        defaults: dict[str, str] = {}
        if action == "render_in_place" and not track and channel:
            # Blind r32: render_in_place(channel='Street Drums (Retrologue)') without track - the channel names the
            # track to print (its mixer channel); use it, so the project-folder defaults below apply as well.
            out = self.audio_export_render(
                action, directory=directory, file_stem=file_stem, sample_rate=sample_rate, bit_depth=bit_depth,
                channel=None, start=start, end=end, start_seconds=start_seconds, length_seconds=length_seconds,
                auto_verify=auto_verify, job_id=job_id, status_token=status_token, project_id=project_id,
                expect_sound=expect_sound,
                track=channel, render_type=render_type, mute_source_events=mute_source_events,
                auto_retain=auto_retain, receipt=receipt, checkpoint=checkpoint, _signal_path=_signal_path)
            if isinstance(out, dict):
                out["track_from_channel"] = channel
            return out
        if (action == "render_in_place" and track and not directory) or (
                action == "mixdown_start" and (not directory or (channels is None and track is None and not file_stem))):
            # Constraint audit: a missing folder/name is not a reason to refuse - use the project's own folder
            # (Rendered for prints, Mixdown for exports; inside the project folder, so the usual folder rule holds).
            binding = {}
            folder = self._project_folder(binding) if action == "mixdown_start" else self._project_folder()
            if binding:
                if project_id is not None and project_id != binding["project_id"]:
                    raise ValueError(f"Nothing was written: project_id {project_id!r} is not the active project.")
                project_id = binding["project_id"]
            if folder is not None and not directory:
                directory = defaults["directory"] = str(folder / ("Rendered" if action == "render_in_place" else "Mixdown"))
                # A multi-channel selection can outlive a project switch. Create its
                # directory in the bound rendering session after validating project_id.
                if action != "mixdown_start" or (channels is None and track is None):
                    Path(directory).mkdir(exist_ok=True)
            if action == "mixdown_start" and channels is None and track is None and not file_stem:
                base = re.sub(r'[\\/:*?"<>|]+', "_", channel or (folder.name if folder else "") or "Mixdown").strip() or "Mixdown"
                file_stem, n = base, 2
                while directory and (Path(directory) / f"{file_stem}.wav").exists():
                    file_stem, n = f"{base} {n}", n + 1
                defaults["file_stem"] = file_stem
        if defaults:
            out = self.audio_export_render(
                action, directory=directory, file_stem=file_stem, sample_rate=sample_rate, bit_depth=bit_depth,
                channel=channel, channels=channels, start=start, end=end, start_seconds=start_seconds, length_seconds=length_seconds,
                auto_verify=auto_verify, job_id=job_id, status_token=status_token, project_id=project_id, track=track,
                expect_sound=expect_sound,
                render_type=render_type, mute_source_events=mute_source_events, auto_retain=auto_retain,
                receipt=receipt, checkpoint=checkpoint, _signal_path=_signal_path)
            if isinstance(out, dict):
                out["defaults_used"] = defaults
            return out
        if action == "render_in_place" and track and directory:
            # Blind r26: Render in Place of an Instrument track is a clear request ('print this to audio'). Cubase's
            # native Render in Place renders audio events only, so do it as export of the channel + import.
            # Pass 3: every non-Audio track goes the same way inside this tool - a MIDI track through the instrument
            # channel it plays, Group/FX/Sampler and other channel tracks through their own channel.
            found = self._track_name_and_family(track)
            if found and found[1] != "native_audio_track_event":
                channel = found[0]
                if found[1] == "native_midi_track_event":
                    channel = self._midi_track_sound_channel(found[0])
                return self._print_instrument_track(found[0], directory=directory, start=start, end=end,
                                                    sample_rate=sample_rate, bit_depth=bit_depth,
                                                    mute_source=mute_source_events, checkpoint=checkpoint,
                                                    render_type=render_type, channel=channel, family=found[1])
        if action == "mixdown_cancel" and (project_id is not None or status_token is not None):
            if project_id is None or status_token is None or type(job_id) is not int or job_id <= 0:
                raise ValueError("Scoped mixdown_cancel requires exact project_id, status_token and positive job_id.")
            expected = getattr(self.mailbox, "expected_project_id", None)
            if expected is not None and expected != project_id:
                raise BridgeError("The export observation must use the attached project's exact ID.")
            observed = observe_mixdown_status(project_id, status_token)
            matches = type(observed.get("job_id")) is int and observed["job_id"] == job_id
            return {
                "ok": False,
                "cancel_applied": False,
                "in_flight_cancel_supported": False,
                "observation_only": True,
                "project_id": project_id,
                "job_id": job_id,
                "status": observed["status"] if matches else "unknown",
                "busy": observed.get("busy") if matches else None,
                "error": ("running_mixdown_cancel_not_supported" if observed.get("busy")
                          else "mixdown_finished_poll_for_terminal_result") if matches else
                         "no_matching_live_export_observation",
            }
        if action == "mixdown_poll" and type(job_id) is int and job_id >= PENDING_JOB_MIN:
            # Never enter the busy mailbox to resolve project_id. Only compare state
            # after a verified archived reply and fresh confirmation of this project.
            from .adapters.export_ops import PENDING_EXPORTS
            pending = PENDING_EXPORTS.get(job_id)
            if pending is not None:
                attached = getattr(self.mailbox, "expected_project_id", None)
                if (project_id not in (None, pending.project_id) or attached not in (None, pending.project_id)
                        or status_token not in (None, pending.status_token)):
                    raise ValueError("Use this export's exact job_id, project_id and status_token.")
            out = poll_pending_export(Path(self.mailbox.root), job_id, observe_dialogs=self._export_dialogs,
                                      expect_sound=expect_sound)
            if out.get("terminal") is True and pending is not None and pending.guard is not None:
                pending.guard.finish_late(out, self, pending.project_id)
            return out
        if project_id is not None and action != "mixdown_start":
            # Blind r26: harmless when it names the active project; checked, then ignored.
            with self.mailbox.session() as session:
                current = active_project(session).id
            if project_id != current:
                raise ValueError(f"Nothing was written: project_id {project_id!r} is not the active project ({current!r}). "
                                 f"{action} always works on the active project; omit project_id or switch with project_switch.")
            project_id = None
        if status_token is not None:
            if action != "mixdown_start":
                raise ValueError("status_token is only accepted by mixdown_start.")
            validate_token(status_token)
        rip_rate = self._project_audio_folder_rate() if action == "render_in_place" else None
        with self.mailbox.session() as session:
            project = active_project(session)
            if project_id is not None and project.id != project_id:
                raise ValueError(f"Nothing was written: project_id {project_id!r} is not the active project ({project.id!r}). "
                                 "Resume the export in its original project.")
            if action == "mixdown_poll":
                if job_id is None:
                    raise ValueError("action='mixdown_poll' requires job_id.")
                out = poll_audio_export_headless(session, project, job_id)
                if out.get("product_unchanged_since_finish") is True:
                    signal_report(out, expect_sound)
                return out
            if action == "mixdown_cancel":
                if job_id is None:
                    raise ValueError("action='mixdown_cancel' requires job_id.")
                return cancel_audio_export_headless(session, project, job_id)
            if action == "render_in_place_undo":
                if receipt is None:
                    raise ValueError("action='render_in_place_undo' requires receipt.")
                return undo_render_in_place_native(session, project, receipt, checkpoint)
            if action == "render_in_place":
                if not track or not directory:
                    raise ValueError("action='render_in_place' requires track (Audio track ID/name) and directory.")
                rows = checked(session, f"{TRACK_ROWS}:{project.wire}")
                try:
                    track_id = self._resolve_track_id(project, rows, track, allowed_families=("native_audio_track_event",))
                except BridgeError:
                    try:  # an Instrument/MIDI/Folder track by that name or ID: say what to use instead
                        other = self._resolve_track_id(project, rows, track)
                    except (BridgeError, ValueError):
                        raise
                    ref = other[len(project.id) + 1:]
                    family = next((n.get("native_class_family") for n in rows.get("tree") or []
                                   if n.get("event_ref") == ref), None)
                    raise ValueError(
                        f"Nothing was written: track {track!r} is not an Audio track ({family}); Render in Place only "
                        "renders Audio tracks that hold audio events. To print an Instrument or MIDI track to audio, use "
                        "audio_export_render(action='mixdown_start', channel=<that track's mixer channel>, directory=..., "
                        "file_stem=..., start=..., end=...) and then audio_import the WAV onto an Audio track.") from None
                track_ref = track_id[len(project.id) + 1 :]
                empty = render_in_place_empty_track_error(project.id, rows, track_ref)
                if empty:
                    raise ValueError(empty)
                if hasattr(session, "timeout"):
                    session.timeout = max(float(session.timeout), 120.0)
                rip = run_render_in_place(
                    session,
                    project,
                    track_ref,
                    directory,
                    render_type=render_type,
                    mute_source_events=mute_source_events,
                    auto_retain=auto_retain,
                    checkpoint=checkpoint,
                )
                # Blind g9 (C1): Cubase's Render in Place writes at the project rate; sample_rate is never silently taken.
                if isinstance(rip, dict):
                    rip["sample_rate"] = {"requested": sample_rate, "actual": rip_rate or "project rate",
                                          **({"why": "Render in Place writes at the project's sample rate (sample_rate "
                                                     "applies to action='mixdown_start')"} if rip_rate != sample_rate else {})}
                return rip
            # mixdown_start
            if not directory or (channels is None and track is None and not file_stem):
                raise ValueError("action='mixdown_start' requires directory and file_stem.")
            created_directory = self._ensure_export_directory(session, project, directory)
            _batch_scope.forget("inspect_mixer_channel_state")
            _batch_scope.forget("transport_status")
            if getattr(project, "wire", None):
                from .core.batch_scope import prefetch
                prefetch(
                    session,
                    "inspect_mixer_channel_state",
                    "inspect_headless_audio_export_signal_path",
                    "transport_status",
                )
            # Resolve start_seconds / length_seconds from explicit seconds, musical start/end, OR active Cubase Locators!
            eff_start = start_seconds
            eff_len = length_seconds
            # Blind d6: start='' (empty) with an end was refused as an invalid position. Empty = not given; an end
            # without a start renders from the project start (bar 1); an end at or before that start is no range
            # (the locators are used, as when nothing is given). Every default is reported in range_defaults.
            range_defaults: dict[str, Any] = {}
            if isinstance(start, str) and not start.strip():
                start, range_defaults["start"] = None, "empty start ignored"
            if isinstance(end, str) and not end.strip():
                end, range_defaults["end"] = None, "empty end ignored"
            if start is None and eff_start is None and end is not None and eff_len is None:
                end_only = self._position_seconds(session, project, end, None)
                if end_only > 0:
                    eff_start, eff_len = 0.0, end_only
                    range_defaults["start"] = "project start (bar 1): no start was given"
                else:
                    range_defaults["end"] = f"end {end!r} is the project start, so it gives no range"
                end = None
            if start is not None or end is not None:
                grid: ScoreGrid | None = None

                def _pos_to_sec(spec: ProjectPositionSpec) -> float:
                    return self._position_seconds(session, project, spec, grid)

                # d42 step 5: musical start AND end are mapped in ONE coordinate read (was one read each); build 46:
                # bar/beat positions in that one read, no time-grid read
                both = None
                if eff_start is None and start is not None and eff_len is None and end is not None:
                    both = self._positions_seconds(session, project, [start, end], grid)
                if eff_start is None and start is not None:
                    eff_start = both[0] if both else _pos_to_sec(start)
                if eff_len is None and end is not None:
                    if eff_start is None:
                        raise ValueError("Provide start (or start_seconds) alongside end.")
                    end_sec = both[1] if both else _pos_to_sec(end)
                    if end_sec <= eff_start:
                        raise ValueError("Mixdown end must be strictly after start.")
                    eff_len = end_sec - eff_start

            if eff_start is None and eff_len is None:
                loc = read_native_transport_positions(session, project)
                if loc is not None:
                    ls = loc.get("left_seconds")
                    rs = loc.get("right_seconds")
                    if isinstance(ls, (int, float)) and isinstance(rs, (int, float)) and rs > ls:
                        eff_start = float(ls)
                        eff_len = float(rs - ls)
                        range_defaults["range"] = f"Left/Right locators ({float(ls):g}..{float(rs):g} s): no range was given"

            if eff_start is None or eff_len is None:
                raise ValueError(
                    "action='mixdown_start' needs a range: start+end (e.g. '1:1','9:1'; an end alone starts at bar 1), "
                    "or start_seconds+length_seconds; with neither, the Left/Right locators are used (they are not set "
                    "to a range now)." + (f" ({'; '.join(range_defaults.values())})" if range_defaults else "")
                )

            from .core.mixer_temporary import observe
            mixer = read_mixer_state(session, project)
            observe(self, project, mixer, mixer_raw_of(mixer))
            notes = {}
            if channels is not None or track is not None:
                targets, notes = stems.resolve(self, session, project, mixer, channels, track)
                ch_id = targets[0][0]["id"]
            elif channel is None:
                outputs = [c for c in mixer["channels"] if c.get("role") == "OutputChannel"]
                if len(outputs) != 1:
                    raise ValueError("Specify channel (e.g. 'Stereo Out') for mixdown_start.")
                ch_id = outputs[0]["id"]
            else:
                stems.exact_id(channel, {ch["id"] for ch in mixer["channels"]})
                ch_id = self._resolve_channel_id(session, project, channel, mixer=mixer)
            ch_row = next((c for c in mixer["channels"] if c["id"] == ch_id), None)
            if ch_row is None or not ch_row.get("role"):
                raise BridgeError("Could not resolve mixer channel kind for headless audio export.")
            # Deploy 21 bridges set the stock export job's signal path explicitly (reported as diagnostics).
            signal_path = None
            if project.supports("inspect_headless_audio_export_signal_path"):
                try:
                    pins = session.call("inspect_headless_audio_export_signal_path")
                except BridgeError:
                    pins = {}
                if pins.get("signal_path_supported") is True:
                    signal_path = _signal_path or "auto"
            path_mode = signal_path
            guard = ExportGuard(mixer)
            prepared = False

            def render(ch_row, requested_stem, last):
                nonlocal prepared
                ch_id = ch_row["id"]
                file_stem = free_export_stem(directory, requested_stem)
                renamed = renamed_output(directory, requested_stem, file_stem)
                signal_path = path_mode
                if path_mode == "auto":
                    signal_path = "complete_master_fx" if ch_row.get("role") == "OutputChannel" else "complete"
                if not prepared:
                    guard.prepare(session, project, checkpoint)
                    prepared = True
                try:
                    fx_channels = self._refuse_export_into_bus(session, project, mixer, ch_row, checkpoint)
                    # An export prepares the strip modules it renders; see _STRIP_EXPORT_FREEZE_NOTE.
                    _EXPORTED_CHANNELS.setdefault(project.id, set()).add("*" if ch_row.get("role") == "OutputChannel" else ch_id)
                    serial = int(ch_id.rsplit("-", 1)[1])
                    with observing_export(self, project.id, status_token) as token, stems.budget(session, batch_deadline):
                        started = start_audio_export_headless(
                            session, project, directory, file_stem, sample_rate, bit_depth, serial, str(ch_row["role"]),
                            eff_start, eff_len, checkpoint, status_token=token, signal_path=signal_path,
                            expect_sound=expect_sound, guard=guard,
                        )
                except (ValueError, BridgeError) as exc:
                    if guard.stopped and getattr(exc, "outcome", None) != "unknown":
                        guard.finish({}, self, session, project, checkpoint)
                    raise
                if signal_path is not None and started.get("status") == "completed":
                    path_read = started.get("signal_path") or {}
                    if path_read.get("applied") is not True or path_read.get("after", signal_path) != signal_path:
                        started["incomplete_signal_path"] = True
                        started["warning"] = f"Cubase did not confirm signal path {signal_path!r} ({path_read.get('error')})."
                if auto_verify and started.get("ok") is True and isinstance(started.get("job_id"), int):
                    try:
                        started["verified_poll"] = poll_audio_export_headless(session, project, int(started["job_id"]))
                    except (BridgeError, MemoryError, OSError, ValueError, ModalDialogUp) as exc:
                        if isinstance(exc, ModalDialogUp):
                            started.update(busy=True, reason="modal_dialog_open", dialogs=exc.names,
                                           collaboration={"pause": True, "reasons": ["modal_dialog_open"]})
                        low = isinstance(exc, MemoryError) or isinstance(exc.__cause__, MemoryError)
                        started["verified_poll_error"] = "insufficient_memory" if low else str(exc)
                if fx_channels:
                    # Sends are not read per slot (cost); an FX bus without channels passes nothing (measured).
                    started["incomplete_signal_path"] = True
                    started["warning"] = (f"FX channels without a channel configuration ({', '.join(fx_channels[:6])}) pass no "
                                          "audio, so anything sent to them is missing here (and in playback). "
                                          + self._SILENT_BUS_FIX)
                if created_directory:
                    started["created_directory"] = created_directory
                if renamed:
                    started["renamed_output"] = renamed
                    started["note"] = (f"{Path(renamed['requested']).name!r} already existed. "
                                       f"The selected export target was {Path(renamed['used']).name!r}.")
                # An intermediate observation compares the mixer and transport but does not
                # restart playback. A batch owns at most one stop and one conditional resume.
                if signal_path is None and _signal_path is not None:
                    started.update(incomplete_signal_path=True, warning="This bridge did not confirm the requested signal path.")
                if render_type is not None:
                    started.update(requested_render_type=render_type,
                                   processing_note="Native signal-path readback does not prove the acoustic result.")
                if channels is None:
                    guard.finish(started, self, session, project, checkpoint)
                else:
                    stems.verify(started, ch_row, Path(directory) / (file_stem + ".wav"), auto_verify)
                signal_report(started, expect_sound)
                if (started.get("signal", {}).get("silent") is True and expect_sound is not False
                        and ch_row.get("role") == "Synth" and started.get("active_project_unchanged") is not False):
                    try:
                        diag = self._silent_instrument_diagnosis(session, project, ch_id, ch_row)
                        started["silence_hint"], started["silence_cause"] = diag["next_step"], diag["cause"]
                    except (BridgeError, ValueError, OSError, MemoryError, ModalDialogUp) as exc:
                        if isinstance(exc, ModalDialogUp):
                            started.update(busy=True, reason="modal_dialog_open", dialogs=exc.names,
                                           collaboration={"pause": True, "reasons": ["modal_dialog_open"]})
                        low = isinstance(exc, MemoryError) or isinstance(exc.__cause__, MemoryError)
                        started["diagnosis_error"] = "insufficient_memory" if low else str(exc)
                if channels is not None and not started.get("busy"):
                    # Read as late as possible, after potentially expensive WAV or plug-in observations.
                    defer = not last and stems.can_continue(started) and not stems.out_of_time(batch_deadline)
                    guard.finish(started, self, session, project, checkpoint, late=defer)
                if range_defaults:
                    started["range_defaults"] = range_defaults
                return started

            if channels is not None:
                return stems.run(targets, notes, render, batch_deadline, dict(
                    action=action, project_id=project.id, directory=directory, file_stem=file_stem,
                    sample_rate=sample_rate, bit_depth=bit_depth, start_seconds=eff_start, length_seconds=eff_len,
                    auto_verify=auto_verify, expect_sound=expect_sound, render_type=render_type))
            answer = render(ch_row, file_stem or stems._stem(None, ch_row), True)
            answer.update(channel_id=ch_id, channel_name=ch_row.get("name"), **notes)
            return answer

    _SILENT_BUS_FIX = ("Fix: create a new one with tracks_create (new Group/FX channels get Cubase's Stereo configuration), "
                       "route the sources to it with routing_set, and remove the old one.")

    def _silent_buses(self, session, project, mixer: dict) -> dict[str, str]:
        """Group/FX channels whose bus has no channel configuration (or cannot be read): name -> 'empty'|'unknown'."""
        bus = {c["name"]: c for c in mixer["channels"] if c.get("role") in ("GroupChannel", "FxChannel") and c.get("name")}
        if not bus:
            return {}
        if not project.supports("inspect_project_track_channel_settings"):
            return {name: "unknown" for name in bus}
        try:
            refs = {node.get("name"): ref for ref, node in _formal_tracks(session, project).items()}
        except BridgeError:
            return {name: "unknown" for name in bus}
        out = {}
        for name, c in bus.items():
            ref = refs.get(name)
            # Performance: a Group/FX channel's speaker configuration is fixed when the track is created, so a bus this
            # server once read as configured (same project, same track ref) is not read again (~0.3 s UI time each).
            if ref and (project.id, ref) in _CONFIGURED_BUSES:
                continue
            state = (read_bus_configuration(session, project, ref, "fx" if c["role"] == "FxChannel" else "group")["state"]
                     if ref else "unknown")
            if state == "configured":
                _CONFIGURED_BUSES.add((project.id, ref))
            else:
                out[name] = state
        return out

    def _refuse_export_into_bus(self, session, project, mixer: dict, ch_row: dict, checkpoint) -> list[str]:
        """Refuse, before any write, an export through a Group/FX bus that has no channels; return such FX names.

        Root cause (deploy21 NOTES round 3, 1294b253 v21_speaker*): Group/FX channels made with Cubase's native default
        configuration through the bridge have an EMPTY bus speaker arrangement, so they pass no audio (realtime and
        export; a channel feeding one stalled its own export into 'disk overload'). Buses with a real (Stereo)
        configuration render exactly: Group, two-level Group, Group-fed channel export, FX send and FX channel export.
        So only paths through empty (or unreadable) buses are refused; FX buses without channels are returned for
        the send warning (sends are not read per slot)."""
        silent = self._silent_buses(session, project, mixer)
        if not silent:
            return []
        role = ch_row.get("role")
        label = ch_row.get("name") or ch_row["id"]

        def why(name: str) -> str:
            return ("has no channel configuration (0 channels), so it passes no audio" if silent[name] == "empty"
                    else "has a channel configuration Cubase did not confirm (it is read only while the transport is "
                         "stopped: stop playback and retry)")

        if role in ("GroupChannel", "FxChannel") and label in silent:
            raise ValueError(f"Nothing was written: the {role.replace('Channel', '')} channel {label!r} {why(label)}. "
                             + self._SILENT_BUS_FIX)
        feeding = []
        for c in mixer["channels"]:
            if c.get("role") in ("OutputChannel", "InputChannel", "VCAChannel", None):
                continue
            try:
                route = read_routing(session, project, c["id"], "output", prepare_choices=False, checkpoint=checkpoint)
            except (BridgeError, KeyError, ValueError):
                continue
            name = ((route or {}).get("current") or {}).get("name")
            if name in silent and name != c.get("name"):
                feeding.append((c.get("name") or c["id"], name))
        if feeding:
            pairs = ", ".join(f"{s} -> {d}" for s, d in feeding[:8])
            raise ValueError(
                f"Nothing was written: {pairs} output into {feeding[0][1]!r}, which {why(feeding[0][1])}; that signal "
                "would be missing from the file (it is silent in playback too). " + self._SILENT_BUS_FIX)
        return sorted(n for n in silent if any(c.get("name") == n and c.get("role") == "FxChannel" for c in mixer["channels"]))

    def _export_dialogs(self, request_id: int) -> list[str]:
        """A matching job identifies the render but cannot identify the owner of a modal."""
        ui = self._ui_status_quiet()
        if not ui or not ui.get("main_lane_busy") or str(ui.get("main_lane_last_request")) != str(request_id):
            return []
        try:
            return [str(w.get("title") or w.get("class") or "untitled") for w in ui_ops.windows(self._ui_lane())
                    if w.get("visible") and w.get("enabled") and w.get("likely_modal")]
        except (BridgeError, OSError, ValueError):
            return []

    # ---- In-process UI layer (build 7583990f+) ----------------------------

    def _ui_lane(self, timeout: float = 5.0) -> UiLane:
        return UiLane(Path(self.mailbox.root), timeout)

    def _ui_status_quiet(self) -> dict | None:
        try:
            return self._ui_lane(1.5).call("ui_status")
        except (BridgeError, OSError, ValueError, AttributeError, TypeError):
            return None

    def _modal_dialogs(self, pid: int) -> list[dict]:
        """Modal dialogs with their whitelist rule: UI lane first, read-only outside census as fallback."""
        try:
            rows = ui_ops.windows(self._ui_lane(1.5))
        except (BridgeError, OSError, ValueError):
            try:
                rows = external_census(pid)
            except OSError:
                return []
        return ui_ops.dialogs(rows)

    def _confirm_open(self, session, pid: int, open_path: str, answered: list[dict], exc: BridgeError | None) -> dict | None:
        """After whitelisted dialog answers, confirm from the project registry that `open_path` became active."""
        target = os.path.normcase(str(Path(open_path).resolve()))
        deadline = time.monotonic() + 45.0
        while time.monotonic() < deadline:
            time.sleep(0.5)
            # The caller's session is reused (the mailbox lock is not re-entrant). The main lane answers again
            # once the open handler, released by the dialog answer, has published its reply.
            try:
                gate = session.call("inspect_native_project_activation_gate")
                root = (gate.get("registry") or {}).get("active_project_root")
                if not isinstance(root, str) or HEX_HANDLE.fullmatch(root) is None:
                    continue
                doc = session.call(f"inspect_native_project_path:expected_pid={pid}:expected_root={root}")
            except BridgeError:
                continue
            path = doc.get("path") if doc.get("ok") is True and doc.get("native_path_verified") is True else None
            if isinstance(path, str) and os.path.normcase(str(Path(path))) == target:
                return {"status": "applied", "opened_via": "open_native_project + whitelisted dialog answer",
                        "project_id": f"{gate['pid']}.{gate['thread']}.{root}", "project_root_token": root,
                        "active": True, "document_path": path, "dialogs_answered": answered,
                        **({"original_request_id": str(exc.request_id)} if exc is not None else {}),
                        "verified_by": "independent native read: active project's document path equals open_path"}
        return {"status": "incomplete", "dialogs_answered": answered,
                **({"original_request_id": str(exc.request_id)} if exc is not None else {}),
                "error": "The open's dialogs were answered but the project did not become active; check cubase_status."}

    def cubase_ui(
        self,
        action: Literal["status", "windows", "dialogs", "answer_dialog", "close_window", "post_input"],
        *,
        answer: str | None = None,
        rule: str | None = None,
        window: str | None = None,
        path: str | None = None,
        input_kind: Literal["click", "key", "char"] | None = None,
        x: int | None = None,
        y: int | None = None,
        allow_input: bool = False,
        include_hidden: bool = False,
    ) -> dict:
        """Maintenance UI layer: window census, whitelisted dialog answers, window close, opt-in posted input."""
        # Measured on deploy 18: a host window class name can carry a lone UTF-16 surrogate, which made the whole
        # tool reply unserializable ("Error executing tool cubase_ui"); such characters become U+FFFD.
        return _clean_surrogates(CubaseStudio._cubase_ui(
            self, action, answer=answer, rule=rule, window=window, path=path, input_kind=input_kind, x=x, y=y,
            allow_input=allow_input, include_hidden=include_hidden))

    def _cubase_ui(
        self,
        action: Literal["status", "windows", "dialogs", "answer_dialog", "close_window", "post_input"],
        *,
        answer: str | None = None,
        rule: str | None = None,
        window: str | None = None,
        path: str | None = None,
        input_kind: Literal["click", "key", "char"] | None = None,
        x: int | None = None,
        y: int | None = None,
        allow_input: bool = False,
        include_hidden: bool = False,
    ) -> dict:
        lane = self._ui_lane()
        if action == "status":
            return lane.call("ui_status")
        if action in ("windows", "dialogs"):
            try:
                rows, source = ui_ops.windows(lane, all_windows=include_hidden), "bridge_ui_lane"
            except BridgeError:
                pids = list_cubase_processes()
                if not pids:
                    raise
                rows, source = external_census(pids[0]), "external_read_only_census"
            if action == "windows":
                return {"source": source, "windows": rows, "dialogs": ui_ops.dialogs(rows)}
            return {"source": source, "dialogs": ui_ops.dialogs(rows), "whitelist": {
                k: {"answers": sorted(v["answers"]), "verified_live": v["verified"], "meaning": v["meaning"]}
                for k, v in ui_ops.DIALOG_RULES.items()}}
        if action == "answer_dialog":
            if not answer:
                raise ValueError("answer_dialog needs answer (see action='dialogs' for each dialog's answers).")
            return ui_ops.answer_dialog(lane, answer, rule=rule, path=path, handle=window)
        if not window:
            raise ValueError(f"{action} needs window (a handle from action='windows').")
        if action == "close_window":
            reply = lane.call(f"ui_close:{window}")
            if reply.get("ok") is not True:
                return {"status": "refused", "error": reply.get("error")}
            gone = ui_ops._wait_gone(lane, window, 5.0)
            return {"status": "applied" if gone else "incomplete", "window_closed": gone,
                    "dialogs_now": ui_ops.dialogs(ui_ops.windows(lane)),
                    **({} if gone else {"error": "SC_CLOSE was posted but the window is still open (a prompt may be up)."})}
        if not allow_input:
            raise ValueError("post_input is off by default; pass allow_input=true to post input to a Cubase window.")
        if input_kind is None or x is None:
            raise ValueError("post_input needs input_kind and x (and y for click).")
        reply = lane.call(f"ui_input:{window}:{input_kind}:{int(x)}:{int(y or 0)}:enable=1")
        return {**{k: v for k, v in reply.items() if k not in ("id", "pid", "thread", "protocol", "lane")},
                "status": "posted" if reply.get("ok") else "refused",
                "note": "Posted input is not verified by the bridge; capture the window or read state to confirm."}

    def window_capture(self, *, window: str | None = None, title_contains: str | None = None,
                       path: str | None = None, max_side: int = 1568) -> tuple[dict, bytes]:
        """Render one Cubase window to PNG without focus/z-order change (UI lane PrintWindow, outside fallback)."""
        source = "bridge_ui_lane"
        try:
            rows = ui_ops.windows(self._ui_lane())
        except BridgeError:
            pids = list_cubase_processes()
            if not pids:
                raise
            rows, source = external_census(pids[0]), "external_read_only_census"
        if window is None:
            needle = (title_contains or "").casefold()
            hits = [w for w in rows if needle and needle in str(w.get("title", "")).casefold()]
            if len(hits) != 1:
                raise ValueError(f"title_contains must match exactly one visible window; matched {[w.get('title') for w in hits]}. "
                                 f"Visible: {[w.get('title') for w in rows][:20]}")
            window = str(hits[0]["handle"])
        title = next((w.get("title") for w in rows if w.get("handle") == window), None)
        out_png = Path(path) if path else Path(self.mailbox.root) / "ui-captures" / f"capture-{time.time_ns()}.png"
        if out_png.suffix.lower() != ".png":
            raise ValueError("path must end with .png")
        out_png.parent.mkdir(parents=True, exist_ok=True)
        meta: dict[str, Any]
        if source == "bridge_ui_lane":
            bmp = out_png.with_suffix(".bmp")
            reply = self._ui_lane(15.0).call(f"ui_capture:{window}:{utf16_hex(str(bmp.resolve()))}")
            if reply.get("ok") is not True:
                raise BridgeError(f"Cubase could not capture the window: {reply.get('error') or reply}")
            try:
                png, meta = ui_ops.encode_capture(bmp, max_side)
            finally:
                bmp.unlink(missing_ok=True)
            meta["capture_via"] = "in-process PrintWindow(PW_RENDERFULLCONTENT)"
        else:
            pixels, w, h = external_capture(int(window, 16))
            png, ow, oh = bgra_to_png(pixels, w, h, max_side)
            meta = {"width": w, "height": h, "image_width": ow, "image_height": oh,
                    "uniform_image": image_is_uniform(pixels), "capture_via": "outside PrintWindow(PW_RENDERFULLCONTENT) fallback"}
        out_png.write_bytes(png)
        meta.update(window=window, title=title, path=str(out_png), bytes=len(png), focus_or_zorder_changed=False)
        if meta.get("uniform_image"):
            meta["warning"] = "The image is a single colour: the window may be GPU-drawn and not repainted, hidden or minimized."
        return meta, png

    def cubase_command(
        self,
        action: Literal["list", "state", "run", "answer"],
        *,
        category: str | None = None,
        command: str | None = None,
        allow_unverified: bool = False,
        answer: str | None = None,
        window: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """List / query / run Cubase key commands by category+name, with independent readback. A command that opens a
        dialog returns the dialog and its answers; `answer` (with run) presses that answer when it opens, and
        action='answer' presses it on the dialog that is open now (window = its handle) and finishes the readback."""
        if action == "answer":
            return self._command_answer(answer, window, category, command)
        if action == "list":
            with self.mailbox.session() as session:
                if hasattr(session, "timeout"):
                    session.timeout = max(float(session.timeout), 20.0)
                raw = checked(session, "list_native_commands")
            cats = raw.get("categories") or []
            rows = [c for c in cats if isinstance(c, dict) and (category is None or c.get("name") == category)]
            return {"total_commands": sum(len(c.get("commands") or []) for c in cats), "category_count": len(cats),
                    "categories": [{"name": c.get("name"), "count": len(c.get("commands") or []),
                                    **({"commands": [{"name": n, "policy": ui_ops.command_policy(c["name"], n)} for n in c.get("commands") or []]}
                                       if category is not None else {})} for c in rows],
                    "policy": "verified_safe runs directly; unverified needs allow_unverified=true (the bridge still refuses its deny list); "
                              "lifecycle (File|Close, File|Quit) only through project_close."}
        if not category or not command:
            raise ValueError("state/run need category and command (see action='list').")
        wire = ui_ops.command_wire(category, command)
        policy = ui_ops.command_policy(category, command)
        if action == "state":
            with self.mailbox.session() as session:
                st = checked(session, f"query_command_state:{wire}")
            return {"category": category, "command": command, "enabled": st.get("enabled"),
                    "bridge_modal_risk": st.get("modal_risk"), "policy": policy}
        if policy == "lifecycle":
            # Pass 2 (owner: do the redirect yourself): Close/Quit run through project_close, which answers the save
            # prompt by its default policy and verifies the result.
            quit_cubase = "quit" in command.casefold() or "exit" in command.casefold()
            out = self.project_close(quit_cubase=quit_cubase, checkpoint=checkpoint)
            return {**out, "routed_to": f"project_close(quit_cubase={quit_cubase})", "category": category,
                    "command": command}
        unverified_note = None
        if policy == "unverified" and not allow_unverified:
            # Pass 2: a key command the person can simply run is run; the result says it is outside the measured list.
            unverified_note = (f"{category}|{command} is not on the verified-safe list; it was run anyway and its effect "
                               "is read back where possible.")
        before = self._command_readback(category)
        if ui_ops.runs_on_ui_thread(category, command) and self._ui_status_quiet() is not None:
            lane = self._ui_lane()
            queued = lane.call(f"ui_command:{wire}")
            if queued.get("ok") is not True:
                return {"status": "refused", "category": category, "command": command, "error": queued.get("error")}
            deadline, state, answered = time.monotonic() + 15.0, {}, []
            blocked: dict | None = None
            while time.monotonic() < deadline:
                state = lane.call("ui_status").get("deferred_command") or {}
                if state.get("state") == "returned":
                    break
                if int(state.get("running_ms") or 0) >= 300:
                    # Still inside the command after 0.3 s: it opened a modal dialog. The Add Track dialog of an
                    # AddTrack command is confirmed with its own defaults (the caller asked for that track);
                    # anything else is reported, never pressed.
                    modal = ui_ops.dialogs(ui_ops.windows(lane))
                    if modal:
                        d = modal[0]
                        if d["rule"] == "add_track" and category == "AddTrack" and not answered:
                            answered.append(ui_ops.answer_dialog(lane, "add", rule="add_track", handle=d["handle"]))
                            continue
                        if answer and len(answered) < 4 and not any(a.get("dialog") == d["handle"] for a in answered):
                            answered.append(ui_ops.answer_dialog(lane, answer, handle=d["handle"]))
                            if answered[-1].get("status") == "applied":
                                deadline = max(deadline, time.monotonic() + 15.0)
                                continue
                        blocked = d
                        break
                time.sleep(0.1)
            via = {"runs_on": "host UI thread", "deferred_command": state,
                   **({"dialogs_answered": answered} if answered else {})}
            if blocked is not None or state.get("state") != "returned":
                if blocked:
                    self._command_waiting = {"category": category, "command": command, "before": before,
                                             "policy": policy, "dialog": blocked.get("handle")}
                    choices = blocked.get("answers") or blocked.get("buttons") or []
                    blocked = {**blocked, "available_answers": choices}
                return {"status": "blocked_by_dialog" if blocked else "incomplete", "category": category,
                        "command": command, "policy": policy, **via, "effect_verified": False,
                        **({"dialog": blocked} if blocked else {}),
                        "error": (f"The command opened Cubase's dialog {blocked.get('title')!r} and is waiting for its "
                                  f"answer ({', '.join(map(str, choices)) or 'no buttons listed'}). It is left open: "
                                  "call cubase_command(action='answer', answer='<one of them>') to press it and finish "
                                  "the command's readback, or ask the user." if blocked else
                                  "The command did not return on the UI thread within 15 s.")}
        else:
            with self.mailbox.session() as session:
                queued = checked(session, f"dispatch_command:{wire}", writes=True)
            time.sleep(0.6)
            via = {"runs_on": "bridge worker thread", "queued": queued.get("queued")}
        after = self._command_readback(category)
        changed = None if before is None or after is None else before != after
        return {"status": "applied" if changed else ("dispatched_unverified" if changed is None else "no_observed_change"),
                "category": category, "command": command, "policy": policy, **via,
                "effect_verified": bool(changed), "before": before, "after": after,
                **({"note": "No independent state read exists for this command; confirm with cubase_window_capture."}
                   if changed is None else {}),
                **({"unverified_command": unverified_note} if unverified_note else {})}

    _command_waiting: dict | None = None

    def _command_answer(self, answer: str | None, window: str | None, category: str | None, command: str | None) -> dict:
        """Press `answer` on the dialog a key command opened (or the one named by window), wait for the command to
        return on the UI thread, then read its effect back like action='run'."""
        if not answer:
            raise ValueError("action='answer' needs answer (one of the dialog's available_answers).")
        if self._ui_status_quiet() is None:
            raise BridgeError("The UI lane is not available, so no dialog can be answered from here.")
        lane = self._ui_lane()
        waiting = self._command_waiting or {}
        handle = window or waiting.get("dialog")
        pressed = ui_ops.answer_dialog(lane, answer, handle=handle)
        out: dict[str, Any] = {"answered": pressed}
        if pressed.get("status") != "applied":
            return {"status": "refused" if not pressed.get("pressed") else "incomplete", **out,
                    "error": pressed.get("error") or "The answer was not accepted.",
                    "dialogs": ui_ops.dialogs(ui_ops.windows(lane))}
        deadline, state = time.monotonic() + 15.0, {}
        while time.monotonic() < deadline:
            state = lane.call("ui_status").get("deferred_command") or {}
            if state.get("state") in ("returned", None, "idle"):
                break
            if int(state.get("running_ms") or 0) >= 300 and ui_ops.dialogs(ui_ops.windows(lane)):
                nxt = ui_ops.dialogs(ui_ops.windows(lane))[0]
                self._command_waiting = {**waiting, "dialog": nxt.get("handle")}
                return {"status": "blocked_by_dialog", **out, "deferred_command": state,
                        "dialog": {**nxt, "available_answers": nxt.get("answers") or nxt.get("buttons") or []},
                        "error": "Cubase opened another dialog; answer it the same way."}
            time.sleep(0.1)
        self._command_waiting = None
        cat = category or waiting.get("category")
        before = waiting.get("before") if (category is None or category == waiting.get("category")) else None
        after = self._command_readback(cat) if cat else None
        changed = None if before is None or after is None else before != after
        return {"status": "applied" if changed else ("answered" if changed is None else "no_observed_change"),
                "category": cat, "command": command or waiting.get("command"), **out, "deferred_command": state,
                "effect_verified": bool(changed), "before": before, "after": after}

    def _ui_run_command(self, lane: UiLane, category: str, command: str, timeout: float = 5.0) -> bool:
        """Run one UI-thread command on the UI lane and wait until it returned (no dialog handling)."""
        queued = lane.call(f"ui_command:{ui_ops.command_wire(category, command)}")
        if queued.get("ok") is not True:
            return False
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if (lane.call("ui_status").get("deferred_command") or {}).get("state") == "returned":
                return True
            time.sleep(0.05)
        return False

    _MAIN_METER_NOTE = (
        "Cubase creates the Main output's loudness meter the first time the Meter (电平) tab of the project window's "
        "right zone is shown in this Cubase session; until then there is nothing to read. ")

    def _prepare_main_meter(self, session, project) -> dict:
        """Create Cubase's Main meter by showing the right zone once, then put the layout back.

        Measured on build 7583990f: in a fresh Cubase process a project whose layout hides the right zone reads
        main_big_meter_not_initialized; showing the right zone (which reopens its last tab, normally 电平) creates the
        meter, and it keeps measuring after the zone is hidden again. Toggling twice restores the visible layout.
        """
        if self._ui_status_quiet() is None:
            return {"main_meter_created": False, "note": self._MAIN_METER_NOTE + "Show the right zone's 电平 tab once."}
        lane = self._ui_lane()
        out: dict[str, Any] = {"action": "Window Zones|Show/Hide Right Zone toggled, then toggled back"}
        first = self._ui_run_command(lane, "Window Zones", "Show/Hide Right Zone")
        created = False
        if first:
            for _ in range(6):
                time.sleep(0.25)
                try:
                    probe = read_master_loudness(session, project)
                except BridgeError:
                    continue
                if (probe.get("native_diagnostics") or {}).get("existing_big_meter") is True:
                    created = True
                    break
        restored = self._ui_run_command(lane, "Window Zones", "Show/Hide Right Zone") if first else True
        out.update(main_meter_created=created, layout_restored=restored)
        if not created:
            out["note"] = (self._MAIN_METER_NOTE + "Toggling the right zone did not create it (its remembered tab is "
                           "probably not 电平): open the right zone's 电平 tab once in Cubase, then read again.")
        if not restored:
            out["warning"] = "The right zone was shown but could not be hidden again; hide it with Window Zones|Show/Hide Right Zone."
        return out

    def _command_readback(self, category: str) -> dict | None:
        try:
            if category == "AddTrack":
                ov = self.project_overview(include_mixer=False, include_inserts=False)
                return {"tracks": sorted((t.get("name") or "", t.get("kind") or "") for t in ov.get("tracks") or [])}
            if category == "Transport":
                tr = self.transport_read()
                return {k: tr.get(k) for k in ("playing", "recording", "position", "cycle")}
        except BridgeError:
            return None
        return None

    def _activate_for_close(self, before: dict, target_root: str | None,
                            checkpoint: Callable[[], None] | None) -> tuple[dict, dict | None, dict | None]:
        """Pick the project project_close closes and activate it first when needed.

        Returns (fresh status, activation result or None, refusal or None).
        """
        rows = [p for p in before.get("open_projects") or [] if isinstance(p, dict) and isinstance(p.get("root"), str)]
        roots = [p["root"] for p in rows]
        active = next((p["root"] for p in rows if p.get("active") is True), None)
        if not before.get("connected"):
            return before, None, None
        if target_root is not None:
            wanted = target_root.strip().lower().rsplit(".", 1)[-1]
            if wanted not in roots:
                return before, None, {"status": "refused", "open_projects": rows,
                                      "error": f"No open project has root {target_root!r}; nothing was closed. "
                                               "Use a root from open_projects."}
        elif before.get("active_project") or not roots:
            return before, None, None
        elif len(roots) > 1:
            return before, None, {"status": "refused", "open_projects": rows,
                                  "error": "No project is active and several are open ("
                                           + ", ".join(roots) + "); nothing was closed. Pass target_root=<root> "
                                           "to close one of them."}
        else:
            wanted = roots[0]
        if wanted == active and before.get("active_project"):
            return before, None, None
        if busy := ui_ops.lifecycle_busy(ui_ops.windows(self._ui_lane())):
            return before, None, busy
        activation = self._project_switch(wanted, checkpoint=checkpoint)
        if activation.get("status") not in ("applied", "no_change"):
            return before, activation, {"status": "refused", "open_projects": rows, "activation": activation,
                                        "error": f"Could not activate project {wanted} before closing it; nothing "
                                                 f"was closed. {activation.get('error') or ''}".strip()}
        after = self.status(probe_timeout=5.0)
        if not after.get("active_project") or (after.get("project_id") or "").rsplit(".", 1)[-1] != wanted:
            return after, activation, {"status": "refused", "open_projects": after.get("open_projects"),
                                       "activation": activation,
                                       "error": f"Project {wanted} did not become active; nothing was closed."}
        return after, activation, None

    @staticmethod
    def _parse_ruler_bars(ocr_text: str | None) -> list[int]:
        """Extract strictly increasing timeline ruler bar numbers from Project window ruler OCR."""
        nums: list[int] = []
        for raw_line in (ocr_text or "").splitlines():
            line = raw_line.strip()
            if not line or "/" in line or ":" in line:
                continue
            for tok in re.findall(r"\b\d{1,4}\b", line):
                val = int(tok)
                if 1 <= val <= 999:
                    nums.append(val)
        if not nums:
            return []
        # Find longest strictly increasing subsequence with plausible ruler step (1..32 bars).
        n = len(nums)
        best: list[list[int]] = [[x] for x in nums]
        for i in range(n):
            for j in range(i):
                diff = nums[i] - nums[j]
                if 1 <= diff <= 32 and len(best[j]) + 1 > len(best[i]):
                    best[i] = best[j] + [nums[i]]
        return max(best, key=lambda seq: (len(seq), -seq[0] if seq else 0))

    @staticmethod
    def _lower_zone_detected(ocr_text: str | None) -> bool:
        """True when Cubase 15's Lower Zone tab strip markers appear in the bottom strip OCR."""
        from .adapters.win_ocr import compact
        body = compact(ocr_text or "")
        markers = (
            "采样器控制", "和弦击垫", "midi外挂", "调制器", "drummachine", "rummachine",
            "samplercontrol", "chordpads", "midiremote", "modulators",
        )
        return any(m in body for m in markers)

    def project_view_range(
        self,
        *,
        start: ProjectPositionSpec | None = None,
        end: ProjectPositionSpec | None = None,
        mode: Literal["range", "full"] = "range",
        hide_lower_zone: bool | None = None,
        restore_locators: bool = True,
        verify_capture: bool = True,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Show a specified musical range (or full project) in the active Cubase Project window, with optional Lower Zone
        collapse. Independently reports both `project_timeline` (arrangement content & locators) and `window_view`
        (Project window zoom, Lower Zone visibility, and OCR-verified visible ruler bars)."""
        from .adapters.win_ocr import ocr_image

        st = self.status(probe_timeout=8.0)
        if not st.get("connected") or not st.get("active_project"):
            raise BridgeError("No active Cubase project is open to view.")
        doc = st.get("document_path")
        proj_name = Path(doc).stem if isinstance(doc, str) else None

        # 1) Independently read the project timeline (arrangement content span + locators).
        # The entire project contributes to the timeline. Only the underlying native reads are paged.
        from sys import maxsize
        arr = self.arrangement_read(limit=maxsize)
        tr = self.transport_read()
        items = [x for x in (arr.get("items") or []) if isinstance(x, dict)]
        midi_parts = [x for x in items if x.get("kind") == "midi_part"]
        audio_events = [x for x in items if x.get("kind") != "midi_part"]

        def _bar_of(entry: dict, *keys: str) -> int | None:
            for key in keys:
                pos = entry.get(key)
                if isinstance(pos, dict) and isinstance(pos.get("bar"), int):
                    return int(pos["bar"])
                if isinstance(pos, str):
                    m = re.match(r"^(\d+)[.:]", pos.strip())
                    if m:
                        return int(m.group(1))
            return None

        start_bars = [b for b in (_bar_of(e, "start_position", "start", "project_start") for e in items) if b is not None]
        end_bars = [b for b in (_bar_of(e, "end_position", "end", "project_end") for e in items) if b is not None]
        lp = tr.get("locators_and_punch") or {}
        prev_left_sec = lp.get("left_seconds", tr.get("left_locator_seconds"))
        prev_right_sec = lp.get("right_seconds", tr.get("right_locator_seconds"))
        project_timeline: dict[str, Any] = {
            "document_path": doc,
            "total_items": arr.get("total_items", len(items)),
            "midi_part_count": len(midi_parts),
            "audio_event_count": len(audio_events),
            "content_first_bar": min(start_bars) if start_bars else None,
            "content_last_bar": max(end_bars) if end_bars else None,
            "bpm": tr.get("bpm"),
            "locators": {
                "left_seconds": prev_left_sec,
                "right_seconds": prev_right_sec,
                "cycle_enabled": lp.get("cycle_enabled"),
            },
        }

        # 2) Locate and activate the active Project window in-process.
        lane = self._ui_lane(10.0)
        rows = ui_ops.windows(lane)
        win = ui_ops.project_window(rows, proj_name) if proj_name else None
        if win is None:
            proj_wins = [w for w in rows if w.get("visible") and str(w.get("title", "")).startswith("Cubase")
                         and str(w.get("class", "")).startswith("SteinbergWindowClass")]
            win = proj_wins[0] if len(proj_wins) == 1 else None
        if win is None:
            return {
                "status": "refused",
                "error": f"Could not identify the active Project window ({proj_name!r}).",
                "project_timeline": project_timeline,
                "visible_windows": [w.get("title") for w in rows],
            }
        win_handle = str(win["handle"])
        lane.call(f"ui_activate:{win_handle}")
        time.sleep(0.15)

        def _capture_and_inspect() -> tuple[dict, list[int], list[int], bool | None, str | None]:
            meta, _png = self.window_capture(window=win_handle, max_side=2560)
            png_path = Path(meta["path"])
            # Crop just the ruler labels, excluding the left/right locator triangles above them.
            # Including the upper ruler edge can suppress the final visible label in Windows OCR.
            ruler = ocr_image(png_path, lang="en-US", region=(0.298, 0.096, 0.978, 0.116)) or ""
            ruler_r = ocr_image(png_path, lang="en-US", region=(0.60, 0.096, 0.978, 0.116)) or ""
            lower_txt = ocr_image(png_path, lang="zh-Hans-CN", region=(0.05, 0.88, 0.96, 0.995))
            bars_all = self._parse_ruler_bars(ruler + "\n" + ruler_r)
            bars_r = self._parse_ruler_bars(ruler_r)
            lower_open = self._lower_zone_detected(lower_txt) if lower_txt is not None else None
            return meta, bars_all, bars_r, lower_open, str(png_path)

        lower_zone_toggled = False
        lower_zone_before: bool | None = None
        if hide_lower_zone is not None:
            _, _, _, lower_zone_before, _ = _capture_and_inspect()
            want_open = not bool(hide_lower_zone)
            if lower_zone_before is None or lower_zone_before != want_open:
                wire_lz = ui_ops.command_wire("Window Zones", "Show/Hide Lower Zone")
                lane.call(f"ui_command:{wire_lz}")
                lower_zone_toggled = True
                time.sleep(0.4)

        # 3) Execute requested zoom: `to_locators` for explicit [start, end], else `full`.
        use_range = mode == "range" and (start is not None or end is not None)
        req_start = start if start is not None else "1:1"
        req_end = end
        zoom_reply: dict[str, Any] = {}
        locators_restored: bool | None = None
        if use_range:
            if req_end is None:
                last_b = project_timeline["content_last_bar"] or 17
                req_end = f"{last_b + 1}:1"
            self.transport_control("set_locators", left=req_start, right=req_end, checkpoint=checkpoint)
            lane.call(f"ui_activate:{win_handle}")
            time.sleep(0.1)
            with self.mailbox.session() as session:
                zoom_reply = session.call("zoom_view:to_locators", writes=True, checkpoint=checkpoint)
            if restore_locators and isinstance(prev_left_sec, (int, float)) and isinstance(prev_right_sec, (int, float)) and prev_right_sec > prev_left_sec:
                try:
                    self.transport_control("set_locators", left_seconds=float(prev_left_sec),
                                           right_seconds=float(prev_right_sec), checkpoint=checkpoint)
                    locators_restored = True
                except (BridgeError, ValueError):
                    locators_restored = False
        else:
            with self.mailbox.session() as session:
                zoom_reply = session.call("zoom_view:full", writes=True, checkpoint=checkpoint)

        window_view: dict[str, Any] = {
            "window_handle": win_handle,
            "window_title": win.get("title"),
            "mode": "range" if use_range else "full",
            "requested_range": {"start": str(req_start), "end": str(req_end)} if use_range else None,
            "zoom_command": zoom_reply.get("command") or ("Zoom to Locators" if use_range else "Zoom Full"),
            "zoom_dispatched": zoom_reply.get("ok") is True and zoom_reply.get("dispatched") is True,
            "zoom_history_changed": zoom_reply.get("verified"),
            "locators_restored": locators_restored,
            "lower_zone_toggled": lower_zone_toggled,
            "lower_zone_before": lower_zone_before,
        }

        if verify_capture:
            time.sleep(0.3)
            _, visible_bars, bars_r, lower_after, cap_path = _capture_and_inspect()
            window_view["visible_ruler_bars_ocr"] = visible_bars
            est_min = visible_bars[0] if visible_bars else None
            # Windows UWP OCR suppresses isolated 1-digit bar labels (1..9) on the purple Cycle bar.
            # When double-digit bars start at 10 and right-half spacing spans the full arrangement width back to bar 1,
            # report both the raw OCR bars and the spacing-derived left bar edge.
            if visible_bars and visible_bars[0] == 10 and len(bars_r) >= 2:
                span_r = bars_r[-1] - bars_r[0]
                if span_r > 0:
                    est_total = round((0.975 - 0.295) * (span_r + 1) / 0.38)
                    derived_min = max(1, visible_bars[-1] - est_total)
                    if derived_min < visible_bars[0]:
                        est_min = derived_min
                        window_view["visible_bar_min_note"] = (
                            "Windows OCR skips single-digit ruler ticks (1..9); left bar estimated from right-half bar spacing."
                        )
            window_view["visible_bar_min"] = est_min
            window_view["visible_bar_max"] = visible_bars[-1] if visible_bars else None
            window_view["lower_zone_visible"] = lower_after
            window_view["capture_path"] = cap_path
            if use_range and visible_bars and est_min is not None:
                try:
                    req_s_bar = int(re.match(r"^(\d+)", str(req_start)).group(1)) if re.match(r"^(\d+)", str(req_start)) else None
                    req_e_bar = int(re.match(r"^(\d+)", str(req_end)).group(1)) if re.match(r"^(\d+)", str(req_end)) else None
                except (AttributeError, ValueError):
                    req_s_bar = req_e_bar = None
                if req_s_bar is not None and req_e_bar is not None:
                    step = max(1, (visible_bars[-1] - visible_bars[0]) // max(1, len(visible_bars) - 1)) if len(visible_bars) >= 2 else 1
                    window_view["requested_range_visible"] = (
                        est_min <= req_s_bar and (visible_bars[-1] + step) >= req_e_bar
                    )
        return {
            "status": "applied" if window_view["zoom_dispatched"] else "incomplete",
            "project_timeline": project_timeline,
            "window_view": window_view,
        }

    def project_close(self, *, unsaved: Literal["refuse", "discard", "save"] = "refuse", quit_cubase: bool = False,
                      target_root: str | None = None, checkpoint: Callable[[], None] | None = None) -> dict:
        """d55 decision 1: the active project's own pending receipts are retained first (core/own_receipts)."""
        self._close_cached_browsers()
        settled = None if quit_cubase else self._settle_own_receipts("closing a project")
        out = self._project_close(unsaved=unsaved, quit_cubase=quit_cubase, target_root=target_root, checkpoint=checkpoint)
        if isinstance(out, dict) and out.get("status") == "applied":
            self._forget_project()
            if quit_cubase and out.get("cubase_exited"):
                _reset_all_host_state()
            elif out.get("closed_root"):
                _forget_project_root(out.get("closed_root"))
        if settled and isinstance(out, dict):
            out = {**out, "receipts_settled": settled["fact"]}
        return out

    def _project_close(self, *, unsaved: Literal["refuse", "discard", "save"] = "refuse", quit_cubase: bool = False,
                       target_root: str | None = None, checkpoint: Callable[[], None] | None = None) -> dict:
        """Close the active project (or quit Cubase) and answer save prompts by policy, then verify independently.

        target_root closes that open project (activating it first when it is not the active one). Without it, an
        inactive project is activated and closed when it is the only one open; with several inactive ones the
        call refuses and names them.
        """
        if self._ui_status_quiet() is None:
            # Measured on deploy 18: right after a project activation the UI lane can miss the 1.5 s probe while Cubase
            # finishes switching, which is not a missing capability. Probe once more with a longer wait.
            try:
                self._ui_lane(8.0).call("ui_status")
            except (BridgeError, OSError, ValueError, AttributeError, TypeError):
                raise BridgeError("Nothing was closed: the bridge UI lane did not answer (Cubase may still be busy "
                                  "activating a project, or the bridge predates build 7583990f). Retry in a moment, or "
                                  "close the project in Cubase yourself.") from None
        lane = self._ui_lane()
        if quit_cubase:
            target_pid = getattr(getattr(self.mailbox, "identity", None), "pid", None)
            ui_st: dict[str, Any] = {}
            try:
                ui_st = lane.call("ui_status")
            except BridgeError:
                ui_st = {}
            if not isinstance(target_pid, int) and isinstance(ui_st.get("pid"), int):
                target_pid = ui_st["pid"]
            all_pids = list_cubase_processes()
            pids = [target_pid] if (isinstance(target_pid, int) and target_pid in all_pids) else all_pids
            deferred = ui_st.get("deferred_command") or {}
            quit_already_running = (
                deferred.get("state") == "running"
                and str(deferred.get("command") or "").casefold() in ("file|quit", "quit")
            )
            if busy := ui_ops.lifecycle_busy(ui_ops.windows(lane)):
                return {**busy, "target_pid": target_pid, "prompts": []}
            if quit_already_running:
                return {"status": "busy", "busy": True, "reason": "quit_in_progress", "target_pid": target_pid,
                        "prompts": [], "error": "Another quit is in progress. Leave it to the user."}
            queued = lane.call("ui_command:File|Quit")
            if queued.get("ok") is not True:
                if busy := ui_ops.lifecycle_busy(ui_ops.windows(lane)):
                    return {**busy, "target_pid": target_pid, "prompts": []}
                return {"status": "refused", "error": queued.get("error")}
            settled = ui_ops.settle_prompts(lane, unsaved, done=lambda: not set(pids) & set(list_cubase_processes()), seconds=90.0)
            if settled.get("busy"):
                return {**settled, "status": "incomplete", "target_pid": target_pid, "prompts": settled.get("answered")}
            gone = not set(pids) & set(list_cubase_processes())
            cancelled = unsaved == "refuse" and any(a.get("answer") == "cancel" and a.get("status") == "applied"
                                                    for a in settled.get("answered") or [])
            return {"status": "applied" if gone else ("refused" if cancelled else "incomplete"),
                    "cubase_exited": gone, "target_pid": target_pid, "prompts": settled.get("answered"),
                    **({} if gone else {"stopped_on": settled.get("stopped_on"), "error": settled.get("error") or
                        ("Quit was cancelled at a save prompt (unsaved='refuse')." if unsaved == "refuse" else "Cubase is still running.")})}
        before = self.status(probe_timeout=5.0)
        before, activation, refusal = self._activate_for_close(before, target_root, checkpoint)
        if refusal is not None:
            return refusal
        if not before.get("connected") or not before.get("active_project"):
            others = before.get("open_projects") or []
            return {"status": "refused", "open_projects": others, "error": "No active project to close." + (
                " Other projects are open but none is active: pass target_root=<root> from open_projects, "
                "or use quit_cubase=true." if others else ""), **({"activation": activation} if activation else {})}
        doc = before.get("document_path")
        name = Path(doc).stem if isinstance(doc, str) else None
        rows = ui_ops.windows(lane)
        if busy := ui_ops.lifecycle_busy(rows):
            return {**busy, "prompts": [], "closed_project": None}
        win = ui_ops.project_window(rows, name) if name else None
        if win is None:
            return {"status": "refused", "error": f"Could not identify the active project's window ({name!r}).",
                    "windows": [w.get("title") for w in rows]}
        root = (before.get("project_id") or "").rsplit(".", 1)[-1]
        closed = lane.call(f"ui_close:{win['handle']}")
        if closed.get("ok") is not True:
            return {"status": "refused", "error": closed.get("error")}
        # DeepSeek d4: the first close request can be spent on an open popup menu (#32768) or a plug-in editor window
        # and Cubase never shows its save prompt; the runner then waited 45 s and left the project open. When nothing
        # was answered, no dialog is up and the window is still there, the close is posted again (at most twice).
        close_attempts = 1
        while True:
            last = close_attempts >= 3
            settled = ui_ops.settle_prompts(lane, unsaved, done=lambda: _window_gone(lane, win["handle"]),
                                            target_window=win["handle"], seconds=45.0 if last else 12.0)
            if (settled.get("finished") or settled.get("answered") or settled.get("stopped_on") or last
                    or _window_gone(lane, win["handle"])):
                break
            if busy := ui_ops.lifecycle_busy(ui_ops.windows(lane)):
                settled.update(busy)
                break
            again = lane.call(f"ui_close:{win['handle']}")
            if again.get("ok") is not True:
                break
            close_attempts += 1
        if settled.get("busy"):
            return {**settled, "status": "incomplete", "project": doc, "closed_project": None,
                    "close_attempts": close_attempts, "prompts": settled.get("answered")}
        if close_attempts > 1:
            settled = {**settled, "close_attempts": close_attempts}
        # Build 59: after closing a heavy plug-in project (e.g. Serum 2), Cubase may hold a brief transient
        # closing/Hub modal for ~200 ms after the project window vanishes; wait for it to clear before status().
        modal_deadline = time.monotonic() + 8.0
        while True:
            try:
                after = self.status(probe_timeout=5.0)
                break
            except ModalDialogUp:
                if time.monotonic() >= modal_deadline:
                    raise
                time.sleep(0.25)
        open_after = after.get("open_projects")
        verified = after.get("connected") is True and isinstance(open_after, list)
        still_open = verified and any(p.get("root") == root for p in open_after)
        ok = verified and settled.get("finished") and not still_open
        cancelled = (unsaved == "refuse" and still_open and any(
            a.get("rule") == "save_changes" and a.get("answer") == "cancel" and a.get("status") == "applied"
            for a in settled.get("answered") or []))
        active_after = after.get("project_id") if verified and after.get("active_project") else None
        result = {"status": "applied" if ok else ("refused" if cancelled else "incomplete"),
                  "closed_project": doc if ok else None, "project": doc, "closed_root": root if ok else None,
                  "prompts": settled.get("answered"), "open_projects_after": open_after if verified else None,
                  "active_project_after": {"id": active_after, "path": after.get("document_path")} if active_after else None,
                  "verified_by": "independent cubase_status open-project list" if verified else None,
                  **({"close_attempts": settled["close_attempts"]} if settled.get("close_attempts") else {}),
                  **({"activated_first": activation} if activation else {})}
        if not ok:
            error = settled.get("error")
            if not verified:
                error = "Could not confirm the open-project list after closing. Read cubase_status before trying again."
            elif not error and cancelled:
                error = "Close was cancelled at the save prompt (unsaved='refuse'); the project stays open."
            result.update(stopped_on=settled.get("stopped_on"), error=error or "The project is still open.")
        return result

    # ---- Undo / Redo -----------------------------------------------------

    def undo_edit(
        self,
        scope: Literal["midi_batch", "track_creation", "track_removal", "project_undo", "project_redo"],
        *,
        request_id: str | None = None,
        checkpoint: Callable[[], None] | None = None,
    ) -> dict:
        """Undo a verified owned MIDI/track batch or a tracks_delete by request ID, or dispatch explicit Cubase Edit|Undo/Redo."""
        if scope != "midi_batch":
            _forget_track_joins()
        if scope == "midi_batch":
            if not request_id:
                raise ValueError("scope='midi_batch' requires request_id (the request_id or retain_request_id of the MIDI edit).")
            try:
                return dict(self.core.undo_midi_edit(request_id, checkpoint))
            except BridgeError as exc:
                from .core.transaction import TXN_ENTRY as _entries
                if "as one Cubase History entry" in str(exc) or str(request_id) in _entries:
                    # a transaction batch, or (build 46) a standalone write whose receipt went with :retain=1
                    return self._undo_transaction_entry(str(request_id), checkpoint)
                if "Provide the retain_request_id" not in str(exc):
                    raise
                # Blind d2-b31: models hold the edit's request_id. Map it to its retain request; if this server has no
                # record of it at all, use Cubase's own Edit > Undo (its last step) and say so.
                journal = getattr(self.mailbox, "journal", None)
                retain = journal.retain_for(request_id) if journal is not None and str(request_id).isdigit() else None
                if retain is not None:
                    out = dict(self.core.undo_midi_edit(retain, checkpoint))
                    return {**out, "request_id_mapped": {"given": request_id, "retain_request_id": retain}}
                out = self.undo_edit("project_undo", checkpoint=checkpoint)
                return {**out, "fell_back_to": "project_undo",
                        "note": (f"{request_id!r} is not a MIDI edit this server finalized, so Cubase's Edit > Undo was "
                                 "used: it undid Cubase's last undo step (check it with the relevant read tool).")}
        if scope == "track_creation":
            if not request_id:
                raise ValueError("scope='track_creation' requires request_id (the creation request_id from tracks_create).")
            return dict(self.core.undo_track_creation(request_id, checkpoint))
        if scope == "track_removal":
            if not request_id:
                raise ValueError("scope='track_removal' requires request_id (the request_id from tracks_delete).")
            return self.undo_track_removal(request_id, checkpoint)
        with self.mailbox.session() as session:
            project = active_project(session)
            removed = _UNDO_BLOCKED_BY_REMOVAL.get(project.id)
            if removed:
                # Measured deploy 21 (v21_corrupt f/g/h): plugin_remove is not a Cubase history step, so Edit|Undo after it
                # reverts an EARLIER step against the changed project; the next structural edit then leaves the project
                # unsaveable ('此工程损坏') and closing it crashed Cubase once.
                raise ValueError(
                    f"Nothing was undone: plugin_remove ({removed}) ran in this project and is not in Cubase's undo history, "
                    "so Edit|Undo/Redo would revert an earlier step against the changed project and corrupt it (measured: "
                    "the project can no longer be saved). Undo by hand instead: plugin_load the plugin again (its settings "
                    "were not kept), or close the project without saving and reopen the saved version.")
            mark = _REMOVAL_UNDO_TOP.get(project.id)
            if mark is not None and scope == "project_undo":
                try:
                    top = read_history_tops(session).get("undo_entry")
                except BridgeError:
                    top = mark[0]
                if top == mark[0]:
                    raise ValueError(
                        f"Nothing was undone: the last change here removed {mark[1]}, which is not a Cubase undo step, so "
                        "Edit|Undo would instead revert the change made before it. To bring the plug-in back, plugin_load "
                        "it again (its previous settings were not kept). Make any other edit first if you really want to "
                        "undo the earlier step.")
                _REMOVAL_UNDO_TOP.pop(project.id, None)
            action: Literal["undo", "redo"] = "undo" if scope == "project_undo" else "redo"
            return dict(dispatch_project_undo_redo(session, action, checkpoint))

    def _undo_transaction_entry(self, request_id: str, checkpoint: Callable[[], None] | None) -> dict:
        """Regress d2d: a MIDI batch that ran inside a transaction is one Cubase History entry (no per-batch owner
        record). It is undone with Cubase's own Undo only when that entry is the top of the History; otherwise
        nothing is undone and the result says what is on top of it."""
        from .core.transaction import TXN_ENTRY
        entry = TXN_ENTRY.get(request_id)
        with self.mailbox.session() as session:
            active_project(session)
            top = read_history_tops(session).get("undo_entry")
        if entry is None or top is None or str(top).lower() != str(entry).lower():
            raise ValueError(
                f"Nothing was undone: the MIDI edit {request_id} is one Cubase History entry "
                + ("this server did not record" if entry is None else f"({entry})")
                + f", and it is not the last undo step (top: {top}). Undo the later steps first with "
                  "undo_edit(scope='project_undo'), or edit the notes back with midi_edit.")
        out = self.undo_edit("project_undo", checkpoint=checkpoint)
        return {**out, "undid_history_entry": entry, "request_id": request_id, "via": "project_undo",
                "note": "This MIDI edit ran as one Cubase History entry, the top one; Cubase's Undo undid it."}

    # ---- Internal Resolution & Enrichment Helpers ------------------------

    @staticmethod
    def _annotate_seconds(target: dict, seconds: float, grid: ScoreGrid | None, tempo: TempoMap | None) -> None:
        if grid is not None and tempo is not None and math.isfinite(seconds):
            tick = tempo.seconds_to_tick(seconds)
            pos = format_tick_position(grid, tick)
            target["position"] = pos["formatted"]
            target["bar"] = pos["bar"]
            target["beat"] = pos["beat"]
            target["tick"] = pos["tick"]
            target["bpm"] = tempo.bpm_at_tick(tick)
            at = compact_position(grid, tempo, seconds=seconds)
            if at:
                target["at"] = at

    @staticmethod
    def _resolve_volume_gain(db: float | Literal["negative_infinity"] | None, linear_gain: float | None) -> float:
        if db is None and linear_gain is None:
            raise ValueError("For Volume automation, specify either db OR linear_gain.")
        if db is not None and linear_gain is not None:
            # DeepSeek d3 validator review: both are fine when they name the same level (0.01 dB).
            try:
                same = abs(db_to_linear(db) - float(linear_gain)) <= max(1e-9, float(linear_gain) * 0.00116)
            except (OverflowError, TypeError, ValueError):
                same = False
            if not same:
                raise ValueError(f"db={db!r} and linear_gain={linear_gain!r} are different levels: specify either db "
                                 "OR linear_gain (both only when they agree).")
            linear_gain = None
        if db is not None:
            try:
                return db_to_linear(db)
            except OverflowError as exc:
                raise ValueError("dB value is outside the representable linear gain range.") from exc
        assert linear_gain is not None
        return float(linear_gain)

    @staticmethod
    def _resolve_track_id(
        project: Project,
        rows: dict,
        target: str,
        *,
        allowed_families: tuple[str, ...] | None = None,
        occurrence_index: int | None = None,
    ) -> str:
        prefix = f"{project.id}."
        def _matches_family(fam: Any) -> bool:
            if allowed_families is None:
                return True
            if not isinstance(fam, str):
                return False
            return any(fam == f or fam.startswith(f + "_") for f in allowed_families)

        tracks = [
            node
            for node in rows.get("tree") or []
            if node.get("formal_track_compatible") is True
            and isinstance(node.get("event_ref"), str)
            and HEX_HANDLE.fullmatch(node["event_ref"])
            and _matches_family(node.get("native_class_family"))
        ]
        # 1) Exact track ID match
        if target.startswith(prefix):
            ref = target[len(prefix) :]
            if any(node["event_ref"] == ref for node in tracks):
                return target
            raise BridgeError(
                f"Track ID {target!r} was not found (or wrong track type). Refresh project_overview. "
                + CubaseStudio._track_choices(tracks, prefix)
            )
        # 2) Exact name match, then case-insensitive match
        exact = [n for n in tracks if n.get("name") == target]
        matches = exact or [n for n in tracks if isinstance(n.get("name"), str) and n["name"].casefold() == target.casefold()]
        if len(matches) == 1:
            return f"{prefix}{matches[0]['event_ref']}"
        if len(matches) > 1:
            if occurrence_index is not None and 0 <= occurrence_index < len(matches):
                return f"{prefix}{matches[occurrence_index]['event_ref']}"
            options = ", ".join(f"{n.get('name')!r} (id={prefix}{n['event_ref']})" for n in matches[:8])
            raise ValueError(f"Track name {target!r} is ambiguous. Pass an exact track ID: {options}")
        former = _former_track(project.id, target)
        if former and former[0].startswith(prefix):
            node = next((n for n in tracks if n["event_ref"] == former[0][len(prefix):]), None)
            if node is not None:
                _note_former_name(target, former[0], str(node.get("name") or former[1]))
                return former[0]
        raise BridgeError(
            f"No matching track found for {target!r}. Call project_overview to list tracks. "
            + CubaseStudio._track_choices(tracks, prefix)
            + _renamed_track_hint(project.id, target)
        )

    @staticmethod
    def _track_name(project: Project, rows: dict, track_id: str, fallback: str) -> str:
        """Display name of a resolved track; a track passed by ID must not name its part after the ID (Stage E)."""
        ref = track_id.removeprefix(f"{project.id}.")
        for node in rows.get("tree") or []:
            if node.get("event_ref") == ref and isinstance(node.get("name"), str) and node["name"].strip():
                return node["name"].strip()
        return fallback if not fallback.startswith(f"{project.id}.") else "Composed"

    @staticmethod
    def _track_choices(tracks: list[dict], prefix: str, limit: int = 10) -> str:
        if not tracks:
            return "No eligible tracks exist in the active project yet; create one with tracks_create."
        shown = ", ".join(f"{n.get('name')!r} (id={prefix}{n['event_ref']})" for n in tracks[:limit])
        more = f" (+{len(tracks) - limit} more)" if len(tracks) > limit else ""
        return f"Eligible tracks: {shown}{more}."

    @staticmethod
    def _midi_part_choices(parts: list[Part], limit: int = 8) -> str:
        """Tell an agent which MIDI part references are valid right now (or how to make one)."""
        if not parts:
            return (
                "The active project has no MIDI parts yet, so there is nothing to read or edit. "
                "Create one first with part_create(track=<Instrument or MIDI track>, name=..., start=..., end=...) "
                "and pass the part_id it returns. Do not invent placeholder part values."
            )
        shown = ", ".join(f"{p.node.get('name')!r} (id={p.id})" for p in parts[:limit])
        more = f" (+{len(parts) - limit} more; see arrangement_read)" if len(parts) > limit else ""
        return (
            f"Available MIDI parts: {shown}{more}. Pass one of these IDs or exact names "
            "(arrangement_read lists them; part_create returns part_id for new parts)."
        )

    @staticmethod
    def _resolve_part(session: MailboxSession, project: Project, parts: list[Part], target: str | None) -> Part:
        _cooperation.verify_part(project, parts, target)
        if target is None:
            return choose_part(session, parts, None)
        if target.startswith(project.id + "."):
            for part in parts:
                if part.id == target:
                    return part
            raise BridgeError(
                f"MIDI part ID {target!r} was not found in the active project (stale, deleted, or not a MIDI part). "
                + CubaseStudio._midi_part_choices(parts)
            )
        exact = [p for p in parts if p.node.get("name") == target]
        matches = exact or [
            p for p in parts if isinstance(p.node.get("name"), str) and p.node["name"].casefold() == target.casefold()
        ]
        if len(matches) == 1:
            return matches[0]
        if len(matches) > 1:
            options = ", ".join(f"{p.node.get('name')!r} (id={p.id})" for p in matches[:8])
            raise ValueError(f"MIDI part name {target!r} is ambiguous. Pass an exact part ID: {options}")
        raise BridgeError(
            f"No MIDI part matching {target!r} in the active project. " + CubaseStudio._midi_part_choices(parts)
        )

    @staticmethod
    def _bus_channel_for_track(session: MailboxSession, project: Project, ref: str, channels: list[dict]) -> str | None:
        """Mixer id of the Group/FX channel behind a Group/FX channel track (by its unique name), else None."""
        try:
            rows = checked(session, track_rows_wire(project, "tracks"))
        except BridgeError:
            return None
        nodes = [n for n in rows.get("tree") or [] if n.get("event_ref") == ref and isinstance(n.get("name"), str)]
        if len(nodes) != 1:
            return None
        # Blind r34: Cubase lists output/input channels as tracks in an "Input/Output" folder; such a track is the
        # mixer channel of the same (unique) name. MIDI/folder/marker-like tracks never map to a channel.
        family = str(nodes[0].get("native_class_family") or (nodes[0].get("typed_content_identity") or {}).get("kind") or "")
        if any(k in family for k in ("midi", "folder", "marker", "chord", "arranger", "ruler", "video", "tempo",
                                     "signature", "transpose")):
            return None
        hits = [ch for ch in channels if ch.get("name") == nodes[0]["name"]]
        if len(hits) == 1 and hits[0].get("role") in ("GroupChannel", "FxChannel", "OutputChannel", "InputChannel"):
            return hits[0]["id"]
        return None

    @staticmethod
    def _resolve_channel_id(
        session: MailboxSession,
        project: Project,
        target: str,
        *,
        mixer: MixerState | None = None,
    ) -> str:
        state = mixer if mixer is not None else read_mixer_state(session, project)
        channels = state["channels"]
        _remember_channel_names(channels)
        # 1) Exact mixer channel ID
        if any(ch["id"] == target for ch in channels):
            return target
        remapped = _proven_remap(target)
        if remapped and remapped.startswith(f"{project.id}.") and any(ch["id"] == remapped for ch in channels):
            return remapped  # blind r28: re-issued, proven earlier by the native track join
        if _MIXER_CHANNEL_ID.fullmatch(target):
            # Blind r34: an ID this server handed out earlier names its channel. Review 2026-12-17 (P0, cross-project
            # round): an explicit old ID is translated only with evidence that Cubase RE-ISSUED it - this server saw
            # the project being de-activated after the ID was issued, no channel ID of that age survived, AND the
            # project track the ID was natively joined to is joined, asked now, to a current channel (one read-only
            # request, only here where the ID is already gone). The name is no evidence: a track deleted and
            # re-created as 'Mix', or renamed while a new track became 'Mix', must never receive the old ID's
            # writes (e.g. plugin_remove emptying the new channel's insert); the renamed original is still followed.
            # NEVER resolve a channel ID from another project root.
            successor, why, old_name = _gone_channel_successor(project, target, channels, session)
            if successor is not None:
                now_name = next((ch.get("name") for ch in channels if ch["id"] == successor), None)
                _CHANNEL_RESOLUTIONS.append({
                    "requested": target, "used": successor, "name": now_name or old_name,
                    "reason": ("The project was re-activated and Cubase re-issued its mixer channel IDs; the "
                               "requested ID's project track is the same track, and this is its channel now"
                               + (f" (it was {old_name!r}, now {now_name!r})."
                                  if old_name and now_name and now_name != old_name else ".")),
                    "evidence": why})
                return successor
            current = ", ".join(f"{ch.get('name')!r} (id={ch['id']})" for ch in channels[:10] if ch.get("name")) or "(none)"
            same_name = [ch for ch in channels if old_name and ch.get("name") == old_name]
            if why in _identity.UNPROVEN_AFTER_REACTIVATION:
                was = f" (it was {old_name!r})" if old_name else ""
                there = (f" A channel named {old_name!r} exists now (id={same_name[0]['id']}), but it may be a "
                         "different channel created or renamed meanwhile, so it was not chosen for you."
                         if same_name else "")
                raise BridgeError(
                    f"Nothing was sent to Cubase: mixer channel ID {target!r}{was} is from before the project was "
                    "re-activated (Cubase re-issues channel IDs then), and which current channel it is could not be "
                    f"confirmed from its project track ({why}).{there} Choose explicitly: pass the channel name, a "
                    "current channel ID, or the project track ID (project_overview lists them; track IDs stay "
                    f"valid). Current channels: {current}."
                )
            if same_name and why in (_identity.NOT_REACTIVATED, _identity.IDS_SURVIVED, _identity.ROLE_CHANGED):
                raise BridgeError(
                    f"Nothing was sent to Cubase: mixer channel ID {target!r} (it was {old_name!r}) no longer exists, "
                    "and Cubase did not re-issue channel IDs since it was handed out, so that channel was removed. "
                    f"A channel named {old_name!r} exists now (id={same_name[0]['id']}), but it is not known to be "
                    f"the same channel ({why}). To act on the channel that is there now, pass its name "
                    f"{old_name!r} or that id."
                )
            raise BridgeError(
                f"Mixer channel ID {target!r} is no longer valid: Cubase re-issues channel IDs when a project is "
                f"switched, opened or reactivated. Current channels: {current}. Use one of these, the channel "
                "name, or the project track ID (track IDs stay valid)."
            )
        # 2) Project track ID -> native track-to-mixer join!
        prefix = f"{project.id}."
        if target.startswith(prefix):
            suffix = target[len(prefix) :]
            if HEX_HANDLE.fullmatch(suffix):
                joined = _track_channel_join(session, project, suffix)
                if joined and any(ch["id"] == joined for ch in channels):
                    return joined
                # Blind r25: the native track->mixer join covers Audio/Instrument tracks only; a Group/FX channel
                # track is the mixer channel of the same (unique) name.
                bus = CubaseStudio._bus_channel_for_track(session, project, suffix, channels)
                if bus:
                    return bus
        # 3) Exact name, then case-insensitive name
        exact = [ch for ch in channels if ch.get("name") == target]
        matches = exact or [
            ch for ch in channels if isinstance(ch.get("name"), str) and ch["name"].casefold() == target.casefold()
        ]
        if len(matches) == 1:
            return matches[0]["id"]
        if len(matches) > 1:
            options = ", ".join(f"{ch.get('name')!r} [{ch.get('role')}] (id={ch['id']})" for ch in matches[:8])
            raise ValueError(f"Mixer channel name {target!r} is ambiguous. Pass an exact channel ID: {options}")
        # 3b) A track's former name (deploy 28, blind r36c): same track, renamed by track_rename / by Cubase.
        former = _former_track(project.id, target)
        if former and former[0].startswith(prefix):
            joined = _track_channel_join(session, project, former[0][len(prefix):])
            by_name = [ch for ch in channels if ch.get("name") == former[1]]
            hit = joined if joined and any(ch["id"] == joined for ch in channels) else (
                by_name[0]["id"] if len(by_name) == 1 else None)
            if hit:
                name = next((ch.get("name") for ch in channels if ch["id"] == hit), former[1])
                _note_former_name(target, former[0], str(name))
                return hit
        # 4) Helpful diagnosis when the user/LLM passed a non-mixer project track (e.g. MIDI / Folder track).
        try:
            rows = checked(session, track_rows_wire(project, "tracks"))
            for node in rows.get("tree") or []:
                if not (node.get("formal_track_compatible") is True or node.get("track_like") is True):
                    continue
                ref = node.get("event_ref")
                tname = node.get("name")
                full_id = f"{prefix}{ref}" if isinstance(ref, str) else None
                if (
                    target == full_id
                    or target == ref
                    or (isinstance(tname, str) and tname.casefold() == target.casefold())
                ):
                    fam = node.get("native_class_family")
                    kind_info = node.get("typed_content_identity") or {}
                    tkind = fam or kind_info.get("kind") or "non-audio"
                    avail = ", ".join(
                        f"{ch.get('name')!r} [{ch.get('role')}]" for ch in channels[:10] if ch.get("name")
                    ) or "(none)"
                    if isinstance(fam, str) and (fam == "native_instrument_track_event" or fam.startswith("native_audio_track_event")):
                        detail = f"Cubase could not verify the native mixer-channel identity for track {tname or target!r} ({tkind})."
                    else:
                        detail = f"Track {tname or target!r} ({tkind}) has no audio mixer channel or VST3 insert/automation slots."
                    raise BridgeError(f"{detail} Available mixer channels: {avail}.")
        except BridgeError as exc:
            if "has no audio mixer channel" in str(exc) or "could not verify the native mixer-channel identity" in str(exc):
                raise
        except Exception:
            pass
        avail = ", ".join(f"{ch.get('name')!r}" for ch in channels[:10] if ch.get("name")) or "(none)"
        raise BridgeError(
            f"No mixer channel matching {target!r}. Available mixer channels: {avail}. Call mixer_read or project_overview."
            + _renamed_track_hint(project.id, target)
        )

    @staticmethod
    def _resolve_audio_event(session: MailboxSession, project: Project, target: str) -> tuple[list[int], str]:
        tree = checked(session, f"inspect_project_track_tree:{project.wire}")
        return CubaseStudio._match_audio_event(project, target, CubaseStudio._audio_event_nodes(tree.get("nodes") or []))

    @staticmethod
    def _audio_event_nodes(nodes: list[dict]) -> list[dict]:
        return [
            n
            for n in nodes
            if (n.get("typed_content_identity") or {}).get("kind") == "audio_event"
            and isinstance(n.get("event_ref"), str)
            and isinstance(n.get("event_path"), list)
        ]

    @staticmethod
    def _match_audio_event(project: Project, target: str, audio_nodes: list[dict]) -> tuple[list[int], str]:
        prefix = f"{project.id}."
        if target.startswith(prefix):
            ref = target[len(prefix) :]
            matched = next((n for n in audio_nodes if n["event_ref"] == ref), None)
            if matched is not None:
                return matched["event_path"], ref
            pieces = _SPLIT_PIECES.get(target)
            split_hint = (f"An earlier split replaced it with left_event_id {pieces[0]!r} and right_event_id "
                          f"{pieces[1]!r} (a split gives both pieces new IDs). " if pieces else "")
            if not pieces and target in _DELETED_AUDIO_EVENTS:
                split_hint = (f"It was deleted by audio_events_delete (request {_DELETED_AUDIO_EVENTS[target]}). To place "
                              "that audio again, audio_import the same file (the pool clip is reused) or duplicate "
                              "another event of it. ")
            raise BridgeError(
                f"Audio event ID {target!r} not found. {split_hint}Refresh project_overview or arrangement_read. "
                + CubaseStudio._audio_event_choices(audio_nodes, prefix)
            )
        exact = [n for n in audio_nodes if n.get("name") == target]
        matches = exact or [
            n for n in audio_nodes if isinstance(n.get("name"), str) and n["name"].casefold() == target.casefold()
        ]
        if len(matches) == 1:
            return matches[0]["event_path"], matches[0]["event_ref"]
        if len(matches) > 1:
            options = ", ".join(f"{n.get('name')!r} (id={prefix}{n['event_ref']})" for n in matches[:8])
            raise ValueError(f"Audio event name {target!r} is ambiguous. Pass an exact event ID: {options}")
        raise BridgeError(
            f"No audio event matching {target!r}. Call arrangement_read to list audio events. "
            + CubaseStudio._audio_event_choices(audio_nodes, prefix)
        )

    @staticmethod
    def _audio_event_choices(audio_nodes: list[dict], prefix: str, limit: int = 8) -> str:
        if not audio_nodes:
            return (
                "The active project has no audio events yet; import one with audio_import "
                "(media_id from media_search) and use the event ID it reports. Do not invent placeholder IDs."
            )
        shown = ", ".join(f"{n.get('name')!r} (id={prefix}{n['event_ref']})" for n in audio_nodes[:limit])
        more = f" (+{len(audio_nodes) - limit} more)" if len(audio_nodes) > limit else ""
        return f"Available audio events: {shown}{more}."

    @staticmethod
    def _match_routing_choice(choices: list[dict], destination: str) -> str:
        # 1) Exact choice_id or destination_id
        for ch in choices:
            if ch["id"] == destination or ch["destination_id"] == destination:
                return ch["id"]
        if re.fullmatch(r"[0-9a-f]{64}", destination):
            raise ValueError("This routing choice_id is stale or belongs to another source or slot. "
                             "Read this route's current choices. Nothing was changed.")
        # 2) Exact name or "Group / Name"
        needle = destination.strip()
        exact = [
            ch
            for ch in choices
            if ch["name"] == needle or " / ".join([*ch["groups"], ch["name"]]) == needle
        ]
        if len(exact) == 1:
            return exact[0]["id"]
        ci = [
            ch
            for ch in choices
            if ch["name"].casefold() == needle.casefold()
            or " / ".join([*ch["groups"], ch["name"]]).casefold() == needle.casefold()
        ]
        if len(ci) == 1:
            return ci[0]["id"]
        matches = exact or ci
        if not matches:
            def normalized(name: str) -> str:
                name = re.sub(r"^(?:编组|效果|group|fx|out)\s*-\s*", "", name.strip().casefold(), count=1)
                return "no bus" if name == "无总线" else name

            localized_needle = " / ".join(normalized(segment) for segment in needle.split(" / "))
            matches = [
                ch for ch in choices
                if normalized(ch["name"]) == localized_needle
                or " / ".join(normalized(segment) for segment in [*ch["groups"], ch["name"]]) == localized_needle
            ]
            if len(matches) == 1:
                return matches[0]["id"]
        if len(matches) > 1:
            options = ", ".join(f"{' / '.join([*c['groups'], c['name']])!r} (choice_id={c['id'][:12]}...)" for c in matches[:8])
            raise ValueError(f"Routing destination {destination!r} is ambiguous: {options}")
        avail = ", ".join(repr(c["name"]) for c in choices[:12])
        raise ValueError(
            f"Routing destination {destination!r} not found. Nothing was changed. Available choices include: {avail}. "
            "Use routing_read for this source and slot to see the current native choices."
        )

    @staticmethod
    def _class_id_fragment(text: str, kind: Literal["effect", "instrument"]) -> str | None:
        """DeepSeek d3 ('56E5300'): a shortened or re-formatted class id (dashes/braces, either GUID byte order) that
        is a unique prefix or substring of one loadable plug-in's class id."""
        frag = "".join(c for c in text if c not in "{}- ").upper()
        if len(frag) < 6 or any(c not in "0123456789ABCDEF" for c in frag):
            return None
        search = search_instrument_catalog if kind == "instrument" else search_plugin_catalog
        rows, offset = [], 0
        while offset is not None:
            page = search("", offset, 200)
            rows += page["instruments"] if kind == "instrument" else page["effects"]
            offset = page.get("next_offset")

        def com(cid: str) -> str:  # the other GUID byte order (Data1/2/3 little-endian)
            b = bytes.fromhex(cid)
            return (b[3::-1] + b[5:3:-1] + b[7:5:-1] + b[8:]).hex().upper()

        hits = {r["class_id"] for r in rows if r.get("load_candidate") and len(r["class_id"]) == 32
                and (frag in r["class_id"].upper() or frag in com(r["class_id"]))}
        if len(hits) == 1:
            return hits.pop()
        if len(hits) > 1 and len(frag) < 32:
            names = ", ".join(f"{r['name']} ({r['class_id']})" for r in rows if r["class_id"] in hits)[:600]
            raise ValueError(f"{text!r} is part of several {kind} class ids: {names}. Pass more of the id or the name.")
        return None

    @staticmethod
    def _resolve_plugin_class_id(plugin: str, kind: Literal["effect", "instrument"]) -> str:
        text = plugin.strip()
        if len(text) == 32 and all(c in "0123456789abcdefABCDEF" for c in text):
            return text.upper()
        cat = search_instrument_catalog(text, 0, 50) if kind == "instrument" else search_plugin_catalog(text, 0, 50)
        rows = cat["instruments"] if kind == "instrument" else cat["effects"]
        loadable = [r for r in rows if r["load_candidate"]]
        exact = [r for r in loadable if r["name"].casefold() == text.casefold()]
        if len(exact) == 1:
            return exact[0]["class_id"]
        if len(loadable) == 1:
            return loadable[0]["class_id"]
        if len(loadable) > 1:
            options = ", ".join(f"{r['name']} ({r['vendor']}, class_id={r['class_id']})" for r in loadable[:8])
            raise ValueError(f"Plugin query {plugin!r} matched multiple {kind}s. Pass an exact class_id: {options}")
        if not loadable:
            # Blind d5: spacing / case / punctuation differ ('Room Works', 'roomworks-se'): squashed names, exact first,
            # then a unique prefix; several distinct names are listed.
            key = re.sub(r"[^0-9a-z]+", "", text.casefold())
            search = search_instrument_catalog if kind == "instrument" else search_plugin_catalog
            every, offset = [], 0
            while offset is not None and key:
                page = search("", offset, 200)
                every += [r for r in (page["instruments"] if kind == "instrument" else page["effects"]) if r["load_candidate"]]
                offset = page.get("next_offset")
            squash = {r["class_id"]: re.sub(r"[^0-9a-z]+", "", r["name"].casefold()) for r in every}
            vsquash = {r["class_id"]: re.sub(r"[^0-9a-z]+", "", f"{r.get('vendor') or ''} {r['name']}".casefold()) for r in every}
            hits = (
                [r for r in every if squash[r["class_id"]] == key or vsquash[r["class_id"]] == key]
                or [r for r in every if squash[r["class_id"]].startswith(key) or vsquash[r["class_id"]].startswith(key)]
            )
            if len(hits) == 1:
                return hits[0]["class_id"]
            if hits:
                options = ", ".join(f"{r['name']} ({r['vendor']}, class_id={r['class_id']})" for r in hits[:8])
                raise ValueError(f"Plugin query {plugin!r} matched several {kind}s: {options}. Pass one name or class_id.")
            # Build 58 (d12): suggest closest installed plug-ins when name differs slightly (e.g. 'HALion Sonic' -> 'HALion 7').
            import difflib
            words = [w for w in re.split(r"[^0-9a-z]+", text.casefold()) if len(w) >= 3]
            near = [r for r in every if any(w in squash[r["class_id"]] for w in words)] if words else []
            if not near and every:
                close_keys = difflib.get_close_matches(key, list(squash.values()), n=4, cutoff=0.5)
                near = [r for r in every if squash[r["class_id"]] in close_keys]
            if near:
                suggest = ", ".join(f"{r['name']} ({r['vendor']}, class_id={r['class_id']})" for r in near[:5])
                by_id = CubaseStudio._class_id_fragment(text, kind)
                if by_id is not None:
                    return by_id
                raise ValueError(f"No loadable VST3 {kind} matched {plugin!r}. Closest installed: {suggest}. "
                                 f"Pass one of those names/class_ids or call plugins_search(kind={kind!r}).")
        by_id = CubaseStudio._class_id_fragment(text, kind)
        if by_id is not None:
            return by_id
        if len(text) == 16 and all(c in "0123456789abcdef" for c in text.casefold()):
            raise ValueError(
                f"{plugin!r} looks like the Cubase bridge build_id (16 hex digits), not a plugin. Pass the plugin "
                f"name or its 32-hex class_id from plugins_search(kind={kind!r}), e.g. plugin='Retrologue'.")
        raise ValueError(f"No loadable VST3 {kind} matched {plugin!r}. Call plugins_search(kind={kind!r}) and pass "
                         "a listed name or 32-hex class_id.")
