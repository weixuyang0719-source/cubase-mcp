"""Track configuration, independent of input/output routing, media and signal measurements."""
from __future__ import annotations

from collections import Counter
from pathlib import Path
import subprocess
from time import sleep

from . import batch_scope, transaction
from .host import TRACK_ROWS, checked
from .mailbox import BridgeError, ModalDialogUp
from .mixer import read_mixer_state
from .prewrite_refusals import PreWriteRefusal, current_tool_writes
from .track_create import read_track_configuration, read_track_configurations

WRITE = "set_project_track_channel_settings"
NO_CONTROL = "channel_configuration_control_unavailable"


def _import_observations(session, project, ref, include_grid):
    """The just-written channel and its timeline in one independent read when available."""
    from .track_create import _configuration_result
    commands = [f"inspect_project_track_channel_settings:{project.wire}:track_ref={ref}:kind=audio",
                "inspect_time_grid"]
    if (include_grid and transaction.READ_BATCH and "read_batch" in (getattr(session, "capabilities", ()) or ())
            and all(transaction.read_batchable(c) for c in commands)):
        envelope = session.call(transaction.encode_read_batch(commands), defer=False)
        if envelope.get("read_batch") is True:
            items = envelope.get("items")
            if ((envelope.get("pid"), envelope.get("thread")) != (project.pid, project.thread)
                    or not isinstance(items, list) or len(items) != 2
                    or any(not isinstance(i, dict) or i.get("pid", project.pid) != project.pid
                           or i.get("thread", project.thread) != project.thread for i in items)):
                raise BridgeError("The import observations could not confirm the same Cubase instance.")
            info = _configuration_result(items[0], ref, "audio")
            return info, items[1] if items[1].get("ok") is True and not info.get("error") else None
    return read_track_configuration(session, project, ref, "audio"), None


def describe_import(session, project, result, ref, path, *, include_grid=False):
    """An observation failure must never turn a confirmed import into an unsuccessful one."""
    source = result.get("source_channels")
    if type(source) is not int or source <= 0:
        from .wav_convert import read_wav_header
        try:
            source = read_wav_header(Path(path))["channels"]
        except Exception:
            source = None  # RF64 and unusual but host-importable files stay importable
        result.update(source_channels=source, source_channels_from="wav_header" if source else "unknown")
    grid_frame = None
    try:
        info, grid_frame = _import_observations(session, project, ref, include_grid)
    except Exception as exc:
        info = {"state": "unknown", "error": str(exc)}
    target = info.get("channel_count") if info.get("state") == "configured" else None
    known = type(source) is int and source > 0 and type(target) is int and target > 0
    result.update(target_channels=target, target_channel_configuration=info.get("channel_configuration"),
                  downmix_possible=(source > target) if known else None)
    if not target:
        result["target_configuration_error"] = info.get("error") or "Target layout not reported."
    if known and source > target:
        result["channel_note"] = (f"{source}-channel media on a {target}-channel track. Cubase may downmix. "
                                  "The track format was left unchanged.")
    return grid_frame


def _tracks(rows):
    return {n["event_ref"]: n for n in rows.get("tree") or []
            if n.get("formal_track_compatible") is True and n.get("event_ref")}


def _resolve(studio, project, rows, track, tracks, scope):
    targets = ([track] if track is not None else []) + (tracks or [])
    scope = scope or ("tracks" if targets else "selection")
    if scope not in ("tracks", "all", "selection") or (scope == "tracks") != bool(targets):
        raise ValueError("Use track, tracks, scope='selection' or scope='all'.")
    nodes = _tracks(rows)
    if targets:
        refs = list(dict.fromkeys(studio._resolve_track_id(project, rows, name).removeprefix(project.id + ".")
                                  for name in targets))
    elif scope == "selection":
        if rows.get("selected_set_complete") is not True:
            raise BridgeError("Cubase did not identify the selected tracks. Pass track or tracks.")
        refs = list(dict.fromkeys(rows.get("selected_track_refs") or []))
        if not all(ref in nodes for ref in refs):
            raise BridgeError("The selected tracks changed. No format was changed.")
    else:
        refs = list(nodes)
    return scope, refs, nodes


class VisibleControls:
    """Use the original strip only when the channel has no accessible parameter pair."""
    def __init__(self, studio, session, project, nodes):
        self.studio, self.session, self.project, self.nodes = studio, session, project, nodes
        self.controls = None

    def click(self, ref, row, checkpoint):
        from ..adapters import channel_strip
        from ..adapters.track_ops import resolve_project_hwnd
        project, session = self.project, self.session
        if self.controls is None:
            self.controls = {}
            self.hwnd = resolve_project_hwnd(session, project)
            self.lane = self.studio._ui_lane(15.0)
            frame = read_mixer_state(session, project)
            if not frame.get("complete"):
                raise BridgeError("Incomplete native MixConsole order.")
            self.channels = frame["channels"]
            self.controls = channel_strip.capture(self.lane, project, self.hwnd,
                                                  [n.get("name") for n in self.nodes.values()], self.channels)
        label = channel_strip.key(row["name"])
        item = self.controls.get(label)
        expected_role = {"audio":"AudioChannel", "group":"GroupChannel", "fx":"FxChannel"}[row["kind"]]
        roles = [c.get("role") for c in self.channels if channel_strip.key(c.get("name")) == label]
        if not item or item[0] != row["before"] or roles != [expected_role]:
            row.update(status="not_submitted", submitted=False, error=(
                "Could not bind the visible icon, number, name and neighbours to this track. "
                "Show the strip in the Project window's lower MixConsole, or use its Channel Configuration button."))
            return
        # OCR can take time. Bind the name to its original identity again, and recheck
        # the native layout. The bridge also compares the full strip pixels at posting time.
        with batch_scope.fresh_reads():
            now = _tracks(checked(session, f"{TRACK_ROWS}:{project.wire}"))
            count = Counter(channel_strip.key(n.get("name")) for n in now.values())
            if ([(r,n.get("name")) for r,n in now.items()] != [(r,n.get("name")) for r,n in self.nodes.items()]
                    or now.get(ref, {}).get("name") != row["name"] or count[label] != 1
                    or resolve_project_hwnd(session, project) != self.hwnd):
                raise BridgeError("The Project window or strip identity changed during format recognition.")
            live = read_track_configuration(session, project, ref, "auto")
        if live.get("bridge_error"):
            raise BridgeError(live["error"])
        if live.get("kind") != row["kind"] or live.get("channel_configuration") != row["before"]:
            row.update(status="not_submitted", submitted=False, error="The native format or track changed.")
            return
        if checkpoint:
            checkpoint()
        row["method"] = "mixconsole_icon"
        try:
            reply = channel_strip.guarded_click(self.lane, project, self.hwnd, item[1])
        except BridgeError as exc:
            if exc.outcome == "unknown":
                _note_click(exc.request_id)
            raise
        row["ui_request_id"] = str(reply.get("id"))
        if reply.get("write_attempted") is False and reply.get("posted") is False:
            row.update(status="not_submitted", submitted=False, error=reply.get("error"))
            return
        _note_click(reply.get("id"))
        if (reply.get("posted") is not True or reply.get("ok") is not True
                or reply.get("pid") != project.pid or reply.get("thread") != project.thread):
            raise BridgeError(reply.get("error") or "The click outcome is unknown.", outcome="unknown")
        row["submitted"] = True
        # The UI lane stays responsive inside a native warning. Never answer it automatically.
        windows = self.lane.call("ui_windows")
        if windows.get("ok") is not True or any(w.get("visible") and (
                w.get("likely_modal") or (w.get("handle") == self.hwnd and not w.get("enabled")))
                for w in windows.get("windows") or []):
            raise BridgeError("Resolve the native Cubase dialog, then read the track configuration.",
                              outcome="unknown")


def _note_click(request_id):
    # UI input is outside the main mailbox. Keep its history separate and never replay it.
    transaction.note_history("ui_input", True, {"id": request_id, "write_attempted": True})
    writes = current_tool_writes()
    if writes is not None:
        writes.append(f"MixConsole Channel Configuration (UI request {request_id})")


def _change(session, project, ref, row, visible, checkpoint):
    requested = row["requested"]
    row.update(method="native_channel", submitted=False)
    wire = (f"{WRITE}:{project.wire}:track_ref={ref}:expected={row['before']}:target={requested}"
            f":expected_kind={row['kind']}")
    try:
        reply = session.call(wire, writes=True, defer=False, checkpoint=checkpoint)
    except PreWriteRefusal as exc:
        reply = exc.reply
    row["request_id"] = str(reply.get("id"))
    if (reply.get("submitted") is False and reply.get("error") == NO_CONTROL
            and reply.get("write_attempted") is False and reply.get("ok") is False):
        visible.click(ref, row, checkpoint)
        if not row["submitted"]:
            return
    elif reply.get("submitted") is False:
        row.update(status="not_submitted", error=reply.get("error") or "The native channel declined the edit.")
        return
    elif (reply.get("submitted") is True and reply.get("setter_calls") == 1
          and reply.get("track_ref") == ref and reply.get("kind") == row["kind"]
          and reply.get("expected") == row["before"] and reply.get("target") == requested):
        row["submitted"] = True
    else:
        raise BridgeError(reply.get("error") or "Incomplete channel configuration receipt.", outcome="unknown")
    # A posted click is asynchronous. Poll only the read; a second click would undo the first.
    for wait in (0, .045, .12):
        if wait:
            sleep(wait)
        current = read_track_configuration(session, project, ref, "auto")
        row["after"] = current.get("channel_configuration")
        row["channel_count"] = current.get("channel_count")
        if current.get("bridge_error") or current.get("kind") != row["kind"]:
            raise BridgeError(current.get("error") or "Channel identity changed.", outcome="unknown")
        if row["after"] == requested:
            row.update(status="applied", confirmed=True)
            return
        if row["after"] != row["before"]:
            break
    row.update(status="unconfirmed", error="The native read did not confirm the requested format. No retry.")


def configure(studio, session, project, track, tracks, scope, target, checkpoint):
    rows = checked(session, f"{TRACK_ROWS}:{project.wire}")
    scope, refs, nodes = _resolve(studio, project, rows, track, tracks, scope)
    info = read_track_configurations(session, project, refs, kind="auto")
    visible = VisibleControls(studio, session, project, nodes)
    results = []
    modal = {}
    stopped = any(value.get("bridge_error") for value in info.values())
    for ref in refs:
        before = info[ref]
        row = {"track_id": f"{project.id}.{ref}", "name": nodes[ref].get("name")}
        results.append(row)
        if before.get("error") == "audio_group_or_fx_track_required":
            row.update(status="not_applicable", error=before["error"])
            continue
        if target is None:
            row.update(before, status="read" if before["state"] != "unknown" else "unknown")
            continue
        layout = before.get("channel_configuration")
        row.update(kind=before.get("kind"), before=layout, channel_count=before.get("channel_count"),
                   requested=target, confirmed=False, submitted=False)
        if before.get("bridge_error"):
            row.update(status="not_submitted", error=before.get("error"), failed_request_id=before.get("request_id"))
        elif stopped:
            row.update(status="not_submitted", error="Stopped after an uncertain outcome.")
        elif layout not in ("mono", "stereo") or not row["kind"]:
            row.update(status="not_submitted", error=before.get("error") or "No Mono/Stereo switch reported.")
        elif layout == target:
            row.update(status="unchanged", confirmed=True, after=layout)
        else:
            try:
                _change(session, project, ref, row, visible, checkpoint)
                stopped = row["status"] == "unconfirmed" or row.get("error") in (
                    "pending_receipt_requires_explicit_resolution", "channel_configuration_project_identity_changed",
                    "channel_configuration_project_or_transport_changed")
            except (BridgeError, ModalDialogUp, OSError, ImportError, subprocess.SubprocessError) as exc:
                if isinstance(exc, ModalDialogUp):
                    modal = {"busy": True, "reason": "modal_dialog_open", "dialogs": exc.names, "error": str(exc)}
                uncertain = row["submitted"] or getattr(exc, "outcome", None) == "unknown"
                row.update(status="unconfirmed" if uncertain else "not_submitted", error=str(exc))
                if uncertain and not row["submitted"]:
                    row["submitted"] = None
                if getattr(exc, "request_id", None) is not None:
                    row["failed_request_id"] = str(exc.request_id)
                stopped = True
    good = {"read", "applied", "unchanged"}
    if scope != "tracks":
        good.add("not_applicable")
    ok = bool(results) and all(r["status"] in good for r in results)
    return {"project_id": project.id, "scope": scope, "track_count": len(results),
            "status": ("read" if target is None else "applied") if ok else "incomplete",
            "changed_count": sum(r["status"] == "applied" for r in results),
            "results": results, **modal, **({"note": "No tracks in the requested scope."} if not results else {})}
