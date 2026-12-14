"""Edit the stored MIDI channel of existing Note and CC events."""

from __future__ import annotations

from collections.abc import Callable
from itertools import batched
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from pydantic import BaseModel, ConfigDict, Field

from ..core.control_move import _event_index, _observe_cohort
from ..core.mailbox import BridgeError, MailboxSession, RecordedWrite
from ..core.midi_values import read_event_payload, restore_value_batch, retain_midi_batch
from ..core.recovery import EDIT_CHANNELS, RETAIN_CHANNELS, UNDO_CHANNELS, verified_channel_edit
from ..core.midi_caps import batch_cap

if TYPE_CHECKING:
    from ..core.host import Part


_BATCH_CAP = 64
_FAMILIES: dict[int, Literal["note", "cc"]] = {1: "note", 2: "cc"}
_CHANNEL_FIELD = 4


class MidiEventChannelEdit(BaseModel):
    model_config = ConfigDict(strict=True, extra="forbid", frozen=True)

    id: str = Field(pattern=r"^[1-9a-f][0-9a-f]{0,15}$", description="Existing Note or CC event ID from a MIDI read.")
    expected_channel: int = Field(ge=1, le=16, description="Current event channel from the MIDI read, from 1 to 16.")
    channel: int = Field(ge=1, le=16, description="New event channel, from 1 to 16.")


class ChangedMidiEventChannel(TypedDict):
    id: str
    kind: Literal["note", "cc"]
    before_channel: int
    channel: int


class EditMidiEventChannelsResult(TypedDict):
    part_id: str
    changed: list[ChangedMidiEventChannel]
    unchanged_ids: list[str]
    operation_count: int
    batches: list[dict[str, str]]
    status: Literal["applied", "no_change", "incomplete"]
    failed_batch_outcome: NotRequired[str]
    request_id: NotRequired[str | None]
    error: NotRequired[str]
    pending_batch: NotRequired[dict]


class _ChannelChange(TypedDict):
    id: str
    kind: int
    before: int
    after: int


def _channels_engine52(session: MailboxSession, part: Part, edits: list[MidiEventChannelEdit],
                       checkpoint: Callable[[], None] | None) -> EditMidiEventChannelsResult | None:
    """Build 52: ONE read_midi_parts (Note/CC rows + shared_copy) and ONE edit_midi_part_events request of `ch` rows."""
    from ..core import midi_caps, midi_fast
    from ..core.midi_read_fast import unshared_rows
    if not midi_caps.engine52(part.project):
        return None
    read = unshared_rows(session, part, ["note", "cc"])
    result: EditMidiEventChannelsResult = {"part_id": part.id, "changed": [], "unchanged_ids": [], "operation_count": 0,
                                           "batches": [], "status": "no_change"}
    changes = []
    for edit in edits:
        row = read["by_id"].get(edit.id)
        if row is None or row["kind"] not in ("note", "cc") or not 0 <= row["channel"] <= 15:
            raise BridgeError(f"Event {edit.id} needs a current Note or CC channel reading in this MIDI part.")
        if row["channel"] + 1 != edit.expected_channel:
            raise BridgeError(f"Event {edit.id} is on channel {row['channel'] + 1}. Read its latest channel before editing.")
        if edit.channel == edit.expected_channel:
            result["unchanged_ids"].append(edit.id)
        else:
            changes.append((edit.id, row["kind"], edit.expected_channel, edit.channel))
    if not changes:
        return result
    fast = midi_fast.event_fields(session, part, [(i, ch - 1, None, None) for i, _, _, ch in changes], checkpoint)
    if fast is None:
        return None
    result["operation_count"] = fast["operation_count"]
    result["batches"] = fast["batches"]
    if fast["status"] != "applied":
        result.update(status="incomplete", error=fast.get("error") or "Cubase did not verify the channel edit.")
        if "failed_batch_outcome" in fast:
            result["failed_batch_outcome"] = fast["failed_batch_outcome"]
        return result
    result["status"] = "applied"
    result["changed"] = [{"id": i, "kind": k, "before_channel": b, "channel": c} for i, k, b, c in changes]
    return result


def edit_midi_event_channels(
    session: MailboxSession, part: Part, edits: list[MidiEventChannelEdit],
    checkpoint: Callable[[], None] | None = None,
) -> EditMidiEventChannelsResult:
    """Verify the target Part and source channels, then settle each owned batch."""
    if not edits or len({edit.id for edit in edits}) != len(edits):
        raise ValueError("Provide at least one event and use each event ID once.")

    if (fast := _channels_engine52(session, part, edits, checkpoint)) is not None:
        return fast
    backing, events, _ = _observe_cohort(session, part)
    changes: list[_ChannelChange] = []
    result: EditMidiEventChannelsResult = {
        "part_id": part.id, "changed": [], "unchanged_ids": [], "operation_count": 0,
        "batches": [], "status": "no_change",
    }
    for edit in edits:
        event = events.get(edit.id, {})
        kind, before = event.get("kind"), event.get("channel_zero_based")
        if type(kind) is not int or kind not in _FAMILIES or type(before) is not int or not 0 <= before <= 15:
            raise BridgeError(f"Event {edit.id} needs a current Note or CC channel reading in this MIDI part.")
        if before + 1 != edit.expected_channel:
            raise BridgeError(f"Event {edit.id} is on channel {before + 1}. Read its latest channel before editing.")
        after = edit.channel - 1
        if before == after:
            result["unchanged_ids"].append(edit.id)
        else:
            changes.append({"id": edit.id, "kind": kind, "before": before, "after": after})

    for group in batched(changes, batch_cap(part.project, _BATCH_CAP)):
        if checkpoint is not None:
            checkpoint()
        try:
            applied, batch = _apply_batch(session, part, backing, events, group, checkpoint)
        except BridgeError as exc:
            result.update(status="incomplete", failed_batch_outcome=exc.outcome, error=str(exc),
                          request_id=str(exc.request_id) if exc.request_id is not None else None)
            if exc.pending_batch is not None:
                result["pending_batch"] = exc.pending_batch
            break
        result["status"] = "applied"
        result["changed"].extend(applied)
        result["batches"].append(batch)
        result["operation_count"] += 1
    return result


def _apply_batch(
    session: MailboxSession, part: Part, backing: str, source: dict[str, dict],
    changes: tuple[_ChannelChange, ...], checkpoint: Callable[[], None] | None,
) -> tuple[list[ChangedMidiEventChannel], dict[str, str]]:
    rows = ";".join(f"{row['id']},{row['kind']},{_CHANNEL_FIELD},{row['before']},{row['after']}" for row in changes)
    command = (f"{EDIT_CHANNELS}:{part.project.wire}:backing={backing}:policy=exclusive_part:"
               f"members={part.path},{part.ref}:{part.selector()}:fields={rows}")
    plan = {"kind": "midi_event_channels", "part_path": part.node["event_path"],
            "backing_token": backing, "changes": list(changes)}
    reply = session.call(command, writes=True, checkpoint=checkpoint,
                         record=RecordedWrite(part.project.root, part.ref, plan))
    request_id = reply["id"]
    undo_wire = f"{UNDO_CHANNELS}:{part.project.wire}:mutation_request_id={request_id}"
    if not verified_channel_edit(reply, part.project.root, part.ref, plan):
        if (reply.get("submitted") is True and reply.get("history_ownership") is True
                and reply.get("undo_available") is True and reply.get("recovery_only_receipt") is True
                and reply.get("scope_project_root") == part.project.root and reply.get("scope_part_id") == part.ref):
            restore_value_batch(session, request_id, "MIDI event channels", undo_wire=undo_wire)
        outcome = "not_submitted" if reply.get("submitted") is False else "unknown"
        error = reply.get("error") or "Cubase could not verify the requested MIDI channel changes."
        raise BridgeError(error, outcome=outcome, request_id=request_id)

    try:
        observed = _event_index(read_event_payload(session, part)["payload"]["events"])
    except BridgeError as exc:
        raise BridgeError("Cubase reported the edit, but the independent MIDI channel readback is unconfirmed.",
                          outcome="unknown", request_id=request_id) from exc
    if observed is None or any(
        row["id"] not in observed or type(observed[row["id"]].get("channel_zero_based")) is not int
        or type(observed[row["id"]].get("kind")) is not int
        for row in changes
    ):
        raise BridgeError("Cubase returned incomplete event identities or channels after the edit.",
                          outcome="unknown", request_id=request_id)
    if any(observed[row["id"]] != dict(source[row["id"]], channel_zero_based=row["after"]) for row in changes):
        restore_value_batch(session, request_id, "MIDI event channel readback", undo_wire=undo_wire)

    applied: list[ChangedMidiEventChannel] = [
        {"id": row["id"], "kind": _FAMILIES[row["kind"]], "before_channel": row["before"] + 1,
         "channel": row["after"] + 1} for row in changes
    ]
    retained = retain_midi_batch(session, request_id, applied, "changed", part=part, edit_operation=RETAIN_CHANNELS)
    return applied, {"edit_request_id": str(request_id), "retain_request_id": retained}
