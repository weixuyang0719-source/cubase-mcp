"""Read and edit audio events on the project timeline.

Supports both baseline 57f1 operations (geometry read/move/trim) and capability-gated
f9942696342500ec native operations (delete, gain/mute properties, linear fades, crossfade,
duplicate, and split) with exact state_token CAS and receipt settle.
"""

from __future__ import annotations

from collections.abc import Callable
import math
import time
from pathlib import PureWindowsPath
import re
import struct
from typing import TYPE_CHECKING, Any, Literal, NotRequired, TypedDict

from ..core.prewrite_refusals import PreWriteRefusal
from ..core.mailbox import BridgeError, MailboxSession
from ..core import transaction as txn

if TYPE_CHECKING:
    from ..core.host import Project

AudioEditAction = Literal["move", "trim_left", "trim_right"]
_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_TOKEN64 = re.compile(r"[0-9a-f]{64}")
_SCOPED_CONTEXT_INSPECT = "inspect_audio_event_context_comparison"
_SOURCE_FILES_INSPECT = "inspect_audio_event_source_files"

_DELETE_OPERATION = "delete_audio_events"
_DELETE_RETAIN = "retain_deleted_audio_events"
_DELETE_UNDO = "undo_deleted_audio_events"

_PROPS_INSPECT = "inspect_audio_event_properties"
_PROPS_EDIT = "edit_audio_event_properties"
_PROPS_RETAIN = "retain_audio_event_properties"
_PROPS_UNDO = "undo_audio_event_properties"

_FADES_INSPECT = "inspect_audio_event_fades"
_FADES_EDIT = "edit_audio_event_fades"
_FADES_RETAIN = "retain_audio_event_fades"
_FADES_UNDO = "undo_audio_event_fades"

_XFADE_CREATE = "create_crossfade"
_XFADE_RETAIN = "retain_crossfade"
_XFADE_UNDO = "undo_crossfade"

_DUP_CREATE = "duplicate_audio_event"
_DUP_RETAIN = "retain_duplicate_audio_event"
_DUP_UNDO = "undo_duplicate_audio_event"

_SPLIT_CREATE = "split_audio_event"
_SPLIT_RETAIN = "retain_split_audio_event"
_SPLIT_UNDO = "undo_split_audio_event"


class AudioEventDetail(TypedDict):
    id: str
    name: str | None
    project_start_seconds: float
    project_end_seconds: float
    duration_seconds: float
    source_sample_rate: float | int | None
    move_supported: bool
    trim_supported: bool
    source_files: list[str]
    state_token: NotRequired[str]
    read_scope: NotRequired[Literal["target_context_and_source_files"]]
    full_project_graph_verified: NotRequired[bool]
    properties: NotRequired[dict[str, Any] | None]
    fades: NotRequired[dict[str, Any] | None]


class AudioEventEditResult(TypedDict):
    event_id: str
    action: AudioEditAction
    requested_seconds: float
    accepted_seconds: float | None
    project_start_seconds: float | None
    project_end_seconds: float | None
    status: Literal["applied", "incomplete", "refused", "no_change"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]
    note: NotRequired[str]
    changed: NotRequired[bool]
    conflicting_event_ids: NotRequired[list[str]]
    user_message: NotRequired[str]


# Cubase keeps an integer stacking-order key on every Audio event (the bridge payload field
# `start_mode`, event+0x80; stock getter/setter are vtable slots 49/50). The track's event
# list orders events by start and breaks ties with that key, so when an inserted, moved or
# trimmed event lands on exactly the start of another event on the same track, Cubase gives
# it a fresh key. The native verifiers compare every payload field, so Duplicate/Split/Move
# report `incomplete` and Trim Left's undo cannot restore the old key (its receipt then stays
# pending). Refuse those edits before writing instead.
SAME_START_REFUSAL = "destination_start_matches_existing_event_start"
SAME_START_TOLERANCE_SECONDS = 1e-6


def same_start_events(
    rows: list[dict[str, Any]],
    event_path: list[int],
    start_seconds: float,
    exclude: tuple[str, ...] = (),
) -> list[str]:
    """Refs of Audio events in the same track container as `event_path` that start at `start_seconds`."""
    container = list(event_path[:-1])
    hits: list[str] = []
    for row in rows:
        if not isinstance(row, dict):
            continue
        ref, path, start = row.get("event_id"), row.get("event_path"), row.get("project_start_seconds")
        if (
            not isinstance(ref, str)
            or ref in exclude
            or not isinstance(path, list)
            or list(path[:-1]) != container
            or type(start) not in (int, float)
        ):
            continue
        if abs(float(start) - start_seconds) <= SAME_START_TOLERANCE_SECONDS:
            hits.append(ref)
    return hits


def same_start_message(action: str, start_seconds: float, conflicting_ids: list[str], *, attempted: bool = False) -> str:
    subject = {
        "duplicate": "The copy",
        "split": "The right-hand piece",
        "move": "The moved event",
        "trim_left": "The trimmed event",
    }.get(action, "The event")
    first = (
        "Cubase made the change, but it was undone again and verified: nothing was changed. "
        if attempted
        else "Refused before writing: nothing was changed. "
    )
    others = ", ".join(conflicting_ids) or "another event"
    return (
        f"{first}{subject} would start at exactly the same time ({start_seconds:.6f} s) as "
        f"{others} on the same track. Cubase then re-orders the stacked events internally, "
        "which this tool cannot verify or undo exactly, and on one audio track only the top one of two stacked "
        "events is heard. Use a different position (even one tick later), put the copy on another audio track, "
        "or move or delete the existing event first."
    )


def _same_start_refusal(
    base: dict[str, Any],
    project: Project,
    action: str,
    start_seconds: float,
    conflicting: list[str],
) -> dict[str, Any]:
    ids = [f"{project.id}.{ref}" for ref in conflicting]
    return {
        **base,
        "status": "refused",
        "error": SAME_START_REFUSAL,
        "changed": False,
        "conflicting_event_ids": ids,
        "user_message": same_start_message(action, start_seconds, ids),
    }


def overlapping_events(
    rows: list[dict[str, Any]],
    event_path: list[int],
    start_seconds: float,
    end_seconds: float | None,
    exclude: tuple[str, ...] = (),
) -> list[dict[str, Any]]:
    """Deploy 33: events on the same track that the edited range [start, end) overlaps (or starts with). Reported, never
    refused: overlapping/stacked events are a normal Cubase edit (only the top one plays where they overlap)."""
    container = list(event_path[:-1])
    hits: list[dict[str, Any]] = []
    for row in rows:
        if not isinstance(row, dict):
            continue
        ref, path = row.get("event_id"), row.get("event_path")
        start, end = row.get("project_start_seconds"), row.get("project_end_seconds")
        if (not isinstance(ref, str) or ref in exclude or not isinstance(path, list) or list(path[:-1]) != container
                or type(start) not in (int, float)):
            continue
        same = abs(float(start) - start_seconds) <= SAME_START_TOLERANCE_SECONDS
        crosses = (end_seconds is not None and type(end) in (int, float)
                   and float(start) < end_seconds - 1e-9 and start_seconds < float(end) - 1e-9)
        if same or crosses:
            hits.append({"event_ref": ref, "same_start": same, "project_start_seconds": float(start),
                         "project_end_seconds": float(end) if type(end) in (int, float) else None})
    return hits


def _overlap_note(project: Project, hits: list[dict[str, Any]], what: str) -> dict[str, Any]:
    ids = [f"{project.id}.{h['event_ref']}" for h in hits]
    stacked = [i for i, h in zip(ids, hits) if h["same_start"]]
    note = (f"{what} overlaps {', '.join(ids)} on the same track; where events overlap Cubase plays the top one"
            + (f" ({', '.join(stacked)} starts at the same time: the two are stacked)" if stacked else "") + ".")
    return {"overlaps": ids, "overlap_note": note}


def _event_wire(project: Project, event_path: list[int], event_ref: str) -> str:
    path_str = ".".join(map(str, event_path))
    return f"{project.wire}:event_path={path_str}:event_id={event_ref}"


def supports_audio_event_delete(project: Project) -> bool:
    return all(project.supports(op) for op in (_DELETE_OPERATION, _DELETE_RETAIN, _DELETE_UNDO))


def supports_audio_event_properties(project: Project) -> bool:
    return all(project.supports(op) for op in (_PROPS_INSPECT, _PROPS_EDIT, _PROPS_RETAIN, _PROPS_UNDO))


def supports_audio_event_fades(project: Project) -> bool:
    return all(project.supports(op) for op in (_FADES_INSPECT, _FADES_EDIT, _FADES_RETAIN, _FADES_UNDO))


def supports_audio_crossfade(project: Project) -> bool:
    return all(project.supports(op) for op in (_XFADE_CREATE, _XFADE_RETAIN, _XFADE_UNDO))


def supports_audio_event_duplicate(project: Project) -> bool:
    return all(project.supports(op) for op in (_DUP_CREATE, _DUP_RETAIN, _DUP_UNDO))


def supports_audio_event_split(project: Project) -> bool:
    return all(project.supports(op) for op in (_SPLIT_CREATE, _SPLIT_RETAIN, _SPLIT_UNDO))


def _settle_p0_audio_receipt(
    session: MailboxSession,
    project: Project,
    reply: dict[str, Any],
    *,
    req_field: str,
    retain_op: str,
    undo_op: str,
    undo_reply: dict[str, Any] | None = None,
    kept: dict[str, Any] | None = None,
) -> tuple[bool, str | None, str | None]:
    """Validate and settle a verified P0 Audio Event receipt (`expected_entry` + `expected_request_id`).

    Returns `(settled_ok, retain_request_id, error_message)`. When an unverified submission is undone,
    the native undo reply is copied into `undo_reply` (if given).
    """
    request_id = reply.get("id")
    source_request = reply.get(req_field)
    entry = reply.get("owned_entry")
    verified = (
        reply.get("ok") is True
        and reply.get("submitted") is True
        and reply.get("effect_verified") is True
        and reply.get("native_history_owned") is True
        and isinstance(entry, str)
        and _HANDLE.fullmatch(entry) is not None
        and type(source_request) is int
        and source_request == request_id
    )
    if txn.take_applied(reply):
        return True, None, None  # live d49 take: verified by content, no receipt, no bridge undo during the take
    if txn.outcome_unknown(reply):
        return False, None, txn.unknown_text(reply)
    if txn.rolled_back(reply):
        return False, None, (reply.get("error") or "Cubase refused part of this edit") +             " - the whole edit was rolled back; nothing changed."
    if not verified:
        if (reply.get("submitted") is True and isinstance(entry, str) and _HANDLE.fullmatch(entry)
                and type(source_request) is int and not txn.retained(kept)):
            try:
                undone = session.call(
                    f"{undo_op}:{project.wire}:expected_entry={entry}:expected_request_id={source_request}",
                    writes=True,
                )
                if undo_reply is not None and isinstance(undone, dict):
                    undo_reply.update(undone)
            except BridgeError:
                pass
        return False, None, reply.get("error") or "Cubase did not verify the native audio event edit."

    if isinstance(kept, dict) and kept.get("deferred_not_run") is not True or txn.retained(kept):
        retain_id = str(kept.get("id")) if kept.get("id") is not None else None  # retained in the same transaction
        if not txn.retained(kept):
            return False, retain_id, kept.get("error") or "Audio event edit applied, but receipt was not released."
        return True, retain_id, None
    retain_wire = f"{retain_op}:{project.wire}:expected_entry={entry}:expected_request_id={source_request}"
    try:
        kept = session.call(retain_wire, writes=True)
    except BridgeError as exc:
        return (
            False,
            str(exc.request_id) if exc.request_id is not None else None,
            f"Audio event edit applied (request {request_id}), but receipt finalization failed: {exc}",
        )
    retain_id = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        return False, retain_id, kept.get("error") or "Audio event edit applied, but receipt was not released."
    return True, retain_id, None


def _p0_write(session: MailboxSession, project: Project, wire: str, retain_op: str, req_field: str,
              checkpoint: Callable[[], None] | None, *, alone: bool = False) -> tuple[dict, dict | None]:
    """Pass 3: the write and its receipt retain travel in ONE transaction when the bridge has transactions (the retain
    names the write's owned_entry/request id by reference); otherwise the write alone, settled as before.
    alone=True (DeepSeek d4): never in a transaction - a write Cubase makes but cannot verify itself is then kept
    for the caller's content read-back instead of being rolled back with the transaction."""
    if alone:
        return session.call(wire, writes=True, checkpoint=checkpoint, defer=False), None
    reply = txn.queued_write(session, wire, checkpoint)
    kept = txn.pre_retain(session, reply, lambda f: (
        f"{retain_op}:{project.wire}:expected_entry={f('owned_entry')}:expected_request_id={f(req_field)}"))
    txn.force(reply)
    return reply, kept


def delete_audio_events(
    session: MailboxSession,
    project: Project,
    targets: list[tuple[list[int], str]],
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Delete the explicit events and finish each verified native request."""
    refs = [ref for _, ref in targets]
    if not refs or len(set(refs)) != len(refs) or not all(_HANDLE.fullmatch(ref) for ref in refs):
        raise ValueError("Provide one or more distinct audio event IDs.")

    path, first_ref = targets[0]
    snapshot = session.call(f"inspect_audio_event_geometry:{_event_wire(project, path, first_ref)}")
    rows = snapshot.get("all_Audio_events")
    if (
        snapshot.get("ok") is not True
        or snapshot.get("two_complete_snapshots_stable") is not True
        or not isinstance(rows, list)
        or snapshot.get("observed_Audio_events") != len(rows)
    ):
        raise BridgeError(
            snapshot.get("error") or "Cubase could not verify the audio event snapshot.",
            request_id=snapshot.get("id"),
        )
    states = {row.get("event_id"): row for row in rows if isinstance(row, dict)}
    if len(states) != len(rows):
        raise BridgeError("Cubase returned an ambiguous audio event snapshot.", request_id=snapshot.get("id"))

    # Pre-write check: the native delete of an event that is linked into a crossfade ends unverified and leaves a
    # receipt to settle, so such events are refused here before anything is selected or written.
    # Build 59: only targets overlapping another event on the same track can be crossfade-linked (skip isolated events),
    # and check all overlapped targets in ONE read_batch exchange instead of N serial exchanges.
    if project.supports(_FADES_INSPECT):
        by_track: dict[tuple[int, ...], list[dict]] = {}
        for row in rows:
            if isinstance(row, dict) and isinstance(row.get("event_path"), list) and row["event_path"]:
                by_track.setdefault(tuple(row["event_path"][:-1]), []).append(row)
        overlapped_refs: list[str] = []
        for path, ref in targets:
            row = states.get(ref)
            if not isinstance(row, dict):
                overlapped_refs.append(ref)
                continue
            peers = by_track.get(tuple(path[:-1]), ()) if path else rows
            try:
                s0, e0 = float(row["project_start_seconds"]), float(row["project_end_seconds"])
                has_ov = any(
                    p.get("event_id") != ref
                    and float(p["project_start_seconds"]) < e0
                    and float(p["project_end_seconds"]) > s0
                    for p in peers if isinstance(p, dict)
                )
            except (KeyError, TypeError, ValueError):
                has_ov = True
            if has_ov:
                overlapped_refs.append(ref)
        linked = []
        if overlapped_refs:
            fade_wires = [f"{_FADES_INSPECT}:{project.wire}:event_id={ref}" for ref in overlapped_refs]
            batch_replies: list[dict] | None = None
            caps = getattr(session, "capabilities", None)
            if len(fade_wires) > 1 and isinstance(caps, (set, frozenset, list, tuple)) and "read_batch" in caps:
                try:
                    _, items = txn.read_items(session, fade_wires)
                    if isinstance(items, list) and len(items) == len(overlapped_refs):
                        batch_replies = [x if isinstance(x, dict) else {} for x in items]
                except BridgeError:
                    batch_replies = None
            for idx, ref in enumerate(overlapped_refs):
                if batch_replies is not None:
                    fades = batch_replies[idx]
                    if fades.get("ok") is True and fades.get("crossfade_linked") is True:
                        linked.append(f"{project.id}.{ref}")
                else:
                    try:
                        fades = read_audio_event_fades(session, project, ref)
                    except BridgeError:
                        continue  # unreadable fades: the native delete keeps its own verification
                    if fades.get("crossfade_linked") is True:
                        linked.append(f"{project.id}.{ref}")
        if linked:
            raise ValueError(
                f"Nothing was deleted: audio event(s) {linked} are part of a crossfade, and deleting a crossfaded event "
                "cannot be verified by the bridge. Remove the crossfade first (in Cubase: select the events, Audio > "
                "Remove Fades), or delete the events in Cubase itself; then re-read with arrangement_read and retry "
                "audio_events_delete(events=[...]) with events that are not crossfaded.")

    prefix = f"{_DELETE_OPERATION}:{project.wire}:targets="
    batches: list[list[tuple[str, str]]] = [[]]
    size = len(prefix)
    for path, ref in targets:
        row = states.get(ref, {})
        token = row.get("state_token")
        if row.get("event_path") != path or not isinstance(token, str) or not _TOKEN64.fullmatch(token):
            raise BridgeError(f"Audio event {ref!r} changed. Refresh arrangement_read.")
        item = f"{ref},{token}"
        if size + 1 + len(item) >= 4096:
            batches.append([])
            size = len(prefix)
        size += bool(batches[-1]) + len(item)
        batches[-1].append((ref, item))

    result: dict = {"status": "applied", "project_id": project.id, "deleted_event_ids": [], "operations": []}
    for batch in batches:
        refs = [ref for ref, _ in batch]
        try:
            reply, kept = _p0_write(session, project, prefix + "|".join(item for _, item in batch), _DELETE_RETAIN,
                                    "audio_delete_request_id", checkpoint)
        except BridgeError as exc:
            return dict(result, status="incomplete", outcome=exc.outcome, request_id=exc.request_id, error=str(exc))
        if txn.outcome_unknown(reply):
            return dict(result, status="incomplete", outcome="unknown", request_id=reply.get("id"),
                        error=txn.unknown_text(reply))
        if txn.rolled_back(reply):
            return dict(result, status="incomplete", outcome="rolled_back", request_id=reply.get("id"),
                        error=(reply.get("error") or "Cubase refused the deletion") + " - rolled back; nothing changed.")

        request_id, source_request = reply["id"], reply.get("audio_delete_request_id")
        entry = reply.get("owned_entry")
        after = reply.get("after")
        if (
            reply.get("ok") is not True
            or reply.get("submitted") is not True
            or reply.get("effect_verified") is not True
            or reply.get("native_history_owned") is not True
            or reply.get("deleted_event_refs") != refs
            or not isinstance(after, dict)
            or after.get("target_events") != [{"event_ref": ref, "present": False} for ref in refs]
            or not isinstance(entry, str)
            or not _HANDLE.fullmatch(entry)
            or type(source_request) is not int
            or source_request != request_id
        ):
            return dict(
                result,
                status="incomplete",
                outcome="not_submitted" if reply.get("submitted") is False else "unknown",
                request_id=request_id,
                receipt_preserved=reply.get("receipt_preserved") is True,
                error=reply.get("error") or "Cubase did not verify the requested deletion and its history entry.",
            )

        ids = [f"{project.id}.{ref}" for ref in refs]
        result["deleted_event_ids"].extend(ids)
        operation = {"request_id": request_id, "deleted_event_ids": ids, "receipt_released": False}
        result["operations"].append(operation)
        retention = f"{_DELETE_RETAIN}:{project.wire}:expected_entry={entry}:expected_request_id={source_request}"
        try:
            if not (isinstance(kept, dict) and (kept.get("deferred_not_run") is not True or txn.retained(kept))):
                kept = session.call(retention, writes=True)
        except BridgeError as exc:
            return dict(
                result,
                status="incomplete",
                outcome="applied_receipt_unconfirmed",
                retain_request_id=exc.request_id,
                error=str(exc),
            )
        operation["retain_request_id"] = kept.get("id")
        if kept.get("ok") is not True or kept.get("receipt_released") is not True:
            return dict(
                result,
                status="incomplete",
                outcome="applied_receipt_unconfirmed",
                error=kept.get("error") or "The deletion applied, but its receipt was not released.",
            )
        operation["receipt_released"] = True
    return result


def read_audio_event_properties(
    session: MailboxSession,
    project: Project,
    event_ref: str,
) -> dict[str, Any]:
    """Read an audio event's gain (dB & native linear), mute state, and fresh state_token (f994+ bridge)."""
    if not _HANDLE.fullmatch(event_ref):
        raise ValueError("Invalid audio event reference.")
    reply = session.call(f"{_PROPS_INSPECT}:{project.wire}:event_id={event_ref}")
    props = reply.get("properties")
    if reply.get("ok") is not True or not isinstance(props, dict) or props.get("event_ref") != event_ref:
        raise BridgeError(
            reply.get("error") or "Cubase could not inspect audio event properties.",
            request_id=reply.get("id"),
        )
    return dict(props)


def read_audio_event_fades(
    session: MailboxSession,
    project: Project,
    event_ref: str,
) -> dict[str, Any]:
    """Read an audio event's fade-in/fade-out lengths, curve shapes, crossfade_linked flag, and state_token (f994+)."""
    if not _HANDLE.fullmatch(event_ref):
        raise ValueError("Invalid audio event reference.")
    reply = session.call(f"{_FADES_INSPECT}:{project.wire}:event_id={event_ref}")
    props = reply.get("properties")
    if reply.get("ok") is not True or not isinstance(props, dict) or props.get("event_ref") != event_ref:
        raise BridgeError(
            reply.get("error") or "Cubase could not inspect audio event fades.",
            request_id=reply.get("id"),
        )
    return dict(props)


def _read_scoped_audio_event(
    session: MailboxSession,
    project: Project,
    event_path: list[int],
    event_ref: str,
) -> AudioEventDetail:
    path = ".".join(map(str, event_path))
    context_wire = f"{_SCOPED_CONTEXT_INSPECT}:{project.wire}:event_path={path}"

    def context() -> tuple[str, str, float, float]:
        reply = session.call(context_wire)
        frame = reply.get("fresh_comparison")
        parent = reply.get("parent_owner_token")
        clip = reply.get("own_owner_token")
        if (
            not all(reply.get(flag) is True for flag in (
                "ok", "read_only", "active_root_unchanged", "history_unchanged", "two_comparisons_stable",
                "fresh_event_identity_unchanged", "fresh_context_roles_verified",
                "fresh_context_owners_unchanged", "fresh_context_semantics_equivalent",
            ))
            or reply.get("expected_pid") != project.pid
            or reply.get("event_token") != event_ref
            or reply.get("event_path") != event_path
            or not isinstance(parent, str)
            or not _HANDLE.fullmatch(parent)
            or not isinstance(clip, str)
            or not _HANDLE.fullmatch(clip)
            or not isinstance(frame, dict)
            or frame.get("known") is not True
            or frame.get("seconds_verified") is not True
            or frame.get("getter_unit") != "seconds"
        ):
            raise BridgeError(
                reply.get("error") or "Cubase could not verify this audio event's scoped context.",
                request_id=reply.get("id"),
            )

        seconds = []
        for key in ("formal_parent_start_raw", "formal_parent_length_raw"):
            scalar = frame.get(key)
            value = scalar.get("value") if isinstance(scalar, dict) else None
            if (
                type(value) not in (int, float)
                or not math.isfinite(value)
                or scalar.get("ieee754_hex") != struct.pack(">d", value).hex()
            ):
                raise BridgeError("Cubase returned an unverified scoped audio scalar.", request_id=reply.get("id"))
            seconds.append(float(value))

        start, duration = seconds
        if duration <= 0 or not math.isfinite(start + duration) or start + duration <= start:
            raise BridgeError("Cubase did not return positive scoped audio bounds.", request_id=reply.get("id"))
        return parent, clip, start, duration

    parent, clip, start, duration = context()
    source = session.call(f"{_SOURCE_FILES_INSPECT}:{_event_wire(project, event_path, event_ref)}")
    frame = source.get("source_files")
    if (
        not all(source.get(flag) is True for flag in (
            "ok", "read_only", "live_event_source_file_path_join", "two_source_file_frames_identical",
            "target_audio_frame_unchanged", "project_history_unchanged",
        ))
        or source.get("event_id") != event_ref
        or not isinstance(frame, dict)
        or frame.get("complete") is not True
        or frame.get("source_clip") != clip
        or not isinstance(frame.get("files"), list)
        or not frame["files"]
    ):
        raise BridgeError(
            source.get("error") or "Cubase could not join the scoped audio event to its source files.",
            request_id=source.get("id"),
        )
    files: list[str] = []
    for entry in frame["files"]:
        file_path = entry.get("absolute_path") if isinstance(entry, dict) else None
        if not isinstance(file_path, str) or not PureWindowsPath(file_path).is_absolute():
            raise BridgeError("Cubase returned an unqualified source file path.", request_id=source.get("id"))
        files.append(file_path)
    if context() != (parent, clip, start, duration):
        raise BridgeError("The audio event context changed during the scoped source read.")

    # The stock formal end getter adds these same two parent-context scalars.
    return {
        "id": f"{project.id}.{event_ref}",
        "name": None,
        "project_start_seconds": start,
        "project_end_seconds": start + duration,
        "duration_seconds": duration,
        "source_sample_rate": None,
        "move_supported": False,
        "trim_supported": False,
        "source_files": files,
        "read_scope": "target_context_and_source_files",
        "full_project_graph_verified": False,
    }


def _target_detail(session, project, selector, event_path, event_ref, grid_out=None):
    """One fresh, read-only target observation. Never issue an edit token or certify peers here."""
    from ..core import batch_scope
    with batch_scope.fresh_reads():
        command = f"{_SOURCE_FILES_INSPECT}:detail:{selector}"
        if grid_out is None:
            data = session.call(command, defer=False)
        else:
            from ..core.arrangement import read_with_grid
            data, frame = read_with_grid(session, project, command)
            if frame is not None:
                grid_out.append(frame)
    if (data.get("host_fault") or data.get("executed") == "unknown" or data.get("setter_called") is True
            or any(k in data and data[k] != v for k, v in (("pid", project.pid), ("thread", project.thread),
                   ("build_id", project.build_id), ("active_root", project.root)))):
        raise BridgeError("Cubase changed or could not verify the audio detail request.", request_id=data.get("id"))
    row = data.get("detail")
    files = data.get("source_files")
    if (not all(data.get(k) is True for k in ("ok", "read_only", "live_event_source_file_path_join",
                "two_source_file_frames_identical", "target_audio_frame_unchanged", "project_history_unchanged"))
            or data.get("setter_called") is not False or data.get("active_root") != project.root
            or data.get("event_id") != event_ref or not isinstance(row, dict)
            or row.get("event_id") != event_ref or row.get("event_path") != event_path
            or not isinstance(row.get("name"), str) or not isinstance(row.get("state_token"), str)
            or not _TOKEN64.fullmatch(row["state_token"])
            or not all(type(row.get(k)) in (float, int) and math.isfinite(row[k]) for k in
                       ("source_sample_rate", "project_start_seconds", "project_end_seconds"))
            or row["source_sample_rate"] <= 0 or row["project_start_seconds"] > row["project_end_seconds"]
            or not all(type(row.get(k)) is bool for k in ("Move_source_units_eligible", "Trim_source_units_eligible"))
            or not isinstance(files, dict) or files.get("complete") is not True
            or not isinstance(files.get("files"), list) or not files["files"]
            or any(not isinstance(x, dict) or not isinstance(x.get("absolute_path"), str)
                   or not x["absolute_path"] for x in files["files"])):
        return None
    for cap, key, wanted in (
            (_PROPS_INSPECT, "properties", ("muted", "gain_db", "gain_native_linear", "gain_silent",
                                            "editable_gain_min_db", "editable_gain_max_db")),
            (_FADES_INSPECT, "fades", ("crossfade_linked", "fade_in_seconds", "fade_out_seconds",
                                       "fade_in_curve_shape", "fade_out_curve_shape"))):
        if project.supports(cap):
            part = row.get(key)
            if (not isinstance(part, dict) or part.get("event_ref") != event_ref
                    or part.get("state_token") != row["state_token"] or any(k not in part for k in wanted)):
                return None
    return data


def read_audio_event(
    session: MailboxSession,
    project: Project,
    event_path: list[int],
    event_ref: str,
    *,
    require_edit_token: bool = False,
    _grid_out: list[dict] | None = None,
    peers: list[dict[str, Any]] | None = None,
    details: bool | None = None,
) -> AudioEventDetail:
    """Read an audio event's exact timeline geometry, source WAV paths, and (when supported) properties & fades.

    `peers`, when given, receives the same verified snapshot's rows for every Audio event in the project.
    `details` (default: not `require_edit_token`) adds the source files, properties and fades reads. Edits only use
    the verified geometry row and its state_token, so they skip those three requests (deploy 22).
    """
    if details is None:
        details = not require_edit_token
    if not _HANDLE.fullmatch(event_ref) or not event_path:
        raise ValueError("Invalid audio event identity.")
    selector = _event_wire(project, event_path, event_ref)
    bundle = None
    if details and not require_edit_token and peers is None and project.supports("audio_geometry_detail_v1"):
        bundle = _target_detail(session, project, selector, event_path, event_ref, _grid_out)
    if bundle:
        row, src = bundle["detail"], bundle
    else:
        geom = session.call(f"inspect_audio_event_geometry:{selector}")
        if (
            not require_edit_token
            and geom.get("ok") is False
            and geom.get("error") == "non_generic_or_uncontextualized_project_child"
            and geom.get("preflight_stage") == "first_graph_capture"
            and project.supports(_SCOPED_CONTEXT_INSPECT)
            and project.supports(_SOURCE_FILES_INSPECT)
        ):
            return _read_scoped_audio_event(session, project, event_path, event_ref)
        row = geom.get("event")
        if (
            geom.get("ok") is not True
            or geom.get("two_complete_snapshots_stable") is not True
            or not isinstance(row, dict)
            or row.get("event_id") != event_ref
            or not isinstance(row.get("state_token"), str)
            or not _TOKEN64.fullmatch(row["state_token"])
        ):
            raise BridgeError(
                geom.get("error") or "Cubase could not verify this audio event's geometry.",
                request_id=geom.get("id"),
            )
    start = float(row["project_start_seconds"])
    end = float(row["project_end_seconds"])
    if not bundle and peers is not None and isinstance(geom.get("all_Audio_events"), list):
        peers.extend(r for r in geom["all_Audio_events"] if isinstance(r, dict))
    files: list[str] = []
    try:
        if not bundle:
            src = session.call(f"{_SOURCE_FILES_INSPECT}:{selector}") if details else {}
        if src.get("ok") is True and isinstance((src.get("source_files") or {}).get("files"), list):
            for entry in src["source_files"]["files"]:
                if isinstance(entry, dict) and isinstance(entry.get("absolute_path"), str):
                    files.append(entry["absolute_path"])
    except BridgeError:
        pass
    detail: AudioEventDetail = {
        "id": f"{project.id}.{event_ref}",
        "name": row.get("name") if isinstance(row.get("name"), str) else None,
        "project_start_seconds": start,
        "project_end_seconds": end,
        "duration_seconds": end - start,
        "source_sample_rate": row.get("source_sample_rate"),
        "move_supported": bool(row.get("Move_source_units_eligible") or row.get("dynamic_source_Move_supported")),
        "trim_supported": bool(row.get("Trim_source_units_eligible") or row.get("dynamic_source_Trim_supported")),
        "source_files": files,
        "state_token": row["state_token"],
    }
    if not details:
        return detail
    if project.supports(_PROPS_INSPECT):
        try:
            props = dict(row["properties"]) if bundle else read_audio_event_properties(session, project, event_ref)
            props.pop("state_token", None)
            detail["properties"] = props
        except BridgeError:
            pass
    if project.supports(_FADES_INSPECT):
        try:
            fades = dict(row["fades"]) if bundle else read_audio_event_fades(session, project, event_ref)
            fades.pop("state_token", None)
            detail["fades"] = fades
        except BridgeError:
            pass
    return detail


def edit_audio_event(
    session: MailboxSession,
    project: Project,
    event_path: list[int],
    event_ref: str,
    action: AudioEditAction,
    target_seconds: float,
    checkpoint: Callable[[], None] | None = None,
) -> AudioEventEditResult:
    """Move or trim an audio event (outward trim = reveal more of its recording, up to the clip edge) and retain the receipt."""
    if action not in ("move", "trim_left", "trim_right"):
        raise ValueError("action must be 'move', 'trim_left', or 'trim_right'.")
    if not math.isfinite(target_seconds) or not 0 <= target_seconds <= 1_000_000:
        raise ValueError("target_seconds must be finite and within 0..1,000,000.")

    peers: list[dict[str, Any]] = []
    detail = read_audio_event(session, project, event_path, event_ref, require_edit_token=True, peers=peers)
    start_s, end_s = detail["project_start_seconds"], detail["project_end_seconds"]
    if action in ("trim_left", "trim_right") and not (start_s < target_seconds < end_s):
        right = action == "trim_right"
        if target_seconds == (end_s if right else start_s):
            return AudioEventEditResult(
                event_id=detail["id"], action=action, requested_seconds=target_seconds, accepted_seconds=target_seconds,
                project_start_seconds=start_s, project_end_seconds=end_s, status="no_change",
                note="The event already ends/starts there; nothing was changed.")
        if (target_seconds > end_s) if right else (target_seconds < start_s):
            # Deploy 25: lengthening = reveal more of the recording (edit_audio_event_geometry extend_*), limited only
            # by the clip's own length (measured b5: refusal carries extend{max_end_seconds,min_start_seconds}).
            return _extend_audio_event(session, project, event_path, event_ref, action, target_seconds, detail, peers,
                                       checkpoint)
        raise ValueError(
            f"Nothing was written: {action} to {target_seconds:.3f}s would leave no audio (event spans {start_s:.3f}s.."
            f"{end_s:.3f}s). Use a target {'after the event start' if right else 'before the event end'}.")

    selector = _event_wire(project, event_path, event_ref)
    wire = f"edit_audio_event_geometry:{selector}:action={action}:position={target_seconds:.17g}:token={detail['state_token']}"
    result: AudioEventEditResult = {
        "event_id": detail["id"],
        "action": action,
        "requested_seconds": target_seconds,
        "accepted_seconds": None,
        "project_start_seconds": None,
        "project_end_seconds": None,
        "status": "incomplete",
    }
    try:
        reply, kept = _geometry_write(session, project, wire, checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    out = _settle_geometry(session, project, reply, result, detail, action, kept=kept)
    return _with_overlap(out, project, peers, event_path, event_ref)  # type: ignore[return-value]


def _geometry_write(session: MailboxSession, project: Project, wire: str,
                    checkpoint: Callable[[], None] | None) -> tuple[dict, dict | None]:
    """Pass 3: geometry write + its owned receipt retain in one transaction (fields by reference) when available."""
    reply = txn.queued_write(session, wire, checkpoint)
    kept = txn.pre_retain(session, reply, lambda f: (
        f"retain_audio_event_geometry_owned:{project.wire}:expected_entry={f('owned_entry')}"
        f":expected_request_id={f('geometry_request_id')}"))
    txn.force(reply)
    return reply, kept


def _with_overlap(out: dict, project: Project, peers: list[dict[str, Any]], event_path: list[int],
                  event_ref: str) -> dict:
    """Deploy 33: say which events the edited event now overlaps (no refusal before writing)."""
    start, end = out.get("project_start_seconds"), out.get("project_end_seconds")
    if out.get("status") == "applied" and type(start) in (int, float):
        hits = overlapping_events(peers, event_path, float(start), float(end) if type(end) in (int, float) else None,
                                  exclude=(event_ref,))
        if hits:
            out.update(_overlap_note(project, hits, "The event"))
    return out


_EXTEND_REFUSAL = "Audio_extend_beyond_clip_bounds"
_LONGER_HINT = ("To go past the recording: repeat it with audio_event_edit(action='duplicate', position=<its end>). "
                "Stretching the audio itself to a new length needs time-stretch (Sizing Applies Time Stretch), which "
                "this server cannot do yet.")


def _extend_audio_event(
    session: MailboxSession,
    project: Project,
    event_path: list[int],
    event_ref: str,
    action: AudioEditAction,
    target_seconds: float,
    detail: AudioEventDetail,
    peers: list[dict[str, Any]],
    checkpoint: Callable[[], None] | None,
) -> AudioEventEditResult:
    """trim_left/trim_right outward: reveal more of the clip (native extend_left/extend_right, deploy 25). A request past
    the clip is done up to the clip edge and reported (clamped_to_clip); nothing to gain -> refusal with the numbers."""
    from ..core.prewrite_refusals import PreWriteRefusal

    right = action == "trim_right"
    native_action = "extend_right" if right else "extend_left"
    start_s, end_s = detail["project_start_seconds"], detail["project_end_seconds"]
    selector = _event_wire(project, event_path, event_ref)
    result: AudioEventEditResult = {
        "event_id": detail["id"], "action": action, "requested_seconds": target_seconds, "accepted_seconds": None,
        "project_start_seconds": None, "project_end_seconds": None, "status": "incomplete",
    }
    result["applied_via"] = native_action  # type: ignore[typeddict-unknown-key]

    def submit(position: float) -> tuple[dict, dict[str, Any] | None]:
        wire = (f"edit_audio_event_geometry:{selector}:action={native_action}:position={position:.17g}"
                f":token={detail['state_token']}")
        try:
            return session.call(wire, writes=True, checkpoint=checkpoint), None
        except PreWriteRefusal as exc:
            return dict(exc.reply, id=exc.request_id), None

    def refused(reply: dict) -> bool:
        return reply.get("ok") is not True and reply.get("submitted") is not True

    try:
        reply, local = submit(target_seconds)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    if local is not None:  # same-start refusal, nothing sent
        return local  # type: ignore[return-value]
    clamped: dict[str, Any] | None = None
    if refused(reply):
        ext = reply.get("extend") if isinstance(reply.get("extend"), dict) else {}
        limit = ext.get("max_end_seconds" if right else "min_start_seconds")
        if reply.get("error") != _EXTEND_REFUSAL or type(limit) not in (int, float):
            code = reply.get("error")
            if code == "finite_Move_or_inward_Normal_trim_only_no_reveal":
                raise ValueError(f"Nothing was written: the loaded Cubase bridge can only shorten audio events "
                                 f"({code}). " + _LONGER_HINT)
            raise ValueError(f"Nothing was written: Cubase refused to lengthen the event ({code}; event spans "
                             f"{start_s:.3f}s..{end_s:.3f}s, target {target_seconds:.3f}s). " + _LONGER_HINT)
        limit = float(limit)
        clip = {"clip_frames": ext.get("clip_frames"), "clip_starts_at_seconds": ext.get("min_start_seconds"),
                "clip_ends_at_seconds": ext.get("max_end_seconds")}
        gain = (limit - end_s) if right else (start_s - limit)
        if gain <= 1e-6:
            # d58py (d11): Cubase's own answer (Audio_extend_beyond_clip_bounds, submitted:false); say the reachable edge.
            raise ValueError(
                f"Nothing was written (Cubase: {_EXTEND_REFUSAL}): the event already reaches the "
                f"{'end' if right else 'start'} of its recording, so the furthest it can "
                f"{'end' if right else 'start'} is {limit:.3f}s (recording spans {ext.get('min_start_seconds')}s.."
                f"{ext.get('max_end_seconds')}s on the timeline; event {start_s:.3f}s..{end_s:.3f}s; requested "
                f"{target_seconds:.3f}s). " + _LONGER_HINT)
        clamped = {"requested_seconds": target_seconds, "applied_seconds": limit, **clip,
                   "note": (f"The recording {'ends' if right else 'starts'} at {limit:.3f}s on the timeline, so the event "
                            f"was lengthened to there, not to {target_seconds:.3f}s. " + _LONGER_HINT)}
        try:
            reply, local = submit(limit)
        except BridgeError as exc:
            result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc),
                          clamped_to_clip=clamped)  # type: ignore[typeddict-unknown-key]
            return result
        if local is not None:
            return local  # type: ignore[return-value]
        if refused(reply):
            raise ValueError(f"Nothing was written: Cubase refused to lengthen the event to the edge of its recording "
                             f"({reply.get('error')}; {clip}). " + _LONGER_HINT)
    out = _with_overlap(_settle_geometry(session, project, reply, result, detail, action), project, peers, event_path,
                        event_ref)
    if clamped is not None:
        out["clamped_to_clip"] = clamped  # type: ignore[typeddict-unknown-key]
    if out.get("status") == "applied":
        out["lengthened"] = True  # type: ignore[typeddict-unknown-key]
    return out


def _settle_geometry(
    session: MailboxSession,
    project: Project,
    reply: dict,
    result: AudioEventEditResult,
    detail: AudioEventDetail,
    action: str,
    kept: dict | None = None,
) -> AudioEventEditResult:
    """Read the geometry reply and retain (or undo) its native receipt (`kept`: retained in the same transaction)."""
    request_id = str(reply["id"])
    result["request_id"] = request_id
    if type(reply.get("accepted_parent_boundary_seconds")) in (int, float):
        result["accepted_seconds"] = float(reply["accepted_parent_boundary_seconds"])
    after = reply.get("after") if isinstance(reply.get("after"), dict) else {}
    if type(after.get("project_start_seconds")) in (int, float):
        result["project_start_seconds"] = float(after["project_start_seconds"])
    if type(after.get("project_end_seconds")) in (int, float):
        result["project_end_seconds"] = float(after["project_end_seconds"])

    if reply.get("error") == "no_change_requested" and reply.get("submitted") is False:
        # The event is already where it was asked to be (blind r21): nothing was submitted.
        result.update(status="no_change", project_start_seconds=detail["project_start_seconds"],
                      project_end_seconds=detail["project_end_seconds"],
                      note="The event is already at that position/length; nothing was changed.")
        return result
    if txn.outcome_unknown(reply):
        result["error"] = txn.unknown_text(reply)
        return result
    if txn.rolled_back(reply):
        result["error"] = (reply.get("error") or f"Cubase refused the audio event {action} edit") +             " - the whole edit was rolled back; nothing changed."
        return result
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        undone: dict[str, Any] = {}
        if reply.get("submitted") is True and reply.get("undo_available") is True and not txn.retained(kept):
            try:
                undone = session.call("undo_audio_event_geometry", writes=True)
                session.call("retain_audio_event_geometry", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or f"Cubase did not verify the audio event {action} edit."
        if reply.get("submitted") is True:
            if undone.get("ok") is True and undone.get("whole_frame_restored") is True:
                result["undone"] = True
            else:
                result["undone"] = False
                result["warning"] = (
                    "The edit was submitted but could not be verified, and undoing it did not restore the exact "
                    "previous project state; Cubase keeps its receipt (cubase_status().pending_receipts), which "
                    "blocks further edits. Check the event in Cubase and save the project under a new name if needed."
                )
        return result

    owned_entry = reply.get("owned_entry")
    geom_req_id = reply.get("geometry_request_id")
    if isinstance(owned_entry, str) and _HANDLE.fullmatch(owned_entry) and type(geom_req_id) is int and geom_req_id > 0:
        retain_wire = (
            f"retain_audio_event_geometry_owned:{project.wire}"
            f":expected_entry={owned_entry}:expected_request_id={geom_req_id}"
        )
    else:
        retain_wire = "retain_audio_event_geometry"

    if not (isinstance(kept, dict) and (kept.get("deferred_not_run") is not True or txn.retained(kept))):
        try:
            kept = session.call(retain_wire, writes=True)
        except BridgeError as exc:
            result.update(
                retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=f"Audio event updated (request {request_id}), but receipt finalization failed: {exc}",
            )
            return result
    result["retain_request_id"] = str(kept.get("id"))
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Audio event updated, but receipt was not released."
        return result
    result["status"] = "applied"
    return result


def edit_audio_event_properties(
    session: MailboxSession,
    project: Project,
    event_ref: str,
    *,
    gain_db: float | None = None,
    muted: bool | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Edit an audio event's clip gain (-60..+24 dB) and/or mute state in one native transaction (f994+)."""
    if not _HANDLE.fullmatch(event_ref):
        raise ValueError("Invalid audio event reference.")
    if gain_db is None and muted is None:
        raise ValueError("Specify gain_db (-60..+24) and/or muted (true/false).")
    if gain_db is not None and (type(gain_db) not in (int, float) or not math.isfinite(gain_db) or not -60.0 <= float(gain_db) <= 24.0):
        raise ValueError("gain_db must be a finite number in [-60.0, 24.0].")

    props = read_audio_event_properties(session, project, event_ref)
    token = props.get("state_token")
    if not isinstance(token, str) or not _TOKEN64.fullmatch(token):
        raise BridgeError("Cubase did not return a valid 64-hex state_token for this audio event.")

    gain_wire = "keep" if gain_db is None else f"{float(gain_db):.17g}"
    mute_wire = "keep" if muted is None else ("1" if muted else "0")
    wire = f"{_PROPS_EDIT}:{project.wire}:event_id={event_ref}:gain_db={gain_wire}:muted={mute_wire}:token={token}"
    result: dict[str, Any] = {"event_id": f"{project.id}.{event_ref}", "status": "incomplete"}
    try:
        reply, kept = _p0_write(session, project, wire, _PROPS_RETAIN, "audio_properties_request_id", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"]) if reply.get("id") is not None else None
    after = reply.get("after")
    if isinstance(after, dict):
        clean_after = dict(after)
        clean_after.pop("state_token", None)
        result["after"] = clean_after
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("changed") is False:
        result["status"] = "no_change"
        return result

    ok, retain_id, err = _settle_p0_audio_receipt(
        session,
        project,
        reply,
        req_field="audio_properties_request_id",
        retain_op=_PROPS_RETAIN,
        undo_op=_PROPS_UNDO,
        kept=kept,
    )
    if retain_id is not None:
        result["retain_request_id"] = retain_id
    if not ok:
        result["error"] = err
        return result
    result["status"] = "applied"
    return result


def edit_audio_event_fades(
    session: MailboxSession,
    project: Project,
    event_ref: str,
    *,
    fade_in_seconds: float | None = None,
    fade_out_seconds: float | None = None,
    checkpoint: Callable[[], None] | None = None,
    current: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Set or clear (0.0) linear Fade In and/or Fade Out lengths in seconds on an unlinked audio event (f994+).

    `current`: a `read_audio_event_fades` result taken in this session with nothing written since; it replaces the
    first fades read. Its state_token is still checked natively, so a stale one is refused before any write.
    """
    if not _HANDLE.fullmatch(event_ref):
        raise ValueError("Invalid audio event reference.")
    if fade_in_seconds is None and fade_out_seconds is None:
        raise ValueError("Specify fade_in_seconds and/or fade_out_seconds (0 clears that fade).")
    for label, val in (("fade_in_seconds", fade_in_seconds), ("fade_out_seconds", fade_out_seconds)):
        if val is not None and (type(val) not in (int, float) or not math.isfinite(val) or not 0.0 <= float(val) <= 1_000_000.0):
            raise ValueError(f"{label} must be finite and in [0, 1000000].")

    fades = current if isinstance(current, dict) and current.get("event_ref") == event_ref else (
        read_audio_event_fades(session, project, event_ref))
    current = (fades.get("fade_in_seconds"), fades.get("fade_out_seconds"))
    wanted = (fade_in_seconds, fade_out_seconds)
    # Measured live on df1d7224 (blind r21): Cubase cannot verify replacing an existing non-zero fade with a different
    # non-zero length in one native transaction (the submit is undone automatically), while x -> 0 and 0 -> x both
    # verify. Such sides are therefore cleared first and set in a second verified transaction (two undo steps).
    replace = [_replaces_fade(cur, req) for cur, req in zip(current, wanted)]
    if not any(replace):
        return _submit_audio_event_fades(session, project, event_ref, fades, fade_in_seconds, fade_out_seconds, checkpoint)

    zero = [r or (req is not None and float(req) == 0.0) for r, req in zip(replace, wanted)]
    clear = _submit_audio_event_fades(session, project, event_ref, fades, 0.0 if zero[0] else None,
                                      0.0 if zero[1] else None, checkpoint)
    steps = [{"step": "clear_existing_fades", **{k: clear.get(k) for k in ("status", "request_id", "retain_request_id", "error")}}]
    if clear.get("status") != "applied":
        clear["steps"] = steps
        return clear
    # Only sides that are now 0 (cleared above, or 0 before) are set; an unchanged non-zero side stays "keep".
    second = tuple(req if req is not None and float(req) > 0 and (rep or not (type(cur) in (int, float) and cur > 0))
                   else None for req, rep, cur in zip(wanted, replace, current))
    if second == (None, None):
        clear["steps"] = steps
        return clear
    final = _submit_audio_event_fades(session, project, event_ref, read_audio_event_fades(session, project, event_ref),
                                      second[0], second[1], checkpoint)
    steps.append({"step": "set_new_fades", **{k: final.get(k) for k in ("status", "request_id", "retain_request_id", "error")}})
    if final.get("status") != "applied":
        # Put the cleared fades back (0 -> old length verifies) so the event ends as it started.
        restore = _submit_audio_event_fades(
            session, project, event_ref, read_audio_event_fades(session, project, event_ref),
            current[0] if replace[0] else None, current[1] if replace[1] else None, checkpoint)
        steps.append({"step": "restore_original_fades",
                      **{k: restore.get(k) for k in ("status", "request_id", "retain_request_id", "error")}})
        final["original_fades_restored"] = restore.get("status") == "applied"
    final["steps"] = steps
    final["undo_steps"] = sum(1 for s in steps if s["status"] == "applied")
    return final


def edit_audio_events_many(
    session: MailboxSession,
    project: Project,
    refs: list[str],
    *,
    fade_in_seconds: float | None = None,
    fade_out_seconds: float | None = None,
    gain_db: float | None = None,
    muted: bool | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """set_fades or set_properties on many events in one call (pass 3). With transactions: one exchange for all the
    state reads, one for every write + its receipt retain (one History entry); without: the same ops one by one.
    A fade that replaces a different non-zero fade takes the single-event two-step route."""
    fades = fade_in_seconds is not None or fade_out_seconds is not None
    if not refs or len(set(refs)) != len(refs) or not all(_HANDLE.fullmatch(r) for r in refs):
        raise ValueError("Provide distinct audio event references.")
    if fades == (gain_db is not None or muted is not None):
        raise ValueError("Give fades (fade_in_seconds/fade_out_seconds) or properties (gain_db/muted), not both.")
    inspect = _FADES_INSPECT if fades else _PROPS_INSPECT
    reads = [session.call(f"{inspect}:{project.wire}:event_id={r}") for r in refs]  # queued: one exchange
    states: dict[str, dict] = {}
    for r, reply in zip(refs, reads):
        props = reply.get("properties")
        if reply.get("ok") is not True or not isinstance(props, dict) or props.get("event_ref") != r:
            raise BridgeError(reply.get("error") or f"Cubase could not inspect audio event {r}.", request_id=reply.get("id"))
        states[r] = dict(props)
    queued: list[tuple[str, Any, Any]] = []
    slow: list[str] = []
    done: list[dict[str, Any]] = []

    def _settle_row(r: str, reply: Any, kept: Any) -> dict[str, Any]:
        return _settle_many_row(session, project, r, reply, kept, fades)

    for r in refs:
        token = states[r].get("state_token")
        if not isinstance(token, str) or not _TOKEN64.fullmatch(token):
            raise BridgeError(f"Cubase did not return a valid state_token for audio event {r}.")
        if fades:
            if any(_replaces_fade(cur, req) for cur, req in ((states[r].get("fade_in_seconds"), fade_in_seconds),
                                                            (states[r].get("fade_out_seconds"), fade_out_seconds))):
                slow.append(r)
                continue
            in_wire = "keep" if fade_in_seconds is None else f"{float(fade_in_seconds):.17g}"
            out_wire = "keep" if fade_out_seconds is None else f"{float(fade_out_seconds):.17g}"
            wire = (f"{_FADES_EDIT}:{project.wire}:event_id={r}:fade_in_seconds={in_wire}"
                    f":fade_out_seconds={out_wire}:fade_curve_shape=linear:token={token}")
            retain_op, field = _FADES_RETAIN, "audio_fades_request_id"
        else:
            gain_wire = "keep" if gain_db is None else f"{float(gain_db):.17g}"
            mute_wire = "keep" if muted is None else ("1" if muted else "0")
            wire = f"{_PROPS_EDIT}:{project.wire}:event_id={r}:gain_db={gain_wire}:muted={mute_wire}:token={token}"
            retain_op, field = _PROPS_RETAIN, "audio_properties_request_id"
        reply = txn.queued_write(session, wire, checkpoint)
        kept = txn.pre_retain(session, reply, lambda f, op=retain_op, fld=field: (
            f"{op}:{project.wire}:expected_entry={f('owned_entry')}:expected_request_id={f(fld)}"))
        queued.append((r, reply, kept))
        if kept is None:
            # d3 live: no transaction formed, so this write already ran alone - settle its receipt now, or Cubase
            # refuses the next write (fresh_audio_fade_graph_and_empty_receipts_required).
            done.append(_settle_row(r, reply, kept))
    events: list[dict[str, Any]] = []
    for r, reply, kept in queued:
        if kept is None:
            events.append(done.pop(0))
            continue
        events.append(_settle_row(r, reply, kept))
    for r in slow:
        out = edit_audio_event_fades(session, project, r, fade_in_seconds=fade_in_seconds,
                                     fade_out_seconds=fade_out_seconds, checkpoint=checkpoint)
        events.append({"event_id": out.get("event_id"), "status": out.get("status"), "error": out.get("error"),
                       "steps": out.get("steps")})
    applied = sum(e["status"] in ("applied", "no_change") for e in events)
    return {"status": "applied" if applied == len(events) else "incomplete", "action": "set_fades" if fades else
            "set_properties", "events": events, "applied_count": applied, "requested_count": len(refs)}


def _settle_many_row(session: MailboxSession, project: Project, r: str, reply: Any, kept: Any,
                     fades: bool) -> dict[str, Any]:
    """One write of edit_audio_events_many: its result row, its receipt retained (or the edit undone)."""
    row: dict[str, Any] = {"event_id": f"{project.id}.{r}", "status": "incomplete"}
    try:
        txn.force(reply)
    except BridgeError as exc:
        row["error"] = str(exc)
        return row
    row["request_id"] = str(reply.get("id"))
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("changed") is False:
        row["status"] = "no_change"
    else:
        ok, retain_id, err = _settle_p0_audio_receipt(
            session, project, reply, req_field="audio_fades_request_id" if fades else "audio_properties_request_id",
            retain_op=_FADES_RETAIN if fades else _PROPS_RETAIN, undo_op=_FADES_UNDO if fades else _PROPS_UNDO,
            kept=kept)
        row.update(status="applied" if ok else "incomplete", retain_request_id=retain_id,
                   **({"error": err} if err else {}))
    return row


def _replaces_fade(current: Any, requested: float | None) -> bool:
    return (requested is not None and type(current) in (int, float) and current > 0 and float(requested) > 0
            and abs(float(requested) - float(current)) > 1e-9)


def _submit_audio_event_fades(
    session: MailboxSession,
    project: Project,
    event_ref: str,
    fades: dict[str, Any],
    fade_in_seconds: float | None,
    fade_out_seconds: float | None,
    checkpoint: Callable[[], None] | None,
) -> dict[str, Any]:
    """One native fade transaction from a fresh `inspect_audio_event_fades` read (`fades`)."""
    token = fades.get("state_token")
    if not isinstance(token, str) or not _TOKEN64.fullmatch(token):
        raise BridgeError("Cubase did not return a valid 64-hex state_token for this audio event.")

    in_wire = "keep" if fade_in_seconds is None else f"{float(fade_in_seconds):.17g}"
    out_wire = "keep" if fade_out_seconds is None else f"{float(fade_out_seconds):.17g}"
    wire = (
        f"{_FADES_EDIT}:{project.wire}:event_id={event_ref}"
        f":fade_in_seconds={in_wire}:fade_out_seconds={out_wire}:fade_curve_shape=linear:token={token}"
    )
    result: dict[str, Any] = {"event_id": f"{project.id}.{event_ref}", "status": "incomplete"}
    try:
        reply, kept = _p0_write(session, project, wire, _FADES_RETAIN, "audio_fades_request_id", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"]) if reply.get("id") is not None else None
    after = reply.get("after")
    if isinstance(after, dict):
        clean_after = dict(after)
        clean_after.pop("state_token", None)
        result["after"] = clean_after
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("changed") is False:
        result["status"] = "no_change"
        return result

    undone: dict[str, Any] = {}
    ok, retain_id, err = _settle_p0_audio_receipt(
        session,
        project,
        reply,
        req_field="audio_fades_request_id",
        retain_op=_FADES_RETAIN,
        undo_op=_FADES_UNDO,
        undo_reply=undone,
        kept=kept,
    )
    if retain_id is not None:
        result["retain_request_id"] = retain_id
    if not ok:
        result["error"] = err
        if undone:
            result["undo_request_id"] = str(undone.get("id"))
            result["undone"] = undone.get("ok") is True and undone.get("whole_frame_restored") is True
            if result["undone"]:
                result["note"] = ("Cubase could not verify this fade change, so it was undone: the event is exactly as "
                                  "before. Re-read it with audio_event_read before retrying.")
        return result
    result["status"] = "applied"
    return result


def create_audio_crossfade(
    session: MailboxSession,
    project: Project,
    left_path: list[int],
    left_ref: str,
    right_path: list[int],
    right_ref: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Create a native crossfade across two strictly partially overlapping audio events on the same track (f994+)."""
    if left_ref == right_ref or not _HANDLE.fullmatch(left_ref) or not _HANDLE.fullmatch(right_ref):
        raise ValueError("Provide two distinct valid audio event references.")

    left = read_audio_event(session, project, left_path, left_ref, require_edit_token=True)
    right = read_audio_event(session, project, right_path, right_ref, require_edit_token=True)
    if not (left["project_start_seconds"] < right["project_start_seconds"] < left["project_end_seconds"] < right["project_end_seconds"]):
        raise ValueError(
            "Crossfade requires strict partial overlap on the same track: left.start < right.start < left.end < right.end."
        )
    wire = (
        f"{_XFADE_CREATE}:{project.wire}:left_event_id={left_ref}:right_event_id={right_ref}"
        f":left_token={left['state_token']}:right_token={right['state_token']}"
    )
    result: dict[str, Any] = {
        "left_event_id": left["id"],
        "right_event_id": right["id"],
        "status": "incomplete",
    }
    try:
        reply, kept = _p0_write(session, project, wire, _XFADE_RETAIN, "audio_crossfade_request_id", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"]) if reply.get("id") is not None else None
    if type(reply.get("overlap_seconds")) in (int, float):
        result["overlap_seconds"] = float(reply["overlap_seconds"])
    if isinstance(reply.get("after"), dict):
        result["after"] = reply["after"]

    ok, retain_id, err = _settle_p0_audio_receipt(
        session,
        project,
        reply,
        req_field="audio_crossfade_request_id",
        retain_op=_XFADE_RETAIN,
        undo_op=_XFADE_UNDO,
        kept=kept,
    )
    if retain_id is not None:
        result["retain_request_id"] = retain_id
    if not ok:
        result["error"] = err
        return result
    result["status"] = "applied"
    return result


def _copy_model_refusal(reply: dict, result: dict[str, Any]) -> None:
    for key in ("volume_model_check", "volume_model_flags"):
        if isinstance(reply.get(key), str):
            result[key] = reply[key]


# Deploy 33 (build 32): Duplicate/Split copy fades, lock/group bits, snap and custom attributes (reply "carried");
# the old fade refusals are gone. What is left about the source itself:
PAYLOAD_REFUSAL = "source_payload_unreadable_or_time_stretched_or_not_sample_domain"
CUT_OUTSIDE = "cut_must_be_at_least_point_0001_project_seconds_inside_qualified_audio_event"
MAX_POSITIONS_PER_EXCHANGE = 16  # legacy bridge command/position buffer
_DUPLICATE_PAGE = 512  # native receipt / host-turn work
# D94 standalone duplicate isn't a dynamic prefix in mailbox_operation_read.h.
# BRIDGE_OP_BUFFER includes NUL. The scanner reads the request ID separately.
_DUPLICATE_WIRE_BYTES = 8192 - 1
_WIRE_TOO_LONG = "operation_too_long_or_extra_token"


def duplicate_batch_size(project: Project) -> int:
    caps = getattr(project, "capabilities", ()) or ()
    return _DUPLICATE_PAGE if "audio_duplicate_batch_v2" in caps else MAX_POSITIONS_PER_EXCHANGE


_MODEL_REFUSALS = (
    "source_audio_duplicate_requires_exact_owned_empty_volume_curve_model",
    "source_audio_split_requires_exact_owned_empty_volume_curve_model",
)


def explain_audio_edit_refusal(result: dict[str, Any], action: str) -> dict[str, Any]:
    """Attach a plain-language, actionable `user_message` to a refused Duplicate/Split (nothing was changed)."""
    error = str(result.get("error") or "")
    if result.get("status") == "applied" or not error:
        return result
    verb = "duplicate" if action == "duplicate" else "split"
    message = None
    if error in _MODEL_REFUSALS:
        check = result.get("volume_model_check")
        if check == "model_point_list":
            message = (f"Cannot {verb} this event: it carries a drawn volume envelope (curve points). Nothing was "
                       f"changed. Remove the envelope in Cubase, or {verb} it in Cubase directly.")
        else:
            message = (f"Cannot {verb} this event: its internal volume-curve state ({check or 'unknown'}, flags "
                       f"0x{result.get('volume_model_flags') or '?'}) is not one this tool has verified yet (typical for "
                       "recorded events or events from a project reopened from disk). Nothing was changed; "
                       f"{verb} it in Cubase directly and report this event to the tool maintainer.")
    elif error == PAYLOAD_REFUSAL:
        message = (f"Cannot {verb} this event here: it is time-stretched/warped or its audio could not be read. Nothing "
                   f"was changed; {verb} it in Cubase directly.")
    elif _WIRE_TOO_LONG in error:
        message = ("The bridge refused the request length or found an extra command token "
                   f"({_WIRE_TOO_LONG})." + (" This page was not executed." if result.get("executed") is False else ""))
    elif "stale" in error or "token" in error:
        message = "The event changed since it was read. Nothing was changed; read it again and retry once."
    if message:
        result["user_message"] = message
    return result


def duplicate_audio_event(
    session: MailboxSession,
    project: Project,
    event_path: list[int],
    event_ref: str,
    position_seconds: float | list[float],
    checkpoint: Callable[[], None] | None = None,
    *,
    alone: bool = False,
) -> dict[str, Any]:
    """Duplicate one audio event onto the same track at one or more positions in ONE native exchange
    (build 32: one Submit, one Cubase undo step for all copies; fades/lock/group/snap are copied and reported as
    "carried"). Copies that overlap or stack on other events are made and reported (overlaps), never refused."""
    if not _HANDLE.fullmatch(event_ref):
        raise ValueError("Invalid audio event reference.")
    positions = [float(v) for v in (position_seconds if isinstance(position_seconds, (list, tuple)) else [position_seconds])]
    size = duplicate_batch_size(project)
    if not positions or len(positions) > size:
        raise ValueError(f"Give 1..{size} positions per native duplicate.")
    if any(not math.isfinite(v) or not 0.0 <= v <= 1_000_000.0 for v in positions):
        raise ValueError("position_seconds must be finite and in [0, 1000000].")

    peers: list[dict[str, Any]] = []
    detail = read_audio_event(session, project, event_path, event_ref, require_edit_token=True, peers=peers)
    try:
        reply, kept = _p0_write(session, project, _dup_wire(project, event_ref, positions, detail), _DUP_RETAIN,
                                "audio_duplicate_request_id", checkpoint, alone=alone)
    except BridgeError as exc:
        reply, kept = exc, None
    return _dup_result(session, project, event_path, detail, peers, positions, reply, kept)


def _dup_wire(project: Project, event_ref: str, positions: list[float], detail: dict[str, Any]) -> str:
    return (f"{_DUP_CREATE}:{project.wire}:event_id={event_ref}"
            f":position_seconds={','.join(f'{v:.17g}' for v in positions)}:token={detail['state_token']}")


def duplicate_pages(project: Project, event_ref: str, positions: list[float]) -> list[list[float]]:
    """Bound each standalone command by its actual ASCII bytes, never quantizing the target times.

    Even when a transaction is requested, pages can fall back to standalone delivery.
    The event token is always 64 hex digits but its actual value is read just in time.
    """
    count = duplicate_batch_size(project)
    if count == MAX_POSITIONS_PER_EXCHANGE:
        return [positions[i:i+count] for i in range(0, len(positions), count)]
    fixed = len(_dup_wire(project, event_ref, [], {"state_token": "0"*64}).encode("ascii"))
    pages, page = [], []
    used = fixed
    for position in positions:
        width = len(f"{float(position):.17g}")
        if page and (len(page) == count or used + 1 + width > _DUPLICATE_WIRE_BYTES):
            pages.append(page)
            page, used = [], fixed
        used += width + bool(page)  # one comma between positions
        page.append(position)
    if page:
        pages.append(page)
    return pages


def duplicate_audio_event_chunks(
    session: MailboxSession,
    project: Project,
    event_path: list[int],
    event_ref: str,
    chunks: list[list[float]],
    checkpoint: Callable[[], None] | None = None,
) -> list[dict[str, Any]]:
    """Several pages of copies in ONE transaction (bridge with transactions): one Duplicate op per page,
    each with its receipt retain, each waiting for the previous one; one History entry for all of them. A refused
    chunk rolls the whole call back (nothing stays). Returns one result per chunk, as duplicate_audio_event."""
    if not _HANDLE.fullmatch(event_ref):
        raise ValueError("Invalid audio event reference.")
    size = duplicate_batch_size(project)
    for chunk in chunks:
        if not chunk or len(chunk) > size or any(
                not math.isfinite(v) or not 0.0 <= v <= 1_000_000.0 for v in chunk):
            raise ValueError(f"Each chunk takes 1..{size} finite positions in [0, 1000000].")
    peers: list[dict[str, Any]] = []
    detail = read_audio_event(session, project, event_path, event_ref, require_edit_token=True, peers=peers)
    queued: list[tuple[list[float], Any, Any, dict[str, Any] | None, dict[str, Any]]] = []
    prev = None
    for chunk in chunks:
        try:
            reply = txn.queued_write(session, _dup_wire(project, event_ref, chunk, detail), checkpoint, after=prev)
        except BridgeError as exc:
            reply = exc
        if not (isinstance(reply, txn.LazyReply) and reply.pending):
            # DeepSeek d4: this chunk already ran on its own (no queue, or something read the reply at once). Its
            # receipt must be settled before the next chunk, or Cubase refuses that one
            # (fresh_active_project_and_empty_mutation_receipts_required) and the call strands the first copies.
            res = _dup_result(session, project, event_path, detail, peers, chunk, reply, None)
            res["ran_alone"] = True
            queued.append((chunk, None, None, res, detail))
            prev = None
            if res.get("status") != "applied":
                break
            if len(queued) < len(chunks):
                peers = []
                detail = read_audio_event(session, project, event_path, event_ref, require_edit_token=True, peers=peers)
            continue
        kept = txn.pre_retain(session, reply, lambda f: (
            f"{_DUP_RETAIN}:{project.wire}:expected_entry={f('owned_entry')}"
            f":expected_request_id={f('audio_duplicate_request_id')}"))
        queued.append((chunk, reply, kept, None, detail))
        prev = reply
    results = []
    for chunk, reply, kept, done, seen in queued:
        if done is not None:
            results.append(done)
            continue
        try:
            txn.force(reply)
        except BridgeError as exc:
            reply, kept = exc, None
        results.append(_dup_result(session, project, event_path, seen, peers, chunk, reply, kept))
    return results


_DUP_ACK = "acknowledge_unverified_audio_event_duplicate"
# Build 44: copies that start exactly where another event on the track starts make Cubase re-stack the two; the native
# effect check then fails with `detached_payload` although every copy is there (DeepSeek d3 repro, 2026-12-08).
_READ_BACK_PREDICATES = ("detached_payload",)


def _settle_dup_by_read_back(session: MailboxSession, project: Project, event_path: list[int], event_ref: str,
                             peers: list[dict[str, Any]], positions: list[float], reply: dict[str, Any],
                             kept: Any, why: list[str] | None = None) -> dict[str, Any] | None:
    """Settle an unverified native duplicate by reading the track back (Python side, build 44).

    Only when Cubase submitted the edit, owns exactly one History entry for it (still the undo top), the frame was
    complete and stable, and the receipt is preserved. The copies count as made when the track holds exactly
    len(positions) new events, one at each requested start (1 us), each with the source's clip, offset and length,
    and every event that was there before is unchanged. Then the unverified receipt is acknowledged (kept, released)
    and the new ids are returned in requested order; otherwise None (the caller undoes as before; `why` says why)."""
    why = why if why is not None else []
    diagnostics = reply.get("effect_diagnostics") if isinstance(reply.get("effect_diagnostics"), dict) else {}
    entry, request = reply.get("owned_entry"), reply.get("audio_duplicate_request_id")
    pre = [("submitted", reply.get("submitted") is True), ("native_history_owned", reply.get("native_history_owned") is True),
           ("complete_and_stable_after", reply.get("complete_and_stable_after") is True),
           ("receipt_preserved", reply.get("receipt_preserved") is True),
           ("predicate", diagnostics.get("failed_predicate") in _READ_BACK_PREDICATES),
           ("owned_entry", isinstance(entry, str) and bool(_HANDLE.fullmatch(entry))),
           ("request_id", type(request) is int and request == reply.get("id")),
           ("not_retained", not txn.retained(kept)), ("not_rolled_back", not txn.rolled_back(reply)),
           ("ack_op", project.supports(_DUP_ACK))]
    failed = [k for k, ok in pre if not ok]
    if failed:
        why.append("precondition " + ",".join(failed))
        return None
    geom_reply, geom, tops = None, None, None
    for attempt in range(4):
        # Regress d2h: right after Cubase re-stacks equal-start events the frame can be unstable for a moment; re-read.
        if attempt:
            time.sleep((0.2, 0.5, 1.0)[attempt - 1])
        try:
            geom_reply, items = txn.read_items(session, [
                f"inspect_audio_event_geometry:{_event_wire(project, event_path, event_ref)}",
                "inspect_project_history_tops"])
        except BridgeError as exc:
            why.append(f"read-back failed: {exc}")
            return None
        if not items or len(items) != 2:
            why.append("read-back incomplete")
            return None
        geom, tops = items
        if isinstance(geom, dict) and ((geom.get("ok") is True and geom.get("two_complete_snapshots_stable") is not True)
                                       or geom.get("error") == "stable_complete_typed_Audio_project_frame_required"):
            continue
        break
    if not isinstance(tops, dict) or tops.get("ok") is False or tops.get("undo_entry") != entry:
        why.append(f"History top moved (top {tops.get('undo_entry') if isinstance(tops, dict) else None}, owned {entry})")
        return None
    if (not isinstance(geom, dict) or geom.get("ok") is not True or geom.get("two_complete_snapshots_stable") is not True
            or not isinstance(geom.get("all_Audio_events"), list)):
        why.append("geometry read-back " + (f"ok={geom.get('ok')} stable={geom.get('two_complete_snapshots_stable')} "
                                            f"error={geom.get('error')} events={type(geom.get('all_Audio_events')).__name__}"
                                            if isinstance(geom, dict) else repr(geom)[:80]))
        return None
    container = list(event_path[:-1])

    def mine(rows: list[Any]) -> dict[str, dict[str, Any]]:
        return {r["event_id"]: r for r in rows if isinstance(r, dict) and isinstance(r.get("event_id"), str)
                and isinstance(r.get("event_path"), list) and list(r["event_path"][:-1]) == container}

    before, after = mine(peers), mine(geom["all_Audio_events"])
    source = before.get(event_ref)
    if source is None or event_ref not in after:
        why.append("source event not found before/after")
        return None
    geometry = ("project_start_seconds", "project_end_seconds", "native_offset_raw", "native_length_raw", "source_clip")

    def same(a: Any, b: Any) -> bool:
        if type(a) in (int, float) and type(b) in (int, float):
            return abs(float(a) - float(b)) <= 1e-6 * max(1.0, abs(float(a)))
        return a == b

    changed = sorted(k for k in before if k not in after or any(not same(before[k].get(f), after[k].get(f)) for f in geometry))
    if changed:
        why.append(f"events that were there changed: {changed[:4]}")
        return None
    new = sorted((r for k, r in after.items() if k not in before), key=lambda r: float(r.get("project_start_seconds", -1)))
    want = sorted(positions)
    length = float(source["project_end_seconds"]) - float(source["project_start_seconds"])
    if len(new) != len(want):
        why.append(f"{len(new)} new events, {len(want)} asked")
        return None
    for row, pos in zip(new, want):
        start, end = row.get("project_start_seconds"), row.get("project_end_seconds")
        if (type(start) not in (int, float) or type(end) not in (int, float)
                or abs(float(start) - pos) > SAME_START_TOLERANCE_SECONDS
                or abs((float(end) - float(start)) - length) > SAME_START_TOLERANCE_SECONDS
                or any(not same(row.get(f), source.get(f)) for f in ("native_offset_raw", "native_length_raw", "source_clip"))):
            why.append(f"copy at {start} does not match the request {pos} / the source")
            return None
    try:
        ack = session.call(f"{_DUP_ACK}:{project.wire}:expected_request_id={request}", writes=True)
    except BridgeError as exc:
        why.append(f"acknowledge failed: {exc}")
        return None
    if not isinstance(ack, dict) or ack.get("ok") is not True or ack.get("receipt_released") is not True:
        why.append(f"acknowledge refused: {ack.get('error') if isinstance(ack, dict) else ack}")
        return None
    by_pos: dict[float, list[str]] = {}
    for row, pos in zip(new, want):
        by_pos.setdefault(pos, []).append(row["event_id"])
    ordered = [by_pos[p].pop(0) for p in positions]
    stacked = sorted({h["event_ref"] for p in positions
                      for h in overlapping_events(list(before.values()), event_path, p, None) if h["same_start"]})
    return {"refs": ordered, "acknowledge_request_id": str(ack.get("id")) if ack.get("id") is not None else None,
            "geometry_request_id": str(geom_reply.get("id")) if isinstance(geom_reply, dict) and geom_reply.get("id") is not None else None,
            "native_predicate": diagnostics.get("failed_predicate"), "stacked_on": stacked}


def _dup_result(session: MailboxSession, project: Project, event_path: list[int], detail: dict[str, Any],
                peers: list[dict[str, Any]], positions: list[float], reply: Any, kept: Any) -> dict[str, Any]:
    result: dict[str, Any] = {
        "source_event_id": detail["id"],
        "requested_seconds": positions[0] if len(positions) == 1 else positions,
        "new_event_id": None,
        "status": "incomplete",
    }
    if isinstance(reply, BridgeError):
        result.update(request_id=str(reply.request_id) if reply.request_id is not None else None, error=str(reply),
                      outcome=reply.outcome, result_unknown=reply.outcome == "unknown")
        if reply.pending_batch:
            result["pending_batch"] = reply.pending_batch
        return result

    result["request_id"] = str(reply["id"]) if reply.get("id") is not None else None
    if txn.outcome_unknown(reply):
        result["result_unknown"] = True
    elif (reply.get("executed") is False and reply.get("ok") is False
          and reply.get("error") == _WIRE_TOO_LONG and reply.get("submitted") is not True):
        result.update(status="refused", error=_WIRE_TOO_LONG, executed=False,
                      outcome="not_submitted", automatic_retry_allowed=False)
        return result
    elif reply.get("submitted") is False and reply.get("ok") is False:
        result["outcome"] = "not_submitted"
    _copy_model_refusal(reply, result)
    if isinstance(reply.get("duplicate_timing_ms"), dict):
        result["duplicate_timing_ms"] = reply["duplicate_timing_ms"]
    refs = reply.get("new_event_refs") if isinstance(reply.get("new_event_refs"), list) else [reply.get("new_event_ref")]
    ids = [f"{project.id}.{r}" if isinstance(r, str) and _HANDLE.fullmatch(r) else None for r in refs]
    result["new_event_id"] = ids[0] if ids else None
    if len(positions) > 1:
        result["new_event_ids"] = ids
    if isinstance(reply.get("carried"), list):
        result["carried"] = reply["carried"] if len(positions) > 1 else (reply["carried"] or [None])[0]
    after = reply.get("after")
    if isinstance(after, dict):
        result["project_start_seconds"] = after.get("project_start_seconds")
        result["project_end_seconds"] = after.get("project_end_seconds")

    if txn.rolled_back(reply):
        result["rolled_back"] = True
    diag = reply.get("effect_diagnostics") if isinstance(reply.get("effect_diagnostics"), dict) else {}
    if diag.get("failed_predicate"):
        result["native_unverified_predicate"] = diag["failed_predicate"]
    settled = None
    if reply.get("effect_verified") is not True and not txn.outcome_unknown(reply):
        why: list[str] = []
        settled = _settle_dup_by_read_back(session, project, event_path, detail["id"].rpartition(".")[2], peers,
                                           positions, reply, kept, why)
        if settled is None and why and result.get("native_unverified_predicate") in _READ_BACK_PREDICATES:
            result["read_back_not_settled"] = "; ".join(why)[:400]
    if settled is not None:
        ids = [f"{project.id}.{r}" for r in settled["refs"]]
        result.pop("error", None)
        result.update(new_event_id=ids[0], status="applied", verified_by="content_read_back",
                      native_effect_verified=False, native_predicate=settled["native_predicate"],
                      acknowledge_request_id=settled["acknowledge_request_id"],
                      note=("Cubase made every copy; its own check could not confirm the copies that start exactly where "
                            "another event starts (Cubase re-stacks the two), so the track was read back: each copy is at "
                            "its requested start with the source's clip, offset and length, nothing else changed. "
                            "One Cubase undo step removes all copies."))
        if len(positions) > 1:
            result["new_event_ids"] = ids
        if settled["stacked_on"]:
            result["stacked_on"] = [f"{project.id}.{r}" for r in settled["stacked_on"]]
        length = float(detail["project_end_seconds"]) - float(detail["project_start_seconds"])
        hits: list[dict[str, Any]] = []
        for v in positions:
            hits += [h for h in overlapping_events(peers, event_path, v, v + length) if h not in hits]
        if hits:
            result.update(_overlap_note(project, hits, "The copy" if len(positions) == 1 else "The copies"))
        return result

    undone: dict[str, Any] = {}
    ok, retain_id, err = _settle_p0_audio_receipt(
        session, project, reply, req_field="audio_duplicate_request_id", retain_op=_DUP_RETAIN, undo_op=_DUP_UNDO,
        undo_reply=undone,
        kept=kept,
    )
    if retain_id is not None:
        result["retain_request_id"] = retain_id
    length = float(detail["project_end_seconds"]) - float(detail["project_start_seconds"])
    hits: list[dict[str, Any]] = []
    for v in positions:
        hits += [h for h in overlapping_events(peers, event_path, v, v + length) if h not in hits]
    if not ok:
        result["error"] = err
        diagnostics = reply.get("effect_diagnostics") if isinstance(reply.get("effect_diagnostics"), dict) else {}
        if (diagnostics.get("payload_differences") == ["start_mode"] and undone.get("ok") is True
                and undone.get("whole_frame_restored") is True):
            # Cubase made the copy, but stacked on an event with the same start it re-orders them; the bridge cannot
            # verify that order yet and undid the copy (build-34 ask).
            result.update(status="refused", changed=False, native_attempt_undone=True,
                          undo_request_id=str(undone.get("id")) if undone.get("id") is not None else None,
                          user_message=("Cubase made the copy, but it starts exactly where another event on this track "
                                        "starts; the bridge cannot verify how Cubase stacks the two yet, so the copy was "
                                        "undone and nothing was changed. Use a position at least one tick later."))
        return result
    result["status"] = "applied"
    if hits:
        result.update(_overlap_note(project, hits, "The copy" if len(positions) == 1 else "The copies"))
    return result


def _overlapped(detail: dict[str, Any], peers: list[dict[str, Any]], event_ref: str) -> bool:
    """True when another Audio event of the geometry snapshot (its all_Audio_events rows) overlaps this one: a
    crossfade needs an overlap, so only then is the event's fade state read (one exchange)."""
    if not peers:
        return False
    start, end = detail["project_start_seconds"], detail["project_end_seconds"]
    for row in peers:
        try:
            if row.get("event_id") != event_ref and float(row["project_start_seconds"]) < end and float(row["project_end_seconds"]) > start:
                return True
        except (KeyError, TypeError, ValueError):
            return True
    return False


def split_audio_event(
    session: MailboxSession,
    project: Project,
    event_path: list[int],
    event_ref: str,
    position_seconds: float,
    checkpoint: Callable[[], None] | None = None,
    *,
    grid_tempo_reader: Callable[[], tuple[Any, Any]] | None = None,
) -> dict[str, Any]:
    """Split a plain unlocked sample-domain audio event at position_seconds into left & right events (f994+)."""
    if not _HANDLE.fullmatch(event_ref):
        raise ValueError("Invalid audio event reference.")
    if not math.isfinite(position_seconds) or not 0.0 <= position_seconds <= 1_000_000.0:
        raise ValueError("position_seconds must be finite and in [0, 1000000].")

    peers: list[dict[str, Any]] = []
    detail = read_audio_event(session, project, event_path, event_ref, require_edit_token=True, peers=peers)
    # Live d49 settle: splitting an event that is linked into a crossfade makes Cubase change the partner too; the
    # native split then ends unverified and its undo does not restore the exact frame, leaving a receipt that only
    # closing the project releases. Refused here before anything is written, as audio_events_delete does.
    if project.supports(_FADES_INSPECT) and _overlapped(detail, peers, event_ref):
        try:
            fades = read_audio_event_fades(session, project, event_ref)
        except BridgeError:
            fades = {}
        if fades.get("crossfade_linked") is True:
            raise ValueError(
                f"Nothing was split: audio event {project.id}.{event_ref} is part of a crossfade, and splitting a "
                "crossfaded event cannot be verified by the bridge (Cubase also changes the other event of the "
                "crossfade). Remove the crossfade first (in Cubase: select the events, Audio > Remove Fades), or split "
                "it in Cubase itself; then re-read with arrangement_read and retry audio_event_edit(action='split').")


    wire = (
        f"{_SPLIT_CREATE}:{project.wire}:event_id={event_ref}"
        f":position_seconds={float(position_seconds):.17g}:token={detail['state_token']}"
    )
    result: dict[str, Any] = {
        "source_event_id": detail["id"],
        "cut_seconds": float(position_seconds),
        "left_event_id": None,
        "right_event_id": None,
        "status": "incomplete",
    }
    try:
        reply, kept = _p0_write(session, project, wire, _SPLIT_RETAIN, "audio_split_request_id", checkpoint)
    except PreWriteRefusal as exc:
        if exc.code != CUT_OUTSIDE:
            raise
        # Cubase's own range check (deploy 33: no Python pre-check); name the numbers in both BBT and seconds (d11).
        bbt_note = ""
        if grid_tempo_reader is not None:
            try:
                from ..musical_notation import format_tick_position
                grid, tempo = grid_tempo_reader()
                if grid is not None and tempo is not None:
                    s_bbt = format_tick_position(grid, tempo.seconds_to_tick(float(detail["project_start_seconds"])))["formatted"]
                    e_bbt = format_tick_position(grid, tempo.seconds_to_tick(float(detail["project_end_seconds"])))["formatted"]
                    c_bbt = format_tick_position(grid, tempo.seconds_to_tick(float(position_seconds)))["formatted"]
                    bbt_note = f" (musical: cut {c_bbt}, event spans {s_bbt} .. {e_bbt})"
            except Exception:  # noqa: BLE001
                pass
        raise ValueError(f"Nothing was written: the split position ({position_seconds:.4f} s) is not inside the "
                         f"audio event ({detail['project_start_seconds']:.4f} s .. {detail['project_end_seconds']:.4f} s"
                         f"{bbt_note}; it must be at least 0.0001 s inside). Pick a position between them (positions "
                         "count 480 ticks per beat, so '13:2:480' is '13:3').") from exc
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"]) if reply.get("id") is not None else None
    _copy_model_refusal(reply, result)
    for key in ("carried", "source_lock_or_group_bits", "other_events_changed", "cubase_made_no_change"):
        if key in reply:
            result[key] = reply[key]
    left_ref = reply.get("left_event_ref")
    right_ref = reply.get("right_event_ref")
    if isinstance(left_ref, str) and _HANDLE.fullmatch(left_ref):
        result["left_event_id"] = f"{project.id}.{left_ref}"
    if isinstance(right_ref, str) and _HANDLE.fullmatch(right_ref):
        result["right_event_id"] = f"{project.id}.{right_ref}"
    after = reply.get("after")
    if isinstance(after, dict):
        result["left"] = {
            "id": result["left_event_id"],
            "project_start_seconds": (after.get("left") or {}).get("project_start_seconds"),
            "project_end_seconds": (after.get("left") or {}).get("project_end_seconds"),
        }
        result["right"] = {
            "id": result["right_event_id"],
            "project_start_seconds": (after.get("right") or {}).get("project_start_seconds"),
            "project_end_seconds": (after.get("right") or {}).get("project_end_seconds"),
        }

    ok, retain_id, err = _settle_p0_audio_receipt(
        session,
        project,
        reply,
        req_field="audio_split_request_id",
        retain_op=_SPLIT_RETAIN,
        undo_op=_SPLIT_UNDO,
        kept=kept,
    )
    if retain_id is not None:
        result["retain_request_id"] = retain_id
    if not ok:
        result["error"] = err
        return result
    result["status"] = "applied"
    return result
