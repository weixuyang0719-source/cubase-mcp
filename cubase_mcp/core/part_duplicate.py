"""One source observation, one mixed edit where supported, then an independent destination read."""
from __future__ import annotations

from dataclasses import dataclass
from math import isfinite

from . import midi_fast, midi_part_events as events, midi_read_fast
from .control_insert import ControlPoint
from .host import Part, active_project, choose_part, current_midi_parts
from .mailbox import BridgeError
from .midi_values import read_event_payload
from .music import Note, ProjectTick, Tick
from .recovery import exact_tick
from .timeline import read_part_timeline


@dataclass
class Music:
    start: Tick
    end: Tick
    # pitch/number, velocity/value, one-based channel, absolute tick, and length for notes.
    notes: list[tuple[int, int, int, Tick, Tick]]
    controls: list[tuple[int, int, int, Tick]]

    def at(self, tick: Tick) -> Music:
        delta = tick - self.start
        return Music(tick, tick + (self.end - self.start),
                     [(p, v, ch, t + delta, length) for p, v, ch, t, length in self.notes],
                     [(c, v, ch, t + delta) for c, v, ch, t in self.controls])


def _coordinate(value) -> Tick:
    if type(value) not in (int, float) or not isfinite(value):
        raise BridgeError("Cubase could not verify a MIDI event's position or duration. No event was skipped.")
    return value


def read_music(session, part: Part, include_controls: bool) -> Music:
    """Capture notes and controllers before creating anything. The content origin can differ from Part start."""
    kinds = ["note", "cc"] if include_controls else ["note"]
    read = midi_read_fast.read_part(session, part, kinds, seconds=False)
    bounds = midi_read_fast._base(part, read).get("part_bounds") if read else None
    if bounds:
        result = Music(bounds["project_start_tick"], bounds["project_end_tick"], [], [])
        for row in read["rows"]:
            if row["kind"] not in kinds:
                continue
            fields = (row["data1"], midi_read_fast.decode7(row["data2_normalized"]),
                      row["channel"] + 1, _coordinate(row["tick"]))
            if row["kind"] == "note":
                result.notes.append((*fields, _coordinate(row["length_tick"])))
            else:
                result.controls.append(fields)
        return result

    # Older bridges supply both event types in the same family snapshot.
    reply = read_event_payload(session, part)
    timeline = read_part_timeline(session.call, part.project, part, reply)
    if timeline is None:
        raise BridgeError("Could not read exact musical bounds of the MIDI Part.")
    result = Music(timeline.project_start_tick, timeline.project_end_tick, [], [])
    for row in reply["payload"]["events"]:
        if row.get("kind") != 1 and not (include_controls and row.get("kind") == 2):
            continue
        tick = _coordinate(timeline.content_origin_tick) + _coordinate(row.get("stored_start_native"))
        ch = row["channel_zero_based"] + 1
        if row["kind"] == 1:
            result.notes.append((row["note_pitch"], row["note_velocity_projection"], ch, tick,
                                 _coordinate(row.get("stored_length_native"))))
        else:
            result.controls.append((row["CC_number"], row["CC_value_integer_projection"], ch, tick))
    if (reply.get("note_count") != len(result.notes)
            or (include_controls and reply.get("cc_count") != len(result.controls))):
        raise BridgeError("Cubase did not return all notes and controllers for this MIDI Part.")
    return result


def _mixed(session, target: Part, music: Music, checkpoint) -> dict | None:
    if not events.available(target.project) or not (music.notes or music.controls):
        return None
    rows = []
    for pitch, velocity, channel, tick, length in music.notes:
        if midi_fast._tick(tick) is None or midi_fast._tick(length) is None:
            return None  # preserve fractional note timing via the existing exact-seconds writer
        rows.append(events.Row("ins_note", position=f"t:{int(tick)}", length=events.tick_length(length),
                               a=pitch, b=velocity, channel0=channel - 1))
    roundtrips = {}
    positions = midi_fast.control_positions(session, target, [c[3] for c in music.controls], roundtrips=roundtrips)
    if positions is None:
        return None
    rows.extend(events.Row("ins_cc", position=positions[t], a=cc, b=value, channel0=ch - 1)
                for cc, value, ch, t in music.controls)
    return {**events.edit_part_events(session, target, rows, checkpoint), "cc_roundtrips": roundtrips}


def _failed(result: dict, stage: str, receipt: dict) -> dict:
    # A Part may already exist even when the edit itself was refused or rolled back.
    keys = ("request_id", "failed_batch_outcome", "pending_batch", "result_unknown", "receipt_id")
    outcome = receipt.get("failed_batch_outcome") or receipt.get("outcome")
    return {**result, **{k: receipt[k] for k in keys if k in receipt},
            "status": "incomplete", "failed_stage": stage, "stage_status": receipt.get("status"),
            "error": receipt.get("error") or f"Cubase did not confirm all requested {stage}.",
            **({"stage_outcome": outcome} if outcome else {}),
            **({"result_unknown": True} if outcome == "unknown" else {})}


def _matches(actual: list, planned: list) -> bool:
    # Keep multiplicity, including coincident pedal events. Bridge ordering can change during insertion.
    return len(actual) == len(planned) and all(
        a[:3] == b[:3] and all(exact_tick(x, y) for x, y in zip(a[3:], b[3:]))
        for a, b in zip(sorted(actual), sorted(planned)))


def populate(studio, created: dict, receipt: dict, music: Music, include_controls: bool, checkpoint) -> dict:
    part_id = created.get("part_id") or (created.get("part") or {}).get("id")
    result = dict(receipt, new_part_id=part_id, notes_copied=0, controls_copied=0,
                  notes_requested=len(music.notes), controls_requested=len(music.controls))
    if created.get("status") != "applied" or not isinstance(part_id, str):
        return _failed(result, "part_create", created)
    stage = "destination"
    try:
        with studio.mailbox.session() as session:
            _, parts = current_midi_parts(session)
            target = choose_part(session, parts, part_id)
            if f"{target.project.id}.{target.node['parent_event_ref']}" != receipt["target_track_id"]:
                raise BridgeError("The new MIDI Part is no longer on its target track.")
            stage = "mixed_edit"
            mixed = _mixed(session, target, music, checkpoint)
        roundtrips = {}
        if mixed is not None:
            roundtrips = mixed.get("cc_roundtrips", {})
            n = len(mixed["new_event_ids"])
            result.update(notes_copied=min(n, len(music.notes)), controls_copied=max(0, n - len(music.notes)))
            if mixed["status"] != "applied" or n != len(music.notes) + len(music.controls):
                return _failed(result, stage, mixed)
        else:
            if music.notes:
                stage = "notes"
                notes = [Note(pitch=p, velocity=v, channel=ch, start=ProjectTick(project_tick=t),
                              duration_ticks=length) for p, v, ch, t, length in music.notes]
                added = studio.core.add_midi_notes(notes, part_id, checkpoint)
                result["notes_copied"] = len(added.get("added") or [])
                if added.get("status") != "applied" or result["notes_copied"] != len(notes):
                    return _failed(result, stage, added)
            if music.controls:
                stage = "controls"
                points = [ControlPoint(controller=c, value=v, channel=ch, position=ProjectTick(project_tick=t))
                          for c, v, ch, t in music.controls]
                added = studio.core.add_midi_controls(points, part_id, checkpoint)
                result["controls_copied"] = len(added.get("added") or [])
                if added.get("status") != "applied" or result["controls_copied"] != len(points):
                    return _failed(result, stage, added)
                roundtrips = {p["requested_project_tick"]: p["mapped_project_tick"] for p in added["added"]
                              if "mapped_project_tick" in p and "requested_project_tick" in p}
        stage = "readback"
        with studio.mailbox.session() as session:
            if active_project(session).id != target.project.id:
                raise BridgeError("The active project changed before reading the copied Part.")
            observed = read_music(session, target, include_controls)
        result.update(notes_copied=len(observed.notes), controls_copied=len(observed.controls))
        mapped = [(c, v, ch, roundtrips.get(t, t)) for c, v, ch, t in music.controls]
        if not (_matches(observed.notes, music.notes) and _matches(observed.controls, mapped)):
            return _failed(result, stage, {"error": "The copied notes or CCs differ in count, value, channel or timing. "
                                                   "Read the destination Part before editing it again."})
        if music.controls:
            if roundtrips:
                result["control_tick_adjustments"] = [
                    {"controller": c, "value": v, "channel": ch, "requested_project_tick": t,
                     "mapped_project_tick": roundtrips[t], "project_tick": actual[3], "tick_delta": actual[3] - t}
                    for (c, v, ch, t), actual in zip(sorted(music.controls), sorted(observed.controls))
                    if t in roundtrips]
                result["control_mapping_source"] = "inspect_midi_native_coordinates.returned_native_absolute"
            deviation = max(abs(a[3] - b[3]) for a, b in zip(sorted(observed.controls), sorted(music.controls)))
            if deviation:
                result["max_control_tick_error"] = deviation
        return {**result, "status": "applied", "events_verified": True}
    except (BridgeError, ValueError) as exc:
        detail = {"error": str(exc), "outcome": getattr(exc, "outcome", None)}
        if getattr(exc, "request_id", None) is not None:
            detail["request_id"] = str(exc.request_id)
        if getattr(exc, "pending_batch", None) is not None:
            detail["pending_batch"] = exc.pending_batch
        return _failed(result, stage, detail)
