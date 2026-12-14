"""Edit existing non-CC MIDI lane events (Pitch Bend, Program Change, Pressure, SysEx)."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from itertools import batched
import math
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession
from ..core.midi_values import read_event_payload
from ..core.midi_caps import batch_cap

if TYPE_CHECKING:
    from ..core.host import Part

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_SYSEX = re.compile(r"f0(?:[0-9a-f]{2})*f7")
_FAMILY_CODE = {
    "program_change": "p",
    "channel_pressure": "a",
    "pitch_bend": "b",
    "poly_pressure": "y",
    "sysex": "s",
}
_NATIVE_FAMILY_NAME = {
    "program_change": "program_change",
    "channel_pressure": "channel_pressure",
    "pitch_bend14": "pitch_bend",
    "poly_pressure": "poly_pressure",
    "sysex": "sysex",
}


@dataclass(frozen=True)
class LaneValueEditSpec:
    event_id: str
    new_value: int | None = None
    new_sysex_hex: str | None = None
    expected_value: int | None = None
    expected_sysex_hex: str | None = None


@dataclass(frozen=True)
class LaneFieldEditSpec:
    event_id: str
    new_channel: int | None = None  # 1..16
    new_seconds: float | None = None
    new_note_number: int | None = None  # 0..127 (poly_pressure only)


class LaneModifyResult(TypedDict):
    part_id: str
    updated_ids: list[str]
    unchanged_ids: list[str]
    operation_count: int
    status: Literal["applied", "no_change", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]
    native_path: NotRequired[str]
    failed_batch_outcome: NotRequired[str]
    batches: NotRequired[list[dict]]


def edit_lane_values(
    session: MailboxSession,
    part: Part,
    edits: list[LaneValueEditSpec],
    checkpoint: Callable[[], None] | None = None,
) -> LaneModifyResult:
    """Update values of existing Pitch Bend, Program Change, Pressure, or SysEx events."""
    if not edits or len({e.event_id for e in edits}) != len(edits):
        raise ValueError("Provide at least one edit with unique event IDs.")
    for item in edits:
        if not _HANDLE.fullmatch(item.event_id):
            raise ValueError(f"Invalid MIDI lane event ID: {item.event_id!r}.")

    snap = session.call(f"inspect_midi_family_values_batch:{part.project.wire}:{part.selector()}")
    if snap.get("ok") is not True or snap.get("two_complete_reads_stable") is not True:
        raise BridgeError(snap.get("error") or "Cubase could not read MIDI lane events.", request_id=snap.get("id"))
    by_id = {
        row["event_id"]: row
        for row in snap.get("family_events") or []
        if isinstance(row, dict) and isinstance(row.get("event_id"), str)
    }

    wire_items: list[str] = []
    changed_ids: list[str] = []
    unchanged_ids: list[str] = []
    engine_values: list[tuple[str, int]] = []   # build 52: `val` rows (SysEx stays on the legacy writer)
    has_sysex = False
    for item in edits:
        row = by_id.get(item.event_id)
        if row is None:
            raise BridgeError(f"MIDI lane event {item.event_id} was not found in this part. Refresh midi_read_lanes.")
        kind = _NATIVE_FAMILY_NAME.get(str(row.get("family")))
        if kind is None:
            raise BridgeError(f"Event {item.event_id} has unsupported family {row.get('family')!r}.")
        code = _FAMILY_CODE[kind]
        if kind == "sysex":
            current_hex = str(row.get("message_hex") or "").lower()
            if item.expected_sysex_hex is not None and item.expected_sysex_hex.lower() != current_hex:
                raise BridgeError(f"SysEx event {item.event_id} changed before editing. Refresh midi_read_lanes.")
            if item.new_sysex_hex is None:
                raise ValueError(f"SysEx event {item.event_id} requires new_sysex_hex.")
            target_hex = item.new_sysex_hex.strip().lower()
            if not _SYSEX.fullmatch(target_hex) or len(target_hex) > 1024:
                raise ValueError("SysEx hex must be even-length lowercase hex starting with f0 and ending with f7 (<=512 bytes).")
            if target_hex == current_hex:
                unchanged_ids.append(item.event_id)
                continue
            wire_items.append(f"{item.event_id},s,{current_hex},{target_hex}")
            changed_ids.append(item.event_id)
            has_sysex = True
        else:
            if row.get("canonical_value_known") is not True or type(row.get("value")) is not int:
                raise BridgeError(f"Event {item.event_id} does not have a canonical editable integer value.")
            current_val = row["value"]
            if item.expected_value is not None and item.expected_value != current_val:
                raise BridgeError(
                    f"Event {item.event_id} value is {current_val}, not expected {item.expected_value}. Refresh midi_read_lanes."
                )
            if item.new_value is None:
                raise ValueError(f"Event {item.event_id} ({kind}) requires new_value.")
            hi = 16383 if kind == "pitch_bend" else 127
            if not 0 <= item.new_value <= hi:
                raise ValueError(f"{kind} value must be in 0..{hi}, got {item.new_value}.")
            if item.new_value == current_val:
                unchanged_ids.append(item.event_id)
                continue
            if kind == "poly_pressure":
                key = row.get("note_number")
                if type(key) is not int or not 0 <= key <= 127:
                    raise BridgeError(f"Poly pressure event {item.event_id} has unreadable note_number.")
                wire_items.append(f"{item.event_id},y,{current_val},{item.new_value},{key}")
            else:
                wire_items.append(f"{item.event_id},{code},{current_val},{item.new_value}")
            changed_ids.append(item.event_id)
            engine_values.append((item.event_id, item.new_value))

    if not wire_items:
        return {
            "part_id": part.id,
            "updated_ids": [],
            "unchanged_ids": unchanged_ids,
            "operation_count": 0,
            "status": "no_change",
        }

    if not has_sysex:
        from ..core import midi_fast  # build 52: ONE edit_midi_part_events request with `val` rows
        if (fast := midi_fast.family_values(session, part, engine_values, checkpoint)) is not None:
            out = {"part_id": part.id, "updated_ids": fast["updated_ids"], "unchanged_ids": unchanged_ids,
                   "operation_count": fast["operation_count"],
                   "status": "applied" if fast["status"] == "applied" else "incomplete", "native_path": fast["native_path"]}
            for k in ("error", "request_id", "failed_batch_outcome", "batches"):
                if k in fast:
                    out[k] = fast[k]
            return out  # type: ignore[return-value]
    wire = (
        f"edit_midi_family_values_batch:{part.project.wire}:{part.selector()}"
        f":shared_content_policy=allow_linked_parts:values={';'.join(wire_items)}"
    )
    result: LaneModifyResult = {
        "part_id": part.id,
        "updated_ids": [],
        "unchanged_ids": unchanged_ids,
        "operation_count": 0,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    request_id = str(reply["id"])
    result["request_id"] = request_id
    receipt = reply.get("receipt")
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True or not receipt:
        if reply.get("submitted") is True and reply.get("undo_available") is True and receipt:
            try:
                session.call(f"control_midi_family_values_batch:receipt={receipt}:action=undo", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify the MIDI lane value edit."
        return result

    try:
        kept = session.call(f"control_midi_family_values_batch:receipt={receipt}:action=retain", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Lane values updated (request {request_id}), but receipt finalization failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Lane values updated, but receipt could not be released."
        return result
    result.update(updated_ids=changed_ids, operation_count=1, status="applied")
    return result


def _fields_engine52(session: MailboxSession, part: Part, edits: list[LaneFieldEditSpec],
                     checkpoint: Callable[[], None] | None) -> LaneModifyResult | None:
    """Build 52: ONE read_midi_parts (family + SysEx rows) and ONE edit_midi_part_events request (`ch` / `move` /
    `num` rows) instead of the family snapshot + edit_midi_family_fields batches."""
    from ..core import midi_caps, midi_fast
    from ..core.midi_read_fast import read_part
    if not midi_caps.engine52(part.project):
        return None
    # The caller supplies IDs, not families. D84/D91 support SysEx moves and return SysEx rows,
    # but parseRead rejects any explicit kind above PolyPressure. Omit the filter once, then
    # match only the requested IDs and check the lane family before reaching the generic writer.
    read = read_part(session, part, None, seconds=False)
    if read is None:
        return None
    requested = {e.event_id for e in edits}
    by_id = {}
    for row in read["rows"]:
        ref = row["event_id"]
        if ref not in requested:
            continue
        if ref in by_id or row["kind"] not in ("program", "pressure", "pitch_bend", "poly_pressure", "sysex"):
            raise BridgeError(f"Event {ref} is not a unique editable MIDI lane event. Refresh midi_read_lanes.",
                              request_id=read.get("request_id"))
        by_id[ref] = row
    rows: list[tuple[str, int | None, float | None, int | None]] = []
    unchanged: list[str] = []
    for item in edits:
        row = by_id.get(item.event_id)
        if row is None:
            raise BridgeError(f"MIDI lane event {item.event_id} was not found in this part. Refresh midi_read_lanes.",
                              request_id=read.get("request_id"))
        sysex = row["kind"] == "sysex"
        if not sysex and (type(row["channel"]) is not int or not 0 <= row["channel"] <= 15):
            raise BridgeError(f"Event {item.event_id} has unreadable MIDI channel.", request_id=read.get("request_id"))
        if sysex and (item.new_channel is not None or item.new_note_number is not None):
            raise ValueError("SysEx events do not have a MIDI channel or note_number.")
        if item.new_note_number is not None and row["kind"] != "poly_pressure":
            raise ValueError(f"note_number is only editable on poly_pressure events, not {row['kind']}.")
        channel0 = item.new_channel - 1 if item.new_channel is not None and item.new_channel - 1 != row["channel"] else None
        key = item.new_note_number  # sent as asked: data1 of a poly row is not yet proven to be the key (live check 12)
        if channel0 is None and item.new_seconds is None and key is None:
            unchanged.append(item.event_id)
            continue
        rows.append((item.event_id, channel0, item.new_seconds, key))
    if not rows:
        return {"part_id": part.id, "updated_ids": [], "unchanged_ids": unchanged, "operation_count": 0, "status": "no_change"}
    fast = midi_fast.event_fields(session, part, rows, checkpoint)
    if fast is None:
        return None
    out: LaneModifyResult = {"part_id": part.id, "updated_ids": fast["updated_ids"], "unchanged_ids": unchanged,
                             "operation_count": fast["operation_count"],
                             "status": "applied" if fast["status"] == "applied" else "incomplete"}
    for k in ("error", "request_id", "native_path", "failed_batch_outcome", "batches"):
        if k in fast:
            out[k] = fast[k]  # type: ignore[literal-required]
    return out


def edit_lane_fields(
    session: MailboxSession,
    part: Part,
    edits: list[LaneFieldEditSpec],
    checkpoint: Callable[[], None] | None = None,
) -> LaneModifyResult:
    """Update channel, project start time, and/or poly key on existing non-CC MIDI lane events."""
    if not edits or len({e.event_id for e in edits}) != len(edits):
        raise ValueError("Provide at least one edit with unique event IDs.")
    for item in edits:
        if not _HANDLE.fullmatch(item.event_id):
            raise ValueError(f"Invalid MIDI lane event ID: {item.event_id!r}.")
        if item.new_channel is not None and not 1 <= item.new_channel <= 16:
            raise ValueError("MIDI channel must be 1..16.")
        if item.new_seconds is not None and (not math.isfinite(item.new_seconds) or abs(item.new_seconds) > 1_000_000):
            raise ValueError("Position seconds out of range.")
        if item.new_note_number is not None and not 0 <= item.new_note_number <= 127:
            raise ValueError("Poly pressure note_number must be 0..127.")

    if (fast := _fields_engine52(session, part, edits, checkpoint)) is not None:
        return fast
    snap = read_event_payload(session, part)
    coords_by_id = {
        row["event_id"]: row
        for row in snap.get("stored_event_coordinates") or []
        if isinstance(row, dict) and isinstance(row.get("event_id"), str)
    }
    family_by_id = {
        row["event_id"]: row
        for row in snap.get("family_events") or []
        if isinstance(row, dict) and isinstance(row.get("event_id"), str)
    }

    prepared: list[tuple[str, str]] = []
    unchanged_ids: list[str] = []
    for item in edits:
        fam = family_by_id.get(item.event_id)
        coord = coords_by_id.get(item.event_id)
        if fam is None or coord is None:
            raise BridgeError(f"MIDI lane event {item.event_id} was not found in this part. Refresh midi_read_lanes.")
        kind = _NATIVE_FAMILY_NAME.get(str(fam.get("family")))
        if kind is None:
            raise BridgeError(f"Event {item.event_id} has unsupported family {fam.get('family')!r}.")
        code = _FAMILY_CODE[kind]
        start_hex = coord.get("stored_start_native_hex")
        if not isinstance(start_hex, str) or len(start_hex) != 16:
            raise BridgeError(f"Event {item.event_id} did not provide a 16-hex stored native start.")
        if kind == "sysex":
            if item.new_channel is not None:
                raise ValueError("SysEx events do not have a MIDI channel.")
            if item.new_note_number is not None:
                raise ValueError("SysEx events do not have a note_number.")
            if item.new_seconds is None:
                unchanged_ids.append(item.event_id)
                continue
            prepared.append((item.event_id, f"{item.event_id},s,-,-,{start_hex},{item.new_seconds:.17g}"))
        else:
            cur_ch = coord.get("channel_zero_based")
            if type(cur_ch) is not int or not 0 <= cur_ch <= 15:
                raise BridgeError(f"Event {item.event_id} has unreadable MIDI channel.")
            new_ch = item.new_channel - 1 if item.new_channel is not None and (item.new_channel - 1) != cur_ch else None
            ch_tok = str(new_ch) if new_ch is not None else "-"
            sec_tok = f"{item.new_seconds:.17g}" if item.new_seconds is not None else "-"
            if kind == "poly_pressure":
                cur_key = fam.get("note_number")
                if type(cur_key) is not int or not 0 <= cur_key <= 127:
                    raise BridgeError(f"Poly pressure event {item.event_id} has unreadable note_number.")
                new_key = item.new_note_number if item.new_note_number is not None and item.new_note_number != cur_key else None
                key_tok = str(new_key) if new_key is not None else "-"
                if ch_tok == "-" and sec_tok == "-" and key_tok == "-":
                    unchanged_ids.append(item.event_id)
                    continue
                prepared.append((item.event_id, f"{item.event_id},y,{cur_ch},{ch_tok},{start_hex},{sec_tok},{cur_key},{key_tok}"))
            else:
                if item.new_note_number is not None:
                    raise ValueError(f"note_number is only editable on poly_pressure events, not {kind}.")
                if ch_tok == "-" and sec_tok == "-":
                    unchanged_ids.append(item.event_id)
                    continue
                prepared.append((item.event_id, f"{item.event_id},{code},{cur_ch},{ch_tok},{start_hex},{sec_tok}"))

    if not prepared:
        return {
            "part_id": part.id,
            "updated_ids": [],
            "unchanged_ids": unchanged_ids,
            "operation_count": 0,
            "status": "no_change",
        }

    result: LaneModifyResult = {
        "part_id": part.id,
        "updated_ids": [],
        "unchanged_ids": unchanged_ids,
        "operation_count": 0,
        "status": "applied",
    }
    for group in batched(prepared, batch_cap(part.project, 64)):
        if checkpoint is not None:
            checkpoint()
        fields_wire = ";".join(row for _, row in group)
        wire = (
            f"edit_midi_family_fields:{part.project.wire}:{part.selector()}"
            f":shared_content_policy=allow_linked_parts:time_policy=native_projected_exact:fields={fields_wire}"
        )
        try:
            reply = session.call(wire, writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=str(exc),
            )
            return result
        request_id = str(reply["id"])
        receipt = reply.get("receipt")
        if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True or not receipt:
            if reply.get("submitted") is True and reply.get("undo_available") is True and receipt:
                try:
                    undone = session.call(f"control_midi_family_fields:receipt={receipt}:action=undo", writes=True)
                    if undone.get("ok") is not True and undone.get("fields_by_ID_exact") is True:
                        session.call(
                            f"control_midi_family_fields:receipt={receipt}:action=resolve_order"
                            ":policy=accept_same_native_onset_raw_order_change",
                            writes=True,
                        )
                except BridgeError:
                    pass
            result.update(
                status="incomplete",
                request_id=request_id,
                error=reply.get("error") or "Cubase did not verify the MIDI lane field edit.",
            )
            return result

        try:
            kept = session.call(f"control_midi_family_fields:receipt={receipt}:action=retain", writes=True)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                request_id=request_id,
                retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=f"Lane fields updated (request {request_id}), but receipt finalization failed: {exc}",
            )
            return result
        if kept.get("ok") is not True or kept.get("retained") is not True:
            result.update(
                status="incomplete",
                request_id=request_id,
                retain_request_id=str(kept["id"]),
                error=kept.get("error") or "Lane fields updated, but Cubase did not release the receipt.",
            )
            return result
        result["updated_ids"].extend(eid for eid, _ in group)
        result["operation_count"] += 1
        result["request_id"] = request_id
        result["retain_request_id"] = str(kept["id"])
    return result
