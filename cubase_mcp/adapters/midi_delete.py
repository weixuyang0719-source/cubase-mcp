"""Delete existing MIDI events (notes, CC, pitch bend, pressure, program, SysEx) by exact ID."""

from __future__ import annotations

from collections.abc import Callable
from itertools import batched
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession
from ..core.midi_caps import batch_cap

if TYPE_CHECKING:
    from ..core.host import Part

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_BATCH_CAP = 128


class DeleteEventsResult(TypedDict):
    part_id: str
    deleted_ids: list[str]
    operation_count: int
    status: Literal["applied", "incomplete"]
    failed_batch_outcome: NotRequired[str]
    request_id: NotRequired[str | None]
    error: NotRequired[str]


def delete_part_events(
    session: MailboxSession,
    part: Part,
    event_ids: list[str],
    checkpoint: Callable[[], None] | None = None,
) -> DeleteEventsResult:
    """Delete explicit MIDI event IDs in chunks of up to 128 and retain each native receipt."""
    if not event_ids:
        raise ValueError("Provide at least one MIDI event ID to delete.")
    cleaned: list[str] = []
    seen: set[str] = set()
    for raw in event_ids:
        if not isinstance(raw, str) or not _HANDLE.fullmatch(raw):
            raise ValueError(f"Invalid MIDI event ID: {raw!r}. Use IDs from midi_read_notes/controls/lanes.")
        if raw in seen:
            raise ValueError(f"Duplicate MIDI event ID in delete request: {raw}.")
        seen.add(raw)
        cleaned.append(raw)

    from ..core import midi_fast  # build 51: all deletes in one edit_midi_part_events request
    if (fast := midi_fast.delete(session, part, cleaned, checkpoint)) is not None:
        return fast  # type: ignore[return-value]
    result: DeleteEventsResult = {
        "part_id": part.id,
        "deleted_ids": [],
        "operation_count": 0,
        "status": "applied",
    }
    for group in batched(cleaned, batch_cap(part.project, _BATCH_CAP)):
        if checkpoint is not None:
            checkpoint()
        ids_wire = ",".join(group)
        command = f"delete_existing_part_events:{part.selector()}:event_ids={ids_wire}"
        try:
            reply = session.call(command, writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                failed_batch_outcome=exc.outcome,
                request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=str(exc),
            )
            return result
        request_id = str(reply["id"])
        if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
            outcome = "not_submitted" if reply.get("submitted") is False else "unknown"
            # If the bridge owns a recovery receipt after a failed effect, attempt owned undo once.
            if reply.get("submitted") is True and reply.get("undo_available") is True:
                outcome = _attempt_owned_undo(session)
            result.update(
                status="incomplete",
                failed_batch_outcome=outcome,
                request_id=request_id,
                error=reply.get("error") or "Cubase did not verify deletion of the requested MIDI events.",
            )
            return result

        # Always retain the verified delete receipt immediately so subsequent edits are unblocked.
        try:
            kept = session.call("retain_existing_part_event_delete", writes=True)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                failed_batch_outcome="applied_pending",
                request_id=str(exc.request_id or request_id),
                error=f"Events deleted (request {request_id}), but receipt finalization failed: {exc}",
            )
            return result
        if kept.get("ok") is not True or kept.get("result_retained") is not True:
            result.update(
                status="incomplete",
                failed_batch_outcome="applied_pending",
                request_id=str(kept.get("id") or request_id),
                error=kept.get("error") or "Events deleted, but Cubase did not release the delete receipt.",
            )
            return result

        result["deleted_ids"].extend(group)
        result["operation_count"] += 1
    return result


def _attempt_owned_undo(session: MailboxSession) -> str:
    try:
        undone = session.call("undo_existing_part_event_delete", writes=True)
    except BridgeError:
        return "unknown"
    if undone.get("ok") is True and undone.get("full_before_restored") is True:
        return "restored"
    if undone.get("receipt_state") == "UndonePartial" and undone.get("payload_by_identity_exact") is True:
        # Release equal-onset permutation partial receipt so the bridge is not wedged.
        try:
            rel = session.call("release_existing_part_delete_partial:ack_equal_time_order_change=1", writes=True)
            if rel.get("ok") is True and rel.get("receipt_released") is True:
                return "restored"
        except BridgeError:
            pass
    return "unknown"
