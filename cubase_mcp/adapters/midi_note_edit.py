"""Edit existing MIDI notes (pitch, velocity, start time, duration, and mute state)."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from itertools import batched
import math
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession
from ..core.midi_values import read_event_payload, restore_value_batch, retain_midi_batch
from ..core.music import Tick
from ..core.midi_caps import ENGINE_ROWS, batch_cap, engine52

if TYPE_CHECKING:
    from ..core.host import Part

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_BATCH_CAP = 64


@dataclass(frozen=True)
class PlannedNoteChange:
    event_id: str
    pitch: int | None = None
    velocity: int | None = None
    start_seconds: float | None = None
    duration_seconds: float | None = None
    start_tick: Tick | None = None
    end_tick: Tick | None = None


class PlannedNoteResult(TypedDict):
    id: str
    pitch: int
    velocity: int
    start_seconds: float
    duration_seconds: float
    channel: int


class PlannedNotesEditResult(TypedDict):
    part_id: str
    changed: list[PlannedNoteResult]
    operation_count: int
    batches: list[dict[str, str]]
    status: Literal["applied", "no_change", "incomplete"]
    failed_batch_outcome: NotRequired[str]
    request_id: NotRequired[str | None]
    error: NotRequired[str]


class NoteMuteResult(TypedDict):
    part_id: str
    mode: Literal["mute", "unmute", "toggle"]
    changed_count: int
    states: list[dict]
    batches: list[dict[str, str]]
    status: Literal["applied", "no_change", "incomplete"]
    failed_batch_outcome: NotRequired[str]
    request_id: NotRequired[str | None]
    error: NotRequired[str]


def edit_notes_planned(
    session: MailboxSession,
    part: Part,
    changes: list[PlannedNoteChange],
    checkpoint: Callable[[], None] | None = None,
) -> PlannedNotesEditResult:
    """Apply arbitrary per-note pitch, velocity, start time, and/or duration edits via native-planned batch."""
    if not changes:
        return {"part_id": part.id, "changed": [], "operation_count": 0, "batches": [], "status": "no_change"}
    if len({c.event_id for c in changes}) != len(changes):
        raise ValueError("Each note ID may appear at most once per call.")
    for item in changes:
        if not _HANDLE.fullmatch(item.event_id):
            raise ValueError(f"Invalid note ID: {item.event_id!r}.")
        if item.pitch is None and item.velocity is None and item.start_seconds is None and item.duration_seconds is None:
            raise ValueError(f"Note {item.event_id} has no requested change.")
        if item.pitch is not None and not 0 <= item.pitch <= 127:
            raise ValueError("MIDI pitch must be 0..127.")
        if item.velocity is not None and not 1 <= item.velocity <= 127:
            raise ValueError("MIDI velocity must be 1..127.")
        if item.start_seconds is not None and (not math.isfinite(item.start_seconds) or not 0 <= item.start_seconds <= 1_000_000):
            raise ValueError("Start time must be in 0..1,000,000 seconds.")
        if item.duration_seconds is not None and (not math.isfinite(item.duration_seconds) or not 0 < item.duration_seconds <= 1_000_000):
            raise ValueError("Duration must be positive and at most 1,000,000 seconds.")

    from ..core import midi_fast  # build 51: pitch/velocity/move/length rows in one tick-domain request
    if (fast := midi_fast.note_changes(session, part, changes, checkpoint)) is not None:
        return fast  # type: ignore[return-value]
    result: PlannedNotesEditResult = {
        "part_id": part.id,
        "changed": [],
        "operation_count": 0,
        "batches": [],
        "status": "applied",
    }
    # build 52.1 routes a legacy batch with a move onto ONE edit_midi_part_events request (one History entry); its
    # parser grows (build 45) up to the wire ceiling, so the 64-note split would only make 31 entries out of 2,000 notes
    routed = engine52(part.project) and any(c.start_seconds is not None for c in changes)
    cap = ENGINE_ROWS if routed else batch_cap(part.project, _BATCH_CAP)
    for group in batched(changes, cap):
        if checkpoint is not None:
            checkpoint()
        encoded_items = []
        for item in group:
            fields = [item.event_id]
            if item.pitch is not None:
                fields.append(f"p{item.pitch}")
            if item.velocity is not None:
                fields.append(f"v{item.velocity}")
            if item.start_seconds is not None:
                fields.append(f"s{item.start_seconds:.17g}")
            if item.duration_seconds is not None:
                fields.append(f"d{item.duration_seconds:.17g}")
            encoded_items.append(",".join(fields))
        wire = f"edit_midi_notes_batch_native_planned:{part.selector()}:notes={';'.join(encoded_items)}"
        try:
            reply = session.call(wire, writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                failed_batch_outcome=exc.outcome,
                request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=str(exc),
            )
            return result
        request_id = reply["id"]
        if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
            if reply.get("submitted") is True and reply.get("undo_available") is True:
                try:
                    restore_value_batch(session, request_id, "note edit")
                except BridgeError as exc:
                    result.update(
                        status="incomplete",
                        failed_batch_outcome=exc.outcome,
                        request_id=str(exc.request_id or request_id),
                        error=str(exc),
                    )
                    return result
            result.update(
                status="incomplete",
                failed_batch_outcome="not_submitted" if reply.get("submitted") is False else "unknown",
                request_id=str(request_id),
                error=reply.get("error") or "Cubase did not verify the note batch edit.",
            )
            return result

        after_rows = reply.get("after") or []
        changed_batch: list[PlannedNoteResult] = []
        for row in after_rows:
            if isinstance(row, dict) and isinstance(row.get("event_id"), str):
                changed_batch.append(
                    PlannedNoteResult(
                        id=row["event_id"],
                        pitch=int(row["pitch"]),
                        velocity=int(row["velocity"]),
                        start_seconds=float(row["start"]),
                        duration_seconds=float(row["duration"]),
                        channel=int(row["ordinary_midi1_channel"]) + 1,
                    )
                )
        try:
            retain_id = retain_midi_batch(session, request_id, changed_batch, "notes")
        except BridgeError as exc:
            result.update(
                status="incomplete",
                failed_batch_outcome=exc.outcome,
                request_id=str(exc.request_id or request_id),
                error=str(exc),
            )
            return result
        result["changed"].extend(changed_batch)
        result["batches"].append({"edit_request_id": str(request_id), "retain_request_id": retain_id})
        result["operation_count"] += 1
    return result


def inspect_note_mutes(session: MailboxSession, part: Part, event_ids: list[str]) -> dict[str, bool]:
    """Read native mute state (True=muted, False=unmuted) for explicit note IDs."""
    if not event_ids:
        return {}
    states: dict[str, bool] = {}
    for group in batched(event_ids, batch_cap(part.project, _BATCH_CAP)):
        ids_wire = ",".join(group)
        wire = f"edit_midi_part_content:{part.project.wire}:action=inspect_note_mute:{part.selector()}:event_ids={ids_wire}"
        reply = session.call(wire)
        if reply.get("ok") is not True:
            raise BridgeError(
                reply.get("error") or "Cubase could not read note mute states.",
                request_id=reply.get("id"),
            )
        for row in reply.get("requested_note_mute_states") or []:
            if isinstance(row, dict) and isinstance(row.get("event_id"), str) and isinstance(row.get("before_muted"), bool):
                states[row["event_id"]] = row["before_muted"]
    return states


def set_note_mutes(
    session: MailboxSession,
    part: Part,
    event_ids: list[str],
    mode: Literal["mute", "unmute", "toggle"],
    checkpoint: Callable[[], None] | None = None,
) -> NoteMuteResult:
    """Mute, unmute, or toggle mute on explicit note IDs in an unshared MIDI part."""
    if mode not in ("mute", "unmute", "toggle"):
        raise ValueError("mute mode must be 'mute', 'unmute', or 'toggle'.")
    if not event_ids or len(set(event_ids)) != len(event_ids):
        raise ValueError("Provide unique note IDs to mute/unmute.")
    for eid in event_ids:
        if not _HANDLE.fullmatch(eid):
            raise ValueError(f"Invalid note ID: {eid!r}.")

    result: NoteMuteResult = {
        "part_id": part.id,
        "mode": mode,
        "changed_count": 0,
        "states": [],
        "batches": [],
        "status": "no_change",
    }
    for group in batched(event_ids, batch_cap(part.project, _BATCH_CAP)):
        if checkpoint is not None:
            checkpoint()
        ids_wire = ",".join(group)
        # Note: midi-note-mute-operation.inc requires `:mute_mode=<mode>:` to be terminated by `:`,
        # so `:event_ids=...` MUST come after `:mute_mode=...`.
        wire = (
            f"edit_midi_part_content:{part.project.wire}:action=mute_notes:{part.selector()}"
            f":mute_mode={mode}:event_ids={ids_wire}"
        )
        try:
            reply = session.call(wire, writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                failed_batch_outcome=exc.outcome,
                request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=str(exc),
            )
            return result
        request_id = reply["id"]
        if reply.get("ok") is True and reply.get("no_op") is True and reply.get("submitted") is False:
            for row in reply.get("requested_note_mute_states") or []:
                result["states"].append(row)
            continue
        if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
            if reply.get("submitted") is True and reply.get("undo_available") is True:
                try:
                    restore_value_batch(session, request_id, "note mute edit")
                except BridgeError as exc:
                    result.update(
                        status="incomplete",
                        failed_batch_outcome=exc.outcome,
                        request_id=str(exc.request_id or request_id),
                        error=str(exc),
                    )
                    return result
            result.update(
                status="incomplete",
                failed_batch_outcome="not_submitted" if reply.get("submitted") is False else "unknown",
                request_id=str(request_id),
                error=reply.get("error") or "Cubase did not verify the note mute edit.",
            )
            return result

        batch_states = list(reply.get("requested_note_mute_states") or [])
        try:
            retain_id = retain_midi_batch(session, request_id, batch_states, "notes")
        except BridgeError as exc:
            result.update(
                status="incomplete",
                failed_batch_outcome=exc.outcome,
                request_id=str(exc.request_id or request_id),
                error=str(exc),
            )
            return result
        result["states"].extend(batch_states)
        result["changed_count"] += int(reply.get("changed_target_count") or 0)
        result["batches"].append({"edit_request_id": str(request_id), "retain_request_id": retain_id})
        result["status"] = "applied"
    return result
