"""Exact value edits for existing ordinary MIDI CC points."""

from __future__ import annotations

from collections.abc import Callable, Iterator
from dataclasses import dataclass
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from pydantic import BaseModel, ConfigDict, Field

from .contracts import ValueBatchRequests
from .mailbox import BridgeError, MailboxSession
from .midi_values import apply_value_batch, read_event_payload, retain_midi_batch
from .recovery import supports_fixed_cc

if TYPE_CHECKING:
    from .host import Part


_EVENT_ID = r"[1-9a-f][0-9a-f]{0,15}"
_ACTION = "process_cc_values"


class ControlValueEdit(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)

    id: str = Field(pattern=f"^{_EVENT_ID}$", description="ID of an existing MIDI Control Change point.")
    expected_value: int = Field(ge=0, le=127, description="Current 7-bit value read from the point.")
    value: int = Field(ge=0, le=127, description="New 7-bit value to store for the point.")


class ChangedControl(TypedDict):
    id: str
    controller: int
    channel: int
    before_value: int
    value: int


class PendingControlEdit(TypedDict):
    edit_request_id: str
    retain_request_id: str | None
    controls: list[ChangedControl]


class EditControlsResult(TypedDict):
    part_id: str
    changed: list[ChangedControl]
    unchanged_ids: list[str]
    operation_count: int
    batches: list[ValueBatchRequests]
    status: Literal["applied", "no_change", "incomplete"]
    error: NotRequired[str]
    failed_batch_outcome: NotRequired[str]
    request_id: NotRequired[str | None]
    pending_batch: NotRequired[PendingControlEdit]


@dataclass(frozen=True)
class _Point:
    controller: int
    channel: int
    value: int


def _points(rows: object, controller: str, channel: str, value: str) -> dict[str, _Point] | None:
    if not isinstance(rows, list):
        return None
    result = {}
    for row in rows:
        if not isinstance(row, dict):
            return None
        event_id, number, raw_channel, raw_value = (row.get(k) for k in ("event_id", controller, channel, value))
        if (not isinstance(event_id, str) or not re.fullmatch(_EVENT_ID, event_id) or event_id in result
                or type(number) is not int or not 0 <= number <= 127
                or type(raw_channel) is not int or not 0 <= raw_channel <= 15
                or type(raw_value) is not int or not 0 <= raw_value <= 127):
            return None
        result[event_id] = _Point(number, raw_channel, raw_value)
    return result


def _read_points(session: MailboxSession, part: Part) -> dict[str, _Point]:
    frame = read_event_payload(session, part, fast_kinds=("cc",))
    controls = [row for row in frame["payload"]["events"] if row.get("kind") == 2]
    points = _points(controls, "CC_number", "channel_zero_based", "CC_value_integer_projection")
    if points is None or type(frame.get("cc_count")) is not int or frame["cc_count"] != len(points):
        raise BridgeError("Cubase returned incomplete MIDI control point IDs or values.", request_id=frame["id"])
    return points


def _batches(part: Part, parameters: str, group: list[str]) -> Iterator[list[str]]:
    # The dynamic writer can stage more than 64 points in one edit. Only the wire length limits this route.
    prefix = f"edit_midi_part_content:{part.project.wire}:action={_ACTION}:{part.selector()}:{parameters}:event_ids="
    capacity = 8191 - len(prefix)
    remaining = capacity
    batch = []
    for event_id in group:
        size = len(event_id) + (1 if batch else 0)
        if size > remaining:
            yield batch
            batch = []
            remaining = capacity
            size = len(event_id)
        batch.append(event_id)
        remaining -= size
    if batch:
        yield batch


def edit_control_values(session: MailboxSession, part: Part, edits: list[ControlValueEdit],
                        checkpoint: Callable[[], None] | None = None) -> EditControlsResult:
    if not edits or len({edit.id for edit in edits}) != len(edits):
        raise ValueError("Provide at least one edit and use each control point ID only once.")

    current = _read_points(session, part)
    groups: dict[int, list[str]] = {}
    unchanged = []
    for edit in edits:
        point = current.get(edit.id)
        if point is None or point.value != edit.expected_value:
            raise BridgeError(f"MIDI control point {edit.id} no longer matches its expected value. Read the part again.")
        if not supports_fixed_cc(point.controller):
            raise BridgeError(f"Controller {point.controller} is outside the supported numeric CC range.")
        if edit.value == point.value:
            unchanged.append(edit.id)
        else:
            groups.setdefault(edit.value, []).append(edit.id)

    from . import midi_fast  # build 51: every value row in one edit_midi_part_events request
    if groups and (fast := midi_fast.control_values(
            session, part, [(i, v) for v, ids in groups.items() for i in ids], checkpoint)) is not None:
        return {**fast, "unchanged_ids": unchanged}  # type: ignore[return-value]
    changed: dict[str, ChangedControl] = {}
    result: EditControlsResult = {
        "part_id": part.id, "changed": [], "unchanged_ids": unchanged, "operation_count": 0, "batches": [],
        "status": "applied" if groups else "no_change",
    }
    for value, ids in groups.items():
        parameters = f"cc_processing=raw7,fixed,{value}"
        for batch in _batches(part, parameters, ids):
            targets = [(event_id, current[event_id]) for event_id in batch]
            plan = {"kind": "control_values", "changes": [
                {"id": event_id, "controller": point.controller, "channel": point.channel,
                 "before": point.value, "after": value}
                for event_id, point in targets
            ]}
            try:
                reply = apply_value_batch(session, part, _ACTION, parameters, plan, checkpoint)
                controls = [ChangedControl(id=event_id, controller=point.controller, channel=point.channel + 1,
                                           before_value=point.value, value=value) for event_id, point in targets]
                retain_request = retain_midi_batch(session, reply["id"], controls, "controls", part=part)
            except BridgeError as exc:
                result.update(status="incomplete", error=str(exc), failed_batch_outcome=exc.outcome,
                              request_id=str(exc.request_id) if exc.request_id is not None else None)
                if exc.pending_batch is not None:
                    result["pending_batch"] = exc.pending_batch
                break
            changed.update((control["id"], control) for control in controls)
            result["batches"].append({"edit_request_id": str(reply["id"]), "retain_request_id": retain_request})
            result["operation_count"] += 1
        if result["status"] == "incomplete":
            break
    result["changed"] = [changed[edit.id] for edit in edits if edit.id in changed]
    return result
