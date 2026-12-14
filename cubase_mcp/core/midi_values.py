"""Shared reads and owned transactions for scoped MIDI event values."""

from collections.abc import Callable
from typing import TYPE_CHECKING, NoReturn

from . import transaction as _txn
from .mailbox import BridgeError, MailboxSession, RecordedWrite
from .recovery import RETAIN_CHANNELS, RETAIN_EDIT, RETAIN_INSERT, retention_verified, value_edit_scope_matches, verify_value_edit

if TYPE_CHECKING:
    from .host import Part


_UNDO = "undo_midi_notes_batch_native_planned"
_SNAPSHOT_FLAGS = ("ok", "complete_known_family_context", "two_full_snapshots_stable",
                   "active_root_unchanged", "history_unchanged")


def read_event_payload(session: MailboxSession, part: "Part", view: str | None = None,
                       fast_kinds: tuple[str, ...] | None = None) -> dict:
    """The whole-Part family snapshot. Callers that only need Notes / CC pass `fast_kinds`: on a bridge with the
    build-51 tick read the same legacy shape comes from ONE read_midi_parts request (no family snapshot)."""
    if fast_kinds and view is None:
        from .midi_read_fast import snapshot
        if (fast := snapshot(session, part, fast_kinds)) is not None:
            return fast
    operation = f"inspect_midi_family_context_snapshot:{part.project.wire}:{part.selector()}"
    reply = session.call(f"{operation}:view={view}" if view else operation)
    payload = reply.get("payload")
    events = payload.get("events") if isinstance(payload, dict) else None
    if (any(reply.get(flag) is not True for flag in _SNAPSHOT_FLAGS)
            or not isinstance(events, list) or payload.get("complete") is not True
            or payload.get("event_count") != len(events)
            or any(not isinstance(row, dict) for row in events)):
        detail = reply.get("error") or "Incomplete MIDI event snapshot."
        raise BridgeError(f"Cubase could not verify the MIDI events for this part: {detail}",
                          request_id=reply.get("id"))
    return reply


# Pass 4: write request id -> the retain that ran in the same transaction (retain_midi_batch uses it).
_PRE_RETAINED: dict[str, dict] = {}


def queue_midi_write(session: MailboxSession, command: str, retain: Callable[[Callable[[str], str]], str],
                     checkpoint: Callable[[], None] | None = None, record: RecordedWrite | None = None) -> dict:
    """A MIDI write and its retain in ONE transaction when the bridge has transactions. A journaled write is then
    keyed by the transaction's request id (item index + retain item recorded with it). Fallback: the write alone."""
    reply = _txn.queued_write(session, command, checkpoint, record=record)
    pre = _txn.pre_retain(session, reply, retain)
    _txn.force(reply)
    if pre is not None and type(reply.get("id")) is int:
        _PRE_RETAINED[str(reply["id"])] = pre
    return reply


def retained_in_transaction(request_id: object) -> bool:
    return _txn.retained(_PRE_RETAINED.get(str(request_id)))


def apply_value_batch(session: MailboxSession, part: "Part", action: str, parameters: str,
                      plan: dict, checkpoint: Callable[[], None] | None = None) -> dict:
    changes = plan["changes"]
    ids = ",".join(row["id"] for row in changes)
    reply = queue_midi_write(
        session, f"edit_midi_part_content:{part.project.wire}:action={action}:{part.selector()}:"
        f"{parameters}:event_ids={ids}", lambda f: RETAIN_EDIT, checkpoint,
        record=RecordedWrite(part.project.root, part.ref, plan),
    )
    request_id = reply["id"]
    if _txn.settled_text(reply):
        raise BridgeError(f"{_txn.settled_text(reply)} Request {request_id}.",
                          outcome="unknown" if _txn.outcome_unknown(reply) else "not_submitted", request_id=request_id)
    if reply.get("ok") is not True or reply.get("submitted") is False:
        outcome = "not_submitted" if reply.get("submitted") is False or reply.get("executed") is False else "unknown"
        reason = reply.get("error") or "Cubase did not submit the requested value edit. Read its current values."
        raise BridgeError(f"{reason} Request {request_id}.", outcome=outcome, request_id=request_id)

    proof = verify_value_edit(plan, reply) if value_edit_scope_matches(
        reply, part.project.root, part.ref, action, len(changes), plan.get("part_path"),
    ) else "unverified"
    if proof == "mismatch":
        if retained_in_transaction(request_id):
            _PRE_RETAINED.pop(str(request_id), None)
            raise BridgeError("Cubase applied different values than requested; the edit was finalized in the same "
                              "transaction, so it was not undone here. Use Edit > Undo or read the part.",
                              outcome="unknown", request_id=request_id)
        restore_value_batch(session, request_id, "controller values" if action == "process_cc_values" else "note values")
    if proof != "matched":
        raise BridgeError("Cubase did not verify the complete owned value edit. Inspect the part before continuing.",
                          outcome="unknown", request_id=request_id)
    return reply


def restore_value_batch(session: MailboxSession, edit_request_id: int, subject: str, *, undo_wire: str = _UNDO) -> NoReturn:
    # The scoped writer established this receipt in the same owned mailbox session.
    message = f"The {subject} differed at edit time. Original request {edit_request_id}."
    try:
        reply = session.call(undo_wire, writes=True)
    except BridgeError as exc:
        raise BridgeError(f"{message} Restoration is unconfirmed.", outcome="unknown",
                          request_id=exc.request_id or edit_request_id) from exc
    if all(reply.get(flag) is True for flag in ("ok", "undo_called", "native_undo_verified", "restored_before_snapshot")):
        raise BridgeError(f"{message} Cubase restored the values from before this edit.",
                          outcome="restored", request_id=reply["id"])
    raise BridgeError(f"{message} Restoration is unconfirmed.", outcome="unknown", request_id=reply["id"])


def retain_midi_batch(session: MailboxSession, request_id: int, changes: list[dict], result_key: str, *,
                      part: "Part | None" = None, insert_receipt: int | None = None,
                      edit_operation: str = RETAIN_EDIT) -> str:
    message = "Cubase applied the MIDI edit. Finalizing this history entry is unconfirmed."
    if insert_receipt is not None:
        operation = RETAIN_INSERT
        wire = f"{operation}:receipt_id={insert_receipt}:expected_pid={part.project.pid}"
        request_key = "insert_request_id"
    else:
        operation = wire = edit_operation
        if operation == RETAIN_CHANNELS:
            if part is None:
                raise ValueError("Channel retention requires the original MIDI part.")
            wire = f"{operation}:{part.project.wire}:mutation_request_id={request_id}"
        request_key = "edit_request_id"
    pending = {request_key: str(request_id), "retain_request_id": None, result_key: changes}
    pre = _PRE_RETAINED.pop(str(request_id), None)
    if pre is not None and _txn.by_transaction(pre):
        return str(request_id)  # one receipt for the whole transaction, released with it
    if pre is not None and pre.get("retained_by_write") is True and _txn.retained(pre):
        # build 46: the write carried :retain=1 and the bridge retired its receipt (reply `retained`); a second
        # retain would find no receipt (live d46: verified_insert_receipt_required_for_retain)
        return str(request_id)
    if pre is not None and pre.get("deferred_not_run") is not True:
        # the retain ran in the write's transaction (journaled with it under the transaction's request id)
        if not retention_verified(operation, pre):
            pending["retain_request_id"] = str(pre.get("id"))
            raise BridgeError(message, outcome="applied_pending", request_id=pre.get("id") or request_id,
                              pending_batch=pending)
        return str(pre["id"])
    record = RecordedWrite(part.project.root, part.ref, {
        "kind": "retention", "mutation_request_id": str(request_id),
    }) if part is not None else None
    try:
        reply = session.call(wire, writes=True, record=record)
    except BridgeError as exc:
        pending["retain_request_id"] = str(exc.request_id) if exc.request_id is not None else None
        raise BridgeError(message, outcome="applied_pending", request_id=exc.request_id or request_id,
                          pending_batch=pending) from exc
    if not retention_verified(operation, reply):
        pending["retain_request_id"] = str(reply["id"])
        raise BridgeError(message, outcome="applied_pending", request_id=reply["id"], pending_batch=pending)
    return str(reply["id"])
