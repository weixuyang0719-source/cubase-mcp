"""Background-safe musical MIDI note transforms (quantize, transpose, scale-snap, legato, humanize, velocity)."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
import math
import random
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession
from ..core.midi_values import read_event_payload
from ..core.music import ScoreGrid, Tick
from ..core.timeline import read_part_timeline
from ..musical_notation import midi_to_note_name
from .midi_note_edit import PlannedNoteChange, edit_notes_planned

if TYPE_CHECKING:
    from ..core.host import Part

TransformKind = Literal[
    "quantize",
    "transpose",
    "velocity_scale",
    "velocity_ramp",
    "humanize",
    "legato",
    "fixed_length",
    "scale_length",
]

# Grid division in quarter-note beats (quarter = 1.0)
_GRID_BEATS: dict[str, float] = {
    "1/1": 4.0,
    "1/2": 2.0,
    "1/2T": 4.0 / 3.0,
    "1/4": 1.0,
    "1/4T": 2.0 / 3.0,
    "1/8": 0.5,
    "1/8T": 1.0 / 3.0,
    "1/16": 0.25,
    "1/16T": 1.0 / 6.0,
    "1/32": 0.125,
    "1/32T": 1.0 / 12.0,
    "1/64": 0.0625,
}

_ROOT_SEMITONES: dict[str, int] = {
    "c": 0, "b#": 0,
    "c#": 1, "db": 1,
    "d": 2,
    "d#": 3, "eb": 3,
    "e": 4, "fb": 4,
    "f": 5, "e#": 5,
    "f#": 6, "gb": 6,
    "g": 7,
    "g#": 8, "ab": 8,
    "a": 9,
    "a#": 10, "bb": 10,
    "b": 11, "cb": 11,
}

_SCALE_INTERVALS: dict[str, tuple[int, ...]] = {
    "major": (0, 2, 4, 5, 7, 9, 11),
    "ionian": (0, 2, 4, 5, 7, 9, 11),
    "minor": (0, 2, 3, 5, 7, 8, 10),
    "natural_minor": (0, 2, 3, 5, 7, 8, 10),
    "aeolian": (0, 2, 3, 5, 7, 8, 10),
    "harmonic_minor": (0, 2, 3, 5, 7, 8, 11),
    "melodic_minor": (0, 2, 3, 5, 7, 9, 11),
    "dorian": (0, 2, 3, 5, 7, 9, 10),
    "phrygian": (0, 1, 3, 5, 7, 8, 10),
    "lydian": (0, 2, 4, 6, 7, 9, 11),
    "mixolydian": (0, 2, 4, 5, 7, 9, 10),
    "locrian": (0, 1, 3, 5, 6, 8, 10),
    "pentatonic_major": (0, 2, 4, 7, 9),
    "pentatonic_minor": (0, 3, 5, 7, 10),
    "blues": (0, 3, 5, 6, 7, 10),
    "whole_tone": (0, 2, 4, 6, 8, 10),
}


@dataclass(frozen=True)
class NoteTransformParams:
    action: TransformKind
    grid_division: str = "1/16"
    strength: float = 1.0
    swing: float = 0.0
    quantize_ends: bool = False
    semitones: int = 0
    scale: str | None = None
    factor: float = 1.0
    offset: int = 0
    start_velocity: int | None = None
    end_velocity: int | None = None
    timing_ticks: int = 12
    velocity_range: int = 8
    seed: int = 42
    gap_ticks: int = 1
    duration_beats: float | None = None


class TransformNotesResult(TypedDict):
    part_id: str
    action: TransformKind
    matched_note_count: int
    changed_count: int
    status: Literal["applied", "no_change", "incomplete"]
    changed: list[dict]
    batches: list[dict[str, str]]
    error: NotRequired[str]


def parse_scale(spec: str) -> set[int]:
    """Parse scale names like 'C major', 'A minor', 'F# dorian', 'Bb pentatonic_minor' into pitch classes 0..11."""
    parts = spec.strip().split()
    if len(parts) < 2:
        raise ValueError(f"Scale must be '<Root> <type>' (e.g. 'C major', 'A minor', 'D dorian'), got {spec!r}.")
    root_key = parts[0].lower().replace("♯", "#").replace("♭", "b")
    scale_key = "_".join(p.lower() for p in parts[1:])
    if root_key not in _ROOT_SEMITONES:
        raise ValueError(f"Unknown scale root {parts[0]!r}.")
    if scale_key not in _SCALE_INTERVALS:
        avail = ", ".join(sorted(_SCALE_INTERVALS))
        raise ValueError(f"Unknown scale type {scale_key!r}. Supported: {avail}")
    root = _ROOT_SEMITONES[root_key]
    return {(root + interval) % 12 for interval in _SCALE_INTERVALS[scale_key]}


def snap_pitch_to_scale(pitch: int, pitch_classes: set[int]) -> int:
    """Snap a MIDI pitch 0..127 to the nearest pitch class in the scale (ties round down)."""
    if (pitch % 12) in pitch_classes:
        return pitch
    for dist in range(1, 7):
        if pitch - dist >= 0 and ((pitch - dist) % 12) in pitch_classes:
            return pitch - dist
        if pitch + dist <= 127 and ((pitch + dist) % 12) in pitch_classes:
            return pitch + dist
    return pitch


def _quantize_tick(tick: float, step_ticks: float, strength: float, swing: float) -> float:
    """Quantize a project tick to step_ticks with strength (0..1) and swing (0..1, delays odd grid steps)."""
    idx = round(tick / step_ticks)
    target = idx * step_ticks
    if swing > 0.0 and (idx % 2) != 0:
        # Cubase-style swing: 0.0 = straight (50/50), 0.5 = triplet (67/33), 1.0 = max 75/25 delay
        target += swing * 0.5 * step_ticks
    return tick + (target - tick) * strength


def transform_midi_notes(
    session: MailboxSession,
    part: Part,
    grid: ScoreGrid,
    params: NoteTransformParams,
    *,
    event_ids: list[str] | None = None,
    start_tick: Tick | None = None,
    end_tick: Tick | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> TransformNotesResult:
    """Compute musical note transforms in Python and apply atomically via edit_midi_notes_batch_native_planned."""
    from ..core.host import map_ticks

    from ..core import midi_fast  # build 52: ONE read_midi_parts (rows + origin) and ONE engine request in ticks
    snap = midi_fast.note_snapshot(session, part)
    if snap is not None:
        origin = snap["content_origin_tick"]
    else:
        snap = read_event_payload(session, part)
        timeline = read_part_timeline(session.call, part.project, part, snap)
        origin = timeline.content_origin_tick if timeline is not None else 0

    all_notes = [
        row
        for row in snap["payload"]["events"]
        if row.get("kind") == 1 and isinstance(row.get("event_id"), str)
    ]
    id_filter = set(event_ids) if event_ids is not None else None
    targets = []
    for row in all_notes:
        eid = row["event_id"]
        if id_filter is not None and eid not in id_filter:
            continue
        p_start = float(row["stored_start_native"]) + float(origin)
        if start_tick is not None and p_start < float(start_tick):
            continue
        if end_tick is not None and p_start >= float(end_tick):
            continue
        targets.append((row, p_start, float(row["stored_length_native"])))

    targets.sort(key=lambda item: (item[1], item[0]["note_pitch"], item[0]["event_id"]))
    if not targets:
        return TransformNotesResult(
            part_id=part.id,
            action=params.action,
            matched_note_count=0,
            changed_count=0,
            status="no_change",
            changed=[],
            batches=[],
        )

    # Plan per-note new (pitch, velocity, start_tick, end_tick)
    planned_ticks: list[tuple[str, int | None, int | None, float | None, float | None, float]] = []
    ticks_to_map: set[Tick] = set()

    if params.action == "quantize":
        beats = _GRID_BEATS.get(params.grid_division.upper())
        if beats is None:
            from ..core.tick_inputs import grid_ticks   # also dotted ('1/8D', '1/8.'), as Cubase's grid list has them
            g = grid_ticks(params.grid_division)
            beats = float(g / 480) if g is not None else None
        if beats is None:
            raise ValueError(f"Unsupported grid_division {params.grid_division!r}. Choose from: {', '.join(_GRID_BEATS)} "
                             "(T = triplet; dotted as '1/8D').")
        if not 0.0 <= params.strength <= 1.0:
            raise ValueError("strength must be in 0.0..1.0.")
        if not 0.0 <= params.swing <= 1.0:
            raise ValueError("swing must be in 0.0..1.0.")
        step = beats * grid.ppq
        for row, p_start, dur in targets:
            new_start = max(0.0, _quantize_tick(p_start, step, params.strength, params.swing))
            if params.quantize_ends:
                p_end = p_start + dur
                new_end = _quantize_tick(p_end, step, params.strength, params.swing)
                if new_end <= new_start:
                    new_end = new_start + max(1.0, step * 0.25)
            else:
                new_end = new_start + dur
            start_changed = abs(new_start - p_start) > 1e-6
            dur_changed = abs((new_end - new_start) - dur) > 1e-6
            if not start_changed and not dur_changed:
                continue
            st_key = round(new_start) if abs(new_start - round(new_start)) < 1e-6 else new_start
            en_key = round(new_end) if abs(new_end - round(new_end)) < 1e-6 else new_end
            # Real Cubase native-planned batch requires explicit canonical duration whenever start moves.
            ticks_to_map.add(st_key)
            if start_changed or dur_changed:
                ticks_to_map.add(en_key)
            planned_ticks.append((
                row["event_id"], None, None,
                st_key if start_changed else None,
                en_key if (start_changed or dur_changed) else None,
                p_start,
            ))

    elif params.action == "transpose":
        if not -127 <= params.semitones <= 127:
            raise ValueError("semitones must be in -127..127.")
        scale_pcs = parse_scale(params.scale) if params.scale else None
        for row, p_start, _ in targets:
            cur_p = int(row["note_pitch"])
            new_p = max(0, min(127, cur_p + params.semitones))
            if scale_pcs is not None:
                new_p = snap_pitch_to_scale(new_p, scale_pcs)
            if new_p != cur_p:
                planned_ticks.append((row["event_id"], new_p, None, None, None, p_start))

    elif params.action == "velocity_scale":
        if not math.isfinite(params.factor) or params.factor < 0:
            raise ValueError("factor must be a finite non-negative number.")
        for row, p_start, _ in targets:
            cur_v = int(row["note_velocity_projection"])
            new_v = max(1, min(127, int(round(cur_v * params.factor + params.offset))))
            if new_v != cur_v:
                planned_ticks.append((row["event_id"], None, new_v, None, None, p_start))

    elif params.action == "velocity_ramp":
        if params.start_velocity is None or params.end_velocity is None:
            raise ValueError("velocity_ramp requires start_velocity and end_velocity (1..127).")
        if not (1 <= params.start_velocity <= 127 and 1 <= params.end_velocity <= 127):
            raise ValueError("start_velocity and end_velocity must be 1..127.")
        t_min = targets[0][1]
        t_max = targets[-1][1]
        span = t_max - t_min
        for idx, (row, p_start, _) in enumerate(targets):
            frac = ((p_start - t_min) / span) if span > 1e-6 else (idx / max(1, len(targets) - 1))
            new_v = max(1, min(127, int(round(params.start_velocity + (params.end_velocity - params.start_velocity) * frac))))
            if new_v != int(row["note_velocity_projection"]):
                planned_ticks.append((row["event_id"], None, new_v, None, None, p_start))

    elif params.action == "humanize":
        if not 0 <= params.timing_ticks <= 480:
            raise ValueError("timing_ticks must be in 0..480.")
        if not 0 <= params.velocity_range <= 64:
            raise ValueError("velocity_range must be in 0..64.")
        rng = random.Random(params.seed)
        for row, p_start, dur in targets:
            dt = rng.randint(-params.timing_ticks, params.timing_ticks) if params.timing_ticks > 0 else 0
            dv = rng.randint(-params.velocity_range, params.velocity_range) if params.velocity_range > 0 else 0
            new_start = max(0.0, p_start + dt) if dt != 0 else None
            cur_v = int(row["note_velocity_projection"])
            new_v = max(1, min(127, cur_v + dv)) if dv != 0 else None
            if new_v == cur_v:
                new_v = None
            if new_start is not None and abs(new_start - p_start) <= 1e-6:
                new_start = None
            if new_start is None and new_v is None:
                continue
            if new_start is not None:
                st = round(new_start) if abs(new_start - round(new_start)) < 1e-6 else new_start
                en_val = new_start + dur
                en = round(en_val) if abs(en_val - round(en_val)) < 1e-6 else en_val
                ticks_to_map.add(st)
                ticks_to_map.add(en)
            else:
                st = None
                en = None
            planned_ticks.append((row["event_id"], None, new_v, st, en, p_start))

    elif params.action == "legato":
        if params.gap_ticks < 0:
            raise ValueError("gap_ticks must be >= 0.")
        # Group simultaneous chord onsets (within 2 ticks) so chord notes extend cleanly to the next chord onset!
        onset_groups: list[float] = []
        for _, p_start, _ in targets:
            if not onset_groups or p_start - onset_groups[-1] > 2.0:
                onset_groups.append(p_start)
        for row, p_start, dur in targets:
            next_onset = next((t for t in onset_groups if t > p_start + 2.0), None)
            if next_onset is None:
                continue
            new_dur = max(1.0, (next_onset - p_start) - float(params.gap_ticks))
            if abs(new_dur - dur) <= 1e-6:
                continue
            st_key = round(p_start) if abs(p_start - round(p_start)) < 1e-6 else p_start
            en_val = p_start + new_dur
            en_key = round(en_val) if abs(en_val - round(en_val)) < 1e-6 else en_val
            ticks_to_map.add(st_key)
            ticks_to_map.add(en_key)
            planned_ticks.append((row["event_id"], None, None, None, en_key, st_key))

    elif params.action == "fixed_length":
        if params.duration_beats is None or not math.isfinite(params.duration_beats) or params.duration_beats <= 0:
            raise ValueError("fixed_length requires positive duration_beats.")
        target_dur = max(1.0, round(params.duration_beats * grid.ppq))
        for row, p_start, dur in targets:
            if abs(target_dur - dur) <= 1e-6:
                continue
            st_key = round(p_start) if abs(p_start - round(p_start)) < 1e-6 else p_start
            en_key = st_key + target_dur
            ticks_to_map.add(st_key)
            ticks_to_map.add(en_key)
            planned_ticks.append((row["event_id"], None, None, None, en_key, st_key))

    elif params.action == "scale_length":
        if not math.isfinite(params.factor) or params.factor <= 0:
            raise ValueError("scale_length requires positive factor.")
        for row, p_start, dur in targets:
            new_dur = max(1.0, round(dur * params.factor))
            if abs(new_dur - dur) <= 1e-6:
                continue
            st_key = round(p_start) if abs(p_start - round(p_start)) < 1e-6 else p_start
            en_key = st_key + new_dur
            ticks_to_map.add(st_key)
            ticks_to_map.add(en_key)
            planned_ticks.append((row["event_id"], None, None, None, en_key, st_key))

    else:
        raise ValueError(f"Unsupported transform action: {params.action!r}.")

    if not planned_ticks:
        return TransformNotesResult(
            part_id=part.id,
            action=params.action,
            matched_note_count=len(targets),
            changed_count=0,
            status="no_change",
            changed=[],
            batches=[],
        )

    fast = midi_fast.planned_note_ticks(session, part, planned_ticks, checkpoint)
    if fast is not None:
        out_fast: TransformNotesResult = {
            "part_id": part.id, "action": params.action, "matched_note_count": len(targets),
            "changed_count": len(fast["changed"]), "status": fast["status"],
            "changed": [{"id": eid, **({"pitch": p, "note_name": midi_to_note_name(p)} if p is not None else {}),
                         **({"velocity": v} if v is not None else {})}
                        for eid, p, v, *_ in planned_ticks] if fast["status"] == "applied" else [],
            "batches": fast["batches"]}
        if "error" in fast:
            out_fast["error"] = fast["error"]
        return out_fast
    mapped = map_ticks(session, part, ticks_to_map) if ticks_to_map else {}
    changes: list[PlannedNoteChange] = []
    for eid, new_p, new_v, new_st, new_en, orig_st in planned_ticks:
        start_sec = mapped[new_st].seconds if new_st is not None else None
        dur_sec: float | None = None
        if new_en is not None:
            eff_st = new_st if new_st is not None else orig_st
            dur_sec = mapped[new_en].seconds - mapped[eff_st].seconds
            if dur_sec <= 0:
                raise BridgeError(f"Transform produced non-positive duration for note {eid}.")
        changes.append(
            PlannedNoteChange(
                event_id=eid,
                pitch=new_p,
                velocity=new_v,
                start_seconds=start_sec,
                duration_seconds=dur_sec,
                start_tick=new_st,
                end_tick=new_en,
            )
        )

    res = edit_notes_planned(session, part, changes, checkpoint)
    enriched = [{**row, "note_name": midi_to_note_name(row["pitch"])} for row in res.get("changed") or []]
    out: TransformNotesResult = {
        "part_id": part.id,
        "action": params.action,
        "matched_note_count": len(targets),
        "changed_count": len(enriched),
        "status": res["status"],
        "changed": enriched,
        "batches": res.get("batches") or [],
    }
    if "error" in res:
        out["error"] = res["error"]
    return out
