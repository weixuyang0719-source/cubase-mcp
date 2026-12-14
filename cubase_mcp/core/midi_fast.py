"""Route every public MIDI edit to the build-51 fast path when the bridge advertises it (owner: no slow twin may stay
selectable). Each core entry point (notes insert, CC insert, note edits, CC value/position edits, deletes) calls the
matching function here first; it returns None when the fast path does not apply (old bridge, or an input the fast
grammar cannot carry exactly), and the legacy path runs unchanged. Results keep the legacy result shapes and add
`native_path: "edit_midi_part_events"`. A single-item call is a one-row request on the same path."""

from __future__ import annotations

from collections.abc import Callable, Sequence
from math import isfinite
from typing import TYPE_CHECKING, Any

from . import midi_caps, midi_part_events as mpe
from .mailbox import BridgeError
from .mailbox import MailboxSession

if TYPE_CHECKING:
    from .host import Part


def _tick(value: Any) -> int | None:
    try:
        v = float(value)
    except (TypeError, ValueError):
        return None
    return int(v) if v >= 0 and v.is_integer() else None


def _short(event_id: str) -> str:
    return str(event_id).rsplit(".", 1)[-1]


def _shape(result: dict, key: str, rows: list, legacy_status_key: str = "status") -> dict:
    out = {"part_id": result["part_id"], key: rows, "operation_count": len(result["requests"]),
           "batches": result["requests"], legacy_status_key: result["status"], "native_path": result["native_path"]}
    for k in ("error", "request_id", "failed_batch_outcome"):
        if k in result:
            out[k] = result[k]
    return out


def _refused_untouched(res: dict) -> bool:
    """Live d52 (build 52.1): 2,000 CC insert rows in a Part with 2,000 notes were refused before any write
    (detached_event_readback_failed, submitted:false, project_touched:false, 13.1 s). An insert the engine refused
    before writing anything goes the legacy way instead (it took 2,000 CC in one call on d50)."""
    return (res.get("status") == "refused" and res.get("failed_batch_outcome") == "not_submitted"
            and not res.get("requests") and not res.get("new_event_ids"))


def add_notes(session: MailboxSession, part: "Part", edits: Sequence[tuple[Any, Any, Any]],
              checkpoint: Callable[[], None] | None = None) -> dict | None:
    """edits: (note, start_tick, end_tick). Positions and lengths go as project ticks (no seconds mapping)."""
    if not mpe.available(part.project):
        return None
    rows, echo = [], []
    for note, start, end in edits:
        s, e = _tick(start), _tick(end)
        if s is None or e is None or e <= s:
            return None   # a sub-tick position: the legacy path (exact seconds mapping) handles it
        rows.append(mpe.Row("ins_note", position=f"t:{s}", length=f"t:{e - s}", a=note.pitch, b=note.velocity,
                            channel0=note.channel - 1))
        echo.append({"pitch": note.pitch, "velocity": note.velocity, "channel": note.channel,
                     "start": {"project_tick": s}, "duration_ticks": e - s})
    res = mpe.edit_part_events(session, part, rows, checkpoint)
    if _refused_untouched(res):
        return None
    added = [{**row, "id": nid} for row, nid in zip(echo, res["new_event_ids"])]
    return _shape(res, "added", added)


def control_positions(session: MailboxSession, part: "Part", ticks: Sequence, *,
                      roundtrips: dict | None = None) -> dict | None:
    """Use the Part's own tempo map for sub-ticks. The bridge's t: grammar accepts integers only."""
    from .host import map_ticks
    from .recovery import exact_tick
    positions, fractional = {}, set()
    for tick in ticks:
        t = _tick(tick)
        if t is not None:
            positions[tick] = f"t:{t}"
        elif (not midi_caps.engine52(part.project) or type(tick) is not float or not isfinite(tick) or tick < 0
              or exact_tick(tick, round(tick))):
            # The mixed editor snaps s: within 1e-6 of an integer. Keep the unsnapped legacy path here.
            return None
        else:
            fractional.add(tick)
    if fractional:
        mapped = map_ticks(session, part, fractional, cc_roundtrips=roundtrips)
        for tick, point in mapped.items():
            if point.seconds < 0:
                return None
            positions[tick] = f"s:{point.seconds:.17g}"
    return positions


def add_controls(session: MailboxSession, part: "Part", points: Sequence[tuple[int, int, int, Any]],
                 checkpoint: Callable[[], None] | None = None) -> dict | None:
    """points: (controller, value, channel 1..16, project_tick)."""
    if not mpe.available(part.project):
        return None
    roundtrips = {}
    positions = control_positions(session, part, [p[3] for p in points], roundtrips=roundtrips)
    if positions is None:
        return None
    rows, echo = [], []
    for controller, value, channel, tick in points:
        rows.append(mpe.Row("ins_cc", position=positions[tick], a=controller, b=value, channel0=channel - 1))
        echo.append({"controller": controller, "value": value, "channel": channel, "project_tick": tick})
    res = mpe.edit_part_events(session, part, rows, checkpoint)
    if _refused_untouched(res):
        return None
    if res["status"] == "applied" and any(p.startswith("s:") for p in positions.values()):
        # Native new_event_ids follow the stored event iteration order. Match on payload and tick,
        # and report actual values if the host's inverse map moved the point even slightly.
        from . import midi_read_fast
        from .recovery import exact_tick
        ids = set(res["new_event_ids"])
        try:
            read = midi_read_fast.read_part(session, part, ["cc"], seconds=False)
            observed = sorted((r["data1"], midi_read_fast.decode7(r["data2_normalized"]), r["channel"] + 1,
                               r["tick"], r["event_id"]) for r in (read or {}).get("rows", [])
                              if r["kind"] == "cc" and r["event_id"] in ids)
        except BridgeError as exc:
            return _shape({**res, "status": "incomplete", "error": str(exc)}, "added", [])
        result = [dict(controller=c, value=v, channel=ch, project_tick=t, id=ref,
                       start_tick=t - read["origin"]) for c, v, ch, t, ref in observed]
        order = sorted(range(len(points)), key=points.__getitem__)
        if len(result) != len(points) or any(
                a[:3] != points[i][:3] or not exact_tick(a[3], roundtrips.get(points[i][3], points[i][3]))
                for a, i in zip(observed, order)):
            return _shape({**res, "status": "incomplete", "error": "CC readback differs from the requested points. "
                           "Inspect the Part before continuing."}, "added", result)
        for i, row in zip(order, result):
            requested = points[i][3]
            if requested in roundtrips:
                row.update(requested_project_tick=requested, mapped_project_tick=roundtrips[requested],
                           tick_delta=row["project_tick"] - requested,
                           mapping_source="inspect_midi_native_coordinates.returned_native_absolute")
            echo[i] = row
        return _shape(res, "added", echo)
    added = [{**row, "id": nid} for row, nid in zip(echo, res["new_event_ids"])]
    return _shape(res, "added", added)


_FAMILY_ROW = {"program_change": "ins_program", "channel_pressure": "ins_pressure", "pitch_bend": "ins_pitch_bend",
               "poly_pressure": "ins_poly_pressure"}


def add_family(session: MailboxSession, part: "Part", points: Sequence[tuple[dict, Any]],
               checkpoint: Callable[[], None] | None = None) -> dict | None:
    """Build 53 (A4): program / channel pressure / pitch bend / poly pressure inserts as ONE edit_midi_part_events
    request in ticks. points: (result fields of the legacy path, project tick). None: not on this bridge / refused
    before any write (the legacy family insert then runs)."""
    if not (mpe.available(part.project) and midi_caps.engine53(part.project)):
        return None
    rows, echo = [], []
    for fields, tick in points:
        t = _tick(tick)
        kind = _FAMILY_ROW.get(fields.get("kind"))
        if t is None or kind is None:
            return None
        ch = int(fields["channel"]) - 1
        if kind == "ins_poly_pressure":
            rows.append(mpe.Row(kind, position=f"t:{t}", a=fields["note_number"], b=fields["pressure"], channel0=ch))
        else:
            value = fields.get("value", fields.get("program_number", fields.get("pressure")))
            rows.append(mpe.Row(kind, position=f"t:{t}", a=value, channel0=ch))
        echo.append({**fields, "project_tick": t})
    res = mpe.edit_part_events(session, part, rows, checkpoint)
    if _refused_untouched(res):
        return None
    added = [{**row, "id": nid} for row, nid in zip(echo, res["new_event_ids"])]
    return _shape(res, "added", added)


def delete(session: MailboxSession, part: "Part", event_ids: Sequence[str],
           checkpoint: Callable[[], None] | None = None) -> dict | None:
    if not mpe.available(part.project):
        return None
    res = mpe.edit_part_events(session, part, [mpe.Row("del", event_id=_short(i)) for i in event_ids], checkpoint)
    done = sum(r["rows"] for r in res["requests"])
    return _shape(res, "deleted_ids", list(event_ids)[:done])


def note_changes(session: MailboxSession, part: "Part", changes: Sequence[Any],
                 checkpoint: Callable[[], None] | None = None) -> dict | None:
    """PlannedNoteChange rows: pitch / velocity / start_tick / end_tick (time edits need ticks; seconds-only -> legacy)."""
    if not mpe.available(part.project):
        return None
    rows = []
    for c in changes:
        eid = _short(c.event_id)
        if (c.start_seconds is not None and c.start_tick is None) or (c.duration_seconds is not None and c.end_tick is None):
            return None
        if c.pitch is not None:
            rows.append(mpe.Row("num", event_id=eid, a=c.pitch))
        if c.velocity is not None:
            rows.append(mpe.Row("vel", event_id=eid, a=c.velocity))
        if c.start_tick is not None:
            s = _tick(c.start_tick)
            if s is None:
                return None
            rows.append(mpe.Row("move", event_id=eid, position=f"t:{s}"))
        if c.end_tick is not None and c.start_tick is not None:
            s, e = _tick(c.start_tick), _tick(c.end_tick)
            if s is None or e is None or e <= s:
                return None
            rows.append(mpe.Row("len", event_id=eid, length=f"t:{e - s}"))
    res = mpe.edit_part_events(session, part, rows, checkpoint)
    return _shape(res, "changed", _changed_notes(session, part, changes) if res["status"] == "applied" else [])


def _changed_notes(session: MailboxSession, part: "Part", changes: Sequence[Any]) -> list[dict]:
    """Live d52: callers read pitch / velocity / times of each changed note (PlannedNoteResult shape). One
    read_midi_parts request after the verified edit gives them."""
    from . import midi_read_fast
    try:
        read = midi_read_fast.read_part(session, part, ["note"])
    except BridgeError:
        read = None
    by_id = {r["event_id"]: r for r in (read or {}).get("rows") or []}
    out = []
    for c in changes:
        r = by_id.get(_short(c.event_id)) or {}
        vel = r.get("data2_normalized")
        out.append({"id": c.event_id, "pitch": r.get("data1", c.pitch), "velocity":
                    midi_read_fast.decode7(vel) if isinstance(vel, (int, float)) else c.velocity,
                    "start_tick": r.get("tick"), "start_seconds": r.get("seconds"),
                    "duration_seconds": r.get("length_seconds"),
                    "channel": (r["channel"] + 1) if isinstance(r.get("channel"), int) else None})
    return out


def note_values(session: MailboxSession, part: "Part", edits: Sequence[tuple[str, int, int, tuple[int, int]]],
                checkpoint: Callable[[], None] | None = None) -> dict | None:
    """edits: (note id, new pitch, new velocity, (old pitch, old velocity)) -> num / vel rows (ChangedNote shape)."""
    if not mpe.available(part.project):
        return None
    rows = []
    for event_id, pitch, velocity, (old_pitch, old_velocity) in edits:
        if pitch != old_pitch:
            rows.append(mpe.Row("num", event_id=_short(event_id), a=pitch))
        if velocity != old_velocity:
            rows.append(mpe.Row("vel", event_id=_short(event_id), a=velocity))
    res = mpe.edit_part_events(session, part, rows, checkpoint)
    changed = [{"id": i, "before_pitch": op, "before_velocity": ov, "pitch": p, "velocity": v}
               for i, p, v, (op, ov) in edits] if res["status"] == "applied" else []
    return _shape(res, "changed", changed)


def control_values(session: MailboxSession, part: "Part", edits: Sequence[tuple[str, int]],
                   checkpoint: Callable[[], None] | None = None) -> dict | None:
    if not mpe.available(part.project):
        return None
    res = mpe.edit_part_events(session, part, [mpe.Row("val", event_id=_short(i), a=v) for i, v in edits], checkpoint)
    return _shape(res, "changed", [{"id": i, "value": v} for i, v in edits] if res["status"] == "applied" else [])


def control_moves(session: MailboxSession, part: "Part", moves: Sequence[tuple[str, Any]],
                  checkpoint: Callable[[], None] | None = None) -> dict | None:
    """moves: (event id, target project tick)."""
    if not mpe.available(part.project):
        return None
    rows = []
    for event_id, tick in moves:
        t = _tick(tick)
        if t is None:
            return None
        rows.append(mpe.Row("move", event_id=_short(event_id), position=f"t:{t}"))
    res = mpe.edit_part_events(session, part, rows, checkpoint)
    return _shape(res, "moved", [{"id": i, "project_tick": _tick(t)} for i, t in moves] if res["status"] == "applied" else [])


# ---------------- build 52: pre-edit reads leave the legacy ops ----------------

def control_moves_checked(session: MailboxSession, part: "Part", moves: Sequence[tuple[str, Any, Any]],
                          checkpoint: Callable[[], None] | None = None) -> dict | None:
    """moves: (event id, expected project tick, target project tick). Build 52: ONE read_midi_parts (CC rows +
    shared_copy) replaces inspect_midi_part_linked_cohort; every changing row goes in ONE edit_midi_part_events request
    (single and multi-row alike). None on older bridges or a sub-tick target (the legacy path runs)."""
    if not midi_caps.engine52(part.project):
        return None
    targets = []
    for event_id, expected, target in moves:
        e, t = _tick(expected), _tick(target)
        if e is None or t is None:
            return None
        targets.append((event_id, e, t))
    from .midi_read_fast import unshared_rows
    read = unshared_rows(session, part, ["cc"])
    by_id = read["by_id"]
    for event_id, expected, _ in targets:
        row = by_id.get(_short(event_id))
        if row is None or row["kind"] != "cc" or row["tick"] != expected:
            raise BridgeError(f"MIDI control point {event_id} no longer matches its expected project tick. Read the part again.",
                              request_id=read.get("request_id"))
    moving = [(i, t) for i, e, t in targets if e != t]
    unchanged = [i for i, e, t in targets if e == t]
    if not moving:
        return {"part_id": part.id, "moved": [], "unchanged_ids": unchanged, "operation_count": 0, "batches": [],
                "status": "no_change", "native_path": mpe.EDIT_OP}
    out = control_moves(session, part, moving, checkpoint)
    out["unchanged_ids"] = unchanged
    return out


def note_snapshot(session: MailboxSession, part: "Part") -> dict | None:
    """Build 52 pre-edit read for midi_edit_notes: legacy-shaped note rows + content origin + Part bounds in ONE
    read_midi_parts request (replaces inspect_midi_family_context_snapshot + inspect_midi_part_endpoint_frames)."""
    if not midi_caps.engine52(part.project):
        return None
    from .midi_read_fast import snapshot
    snap = snapshot(session, part, ("note",))
    if snap is None or not isinstance(snap.get("content_origin_tick"), (int, float)):
        return None
    return snap


def planned_note_ticks(session: MailboxSession, part: "Part", plans: Sequence[tuple[str, Any, Any, Any, Any]],
                       checkpoint: Callable[[], None] | None = None) -> dict | None:
    """plans: (event id, pitch|None, velocity|None, new start tick|None, new end tick|None, current start tick) in
    project ticks, no seconds mapping (no coordinate queries). ONE edit_midi_part_events request. None when a tick is
    not whole (the legacy planner runs)."""
    if not midi_caps.engine52(part.project):
        return None
    rows = []
    for event_id, pitch, velocity, start, end, current in plans:
        eid = _short(event_id)
        if pitch is not None:
            rows.append(mpe.Row("num", event_id=eid, a=pitch))
        if velocity is not None:
            rows.append(mpe.Row("vel", event_id=eid, a=velocity))
        s = _tick(start) if start is not None else None
        if start is not None and s is None:
            return None
        if s is not None:
            rows.append(mpe.Row("move", event_id=eid, position=f"t:{s}"))
        if end is not None:
            e = _tick(end)
            base = s if s is not None else _tick(current)
            if e is None or base is None:
                return None   # a length-only change needs the current start: legacy planner
            if e <= base:
                return None
            rows.append(mpe.Row("len", event_id=eid, length=f"t:{e - base}"))
    if not rows:
        return None
    res = mpe.edit_part_events(session, part, rows, checkpoint)
    return _shape(res, "changed", [{"id": p[0]} for p in plans] if res["status"] == "applied" else [])


def family_values(session: MailboxSession, part: "Part", edits: Sequence[tuple[str, int]],
                  checkpoint: Callable[[], None] | None = None) -> dict | None:
    """Build 52 `val` rows: Program (0..127), Channel / Poly Pressure (0..127), Pitch Bend (0..16383)."""
    if not midi_caps.engine52(part.project):
        return None
    res = mpe.edit_part_events(session, part, [mpe.Row("val", event_id=_short(i), a=v) for i, v in edits], checkpoint)
    if _refused_untouched(res):
        return None  # live d52: tick_mapping_witness_failed_refusing_tick_edits on a family-only Part -> legacy writer
    return _shape(res, "updated_ids", [i for i, _ in edits] if res["status"] == "applied" else [])


def event_fields(session: MailboxSession, part: "Part", edits: Sequence[tuple[str, int | None, float | None, int | None]],
                 checkpoint: Callable[[], None] | None = None) -> dict | None:
    """Build 52 `ch` / `move` / `num` rows for existing events of any kind. edits: (id, channel0|None,
    project seconds|None, poly key|None)."""
    if not midi_caps.engine52(part.project):
        return None
    rows = []
    for event_id, channel0, seconds, key in edits:
        eid = _short(event_id)
        if channel0 is not None:
            rows.append(mpe.Row("ch", event_id=eid, a=channel0))
        if seconds is not None:
            if seconds < 0:
                return None
            rows.append(mpe.Row("move", event_id=eid, position=f"s:{float(seconds):.17g}"))
        if key is not None:
            rows.append(mpe.Row("num", event_id=eid, a=key))
    if not rows:
        return None
    res = mpe.edit_part_events(session, part, rows, checkpoint)
    if _refused_untouched(res):
        return None
    return _shape(res, "updated_ids", [e[0] for e in edits] if res["status"] == "applied" else [])

