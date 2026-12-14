"""Load a plug-in's own sound file (e.g. a Kontakt .nki) by dropping it on the plug-in's editor (deploy 29, build 29).

Proven live (deploy 29 f8, build a9e8dadedb3882a5): NOIRE Pure.nki dropped on Kontakt 8's offscreen editor loaded the
instrument (no dialog, editor never took the foreground) and a short mixdown peaked at -2.1 dBFS.

Order (the probe's): open the editor parked offscreen -> capture the state (receipt; a plug-in whose state cannot be
captured gets a stateless drop) -> drop with scan=candidates (never align=cursor) -> observe until the gesture returned ->
close the editor -> settle keep=1 (the loaded sound is kept; nothing is restored).

An unambiguous Progress window may disappear on its own. Observe the same gesture briefly.
All dialogs are left untouched. Keep unresolved loads for explicit finish_load.
"""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass, field
import hashlib
from pathlib import Path
import time
import uuid

from ..core.host import Project
from ..core.mailbox import BridgeError, MailboxSession, ModalDialogUp


def _hex(path: Path | str) -> str:
    return "".join(f"{ord(c):04x}" for c in str(path))


def _sha256(path: Path) -> str:
    d = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            d.update(block)
    return d.hexdigest()


@dataclass
class PendingDrop:
    """State held for finish_drop if a modal interrupts a load or cleanup."""
    project_id: str
    track_ref: str
    native_track: str
    cid: str
    editor_receipt: int
    window: str
    receipt: int
    file: str
    started: float = field(default_factory=time.monotonic)
    queued: bool = True
    editor_closed: bool = False
    changed: bool | None = None
    drop_id: int = 0
    file_sha256: str = ""
    submission_unconfirmed: bool = False


def _open_wire(p: Project, native: str, t_ref: str, cid: str) -> str:
    return f"open_plugin_editor:{p.wire}:track_id={native}:section=Synth:track_ref={t_ref}:cid={cid}:placement=offscreen"


def _close_wire(p: Project, native: str, t_ref: str, cid: str, editor_receipt: int) -> str:
    return (f"close_plugin_editor:{p.wire}:track_id={native}:section=Synth:track_ref={t_ref}:cid={cid}"
            f":editor_receipt={editor_receipt}")


def _state_wire(action: str, p: Project, t_ref: str, receipt: int = 0, archive_hex: str = "-", keep: int = 0) -> str:
    return (f"instrument_preset_state:action={action}:{p.wire}:track_ref={t_ref}:receipt={receipt}"
            f":path_hex=-:file_sha256=-:archive_hex={archive_hex}:keep={keep}")


def _observe_wire(p: Project, t_ref: str, receipt: int) -> str:
    return f"observe_plugin_file_drop:{p.wire}:track_ref={t_ref}:receipt={receipt}"


def _pause_dialog(out: dict, pend: PendingDrop, dialogs: list[dict]) -> dict:
    """A window classification cannot tell who opened it. Keep the editor and receipt for finish_load."""
    titles = [str(w["title"])[:300] for w in dialogs if isinstance(w, dict) and w.get("title")]
    out.update(status="needs_user", ok=False, busy=True, reason="modal_dialog_open",
               written=pend.queued, dialog=titles or ["(a dialog)"],
               needs_user=("Cubase is busy with a dialog. Leave it to the user. Once it is gone, call "
                           "instrument_preset_load(action='finish_load', track=...) to finish this request."))
    return out


def _modal_rows(session: MailboxSession, pend: PendingDrop, observation: dict) -> list[dict]:
    # D83 already includes these rows on gesture. Legacy replies need one read.
    rows = (observation.get("gesture") or {}).get("plugin_windows")
    if not isinstance(rows, list):
        try:
            reply = session.call("inspect_plugin_windows")
            if reply.get("ok") is False:
                return []
            rows = reply.get("windows") or reply.get("plugin_windows") or []
        except ModalDialogUp:
            raise
        except Exception:  # optional metadata can never authorize cleanup
            return []
    if not isinstance(rows, list) or not all(isinstance(w, dict) for w in rows):
        return []
    return [w for w in rows if w.get("window") != pend.window and w.get("likely_modal") is True]


# Only how long to passively watch one recognizable progress indication in
# this call. A longer load can be continued with finish_load, never re-dropped.
_PROGRESS_GRACE = 8.0
_ASYNC_GRACE = 8.0
_POLL = 0.5


def _still_pending(out: dict, why: str) -> None:
    out.update(status="needs_user", written=True, ok=False, reason=why,
               needs_user="The drop is still pending. Use finish_load on this track later. Do not repeat the drop.")


def _observe_drop(session: MailboxSession, project: Project, pend: PendingDrop, out: dict,
                  *, timeout_s: float, checkpoint=None, finishing=False) -> dict | None:
    """Poll only the submitted gesture. None always leaves the editor and state receipt pending."""
    deadline = time.monotonic() + timeout_s
    progress_start = returned = progress_handle = None
    previous_size = None
    accept_unchanged = False
    delay = 0 if finishing else _POLL
    while time.monotonic() < deadline:
        if delay:
            time.sleep(min(delay, max(0, deadline-time.monotonic())))
        if checkpoint is not None:
            checkpoint()
        delay = _POLL
        if time.monotonic() >= deadline:
            break
        try:
            wire = _observe_wire(project, pend.track_ref, pend.receipt)
            o = session.call(wire + (":accept_unchanged=1" if accept_unchanged else ""), defer=False)
        except ModalDialogUp:
            raise
        except (OSError, RuntimeError, ValueError) as exc:
            _still_pending(out, "observation_unavailable")
            out["error"] = str(exc)
            return None
        now = time.monotonic()
        if not isinstance(o, dict) or not isinstance(o.get("gesture", {}), dict):
            _still_pending(out, "observation_unavailable")
            return None
        g = o.get("gesture") or {}
        matched = (pend.drop_id > 0 and str(g.get("request")) == str(pend.drop_id)
                   and str(g.get("receipt")) == str(pend.receipt))
        if ((pend.drop_id and "request" in g and str(g["request"]) != str(pend.drop_id))
                or any(k in row and str(row[k]) != str(pend.receipt)
                       for row, k in ((g, "receipt"), (o, "receipt_id")))):
            _still_pending(out, "drop_identity_changed")
            out["needs_user"] = "This observation belongs to a different load. Inspect Cubase before continuing."
            return None
        windows = g.get("plugin_windows")
        modal = o.get("plugin_dialog_up") or (isinstance(windows, list) and any(
            isinstance(w, dict) and w.get("likely_modal") for w in windows))
        if modal:
            dialogs = _modal_rows(session, pend, o)
            w = dialogs[0] if len(dialogs) == 1 else {}
            handle = w.get("window")
            if (o.get("ok") is True and matched and g.get("state") == "running"
                    and o.get("drop_in_progress") is True and handle and w.get("enabled") is True
                    and (w.get("new_since_drop_queued") is True or w.get("owned_by_editor") is True
                         or w.get("owned_by_bridge_editor") is True)
                    and str(w.get("title") or "").strip().casefold() in ("progress", "进度")
                    and (progress_handle is None or handle == progress_handle)):
                out.pop("progress_cleared", None)
                if progress_start is None:
                    progress_start, progress_handle = now, handle
                out["progress_wait_seconds"] = round(now-progress_start, 3)
                if now-progress_start < _PROGRESS_GRACE and now < deadline:
                    continue
            _pause_dialog(out, pend, dialogs)
            return None
        if progress_start is not None and not out.get("progress_cleared"):
            out["progress_wait_seconds"] = round(now-progress_start, 3)
            out["progress_cleared"] = True
        if (o.get("drop_in_progress") or g.get("drop_in_progress")
                or o.get("error") == "gesture_still_queued_or_running_observe_later"):
            if finishing and progress_start is None:
                _still_pending(out, "drop_in_progress")
                return None
            continue
        if (not matched or g.get("state") not in ("returned", "not_delivered")
                or not isinstance(g.get("Drop_called"), bool)
                or (g.get("state") == "not_delivered" and g["Drop_called"])):
            _still_pending(out, "observation_unavailable")
            out["error"] = o.get("error") or "No matching completed gesture was observed."
            return None
        if returned is None:
            returned = now
        # An asynchronous loader can return before its first visible state change.
        # Accept a persistently unchanged capture only on explicit finish_load.
        if o.get("error") in ("state_unchanged_so_far_observe_again_or_accept_unchanged",
                              "state_not_yet_stable_or_instance_changed_observe_again"):
            previous_size = None
            if now - returned < _ASYNC_GRACE:
                continue
            if (finishing and pend.receipt and not accept_unchanged and o.get("stable") is True
                    and o["error"] == "state_unchanged_so_far_observe_again_or_accept_unchanged"):
                accept_unchanged = True
                continue
            _still_pending(out, "state_not_confirmed")
            return None
        if o.get("ok") is not True or o.get("error"):
            _still_pending(out, "observation_unavailable")
            out["error"] = o.get("error") or "No completed gesture was observed."
            return None
        if pend.receipt and g["Drop_called"]:
            if o.get("state_unstable") is True:
                # D83 never decides from a single comparison for unstable plug-ins.
                # Require sustained change and the same resulting length across polls.
                delta = o.get("change_from_original") or {}
                sizes = delta.get("component_bytes")
                if (not isinstance(sizes, list) or len(sizes) != 2
                        or not all(type(n) is int and n >= 0 for n in sizes)
                        or not isinstance(o.get("state_changed_from_original"), bool)
                        or not all(isinstance(noise, dict) and type(noise.get("differing_bytes")) is int
                                   and noise["differing_bytes"] >= 0 and type(noise.get("length_stable")) is bool
                                   for noise in (o.get("capture_read_noise"), o.get("read_noise")))
                        or type(delta.get("differing_bytes")) is not int):
                    _still_pending(out, "state_not_confirmed")
                    return None
                size = sizes[1] if sizes[1] > 0 and _changed(o) else None
                if size is None or previous_size != size:
                    previous_size = size
                    if now - returned < _ASYNC_GRACE:
                        continue
                    unchanged = (finishing and sizes[1] > 0 and sizes[0] == sizes[1]
                                 and o["read_noise"]["length_stable"] and o["capture_read_noise"]["length_stable"]
                                 and not _changed(o))
                    if not unchanged:
                        _still_pending(out, "state_not_confirmed")
                        return None
            elif o.get("stable") is not True or not isinstance(o.get("state_changed_from_original"), bool):
                _still_pending(out, "state_not_confirmed")
                return None
        out["observe_request_id"] = str(o.get("id")) if o.get("id") is not None else None
        if o.get("state_unstable"):
            out["verification_basis"] = ("State change relative to read noise. The preset identity and audible "
                                         "output are not verified. Audition the track before using it.")
        if (sizes := (o.get("change_from_original") or {}).get("component_bytes")):
            out["component_bytes"] = sizes
        return o
    _still_pending(out, "observation_timeout")
    return None


def _changed(obs: dict) -> bool:
    """Did the drop change the plug-in's state beyond its own read-to-read noise?"""
    if not obs.get("state_changed_from_original"):
        return False
    if not obs.get("state_unstable"):
        return True
    change = obs.get("change_from_original") or {}
    noise = obs.get("capture_read_noise") or {}
    sizes = change.get("component_bytes") or []
    current = obs.get("read_noise") or {}
    if current.get("length_stable") is False:
        return False
    if len(sizes) == 2 and sizes[0] != sizes[1] and noise.get("length_stable") is True:
        return True
    return int(change.get("differing_bytes") or 0) > 10 * max(
        1, int(noise.get("differing_bytes") or 0), int(current.get("differing_bytes") or 0))


def _close_and_settle(session: MailboxSession, p: Project, pend: PendingDrop, out: dict) -> None:
    if not pend.editor_closed:
        closed = session.call(_close_wire(p, pend.native_track, pend.track_ref, pend.cid, pend.editor_receipt), writes=True)
        after = closed.get("after") or {}
        pend.editor_closed = closed.get("ok") is True and after.get("editor_open") is False
        out["close_request_id"] = str(closed.get("id"))
        if not pend.editor_closed:
            out["error"] = f"The plug-in editor did not close: {closed.get('error') or 'Cubase still reports it open'}."
            out["editor_closed"] = False
            return
    out["editor_closed"] = pend.editor_closed
    if pend.receipt:
        # keep=1 keeps the current (dropped) state and calls no state setter; an untouched receipt reports released_untouched.
        settled = session.call(_state_wire("settle", p, pend.track_ref, receipt=pend.receipt, keep=1), writes=True)
        out["receipt_released"] = settled.get("ok") is True and settled.get("receipt_pending") is False
        out["settle_request_id"] = str(settled.get("id"))
        if settled.get("released_untouched") is not None:
            out["released_untouched"] = settled.get("released_untouched")
        if not out["receipt_released"]:
            out["error"] = f"The state receipt was not released: {settled.get('error') or 'still pending'}."


def drop_plugin_file(
    session: MailboxSession,
    project: Project,
    *,
    native_track: str,
    track_ref: str,
    cid: str,
    path: Path,
    archive_root: Path,
    timeout_s: float = 120.0,
    checkpoint: Callable[[], None] | None = None,
    on_queued: Callable[[PendingDrop], None] | None = None,
) -> tuple[dict, PendingDrop | None]:
    """Drop `path` on the plug-in editor of the track's instrument. Returns (result, pending-if-needs_user)."""
    path = Path(path)
    out: dict = {"route": "plugin_file_drop", "status": "failed", "file": str(path)}
    ext = path.suffix.lower().lstrip(".")
    sha = _sha256(path)
    opened = session.call(_open_wire(project, native_track, track_ref, cid), writes=True, checkpoint=checkpoint)
    out["open_request_id"] = str(opened.get("id"))
    editor_receipt = opened.get("editor_receipt")
    window = (opened.get("window") or {}).get("handle")
    points = (opened.get("drop_support") or {}).get("candidate_points") or []
    pend = PendingDrop(project.id, track_ref, native_track, cid, int(editor_receipt or 0), str(window or ""),
                       0, str(path), queued=False)
    if opened.get("ok") is not True or not editor_receipt or not window:
        out["error"] = f"Nothing was changed: the plug-in editor did not open ({opened.get('error') or 'no window'})."
        return out, None
    try:
        if not points:
            _close_and_settle(session, project, pend, out)
            out.update(status="not_loaded", written=False,
                       error="Nothing was changed: the plug-in's editor offers no place that accepts a dropped file.")
            return out, None
        time.sleep(1.5)  # live f4nexus: some plug-ins write editor state into their own state when the editor opens
        run = (Path(archive_root) / f"drop-{uuid.uuid4().hex[:12]}").resolve()
        run.mkdir(parents=True, exist_ok=True)
        cap = session.call(_state_wire("capture", project, track_ref, archive_hex=_hex(run)), writes=True)
        receipt = cap.get("receipt_id") if cap.get("ok") is True and type(cap.get("receipt_id")) is int else 0
        pend.receipt = int(receipt or 0)
        out["state_receipt"] = pend.receipt or None
        if not receipt:
            out["state_capture"] = cap.get("error") or "not_captured"
        x, y = points[0]
        wire = (f"drop_file_on_plugin_editor:{project.wire}:track_ref={track_ref}:receipt={pend.receipt}:window={window}"
                f":x={x}:y={y}:extension={ext}:path_hex={_hex(path)}:file_sha256={sha}"
                + (":state=none" if not receipt else "") + ":scan=candidates")
        try:
            dropped = session.call(wire, writes=True)
        except BridgeError as exc:
            if exc.outcome != "unknown":
                raise
            # A lost reply can mean the gesture is already running. An exact
            # archived queued reply is mandatory before even attempting finish.
            pend.submission_unconfirmed = True
            pend.drop_id = exc.request_id or 0
            pend.file_sha256 = sha
            if on_queued is not None:
                on_queued(pend)
            out.update(status="needs_user", ok=False, written=None, outcome="unknown",
                       reason="drop_submission_unconfirmed", drop_request_id=str(exc.request_id or ""),
                       needs_user="Check Cubase. Only use finish_load with verifiable evidence. Do not repeat this load.")
            return out, pend
        out["drop_request_id"] = str(dropped.get("id"))
        if dropped.get("ok") is not True or dropped.get("queued") is not True:
            out["error"] = f"Nothing was changed: Cubase refused the drop ({dropped.get('error') or 'not queued'})."
            _close_and_settle(session, project, pend, out)
            return out, None
        pend.queued = True
        pend.drop_id = int(dropped["id"]) if str(dropped.get("id", "")).isdigit() else 0
        pend.file_sha256 = sha
        if on_queued is not None:
            on_queued(pend)
        obs = _observe_drop(session, project, pend, out, timeout_s=timeout_s, checkpoint=checkpoint)
        if obs is None:
            return out, pend
        g = obs.get("gesture") or {}
        out["gesture"] = {k: g.get(k) for k in ("state", "Drop_called", "Drop_result", "Drop_effect", "DragEnter_effect") if k in g}
        changed = bool(g["Drop_called"] and (_changed(obs) if receipt else g.get("Drop_effect")))
        out["state_changed"] = changed
        pend.changed = changed
        _close_and_settle(session, project, pend, out)
        if out.get("error"):
            _still_pending(out, "cleanup_incomplete")
            return out, pend
        if changed:
            out.update(status="loaded", written=True)
        else:
            out.update(status="not_loaded", written=False,
                       error=("The plug-in did not take the file (its state did not change); nothing was changed."
                              if g.get("Drop_called") else "The plug-in refused the dropped file; nothing was changed."))
        return out, None
    except ModalDialogUp as exc:
        return _pause_dialog(out, pend, exc.dialogs), pend
    except BaseException as exc:
        # A cancelled wait or interrupted observation is not permission to close a busy editor.
        if pend.queued or pend.submission_unconfirmed or getattr(exc, "outcome", None) == "unknown":
            raise
        try:
            _close_and_settle(session, project, pend, out)
        except Exception:  # noqa: BLE001 - the original error is the one to report
            pass
        raise


def finish_drop(session: MailboxSession, project: Project, pend: PendingDrop, *, checkpoint=None) -> dict:
    """Explicitly finish the pending load or cleanup. Never replay the drop itself."""
    out: dict = {"route": "plugin_file_drop", "status": "failed", "file": pend.file}
    if pend.submission_unconfirmed:
        raise ValueError("Verify the archived drop reply before finish_load. Do not resubmit this load.")
    if project.id != pend.project_id:
        raise ValueError("The pending drop belongs to another project. Switch back to it first.")
    try:
        if pend.queued and not pend.editor_closed:
            o = _observe_drop(session, project, pend, out, timeout_s=20.0, checkpoint=checkpoint, finishing=True)
            if o is None:
                return out
            pend.changed = bool(o["gesture"]["Drop_called"] and _changed(o)) if pend.receipt else None
        out["state_changed"] = pend.changed
        _close_and_settle(session, project, pend, out)
    except ModalDialogUp as exc:
        return _pause_dialog(out, pend, exc.dialogs)
    if out.get("error"):
        _still_pending(out, "cleanup_incomplete")
        out["written"] = pend.queued
    else:
        if not pend.queued:
            out.update(status="not_loaded", written=False, error="The drop was never queued. Cleanup is complete.")
            return out
        out["status"] = "loaded" if out.get("state_changed") else "finished"
        out["written"] = bool(out.get("state_changed"))
        out["note"] = "The plug-in's current sound was kept. Audition to check the result."
    return out
