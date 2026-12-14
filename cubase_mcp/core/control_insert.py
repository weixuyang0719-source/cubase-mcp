"""Insert MIDI controller points into one unshared Part through an owned native edit."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from itertools import batched
import os
import re
from typing import TYPE_CHECKING, Literal, NoReturn, NotRequired, TypedDict, cast

from pydantic import BaseModel, ConfigDict, Field

from . import midi_caps
from .contracts import ExistingControl, NoteBatchRequests
from .mailbox import BridgeError, MailboxSession
from .midi_values import queue_midi_write, read_event_payload, retain_midi_batch, retained_in_transaction
from .music import MusicalPosition, ScoreGrid, Tick, resolve_tick
from .recovery import exact_tick

if TYPE_CHECKING:
    from .host import MappedTick, Part


_INSERT = "insert_midi_family_into_existing_part"
_NATIVE_BATCH_SIZE = 32
_OWNED = ("submitted", "precommit_unchanged", "history_ownership", "effect_verified",
          "independent_fresh_readback", "undo_available", "exclusive_part_verified")
_MAPPED = ("available", "called", "native_idempotent", "first_tempo_position_unchanged")


class ControlPoint(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)

    controller: int = Field(ge=0, le=127, description="MIDI Control Change number.")
    value: int = Field(ge=0, le=127, description="Raw 7-bit Control Change value.")
    channel: int = Field(ge=1, le=16, description="Stored MIDI channel, from 1 to 16.")
    position: MusicalPosition = Field(description="Project bar, beat and tick, or an absolute project tick.")


class PendingControlInsert(TypedDict):
    insert_request_id: str
    retain_request_id: str | None
    controls: list[ExistingControl]


class _FamilyInsertResult(TypedDict):
    part_id: str
    operation_count: int
    batches: list[NoteBatchRequests]
    status: Literal["applied", "incomplete"]
    error: NotRequired[str]
    failed_batch_outcome: NotRequired[str]
    request_id: NotRequired[str | None]


class AddControlsResult(_FamilyInsertResult):
    added: list[ExistingControl]
    pending_batch: NotRequired[PendingControlInsert]


@dataclass(frozen=True)
class _FamilyInsertPoint:
    position: MusicalPosition
    native_fields: tuple[str | int, ...]
    expected_fields: dict[str, int | float]
    result_fields: dict


def add_control_points(session: MailboxSession, part: Part, controls: list[ControlPoint],
                       grid: ScoreGrid | None = None,
                       checkpoint: Callable[[], None] | None = None) -> AddControlsResult:
    points = [
        _FamilyInsertPoint(point.position, ("c", point.channel - 1, point.controller, point.value),
                           {"kind": 2, "channel_zero_based": point.channel - 1,
                            "CC_number": point.controller, "CC_value_integer_projection": point.value},
                           {"controller": point.controller, "value": point.value, "channel": point.channel})
        for point in controls
    ]
    return cast(AddControlsResult, _add_family_points(session, part, points, grid, checkpoint,
                                                       result_key="controls", subject="CC"))


def _add_family_points(session: MailboxSession, part: Part, input_points: list[_FamilyInsertPoint],
                       grid: ScoreGrid | None, checkpoint: Callable[[], None] | None,
                       *, result_key: str, subject: str) -> dict:
    from .host import map_ticks

    if not input_points:
        raise ValueError("Provide at least one MIDI control point.")
    points = [(point, resolve_tick(point.position, grid)) for point in input_points]
    if result_key == "controls":  # build 51: CC inserts as one edit_midi_part_events request in ticks
        from . import midi_fast
        cc = [(p.result_fields["controller"], p.result_fields["value"], p.result_fields["channel"], tick) for p, tick in points]
        if (fast := midi_fast.add_controls(session, part, cc, checkpoint)) is not None:
            return fast
    elif result_key == "events":  # build 53 (A4): family inserts as one edit_midi_part_events request in ticks
        from . import midi_fast
        if (fast := midi_fast.add_family(session, part, [(p.result_fields, tick) for p, tick in points],
                                         checkpoint)) is not None:
            return fast
    mapped = map_ticks(session, part, {tick for _, tick in points})
    if any(abs(position.seconds) > 1_000_000 for position in mapped.values()):
        raise ValueError("A MIDI control point falls outside the native ±1,000,000 project-second range.")

    before_ids = set(_read_events(session, part))
    result = {"part_id": part.id, "added": [], "operation_count": 0, "batches": [], "status": "applied"}
    for batch in _insert_batches(part, points, mapped):
        if checkpoint is not None:
            checkpoint()
        try:
            added, requests, before_ids = _add_batch(session, part, batch, mapped, before_ids, checkpoint,
                                                     result_key=result_key, subject=subject)
        except BridgeError as exc:
            result.update(status="incomplete", error=str(exc), failed_batch_outcome=exc.outcome,
                          request_id=str(exc.request_id) if exc.request_id is not None else None)
            if exc.pending_batch is not None:
                result["pending_batch"] = exc.pending_batch
            return result
        result["added"].extend(added)
        result["batches"].append(requests)
        result["operation_count"] += 1
    return result


# d46: the native insert parsers refuse an argument longer than 7,000 bytes (insert_request_wire.hpp
# `missing_or_large_insert_wire`, midi-family-existing-insert.inc `bounded_family_insert_wire_required`); there is no
# item-count cap (kRequestItems = 2^20). Batches are bounded by the wire bytes instead of a fixed 32 points (600 CC:
# 19 requests -> 3). Build 47 lifts the byte limit: a bridge that advertises one of _LARGE_INSERT_CAPS gets
# _LARGE_INSERT_LIMIT. CUBASE_MCP_INSERT_WIRE_LIMIT overrides both (0 = the old fixed 32-point batches).
# Live d46: build 46 still verifies at most 32 inserted events (insert_delta_policy.hpp `count>32` ->
# insert_effect_failed_owned_undo_restored, first_mismatch_field snapshot_complete_or_request_count; the build-45 cap
# removal reached the parser only). So on build 46 a batch is at most 32 events AND within 7,000 bytes.
_INSERT_WIRE_LIMIT = 7000
_INSERT_ITEMS_BUILD46 = 32
_LARGE_INSERT_CAPS = ("insert_into_existing_midi_part_large_wire",)  # name to be confirmed by native-47
_LARGE_INSERT_LIMIT = 1 << 19


def _large_insert(project: object) -> bool:
    supports = getattr(project, "supports", None)
    return callable(supports) and any(supports(cap) for cap in _LARGE_INSERT_CAPS)


def _insert_wire_limit(project: object) -> int:
    override = os.environ.get("CUBASE_MCP_INSERT_WIRE_LIMIT")
    if override is not None and override.strip().isdigit():
        return int(override)
    if midi_caps.unbounded(project):  # build 50: dynamic wire, no item cap -> one request per insert
        return midi_caps.UNBOUNDED_WIRE_BYTES
    return _LARGE_INSERT_LIMIT if _large_insert(project) else _INSERT_WIRE_LIMIT


def _insert_item_limit(project: object) -> int:
    """Events per insert request: 32 until the bridge advertises unbounded MIDI requests (build 50; no cap then)."""
    if midi_caps.unbounded(project):  # live-proven size only (d50: 2,000 per request)
        return midi_caps.batch_cap(project, _INSERT_ITEMS_BUILD46, "insert_into_existing_midi_part")
    if _large_insert(project):
        return midi_caps.UNBOUNDED_ITEMS
    return _INSERT_ITEMS_BUILD46


def _joining_row(point: _FamilyInsertPoint, tick: Tick, mapped: dict[Tick, MappedTick]) -> str:
    return f"cc,{point.native_fields[2]},{point.native_fields[3]},{mapped[tick].seconds:.17g}"


def _family_row(point: _FamilyInsertPoint, tick: Tick, mapped: dict[Tick, MappedTick]) -> str:
    return ",".join((*map(str, point.native_fields), f"{mapped[tick].seconds:.17g}"))


def _insert_batches(part: Part, points: list[tuple[_FamilyInsertPoint, Tick]],
                    mapped: dict[Tick, MappedTick]) -> list[tuple[tuple[_FamilyInsertPoint, Tick], ...]]:
    """Largest batches whose wire argument (everything after `op:`) stays within the bridge's byte limit."""
    limit = _insert_wire_limit(part.project)
    if limit <= 0:
        return list(batched(points, _NATIVE_BATCH_SIZE))
    joining = _joining_cc(part, tuple(points))
    if joining:
        head, row = len(f"{part.selector()}:events="), _joining_row
    else:
        head = len(f"{part.project.wire}:{part.selector()}:expected_observation_sha256={'0' * 64}:"
                   "shared_content_policy=exclusive_part:time_policy=native_projected_exact:events=")
        row = _family_row
    items = _insert_item_limit(part.project)
    out: list[tuple[tuple[_FamilyInsertPoint, Tick], ...]] = []
    current: list[tuple[_FamilyInsertPoint, Tick]] = []
    size = head
    for point, tick in points:
        width = len(row(point, tick, mapped)) + (1 if current else 0)
        if current and (size + width > limit or len(current) >= items):
            out.append(tuple(current))
            current, size, width = [], head, width - 1
        current.append((point, tick))
        size += width
    if current:
        out.append(tuple(current))
    return out


def _read_events(session: MailboxSession, part: Part) -> dict[str, dict]:
    from .host import HEX_HANDLE

    state = read_event_payload(session, part)
    events = {}
    for event in state["payload"]["events"]:
        event_id = event.get("event_id")
        if not isinstance(event_id, str) or not HEX_HANDLE.fullmatch(event_id) or event_id in events:
            raise BridgeError("Cubase did not verify unique MIDI event IDs. Read the MIDI part again.",
                              request_id=state.get("id"))
        events[event_id] = event
    return events


def _observation_digest(session: MailboxSession, part: Part, event_count: int) -> str:
    from .host import checked

    state = checked(session, f"inspect_musical_insert_target:{part.project.wire}:{part.selector()}")
    observed = state.get("observation")
    if (not isinstance(observed, dict) or observed.get("expected_pid") != part.project.pid
            or observed.get("expected_root") != part.project.root or observed.get("part_id") != part.ref
            or observed.get("part_path") != part.node["event_path"]
            or type(observed.get("shared_alias_count")) is not int or observed["shared_alias_count"] != 1):
        raise BridgeError("Choose an unshared MIDI part with a verified project identity.", request_id=state["id"])
    digest = observed.get("observation_sha256")
    if (not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest)
            or type(observed.get("event_count")) is not int or observed["event_count"] != event_count):
        raise BridgeError("The MIDI part changed or its insertion target could not be verified. Read it again.",
                          request_id=state["id"])
    return digest


def _add_batch(session: MailboxSession, part: Part, batch: tuple[tuple[_FamilyInsertPoint, Tick], ...],
               mapped: dict[Tick, MappedTick], before_ids: set[str],
               checkpoint: Callable[[], None] | None, *, result_key: str,
               subject: str) -> tuple[list[dict], NoteBatchRequests, set[str]]:
    from .host import require_ok

    if _joining_cc(part, batch):
        return _add_cc_batch_joining(session, part, batch, mapped, before_ids, checkpoint, result_key=result_key,
                                     subject=subject)
    digest = _observation_digest(session, part, len(before_ids))
    payload = ";".join(_family_row(point, tick, mapped) for point, tick in batch)
    wire = (f"{_INSERT}:{part.project.wire}:{part.selector()}:expected_observation_sha256={digest}:"
            f"shared_content_policy=exclusive_part:time_policy=native_projected_exact:events={payload}")
    # Pass 4: insert + its retain in one transaction when the bridge has transactions.
    reply = require_ok(queue_midi_write(session, wire, lambda f: (
        f"retain_existing_midi_part_insert:receipt_id={f('receipt_id')}:expected_pid={part.project.pid}"), checkpoint), wire)
    request_id, receipt, queued = reply["id"], reply.get("receipt_id"), reply.get("queued_commands")
    if (any(reply.get(flag) is not True for flag in _OWNED)
            or type(reply.get("submit_count")) is not int or reply["submit_count"] != 1
            or type(queued) is not int or queued != len(batch) or type(receipt) is not int or receipt <= 0
            or reply.get("receipt_process_id") != part.project.pid or reply.get("project_root_token") != part.project.root
            or reply.get("part_id") != part.ref or reply.get("expected_observation_sha256") != digest
            or reply.get("shared_content_policy") != "exclusive_part"):
        raise BridgeError(f"Cubase did not verify ownership of {subject} insertion request {request_id}. Inspect the part.",
                          outcome="unknown", request_id=request_id)

    accepted = reply.get("accepted_positions")
    if (not isinstance(accepted, list) or len(accepted) != len(batch)
            or any(not _position_matches(position, tick, mapped[tick]) for position, (_, tick) in zip(accepted, batch))):
        _restore_batch(session, part, receipt, request_id, subject)
    try:
        after = _read_events(session, part)
    except BridgeError as exc:
        raise BridgeError(
            f"Cubase could not independently verify {subject} insertion request {request_id}. Inspect the part.",
            outcome="unknown", request_id=request_id,
        ) from exc
    added = _confirmed_points(reply.get("new_event_ids"), accepted, batch, before_ids, after)
    if added is None:
        _restore_batch(session, part, receipt, request_id, subject)
    retain_request = retain_midi_batch(session, request_id, added, result_key, part=part, insert_receipt=receipt)
    return added, {"insert_request_id": str(request_id), "retain_request_id": retain_request}, set(after)


_JOINING_INSERT = "insert_into_existing_midi_part"
CC_JOINING = os.environ.get("CUBASE_MCP_CC_JOINING", "1") != "0"


def _joining_cc(part: Part, batch: tuple[tuple[_FamilyInsertPoint, Tick], ...]) -> bool:
    """Build 40: plain CC points on channel 1 use the joining insert (one History entry inside a shared transaction).
    Its `cc,number,value,start` wire has no channel field, so other channels keep the family insert."""
    supports = getattr(part.project, "supports", None)
    return (CC_JOINING and callable(supports) and supports(_JOINING_INSERT)
            and all(len(p.native_fields) == 4 and p.native_fields[0] == "c" and p.native_fields[1] == 0 for p, _ in batch))


def _add_cc_batch_joining(session: MailboxSession, part: Part, batch: tuple[tuple[_FamilyInsertPoint, Tick], ...],
                          mapped: dict[Tick, MappedTick], before_ids: set[str],
                          checkpoint: Callable[[], None] | None, *, result_key: str,
                          subject: str) -> tuple[list[dict], NoteBatchRequests, set[str]]:
    from .host import require_ok

    project = part.project
    payload = ";".join(_joining_row(point, tick, mapped) for point, tick in batch)
    wire = f"{_JOINING_INSERT}:{part.selector()}:events={payload}"
    reply = require_ok(queue_midi_write(session, wire, lambda f: (
        f"retain_existing_midi_part_insert:receipt_id={f('receipt_id')}:expected_pid={project.pid}"), checkpoint), wire)
    request_id, receipt = reply["id"], reply.get("receipt_id")
    flags = ("submitted", "history_ownership", "effect_verified", "independent_fresh_readback", "undo_available")
    if (any(reply.get(flag) is not True for flag in flags) or reply.get("submit_count") != 1
            or type(receipt) is not int or receipt <= 0 or reply.get("receipt_process_id") != project.pid
            or reply.get("project_root_token") != project.root or reply.get("part_id") != part.ref):
        raise BridgeError(f"Cubase did not verify ownership of {subject} insertion request {request_id}. Inspect the part.",
                          outcome="unknown", request_id=request_id)
    events = reply.get("events")
    ids = [e.get("fresh_event_id") for e in events] if isinstance(events, list) else None
    try:
        after = _read_events(session, part)
    except BridgeError as exc:
        raise BridgeError(
            f"Cubase could not independently verify {subject} insertion request {request_id}. Inspect the part.",
            outcome="unknown", request_id=request_id,
        ) from exc
    added = _confirmed_joining(ids, batch, mapped, before_ids, after)
    if added is None:
        _restore_batch(session, part, receipt, request_id, subject)
    retain_request = retain_midi_batch(session, request_id, added, result_key, part=part, insert_receipt=receipt)
    return added, {"insert_request_id": str(request_id), "retain_request_id": retain_request}, set(after)


def _confirmed_joining(ids: object, batch: tuple[tuple[_FamilyInsertPoint, Tick], ...],
                       mapped: dict[Tick, MappedTick], before_ids: set[str], after: dict[str, dict]) -> list[dict] | None:
    """Every requested point is a new event on the independent read with the requested kind/channel/number/value at
    the mapped part-local tick (the joining reply has no per-point coordinate proof for CC)."""
    if (not isinstance(ids, list) or len(ids) != len(batch) or any(not isinstance(i, str) for i in ids)
            or len(set(ids)) != len(ids) or set(ids) != after.keys() - before_ids or not before_ids <= after.keys()):
        return None
    added = []
    for event_id, (point, tick) in zip(ids, batch):
        row = after[event_id]
        stored = row.get("stored_start_native")
        if (any(not _native_number_matches(row.get(field), expected) for field, expected in point.expected_fields.items())
                or not exact_tick(stored, mapped[tick].part_tick)):
            return None
        added.append(dict(point.result_fields, id=event_id, start_tick=stored,
                          project_tick=tick + (stored - mapped[tick].part_tick)))
    return added


def _position_matches(position: object, tick: Tick, mapped: MappedTick) -> bool:
    return (isinstance(position, dict) and all(position.get(flag) is True for flag in _MAPPED)
            and type(position.get("requested_seconds")) in (int, float)
            and position.get("requested_seconds") == mapped.seconds
            and exact_tick(position.get("native_absolute_coordinate"), tick)
            and exact_tick(position.get("native_context_local_coordinate"), mapped.part_tick)
            and exact_tick(position.get("second_roundtrip_native"), position["native_absolute_coordinate"]))


def _confirmed_points(ids: object, accepted: list[dict], batch: tuple[tuple[_FamilyInsertPoint, Tick], ...],
                      before_ids: set[str], after: dict[str, dict]) -> list[dict] | None:
    if (not isinstance(ids, list) or len(ids) != len(batch) or any(not isinstance(event_id, str) for event_id in ids)
            or len(set(ids)) != len(ids) or set(ids) != after.keys() - before_ids or not before_ids <= after.keys()):
        return None
    added = []
    for event_id, position, (point, _) in zip(ids, accepted, batch):
        row = after[event_id]
        stored = row.get("stored_start_native")
        if (any(not _native_number_matches(row.get(field), expected) for field, expected in point.expected_fields.items())
                or not exact_tick(stored, position["native_context_local_coordinate"])):
            return None
        added.append(dict(point.result_fields, id=event_id, start_tick=stored,
                          project_tick=position["native_absolute_coordinate"] +
                          (stored - position["native_context_local_coordinate"])))
    return added


def _native_number_matches(actual: object, expected: int | float) -> bool:
    # Cubase's JSON prints some normalized doubles as integer literals.
    return actual == expected and (type(actual) is int or (type(expected) is float and type(actual) is float))


def _restore_batch(session: MailboxSession, part: Part, receipt: int, request_id: int, subject: str) -> NoReturn:
    from .host import checked

    message = f"{subject} insertion request {request_id} did not match the requested points."
    if retained_in_transaction(request_id):
        raise BridgeError(f"{message} It was finalized in the same transaction, so it was not undone here. Use Edit > "
                          "Undo or read the part.", outcome="unknown", request_id=request_id)
    try:
        restored = checked(session, f"undo_existing_midi_part_insert:receipt_id={receipt}:"
                           f"expected_pid={part.project.pid}", writes=True)
    except BridgeError as exc:
        raise BridgeError(f"{message} The exact edit could not be restored. Inspect the part.",
                          outcome="unknown", request_id=request_id) from exc
    if all(restored.get(flag) is True for flag in ("undo_called", "restored_before_snapshot", "native_undo_verified")):
        raise BridgeError(f"{message} Cubase restored the state before this batch.",
                          outcome="restored", request_id=request_id)
    raise BridgeError(f"{message} Restoration is unconfirmed. Inspect the part.",
                      outcome="unknown", request_id=request_id)


