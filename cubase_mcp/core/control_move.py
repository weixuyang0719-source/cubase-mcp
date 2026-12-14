"""Exact project-time moves for existing CC points in an unshared MIDI part."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from math import isfinite
import re
from struct import pack
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from pydantic import BaseModel, ConfigDict, Field

from . import midi_caps
from .mailbox import BridgeError, MailboxSession
from .midi_values import read_event_payload, restore_value_batch, retain_midi_batch
from .music import MusicalPosition, ScoreGrid, Tick, resolve_tick
from .recovery import _VALUE_GUARDS

if TYPE_CHECKING:
    from .host import MappedTick, Part


_EVENT_ID = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_ACTION = "unshared_CC_reference_canonical_time_geometry"
_POLICY = "refuse_shared_contents"
_POINT_LENGTH = "0000000000000000"
_SHAPES = ("linear", "bezier_parameters", "hold")
_COHORT_FLAGS = ("ok", "read_only", "project_MIDI_Part_census_complete", "cohort_complete",
                 "two_complete_cohort_observations_stable", "active_root_unchanged", "history_unchanged")
_TIME_FLAGS = ("point_duration_is_not_editable_length", "Part_edges_offset_unchanged",
               "ordinary_copies_mutes_CCshape_guarded")


class ControlMove(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)

    id: str = Field(pattern=f"^{_EVENT_ID.pattern}$", description="ID of an existing MIDI Control Change point.")
    expected_project_tick: Tick = Field(description="Exact current project_tick from read_midi_controls.")
    position: MusicalPosition = Field(description="New position in the project.")


class MovedControl(TypedDict):
    id: str
    controller: int
    channel: int
    value: int
    shape: str
    before_project_tick: Tick
    project_tick: Tick
    start_tick: Tick


class PendingControlMove(TypedDict):
    edit_request_id: str
    retain_request_id: str | None
    controls: list[MovedControl]


class MoveControlsResult(TypedDict):
    part_id: str
    moved: list[MovedControl]
    unchanged_ids: list[str]
    operation_count: int
    status: Literal["applied", "no_change", "incomplete"]
    error: NotRequired[str]
    failed_id: NotRequired[str]
    failed_batch_outcome: NotRequired[str]
    request_id: NotRequired[str | None]
    pending_batch: NotRequired[PendingControlMove]


@dataclass(frozen=True)
class _ControlData:
    controller: int
    channel: int
    value: int
    shape: str
    curve_bits: bytes


@dataclass(frozen=True)
class _ControlPoint:
    data: _ControlData
    local_bits: str
    seconds_bits: str


@dataclass(frozen=True)
class _Move:
    id: str
    before: _ControlPoint
    before_tick: Tick
    target_tick: Tick
    before_bits: str
    target_bits: str


def _bits(value: object) -> str | None:
    if type(value) not in (int, float):
        return None
    try:
        double = float(value)
    except OverflowError:
        return None
    if not isfinite(double) or double != value:
        return None
    return pack(">d", double).hex()


def _quantity_bits(field: object) -> str | None:
    if not isinstance(field, dict):
        return None
    value = _bits(field.get("value"))
    return value if field.get("ieee754_hex") == value else None


def _event_index(rows: object) -> dict[str, dict] | None:
    if not isinstance(rows, list):
        return None
    events = {}
    for row in rows:
        event_id = row.get("event_id") if isinstance(row, dict) else None
        if not isinstance(event_id, str) or not _EVENT_ID.fullmatch(event_id) or event_id in events:
            return None
        events[event_id] = row
    return events


def _control(frame: dict, event_id: str) -> _ControlPoint | None:
    if (frame.get("kind") != 2 or frame.get("event_id") != event_id
            or "stored_length_native" not in frame or frame["stored_length_native"] is not None):
        return None
    controller, channel, value = (frame.get(key) for key in
                                  ("CC_number", "channel_zero_based", "CC_value_integer_projection"))
    shape = frame.get("CC_shape")
    if (type(controller) is not int or not 0 <= controller <= 127
            or type(channel) is not int or not 0 <= channel <= 15
            or type(value) is not int or not 0 <= value <= 127 or not isinstance(shape, dict)):
        return None
    kind, semantic, xyz = shape.get("kind"), shape.get("semantic"), shape.get("xyw_float32")
    local, seconds = _bits(frame.get("stored_start_native")), _bits(frame.get("getter_start_scalar"))
    if (type(kind) is not int or not 0 <= kind < len(_SHAPES) or semantic != _SHAPES[kind]
            or not isinstance(xyz, list) or len(xyz) != 3 or any(_bits(item) is None for item in xyz)
            or local is None or seconds is None):
        return None
    # The native nine-digit shape projections round trip the stored float32s.
    try:
        curve_bits = pack(">fff", *xyz)
    except OverflowError:
        return None
    return _ControlPoint(_ControlData(controller, channel, value, semantic, curve_bits), local, seconds)


def _source_matches(endpoint: dict, point: _ControlPoint, before_bits: str) -> bool:
    start = endpoint.get("start")
    return (endpoint.get("kind") == 2 and endpoint.get("duration_applicable") is False
            and isinstance(start, dict) and start.get("available") is True
            and start.get("canonical_idempotent") is True and start.get("stored_origin_reconstruction_exact") is True
            and start.get("same_input_mapping_repeated_stable") is True
            and start.get("stored_native_is_projection") is False
            and _quantity_bits(start.get("stored_local_native")) == point.local_bits
            and _quantity_bits(start.get("native_inverse_scalar")) == point.seconds_bits
            and _quantity_bits(start.get("absolute_native")) == before_bits)


def _observe_cohort(session: MailboxSession, part: Part) -> tuple[str, dict[str, dict], dict[str, dict]]:
    reply = session.call(f"inspect_midi_part_linked_cohort:{part.project.wire}:{part.selector()}")
    members, backing = reply.get("members"), reply.get("formal_shared_backing_token")
    if (any(reply.get(flag) is not True for flag in _COHORT_FLAGS)
            or reply.get("expected_pid") != part.project.pid or reply.get("expected_root") != part.project.root
            or reply.get("target_part_id") != part.ref or not isinstance(backing, str)
            or not _EVENT_ID.fullmatch(backing) or reply.get("has_linked_aliases") is not False
            or type(reply.get("cohort_size")) is not int or reply["cohort_size"] != 1
            or not isinstance(members, list) or len(members) != 1 or not isinstance(members[0], dict)):
        raise BridgeError("Cubase could not verify this MIDI part as unshared.", request_id=reply.get("id"))
    member = members[0]
    payload, endpoints = member.get("payload"), member.get("endpoint_frame")
    if (member.get("root") != part.project.root or member.get("part_id") != part.ref
            or member.get("part_path") != part.path or member.get("formal_Part_data_token") != backing
            or member.get("complete_known_family_context") is not True
            or not isinstance(payload, dict) or payload.get("complete") is not True
            or not isinstance(endpoints, dict) or endpoints.get("complete") is not True
            or endpoints.get("part_id") != part.ref or endpoints.get("part_path") != part.path):
        raise BridgeError("Cubase returned mismatched MIDI part endpoints.", request_id=reply.get("id"))
    events, coordinates = _event_index(payload.get("events")), _event_index(endpoints.get("events"))
    if (events is None or coordinates is None or payload.get("event_count") != len(events)
            or events.keys() != coordinates.keys()):
        raise BridgeError("Cubase returned incomplete MIDI point identities.", request_id=reply.get("id"))
    return backing, events, coordinates


def move_control_points(session: MailboxSession, part: Part, moves: list[ControlMove],
                        grid: ScoreGrid | None = None,
                        checkpoint: Callable[[], None] | None = None) -> MoveControlsResult:
    """Move exact existing points in order, settling each owned edit before the next."""
    # Host owns the shared position mapper and imports this operation for its MCP entry point.
    from .host import map_ticks

    if not moves or len({move.id for move in moves}) != len(moves):
        raise ValueError("Provide at least one move and use each control point ID only once.")
    positions = [(move, resolve_tick(move.position, grid)) for move in moves]
    from . import midi_fast
    if (fast := midi_fast.control_moves_checked(session, part, [(m.id, m.expected_project_tick, t) for m, t in positions],
                                                checkpoint)) is not None:
        return fast  # type: ignore[return-value]  # build 52: one read (rows + shared_copy) + ONE engine request
    backing, events, endpoints = _observe_cohort(session, part)
    prepared = []
    for move, target in positions:
        before_bits, target_bits = _bits(move.expected_project_tick), _bits(target)
        if before_bits is None or target_bits is None:
            raise ValueError("Cubase needs an exactly representable project tick for each CC move.")
        before = _control(events.get(move.id, {}), move.id)
        if before is None or not _source_matches(endpoints[move.id], before, before_bits):
            raise BridgeError(f"MIDI control point {move.id} no longer matches its expected project tick. Read the part again.")
        prepared.append(_Move(move.id, before, move.expected_project_tick, target, before_bits, target_bits))

    from . import midi_fast  # build 51: every CC move as a tick row of one edit_midi_part_events request
    moving = [move for move in prepared if move.before_bits != move.target_bits]
    if moving and (fast := midi_fast.control_moves(session, part, [(m.id, m.target_tick) for m in moving], checkpoint)) is not None:
        return {**fast, "unchanged_ids": [m.id for m in prepared if m.before_bits == m.target_bits]}  # type: ignore[return-value]
    mapped = map_ticks(session, part, {move.target_tick for move in prepared if move.before_bits != move.target_bits})
    result: MoveControlsResult = {"part_id": part.id, "moved": [], "unchanged_ids": [],
                                  "operation_count": 0, "status": "applied" if mapped else "no_change"}
    changing = [move for move in prepared if move.before_bits != move.target_bits]
    if len(changing) > 1 and midi_caps.unbounded(part.project):
        # Build 50: every row in ONE request (one host edit, one History entry, one receipt).
        result["unchanged_ids"] = [move.id for move in prepared if move.before_bits == move.target_bits]
        size = midi_caps.batch_cap(part.project, 1, "edit_linked_midi_event_times")
        for start in range(0, len(changing), size):
            chunk = changing[start:start + size]
            if checkpoint is not None and start:
                checkpoint()
            try:
                result["moved"].extend(_apply_many(session, part, backing, chunk, mapped, checkpoint))
            except (BridgeError, OSError) as error:
                if isinstance(error, OSError):
                    error = BridgeError("Cubase could not confirm the latest move state.", outcome="unknown")
                result.update(status="incomplete", error=str(error), failed_id=chunk[0].id,
                              failed_batch_outcome=error.outcome,
                              request_id=str(error.request_id) if error.request_id is not None else None)
                if error.pending_batch is not None:
                    result["pending_batch"] = error.pending_batch
                return result
            result["operation_count"] += 1
        return result
    for move in prepared:
        if move.before_bits == move.target_bits:
            result["unchanged_ids"].append(move.id)
            continue
        try:
            result["moved"].append(_apply_one(session, part, backing, move, mapped[move.target_tick], checkpoint))
        except (BridgeError, OSError) as error:
            if isinstance(error, OSError):
                error = BridgeError("Cubase could not confirm the latest move state.", outcome="unknown")
            result.update(status="incomplete", error=str(error), failed_id=move.id, failed_batch_outcome=error.outcome,
                          request_id=str(error.request_id) if error.request_id is not None else None)
            if error.pending_batch is not None:
                result["pending_batch"] = error.pending_batch
            break
        result["operation_count"] += 1
    return result


def _apply_one(session: MailboxSession, part: Part, backing: str, move: _Move, mapped: MappedTick,
               checkpoint: Callable[[], None] | None) -> MovedControl:
    from .host import checked

    target_local, target_seconds = _bits(mapped.part_tick), _bits(mapped.seconds)
    if target_local is None or target_seconds is None or target_local == move.before.local_bits:
        raise BridgeError("Cubase could not map this move to a different exact local tick.")
    row = (f"{move.id},2,{move.before.local_bits},{_POINT_LENGTH},{mapped.seconds:.17g},0,"
           f"{move.before_bits},{move.target_bits}")
    command = (f"edit_linked_midi_event_times:{part.project.wire}:backing={backing}:policy={_POLICY}:"
               f"members={part.path},{part.ref}:{part.selector()}:times={row}")
    try:
        reply = checked(session, command, writes=True, checkpoint=checkpoint)
    except OSError as error:
        raise BridgeError("Cubase could not confirm this move request.", outcome="unknown") from error
    request_id = reply["id"]
    if reply.get("submitted") is False and reply.get("no_op") is True and reply.get("submit_count") == 0:
        raise BridgeError("Cubase did not submit the requested move. Read the point again.", request_id=request_id)
    from . import transaction as _txn
    take = _txn.take_applied(reply)  # live d49: during a take, no receipt and no bridge undo; checked by read-back
    if not take and not _verified_echo(reply, part, backing, move, target_local, target_seconds):
        raise BridgeError("Cubase did not verify the expected CC move. Inspect the part before continuing.",
                          outcome="unknown", request_id=request_id)

    try:
        frame = read_event_payload(session, part)
    except (BridgeError, OSError) as error:
        raise BridgeError("Cubase reported the move, but its independent readback is unconfirmed.",
                          outcome="unknown", request_id=request_id) from error
    rows = _event_index(frame["payload"]["events"])
    after = _control(rows.get(move.id, {}), move.id) if rows is not None else None
    if after != _ControlPoint(move.before.data, target_local, target_seconds):
        if take:
            raise BridgeError("Cubase reported the move during the take, but the read-back differs; it cannot be undone "
                              "by the bridge while recording. Read the part after the take.", outcome="unknown",
                              request_id=request_id)
        restore_value_batch(session, request_id, "controller point readback")

    data = move.before.data
    point: MovedControl = {"id": move.id, "controller": data.controller, "channel": data.channel + 1,
                           "value": data.value, "shape": data.shape, "before_project_tick": move.before_tick,
                           "project_tick": move.target_tick, "start_tick": mapped.part_tick}
    if take:
        point["recording_note"] = _txn.TAKE_NOTE  # type: ignore[typeddict-unknown-key]
        return point
    retain_midi_batch(session, request_id, [point], "controls")
    return point


def _verified_echo(reply: dict, part: Part, backing: str, move: _Move,
                   target_local: str, target_seconds: str) -> bool:
    return _verified_echo_rows(reply, part, backing, [(move, target_local, target_seconds)])


def _verified_echo_rows(reply: dict, part: Part, backing: str, rows: list[tuple[_Move, str, str]]) -> bool:
    """The reply echoes every row in request order; the tick-bit pair is echoed for the first row only (build 50)."""
    first = rows[0][0]
    counts = {"cohort_size": 1, "submit_count": 1, "targets": len(rows), "queued_commands": len(rows)}
    if (any(reply.get(flag) is not True for flag in _VALUE_GUARDS + _TIME_FLAGS)
            or reply.get("semantic_action") != _ACTION or reply.get("scope_project_root") != part.project.root
            or reply.get("scope_part_id") != part.ref or reply.get("reference_Part_id") != part.ref
            or reply.get("shared_content_policy") != _POLICY or reply.get("formal_backing_token") != backing
            or reply.get("shared_stored_native_plan") is not False or reply.get("recovery_only_receipt") is not False
            or reply.get("expected_project_tick_bits") != first.before_bits
            or reply.get("target_project_tick_bits") != first.target_bits
            or any(type(reply.get(key)) is not int or reply[key] != want for key, want in counts.items())):
        return False
    for name in ("before", "after"):
        echoed = reply.get(name)
        if not isinstance(echoed, list) or len(echoed) != len(rows):
            return False
        for row, (move, target_local, target_seconds) in zip(echoed, rows):
            seconds = move.before.seconds_bits if name == "before" else target_seconds
            if (not isinstance(row, dict) or row.get("event_id") != move.id or row.get("kind") != 2
                    or _bits(row.get("start_seconds")) != seconds
                    or "Note_duration_seconds" not in row or row["Note_duration_seconds"] is not None
                    or row.get("planned_stored_start_bits") != target_local
                    or row.get("planned_Note_length_bits") != _POINT_LENGTH):
                return False
    return True


def _apply_many(session: MailboxSession, part: Part, backing: str, moves: list[_Move],
                mapped: dict[Tick, MappedTick], checkpoint: Callable[[], None] | None) -> list[MovedControl]:
    """All CC rows in one `edit_linked_midi_event_times` request (bridge advertises unbounded MIDI requests)."""
    from .host import checked

    rows: list[tuple[_Move, str, str]] = []
    wire_rows = []
    for move in moves:
        target = mapped[move.target_tick]
        target_local, target_seconds = _bits(target.part_tick), _bits(target.seconds)
        if target_local is None or target_seconds is None or target_local == move.before.local_bits:
            raise BridgeError(f"Cubase could not map the move of {move.id} to a different exact local tick. "
                              "Nothing was written.")
        rows.append((move, target_local, target_seconds))
        wire_rows.append(f"{move.id},2,{move.before.local_bits},{_POINT_LENGTH},{target.seconds:.17g},0,"
                         f"{move.before_bits},{move.target_bits}")
    command = (f"edit_linked_midi_event_times:{part.project.wire}:backing={backing}:policy={_POLICY}:"
               f"members={part.path},{part.ref}:{part.selector()}:times={';'.join(wire_rows)}")
    try:
        reply = checked(session, command, writes=True, checkpoint=checkpoint)
    except OSError as error:
        raise BridgeError("Cubase could not confirm this move request.", outcome="unknown") from error
    request_id = reply["id"]
    if reply.get("submitted") is False and reply.get("no_op") is True and reply.get("submit_count") == 0:
        raise BridgeError("Cubase did not submit the requested moves. Read the points again.", request_id=request_id)
    from . import transaction as _txn
    take = _txn.take_applied(reply)
    if not take and not _verified_echo_rows(reply, part, backing, rows):
        raise BridgeError("Cubase did not verify the expected CC moves. Inspect the part before continuing.",
                          outcome="unknown", request_id=request_id)
    try:
        frame = read_event_payload(session, part)
    except (BridgeError, OSError) as error:
        raise BridgeError("Cubase reported the moves, but their independent readback is unconfirmed.",
                          outcome="unknown", request_id=request_id) from error
    index = _event_index(frame["payload"]["events"])
    for move, target_local, target_seconds in rows:
        after = _control(index.get(move.id, {}), move.id) if index is not None else None
        if after != _ControlPoint(move.before.data, target_local, target_seconds):
            if take:
                raise BridgeError("Cubase reported the moves during the take, but the read-back differs; they cannot be "
                                  "undone by the bridge while recording. Read the part after the take.",
                                  outcome="unknown", request_id=request_id)
            restore_value_batch(session, request_id, "controller point readback")
    points: list[MovedControl] = []
    for move, _, _ in rows:
        data = move.before.data
        point: MovedControl = {"id": move.id, "controller": data.controller, "channel": data.channel + 1,
                               "value": data.value, "shape": data.shape, "before_project_tick": move.before_tick,
                               "project_tick": move.target_tick, "start_tick": mapped[move.target_tick].part_tick}
        if take:
            point["recording_note"] = _txn.TAKE_NOTE  # type: ignore[typeddict-unknown-key]
        points.append(point)
    if not take:
        retain_midi_batch(session, request_id, points, "controls")
    return points

