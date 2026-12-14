"""Extended transport, markers (legacy slots + f994+ native Marker Tracks CRUD), history, Undo/Redo, and MIDI routing."""

from __future__ import annotations

from collections.abc import Callable
from math import isfinite
import re
from time import monotonic, sleep
from typing import TYPE_CHECKING, Any, Literal, NotRequired, TypedDict
from urllib.parse import quote

from ..core import transaction as txn
from ..core.mailbox import BridgeError, MailboxSession
from ..core.transport import TransportResult, _read as read_native_transport, transport as core_transport

if TYPE_CHECKING:
    from ..core.host import Project

ExtendedTransportAction = Literal[
    "status",
    "play",
    "stop",
    "return_to_zero",
    "step_bar_forward",
    "step_bar_back",
    "goto_end",
    "to_left_locator",
    "to_right_locator",
    "locate_next_marker",
    "locate_prev_marker",
    "locate_marker",
    "toggle_cycle",
    "toggle_metronome",
]
DirectTransportAction = Literal["set_position", "set_locators"]
MarkerType = Literal["position", "cycle"]

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_INSPECT_TRANSPORT_POSITIONS = "inspect_native_transport_positions"
_MARKER_SETTLE_TOLERANCE = 1e-6
_MARKER_CRUD_OPS = ("inspect_marker_tracks", "create_marker", "edit_marker", "delete_marker", "retain_marker_edit", "undo_marker_edit")

# Verified non-modal Transport commands allowed by command_dispatch.inc.
_DISPATCH_TRANSPORT: dict[str, tuple[str, str, bool]] = {
    # action -> (category, command, expects_cursor_move)
    "step_bar_forward": ("Transport", "Step Bar", True),
    "step_bar_back": ("Transport", "Step Back Bar", True),
    "goto_end": ("Transport", "Goto End", True),
    "to_left_locator": ("Transport", "To Left Locator", True),
    "to_right_locator": ("Transport", "To Right Locator", True),
    "locate_next_marker": ("Transport", "Locate Next Marker", True),
    "locate_prev_marker": ("Transport", "Locate Previous Marker", True),
    "toggle_cycle": ("Transport", "Cycle", False),
    "toggle_metronome": ("Transport", "Metronome On", False),
}


class ExtendedTransportResult(TypedDict):
    action: str
    status: Literal["observed", "unchanged", "applied", "queued", "unconfirmed"]
    playing: bool
    recording: bool
    position_seconds: float
    position: NotRequired[str | None]
    bar: NotRequired[int | None]
    beat: NotRequired[int | None]
    tick: NotRequired[int | float | None]
    bpm: NotRequired[float | None]
    marker_slot: NotRequired[int]
    position_before_seconds: NotRequired[float]
    position_before_request_id: NotRequired[str]
    position_readback_request_id: NotRequired[str]
    request_id: NotRequired[str]
    note: NotRequired[str]
    project_id: NotRequired[str]
    cycle_enabled: NotRequired[bool]
    cycle_before: NotRequired[bool]
    cycle_before_request_id: NotRequired[str]
    cycle_readback_request_id: NotRequired[str]
    metronome_enabled: NotRequired[bool]
    metronome_before: NotRequired[bool]
    metronome_before_request_id: NotRequired[str]
    metronome_readback_request_id: NotRequired[str]


class ProjectHistoryState(TypedDict):
    undo_available: bool
    redo_available: bool
    inhibited_or_active_group: bool


class ProjectUndoRedoResult(TypedDict):
    action: Literal["undo", "redo"]
    status: Literal["applied", "queued", "refused"]
    before: ProjectHistoryState
    after: ProjectHistoryState
    request_id: NotRequired[str]
    error: NotRequired[str]


def supports_marker_tracks_crud(project: Project) -> bool:
    return all(project.supports(op) for op in _MARKER_CRUD_OPS)


def _dispatch_command(
    session: MailboxSession,
    category: str,
    command: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    wire = f"dispatch_command:{quote(category, safe='')}|{quote(command, safe='')}"
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    if reply.get("ok") is not True or reply.get("queued") is not True:
        raise BridgeError(
            reply.get("error") or f"Cubase refused command {category}|{command}.",
            request_id=reply.get("id"),
        )
    return reply


def read_native_transport_positions(session: MailboxSession, project: Project) -> dict[str, Any] | None:
    """Read scoped positions and any available transport flags."""
    if not project.supports(_INSPECT_TRANSPORT_POSITIONS):
        return None
    reply = session.call(f"{_INSPECT_TRANSPORT_POSITIONS}:{project.wire}")
    if reply.get("ok") is not True or not isinstance(reply.get("after"), dict):
        return None
    after = dict(reply["after"])
    if "metronome_enabled" in after:
        try:
            _qualify_transport_snapshot(reply, project, require_flag="metronome_enabled")
        except BridgeError:
            after.pop("metronome_enabled")
    return after


def _qualify_transport_snapshot(
    reply: dict, project: Project, *, require_flag: str | None = None,
) -> tuple[dict, str]:
    after = reply.get("after")
    request_id = reply.get("id")
    if (reply.get("ok") is not True or reply.get("read_only") is not True
            or reply.get("verified") is not True or reply.get("readback_observed") is not True
            or reply.get("submitted") is not False or reply.get("pid") != project.pid
            or reply.get("thread") != project.thread or reply.get("build_id") not in (None, project.build_id)
            or any(key in reply and reply[key] != project.root for key in ("expected_root", "active_root"))
            or type(request_id) is not int or request_id <= 0 or not isinstance(after, dict)
            or any(type(after.get(key)) is not bool for key in ("playing", "recording"))
            or (require_flag is not None and type(after.get(require_flag)) is not bool)
            or type(after.get("position_seconds")) not in (int, float)
            or not isfinite(after["position_seconds"])):
        raise BridgeError(reply.get("error") or "Cubase could not verify transport state on the intended project.",
                          request_id=request_id)
    return after, str(request_id)


def _read_scoped_transport_snapshot(
    session: MailboxSession, project: Project, *, require_flag: str | None = None,
) -> tuple[dict, str]:
    return _qualify_transport_snapshot(
        session.call(f"{_INSPECT_TRANSPORT_POSITIONS}:{project.wire}"), project, require_flag=require_flag,
    )


def _toggle_scoped_transport_flag(
    session: MailboxSession, project: Project, flag: Literal["cycle", "metronome"],
    checkpoint: Callable[[], None] | None,
) -> ExtendedTransportResult:
    action = f"toggle_{flag}"
    field = f"{flag}_enabled"
    category, command, _ = _DISPATCH_TRANSPORT[action]
    before, before_id = _read_scoped_transport_snapshot(session, project, require_flag=field if flag == "cycle" else None)
    enabled = before.get(field)
    if enabled is not None and type(enabled) is not bool:
        raise BridgeError(f"Cubase did not return a valid {flag} flag.", request_id=int(before_id))
    reply = _dispatch_command(session, category, command, checkpoint)
    result: ExtendedTransportResult = {
        "action": action, "status": "queued" if enabled is None else "unconfirmed", "project_id": project.id,
        "request_id": str(reply["id"]), "playing": before["playing"], "recording": before["recording"],
        "position_seconds": before["position_seconds"],
    }
    if enabled is None:
        result["note"] = f"Cubase queued {command}. The active bridge did not report a qualified {flag} state."
        sleep(0.08)
        try:
            after, _ = _read_scoped_transport_snapshot(session, project)
        except BridgeError:
            return result
        result.update(playing=after["playing"], recording=after["recording"], position_seconds=after["position_seconds"])
        return result
    result.update({
        f"{flag}_before": enabled, f"{flag}_before_request_id": before_id,
        "note": (f"Cubase queued {command}. A flip on the original project was not confirmed. "
                 f"Read {flag} state before submitting another toggle."),
    })

    # The native command is queued. Poll the original project's native snapshot
    # only. A read or ownership failure ends verification of this dispatch.
    deadline = monotonic() + 0.6
    for attempt in range(6):
        try:
            after, after_id = _read_scoped_transport_snapshot(session, project, require_flag=field)
        except BridgeError:
            break
        if after_id in (before_id, result["request_id"]):
            break
        result.update({
            "playing": after["playing"], "recording": after["recording"], "position_seconds": after["position_seconds"],
            f"{flag}_readback_request_id": after_id,
        })
        if after["recording"]:
            break
        if after[field] is not enabled:
            result.update({"status": "applied", field: after[field]})
            result.pop("note")
            return result
        if attempt == 5 or monotonic() >= deadline:
            break
        sleep(0.06)
    return result


def _marker_slot_position(session: MailboxSession, project: Project, marker_slot: int) -> float | None:
    if not project.supports("inspect_marker_tracks"):
        return None
    tracks = read_marker_tracks(session, project)["tracks"]
    if len(tracks) != 1:
        return None
    matches = [marker for marker in tracks[0]["markers"]
               if marker.get("type") == "position" and marker.get("marker_id") == marker_slot]
    if len(matches) != 1:
        return None
    seconds = matches[0].get("start_seconds")
    return float(seconds) if type(seconds) in (int, float) and isfinite(seconds) else None


def _confirm_marker_position(
    session: MailboxSession, project: Project, marker_slot: int,
    before: dict, before_id: str, reply: dict,
) -> ExtendedTransportResult:
    position = before["position_seconds"]
    result: ExtendedTransportResult = {
        "action": "locate_marker", "status": "unconfirmed", "project_id": project.id,
        "marker_slot": marker_slot, "request_id": str(reply["id"]),
        "playing": before["playing"], "recording": before["recording"], "position_seconds": position,
        "position_before_seconds": position, "position_before_request_id": before_id,
        "note": ("Cubase could not confirm the marker location on the intended project. "
                 "Read the current transport before dispatching again."),
    }
    outcome = reply.get("outcome")
    verification = reply.get("verify")
    if (reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or reply.get("build_id") not in (None, project.build_id) or reply.get("slot") != marker_slot
            or reply.get("category") != "Transport" or reply.get("commands_executed") is not True
            or reply.get("dispatched") is not True or outcome not in ("landed", "unchanged_at_target")
            or not isinstance(verification, dict) or verification.get("read_back_ok") is not True
            or verification.get("settled") is not True):
        return result

    # The native marker probe can finish before its queued command moves the cursor.
    # Read only the original project's transport and never dispatch again during verification.
    deadline = monotonic() + 0.6
    try:
        for attempt in range(6):
            after, after_id = _read_scoped_transport_snapshot(session, project)
            result.update(playing=after["playing"], recording=after["recording"],
                          position_seconds=after["position_seconds"], position_readback_request_id=after_id)
            if before["playing"] or after["playing"] or after["recording"]:
                return result
            if abs(after["position_seconds"] - position) > _MARKER_SETTLE_TOLERANCE:
                result["status"] = "applied"
                result.pop("note")
                return result
            if attempt == 5 or monotonic() >= deadline:
                break
            sleep(0.06)
        if outcome == "unchanged_at_target":
            target = _marker_slot_position(session, project, marker_slot)
            if (target is not None and abs(target - position) <= _MARKER_SETTLE_TOLERANCE
                    and abs(target - after["position_seconds"]) <= _MARKER_SETTLE_TOLERANCE):
                result["status"] = "unchanged"
                result.pop("note")
    except BridgeError:
        pass
    return result


def set_transport_seconds(
    session: MailboxSession,
    project: Project,
    action: DirectTransportAction,
    *,
    seconds: float | None = None,
    left_seconds: float | None = None,
    right_seconds: float | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    if action == "set_position":
        if seconds is None or not isfinite(seconds) or left_seconds is not None or right_seconds is not None:
            raise ValueError("set_position requires just one finite seconds value.")
        operation, fields = "set_transport_position", f"seconds={seconds:.17g}"
    else:
        if (
            seconds is not None
            or left_seconds is None
            or right_seconds is None
            or not isfinite(left_seconds)
            or not isfinite(right_seconds)
            or left_seconds > right_seconds
        ):
            raise ValueError("set_locators requires finite seconds with left_seconds <= right_seconds.")
        operation, fields = "set_transport_locators", f"left_seconds={left_seconds:.17g}:right_seconds={right_seconds:.17g}"
    command = f"{operation}:{project.wire}:{fields}"
    try:
        reply = session.call(command, writes=True, checkpoint=checkpoint)
    except BridgeError as error:
        return {
            "action": action,
            "project_id": project.id,
            "status": "unconfirmed" if error.outcome == "unknown" else "refused",
            "request_id": str(error.request_id) if error.request_id is not None else None,
            "error": str(error),
        }
    verified = reply.get("ok") is True and reply.get("effect_verified") is True
    submitted = reply.get("submitted") is True
    status = ("applied" if submitted else "unchanged") if verified else ("unconfirmed" if submitted else "refused")
    return {
        "action": action,
        "project_id": project.id,
        "request_id": str(reply["id"]),
        "status": status,
        "effect_verified": verified,
        "before": reply.get("before"),
        "after": reply.get("after"),
        "error": reply.get("error"),
    }


def extended_transport(
    session: MailboxSession,
    action: ExtendedTransportAction,
    *,
    marker_slot: int | None = None,
    checkpoint: Callable[[], None] | None = None,
    expected_root: str | None = None,
    project: Project | None = None,
) -> ExtendedTransportResult:
    """Execute core or extended Transport actions and read back the live transport state."""
    if action in ("toggle_cycle", "toggle_metronome") and project is not None and project.supports(_INSPECT_TRANSPORT_POSITIONS):
        flag = "cycle" if action == "toggle_cycle" else "metronome"
        if expected_root is not None and project.root != expected_root:
            raise BridgeError(f"The {flag} transport scope differs from the intended project.")
        return _toggle_scoped_transport_flag(session, project, flag, checkpoint)
    if action in ("status", "play", "stop", "return_to_zero"):
        core: TransportResult = core_transport(session, action, checkpoint, expected_root=expected_root)
        out: ExtendedTransportResult = {
            "action": core["action"],
            "status": core["status"],
            "playing": core["playing"],
            "recording": core["recording"],
            "position_seconds": core["position_seconds"],
        }
        if "request_id" in core:
            out["request_id"] = core["request_id"]
        if "reason" in core:
            out["note"] = core["reason"]
        return out

    if action == "locate_marker":
        if type(marker_slot) is not int or not 1 <= marker_slot <= 9:
            raise ValueError("action='locate_marker' requires marker_slot from 1 to 9.")
        if project is not None and project.supports(_INSPECT_TRANSPORT_POSITIONS):
            if expected_root is not None and project.root != expected_root:
                raise BridgeError("The marker transport scope differs from the intended project.")
            baseline = _read_scoped_transport_snapshot(session, project)
        else:
            baseline = None
        reply = session.call(f"marker_locate:slot={marker_slot}", writes=True, checkpoint=checkpoint)
        if reply.get("ok") is not True:
            raise BridgeError(reply.get("error") or f"Could not locate marker slot {marker_slot}.", request_id=reply.get("id"))
        if baseline is not None and project is not None:
            before, before_id = baseline
            return _confirm_marker_position(session, project, marker_slot, before, before_id, reply)
        state = read_native_transport(session)
        outcome = reply.get("outcome")
        status: Literal["applied", "unchanged", "unconfirmed"] = (
            "applied" if outcome == "landed" else "unchanged" if outcome == "unchanged_at_target" else "unconfirmed"
        )
        res: ExtendedTransportResult = {
            "action": action,
            "status": status,
            "playing": state["playing"],
            "recording": state["recording"],
            "position_seconds": state["position_seconds"],
            "marker_slot": marker_slot,
            "request_id": str(reply["id"]),
        }
        if outcome not in ("landed", "unchanged_at_target"):
            res["note"] = f"Marker slot {marker_slot} outcome: {outcome}."
        return res

    if action not in _DISPATCH_TRANSPORT:
        raise ValueError(f"Unsupported transport action: {action!r}.")

    cat, cmd, expects_move = _DISPATCH_TRANSPORT[action]
    before = read_native_transport(session)
    reply = _dispatch_command(session, cat, cmd, checkpoint)
    after = before
    if expects_move:
        deadline = monotonic() + 0.6
        while monotonic() < deadline:
            sleep(0.05)
            after = read_native_transport(session)
            if abs(after["position_seconds"] - before["position_seconds"]) > 1e-6:
                break
        status_out: Literal["applied", "queued", "unchanged"] = (
            "applied" if abs(after["position_seconds"] - before["position_seconds"]) > 1e-6 else "queued"
        )
    else:
        sleep(0.08)
        after = read_native_transport(session)
        status_out = "queued"
    res = {
        "action": action,
        "status": status_out,
        "playing": after["playing"],
        "recording": after["recording"],
        "position_seconds": after["position_seconds"],
        "request_id": str(reply["id"]),
    }
    if not expects_move:
        res["note"] = f"Dispatched {cat}|{cmd}. This command has no qualified native toggle readback on the active bridge."
    return res


def read_markers(session: MailboxSession) -> dict:
    """Read enabled marker slots (1..9) and cycle marker command availability."""
    markers = session.call("inspect_markers")
    if markers.get("ok") is not True:
        raise BridgeError(markers.get("error") or "Cubase could not inspect markers.", request_id=markers.get("id"))
    cycle = session.call("inspect_cycle_markers")
    slots = [
        {"slot": p["slot"], "command": p["command"], "enabled": bool(p.get("enabled"))}
        for p in markers.get("probes") or []
        if isinstance(p, dict) and p.get("kind") == "slot"
    ]
    return {
        "position_seconds": markers.get("position_seconds"),
        "marker_slots": slots,
        "enabled_slot_count": sum(1 for s in slots if s["enabled"]),
        "cycle_markers_enabled_commands": cycle.get("members_enabled") if cycle.get("ok") is True else None,
    }


def read_marker_tracks(session: MailboxSession, project: Project) -> dict[str, Any]:
    """Read native Marker Tracks and all position/cycle markers with exact refs and seconds (f994+)."""
    reply = session.call(f"inspect_marker_tracks:{project.wire}")
    tracks = reply.get("tracks")
    if reply.get("ok") is not True or not isinstance(tracks, list):
        raise BridgeError(
            reply.get("error") or "Cubase could not inspect native marker tracks.",
            request_id=reply.get("id"),
        )
    formatted_tracks: list[dict[str, Any]] = []
    for tr in tracks:
        if not isinstance(tr, dict):
            continue
        tref = tr.get("track_ref")
        t_entry: dict[str, Any] = {
            "track_ref": tref,
            "track_id": f"{project.id}.{tref}" if isinstance(tref, str) else None,
            "name": tr.get("name"),
            "markers": [],
        }
        for mk in tr.get("markers") or []:
            if not isinstance(mk, dict):
                continue
            m_entry = dict(mk)
            eref = mk.get("event_ref")
            if isinstance(eref, str):
                m_entry["id"] = f"{project.id}.{eref}"
            t_entry["markers"].append(m_entry)
        formatted_tracks.append(t_entry)
    return {"project_id": project.id, "tracks": formatted_tracks}


def _encode_marker_desc(description: str) -> str:
    if description == "":
        return "-"
    raw = description.encode("utf-8")
    if b"\x00" in raw:
        raise ValueError("Marker description must not contain NUL bytes.")
    return raw.hex()


def mutate_marker(
    session: MailboxSession,
    project: Project,
    action: Literal["create", "edit", "delete"],
    track_ref: str,
    *,
    event_ref: str | None = None,
    marker_type: MarkerType | None = None,
    start_seconds: float | None = None,
    end_seconds: float | None = None,
    description: str | None = None,
    checkpoint: Callable[[], None] | None = None,
    start_tick: float | None = None,
    end_tick: float | None = None,
) -> dict[str, Any]:
    """Create, edit, or delete a position/cycle marker on a Marker Track and settle its receipt (f994+).

    start_tick / end_tick (project ticks, preferred) are sent natively as start/end_project_native: Cubase maps
    the musical position itself, with no seconds round trip in Python. Seconds are the fallback."""
    op_map = {"create": "create_marker", "edit": "edit_marker", "delete": "delete_marker"}
    native_op = op_map[action]
    if not (project.supports(native_op) and project.supports("retain_marker_edit") and project.supports("undo_marker_edit")):
        raise BridgeError(f"The loaded Cubase bridge does not advertise {native_op} (requires f994+).")
    if not _HANDLE.fullmatch(track_ref):
        raise ValueError(f"Invalid marker track_ref: {track_ref!r}.")

    parts = [f"{native_op}:{project.wire}", f"track_ref={track_ref}"]

    def _endpoint(name: str, seconds: float | None, tick: float | None) -> None:
        if tick is not None:
            if not isfinite(tick) or tick < 0:
                raise ValueError(f"{name} must be a finite project tick >= 0.")
            parts.append(f"{name}_project_native={float(tick):.17g}")
        elif seconds is not None:
            if not isfinite(seconds) or seconds < 0:
                raise ValueError(f"{name}_seconds must be finite and >= 0.")
            parts.append(f"{name}_seconds={float(seconds):.17g}")

    if (start_tick is not None or end_tick is not None) and action != "delete":
        if action == "create":
            if marker_type not in ("position", "cycle"):
                raise ValueError("action='create' requires marker_type='position' or 'cycle'.")
            if start_tick is None and start_seconds is None:
                raise ValueError("action='create' requires a start position.")
            parts.append(f"type={marker_type}")
            if marker_type == "cycle":
                if end_tick is None and end_seconds is None:
                    raise ValueError("Nothing was written: a cycle marker is a range, so it needs end as well as start "
                                     "(e.g. start='1:1', end='3:1' for two bars of 4/4). For a single point use "
                                     "marker_type='position' (no end).")
                if start_tick is not None and end_tick is not None and end_tick <= start_tick:
                    raise ValueError("Nothing was written: a cycle marker needs end after start (e.g. start='1:1', "
                                     "end='3:1').")
            elif end_tick is not None or end_seconds is not None:
                raise ValueError("Position markers must not specify an end.")
        else:
            if not event_ref or not _HANDLE.fullmatch(event_ref):
                raise ValueError("action='edit' requires a valid marker event_ref.")
            parts.append(f"event_ref={event_ref}")
        _endpoint("start", start_seconds, start_tick)
        _endpoint("end", end_seconds, end_tick)
        if description is not None:
            parts.append(f"description_utf8_hex={_encode_marker_desc(description)}")
    elif action == "create":
        if marker_type not in ("position", "cycle"):
            raise ValueError("action='create' requires marker_type='position' or 'cycle'.")
        if start_seconds is None or not isfinite(start_seconds) or start_seconds < 0:
            raise ValueError("action='create' requires finite non-negative start_seconds.")
        parts.append(f"type={marker_type}")
        parts.append(f"start_seconds={float(start_seconds):.17g}")
        if marker_type == "cycle":
            if end_seconds is None or not isfinite(end_seconds) or end_seconds <= start_seconds:
                raise ValueError("Cycle markers require end_seconds > start_seconds.")
            parts.append(f"end_seconds={float(end_seconds):.17g}")
        elif end_seconds is not None:
            raise ValueError("Position markers must not specify end_seconds.")
        if description is not None:
            parts.append(f"description_utf8_hex={_encode_marker_desc(description)}")
    elif action == "edit":
        if not event_ref or not _HANDLE.fullmatch(event_ref):
            raise ValueError("action='edit' requires a valid marker event_ref.")
        if start_seconds is None and end_seconds is None and description is None:
            raise ValueError("action='edit' requires at least one of start_seconds, end_seconds, or description.")
        parts.append(f"event_ref={event_ref}")
        if start_seconds is not None:
            if not isfinite(start_seconds) or start_seconds < 0:
                raise ValueError("start_seconds must be finite and >= 0.")
            parts.append(f"start_seconds={float(start_seconds):.17g}")
        if end_seconds is not None:
            if not isfinite(end_seconds) or end_seconds < 0:
                raise ValueError("end_seconds must be finite and >= 0.")
            parts.append(f"end_seconds={float(end_seconds):.17g}")
        if description is not None:
            parts.append(f"description_utf8_hex={_encode_marker_desc(description)}")
    else:
        if not event_ref or not _HANDLE.fullmatch(event_ref):
            raise ValueError("action='delete' requires a valid marker event_ref.")
        parts.append(f"event_ref={event_ref}")

    wire = ":".join(parts)
    result: dict[str, Any] = {
        "project_id": project.id,
        "action": action,
        "track_id": f"{project.id}.{track_ref}",
        "status": "incomplete",
    }
    try:
        reply, pre = txn.write_with_retain(session, wire, lambda f: f"retain_marker_edit:{project.wire}:mutation_request_id={f('mutation_request_id')}", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = reply["id"]
    result["request_id"] = str(req_id)
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("changed") is False:
        result["status"] = "no_change"
        return result

    # NOTE: p0_marker_edit emits mutation_request_id as integer %llu!
    mut_id = reply.get("mutation_request_id")
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or str(mut_id) != str(req_id)
    ):
        if reply.get("submitted") is True and reply.get("undo_available") is True and mut_id:
            try:
                txn.undo_unless(session, reply, pre, f"undo_marker_edit:{project.wire}:mutation_request_id={mut_id}")
            except BridgeError:
                pass
        result["error"] = reply.get("error") or f"Cubase did not verify marker {action!r}."
        return result

    try:
        kept = txn.retain_now(session, pre, f"retain_marker_edit:{project.wire}:mutation_request_id={mut_id}")
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Marker {action} succeeded (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Marker edit succeeded, but receipt was not released."
        return result
    eref_out = reply.get("event_ref")
    result.update(
        event_ref=eref_out,
        marker_id=reply.get("marker_id"),
        id=f"{project.id}.{eref_out}" if isinstance(eref_out, str) and _HANDLE.fullmatch(eref_out) else None,
        status="applied",
    )
    return result


def read_project_history(session: MailboxSession) -> ProjectHistoryState:
    """Read unfiltered project undo/redo presence."""
    reply = session.call("inspect_project_history")
    if reply.get("ok") is not True:
        raise BridgeError(reply.get("error") or "Cubase could not read project history.", request_id=reply.get("id"))
    return ProjectHistoryState(
        undo_available=bool(reply.get("undo_entry_present")),
        redo_available=bool(reply.get("redo_entry_present")),
        inhibited_or_active_group=bool(reply.get("inhibited_or_active_group")),
    )


def _history_tops(session: MailboxSession) -> tuple | None:
    """Undo/redo top tokens (inspect_project_history_tops), or None when the bridge cannot read them."""
    if "inspect_project_history_tops" not in set(getattr(session, "capabilities", None) or ()):
        return None
    try:
        reply = session.call("inspect_project_history_tops")
    except BridgeError:
        return None
    if reply.get("ok") is not True:
        return None
    return reply.get("undo_entry"), reply.get("redo_entry")


def dispatch_project_undo_redo(
    session: MailboxSession,
    action: Literal["undo", "redo"],
    checkpoint: Callable[[], None] | None = None,
) -> ProjectUndoRedoResult:
    """Trigger Cubase's native Edit|Undo or Edit|Redo command explicitly."""
    if action not in ("undo", "redo"):
        raise ValueError("action must be 'undo' or 'redo'.")
    before = read_project_history(session)
    if before["inhibited_or_active_group"]:
        return ProjectUndoRedoResult(
            action=action,
            status="refused",
            before=before,
            after=before,
            error="Cubase history is currently inhibited or inside an active edit group.",
        )
    if action == "undo" and not before["undo_available"]:
        return ProjectUndoRedoResult(
            action=action,
            status="refused",
            before=before,
            after=before,
            error="Nothing to undo in Cubase project history.",
        )
    if action == "redo" and not before["redo_available"]:
        return ProjectUndoRedoResult(
            action=action,
            status="refused",
            before=before,
            after=before,
            error="Nothing to redo in Cubase project history.",
        )
    cmd = "Undo" if action == "undo" else "Redo"
    tops = _history_tops(session)
    reply = _dispatch_command(session, "Edit", cmd, checkpoint)
    # d40 live: Edit|Undo is queued to Cubase's UI thread and can land after 0.12 s; poll (up to ~2 s) until the
    # history tops (or, without that op, the presence flags) move, instead of reporting "queued" at once.
    deadline = monotonic() + 2.0
    sleep(0.06)
    while True:
        after = read_project_history(session)
        now = _history_tops(session)
        moved = (now != tops) if tops is not None and now is not None else (after != before)
        if moved or monotonic() >= deadline:
            break
        sleep(0.06)
    return ProjectUndoRedoResult(
        action=action,
        status="applied" if moved else "queued",
        before=before,
        after=after,
        request_id=str(reply["id"]),
    )


def read_midi_track_routing(session: MailboxSession, project: Project, track_ref: str) -> dict:
    """Read MIDI input and output routing connections of an ordinary MIDI track."""
    reply = session.call(f"inspect_midi_track_routing:{project.wire}:track_ref={track_ref}")
    if reply.get("ok") is not True:
        raise BridgeError(
            reply.get("error") or "Cubase could not read MIDI track routing (only ordinary MIDI tracks are supported).",
            request_id=reply.get("id"),
        )
    return {
        "track_id": f"{project.id}.{track_ref}",
        "track_name": reply.get("track_name"),
        "midi_input": reply.get("MIDI_input_routing"),
        "midi_output": reply.get("MIDI_output_routing"),
    }
