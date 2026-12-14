"""Background-safe Note Expression catalog inspection and native per-note expression CRUD."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
import math
import re
import struct
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession
from ..core.plugins import _channel_address

if TYPE_CHECKING:
    from ..core.host import Part, Project

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")


def _f64_hex(value: float) -> str:
    """Encode finite float64 as 16-char zero-padded lowercase IEEE-754 hex (no -0.0)."""
    if not math.isfinite(value):
        raise ValueError(f"Expected finite float, got {value!r}.")
    clean = 0.0 if value == 0.0 else float(value)
    return f"{struct.unpack('>Q', struct.pack('>d', clean))[0]:016x}"


def _norm_hex(value: float) -> str:
    if not math.isfinite(value) or not 0.0 <= value <= 1.0:
        raise ValueError(f"Normalized Note Expression value must be in 0.0..1.0, got {value!r}.")
    return _f64_hex(value)


@dataclass(frozen=True)
class NoteExpressionPointSpec:
    parameter_id: int
    seconds: float
    normalized: float


@dataclass(frozen=True)
class NoteExpressionValueEditSpec:
    note_id: str
    point_id: str
    parameter_id: int
    new_normalized: float
    expected_normalized: float | None = None


@dataclass(frozen=True)
class NoteExpressionFieldEditSpec:
    note_id: str
    point_id: str
    parameter_id: int
    new_normalized: float | None = None
    new_seconds: float | None = None


class NoteExpressionMutationResult(TypedDict):
    part_id: str
    action: str
    status: Literal["applied", "incomplete"]
    receipt_serial: NotRequired[int]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    before_point_count: NotRequired[int]
    after_point_count: NotRequired[int]
    error: NotRequired[str]


def read_instrument_note_expression_types(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    *,
    bus_index: int = 0,
    channel: int = 1,
) -> dict:
    """Read VST3 Note Expression types supported by an Instrument Track's primary instrument."""
    if not 0 <= bus_index <= 63:
        raise ValueError("bus_index must be 0..63.")
    if not 1 <= channel <= 16:
        raise ValueError("MIDI channel must be 1..16.")
    native, _ = _channel_address(project, channel_id)
    epoch_hex, serial_str = native.split("-", 1)
    ch0 = channel - 1
    collected: list[dict] = []
    offset = 0
    supported = False
    total = 0
    while True:
        wire = (
            f"inspect_instrument_note_expression_types:{project.wire}"
            f":epoch={epoch_hex}:serial={serial_str}:bus_index={bus_index}:channel={ch0}"
            f":offset={offset}:limit=16"
        )
        reply = session.call(wire)
        if reply.get("ok") is not True:
            raise BridgeError(
                reply.get("error") or "Cubase could not read instrument Note Expression types.",
                request_id=reply.get("id"),
            )
        supported = bool(reply.get("supported"))
        total = int(reply.get("type_count") or 0)
        rows = reply.get("types") or []
        collected.extend(r for r in rows if isinstance(r, dict))
        if not reply.get("has_more") or not rows or len(collected) >= total or offset >= 512:
            break
        offset += len(rows)
    return {
        "channel_id": channel_id,
        "bus_index": bus_index,
        "channel": channel,
        "supported": supported,
        "type_count": total,
        "types": collected,
    }


def read_part_note_expression(session: MailboxSession, part: Part) -> dict:
    """Read native Note Expression census (all per-note streams and points) in a MIDI Part."""
    wire = f"inspect_native_note_expression_census:{part.project.wire}:{part.selector()}"
    reply = session.call(wire)
    if reply.get("ok") is not True or reply.get("two_full_snapshots_stable") is not True:
        raise BridgeError(
            reply.get("error") or "Cubase could not read Note Expression data for this MIDI Part.",
            request_id=reply.get("id"),
        )
    return {
        "part_id": part.id,
        "note_count": int(reply.get("note_count") or 0),
        "point_count": int(reply.get("observed_expression_point_count") or 0),
        "complete": reply.get("known_native_storage_complete") is True,
        "notes": reply.get("notes") or [],
        "points": reply.get("points") or [],
    }


def _finalize_ne_tx(
    session: MailboxSession,
    part: Part,
    action: str,
    wire: str,
    checkpoint: Callable[[], None] | None,
) -> NoteExpressionMutationResult:
    result: NoteExpressionMutationResult = {"part_id": part.id, "action": action, "status": "incomplete"}
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    request_id = str(reply["id"])
    result["request_id"] = request_id
    serial = reply.get("note_expression_values_serial")
    if type(serial) is int:
        result["receipt_serial"] = serial
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or type(serial) is not int
    ):
        if reply.get("submitted") is True and reply.get("undo_available") is True and type(serial) is int:
            try:
                session.call(
                    f"undo_native_note_expression_values:{part.project.wire}:receipt_serial={serial}",
                    writes=True,
                )
            except BridgeError:
                pass
        result["error"] = reply.get("error") or f"Cubase did not verify Note Expression {action}."
        return result
    try:
        kept = session.call(
            f"retain_native_note_expression_values:{part.project.wire}:receipt_serial={serial}",
            writes=True,
        )
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Note Expression {action} succeeded (request {request_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Note Expression edit succeeded, but receipt was not released."
        return result
    result["status"] = "applied"
    return result


def initialize_note_expression(
    session: MailboxSession,
    part: Part,
    note_id: str,
    points: list[NoteExpressionPointSpec],
    checkpoint: Callable[[], None] | None = None,
) -> NoteExpressionMutationResult:
    """Initialize Note Expression storage on a note that currently has no Note Expression points (1..16 points)."""
    if not _HANDLE.fullmatch(note_id):
        raise ValueError(f"Invalid note_id: {note_id!r}.")
    if not 1 <= len(points) <= 16:
        raise ValueError("Provide 1..16 Note Expression points to initialize.")
    ordered = sorted(points, key=lambda p: (p.seconds, p.parameter_id))
    multi = len({p.parameter_id for p in ordered}) > 1 or any(
        ordered[i].seconds == ordered[i - 1].seconds for i in range(1, len(ordered))
    )
    op = "initialize_native_note_expression_storage_multi" if multi else "initialize_native_note_expression_storage"
    pts_wire = ";".join(f"{p.parameter_id},{_f64_hex(p.seconds)},{_norm_hex(p.normalized)}" for p in ordered)
    wire = (
        f"{op}:{part.project.wire}:{part.selector()}:note_id={note_id}"
        f":shared_content_policy=allow_linked_parts:mode_policy=native_storage_unqualified"
        f":execution=apply:points={pts_wire}"
    )
    return _finalize_ne_tx(session, part, "initialize", wire, checkpoint)


def _read_stream_owner(
    session: MailboxSession,
    part: Part,
    note_id: str,
    witness: dict,
    requested_seconds: float,
) -> str:
    point_id = witness["event_id"]
    parameter = witness["native_note_expression_parameter_u32"]
    wire = (
        f"inspect_native_note_expression_time_qualification:{part.project.wire}:{part.selector()}"
        f":points={note_id},{point_id},{parameter},{_f64_hex(requested_seconds)}"
    )
    reply = session.call(wire)
    rows = reply.get("points")
    if (
        reply.get("ok") is not True
        or reply.get("read_only") is not True
        or reply.get("active_root_unchanged") is not True
        or reply.get("history_unchanged") is not True
        or reply.get("complete_before_after_NE_frames_unchanged") is not True
        or reply.get("setter_called") is not False
        or reply.get("submit_called") is not False
        or reply.get("receipt_created") is not False
        or type(reply.get("point_count")) is not int
        or reply["point_count"] != 1
        or not isinstance(rows, list)
        or len(rows) != 1
        or not isinstance(rows[0], dict)
    ):
        raise BridgeError(
            reply.get("error") or "Cubase could not verify the Note Expression stream owner.",
            request_id=reply.get("id"),
        )

    row = rows[0]
    owner = row.get("context_owner")
    if (
        row.get("note_id") != note_id
        or row.get("point_id") != point_id
        or type(row.get("native_parameter_u32")) is not int
        or row["native_parameter_u32"] != parameter
        or row.get("stored_native_position") != witness["stored_native_position"]
        or row.get("formal_context_scalar") != witness["formal_time_scalar"]
        or row.get("requested_project_seconds") != requested_seconds
        or not isinstance(owner, str)
        or not _HANDLE.fullmatch(owner)
    ):
        raise BridgeError("The Note Expression witness changed during the owner read.", request_id=reply.get("id"))
    return owner


def edit_note_expression_collection(
    session: MailboxSession,
    part: Part,
    note_id: str,
    parameter_id: int,
    *,
    add_points: list[tuple[float, float]] | None = None,
    delete_point_ids: list[str] | None = None,
    new_parameter_id: int | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> NoteExpressionMutationResult:
    """Add/delete points in an existing Note Expression stream, or add a new parameter to an existing note stream."""
    if not _HANDLE.fullmatch(note_id):
        raise ValueError(f"Invalid note_id: {note_id!r}.")
    if not add_points and not delete_point_ids:
        raise ValueError("Provide add_points and/or delete_point_ids.")
    if new_parameter_id is not None and delete_point_ids:
        raise ValueError("add_parameter does not support simultaneous deletes.")
    census = read_part_note_expression(session, part)
    note_row = next(
        (row for row in census["notes"] if isinstance(row, dict) and row.get("note_id") == note_id),
        None,
    )
    if (
        census["complete"] is not True
        or note_row is None
        or note_row.get("complete") is not True
        or note_row.get("contents_census_complete") is not True
    ):
        raise BridgeError(f"Note {note_id} has no verified Note Expression census.")

    start_idx = note_row.get("first_point_index")
    count = note_row.get("observed_point_count")
    points = census["points"]
    if (
        type(start_idx) is not int
        or type(count) is not int
        or start_idx < 0
        or count < 2
        or start_idx + count > len(points)
    ):
        raise BridgeError(f"Note {note_id} has no initialized Note Expression stream.")

    candidates: list[tuple[dict, str]] = []
    for index in range(start_idx, start_idx + count):
        leaf = points[index]
        if not isinstance(leaf, dict) or leaf.get("class") != "MNoteChangeEvent" or leaf.get("complete") is not True:
            continue
        leaf_parameter = leaf.get("native_note_expression_parameter_u32")
        leaf_id = leaf.get("event_id")
        parent = leaf.get("parent_point_index")
        if (
            type(leaf_parameter) is not int
            or not isinstance(leaf_id, str)
            or not _HANDLE.fullmatch(leaf_id)
            or type(parent) is not int
            or not start_idx <= parent < index
            or any(type(leaf.get(key)) not in (int, float) or not math.isfinite(leaf[key])
                   for key in ("normalized_value", "stored_native_position", "formal_time_scalar"))
        ):
            continue
        stream = points[parent]
        if (
            not isinstance(stream, dict)
            or stream.get("class") != "MidiStreamArticulation"
            or stream.get("node_kind") != "container"
            or stream.get("complete") is not True
        ):
            continue
        stream_id = stream.get("event_id")
        if isinstance(stream_id, str) and _HANDLE.fullmatch(stream_id):
            candidates.append((leaf, stream_id))

    if new_parameter_id is not None:
        if any(leaf["native_note_expression_parameter_u32"] == new_parameter_id for leaf, _ in candidates):
            raise BridgeError(f"Note Expression parameter {new_parameter_id} already exists on note {note_id}.")
    else:
        candidates = [(leaf, stream) for leaf, stream in candidates
                      if leaf["native_note_expression_parameter_u32"] == parameter_id]
    if delete_point_ids:
        requested_ids = set(delete_point_ids)
        candidates = [(leaf, stream) for leaf, stream in candidates if leaf["event_id"] in requested_ids]
        if {leaf["event_id"] for leaf, _ in candidates} != requested_ids:
            raise BridgeError(f"The requested points are not owned by the Note Expression parameter on note {note_id}.")
    if len({stream for _, stream in candidates}) != 1:
        raise BridgeError(f"Could not verify a unique Note Expression stream on note {note_id}.")

    witness, stream_id = candidates[0]
    witness_param = witness["native_note_expression_parameter_u32"]
    witness_val_hex = _norm_hex(witness["normalized_value"])
    requested_seconds = min(point[0] for point in add_points) if add_points else witness["formal_time_scalar"]
    owner = _read_stream_owner(session, part, note_id, witness, requested_seconds)
    add_wire = (
        ";".join(f"{_f64_hex(sec)},{_norm_hex(val)}" for sec, val in sorted(add_points, key=lambda pair: pair[0]))
        if add_points
        else "-"
    )
    del_wire = ";".join(delete_point_ids) if delete_point_ids else "-"
    if new_parameter_id is not None:
        wire = (
            f"add_native_note_expression_parameter_to_existing_stream:{part.project.wire}:{part.selector()}"
            f":note_id={note_id}:stream_id={stream_id}:owner={owner}:witness={witness['event_id']}"
            f":parameter={witness_param}:expected_value={witness_val_hex}"
            f":shared_content_policy=allow_linked_parts:mode_policy=preserve_storage_flags"
            f":add={add_wire}:delete=-:new_parameter={new_parameter_id}"
        )
        return _finalize_ne_tx(session, part, "add_parameter", wire, checkpoint)

    wire = (
        f"edit_native_note_expression_point_collection:{part.project.wire}:{part.selector()}"
        f":note_id={note_id}:stream_id={stream_id}:owner={owner}:witness={witness['event_id']}"
        f":parameter={witness_param}:expected_value={witness_val_hex}"
        f":shared_content_policy=allow_linked_parts:mode_policy=preserve_storage_flags"
        f":add={add_wire}:delete={del_wire}"
    )
    return _finalize_ne_tx(session, part, "edit_collection", wire, checkpoint)


def edit_note_expression_values(
    session: MailboxSession,
    part: Part,
    edits: list[NoteExpressionValueEditSpec],
    checkpoint: Callable[[], None] | None = None,
) -> NoteExpressionMutationResult:
    """Batch-update normalized values on 1..64 existing Note Expression points."""
    if not 1 <= len(edits) <= 64:
        raise ValueError("Provide 1..64 Note Expression value edits.")
    census = read_part_note_expression(session, part)
    pts_by_id = {
        p["event_id"]: p
        for p in census["points"]
        if isinstance(p, dict) and isinstance(p.get("event_id"), str)
    }
    rows_wire: list[str] = []
    for item in edits:
        if not _HANDLE.fullmatch(item.note_id) or not _HANDLE.fullmatch(item.point_id):
            raise ValueError(f"Invalid note_id or point_id: {item.note_id!r}, {item.point_id!r}.")
        cur = pts_by_id.get(item.point_id)
        if cur is None or type(cur.get("normalized_value")) not in (int, float):
            raise BridgeError(f"Note Expression point {item.point_id} not found in census.")
        old_val = float(cur["normalized_value"])
        if item.expected_normalized is not None and abs(item.expected_normalized - old_val) > 1e-6:
            raise BridgeError(f"Point {item.point_id} value changed ({old_val} != {item.expected_normalized}).")
        old_hex = _norm_hex(old_val)
        new_hex = _norm_hex(item.new_normalized)
        if old_hex == new_hex:
            continue
        rows_wire.append(f"{item.note_id},{item.point_id},{item.parameter_id},{old_hex},{new_hex}")
    if not rows_wire:
        return {"part_id": part.id, "action": "edit_values", "status": "applied"}
    wire = (
        f"edit_native_note_expression_values:{part.project.wire}:{part.selector()}"
        f":shared_content_policy=allow_linked_parts:values={';'.join(rows_wire)}"
    )
    return _finalize_ne_tx(session, part, "edit_values", wire, checkpoint)


def edit_note_expression_fields(
    session: MailboxSession,
    part: Part,
    edits: list[NoteExpressionFieldEditSpec],
    checkpoint: Callable[[], None] | None = None,
) -> NoteExpressionMutationResult:
    """Batch-update normalized value and/or project time on 1..64 existing Note Expression points."""
    if not 1 <= len(edits) <= 64:
        raise ValueError("Provide 1..64 Note Expression point edits.")
    census = read_part_note_expression(session, part)
    pts_by_id = {
        p["event_id"]: p
        for p in census["points"]
        if isinstance(p, dict) and isinstance(p.get("event_id"), str)
    }
    rows_wire: list[str] = []
    for item in edits:
        if not _HANDLE.fullmatch(item.note_id) or not _HANDLE.fullmatch(item.point_id):
            raise ValueError(f"Invalid note_id or point_id.")
        if item.new_normalized is None and item.new_seconds is None:
            raise ValueError(f"Edit for point {item.point_id} must set new_normalized and/or new_seconds.")
        cur = pts_by_id.get(item.point_id)
        if cur is None or type(cur.get("normalized_value")) not in (int, float) or type(cur.get("stored_native_position")) not in (int, float):
            raise BridgeError(f"Note Expression point {item.point_id} not found with readable position/value.")
        old_val_hex = _norm_hex(float(cur["normalized_value"]))
        old_pos_hex = _f64_hex(float(cur["stored_native_position"]))
        new_val_tok = _norm_hex(item.new_normalized) if item.new_normalized is not None else "-"
        new_sec_tok = _f64_hex(item.new_seconds) if item.new_seconds is not None else "-"
        rows_wire.append(
            f"{item.note_id},{item.point_id},{item.parameter_id},{old_val_hex},{old_pos_hex},{new_val_tok},{new_sec_tok}"
        )
    wire = (
        f"edit_native_note_expression_point_fields:{part.project.wire}:{part.selector()}"
        f":shared_content_policy=allow_linked_parts:mode_policy=preserve_storage_mode_unqualified"
        f":fields={';'.join(rows_wire)}"
    )
    return _finalize_ne_tx(session, part, "edit_points", wire, checkpoint)
