"""Reconnect an explicitly requested finish_load to this client's own queued drop.

Call within the same NativeMailbox.session lock as the associated load/finish.
A marker is only a lookup key. The two named native archives and the current
activation inventory and bridge editor must still agree. The caller's finish_drop
must also match gesture.request and gesture.receipt before any cleanup. Do not
use observe_plugin_file_drop as a discovery probe: it can advance the receipt.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
from tempfile import NamedTemporaryFile

from ..core.batch_scope import fresh_reads
from ..core.host import Project
from ..core.mailbox import MailboxSession
from .plugin_file_drop import PendingDrop


_FIELDS = ("project_id", "native_track", "track_ref", "cid", "window", "editor_receipt",
           "drop_id", "receipt", "file", "file_sha256")
_KIND = "Instrument_preset_state_owned_or_unknown"


def _require(condition, detail: str) -> None:
    if not condition:
        raise ValueError(f"Cannot verify pending file drop ({detail}). Leave the editor and receipt in place. "
                         "Check Cubase before continuing. Do not repeat the load.")


def _positive(n) -> bool:
    return type(n) is int and 0 < n < 2**64


def _valid(row: dict) -> bool:
    return (set(row) == set(_FIELDS)
            and all(_positive(row[k]) for k in ("receipt", "editor_receipt", "drop_id"))
            and row["drop_id"] > row["editor_receipt"]
            and all(isinstance(row[k], str) and row[k] for k in (*_FIELDS[:5], "file", "file_sha256"))
            and re.fullmatch(r"[a-fA-F0-9]{64}", row["file_sha256"]) is not None
            and re.fullmatch(r"[a-fA-F0-9]{32}", row["cid"]) is not None
            and re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", row["window"]) is not None)


def _path(root: Path, project_id: str, track_ref: str) -> Path:
    # Never insert a caller-provided track ID, file name or project path in a path.
    key = hashlib.sha256(f"{project_id}\0{track_ref}".encode("utf8")).hexdigest()
    return Path(root) / f"drop-{key}.json"


def _encode(row: dict) -> bytes:
    return json.dumps(row, ensure_ascii=True, sort_keys=True, separators=(",", ":")).encode("ascii")


def _read(path: Path) -> dict | None:
    try:
        _require(not path.is_symlink(), "marker is a link")
        data = path.read_bytes()
    except FileNotFoundError:
        return None
    except OSError as exc:
        raise ValueError("Cannot read the pending drop record. Do not repeat this load.") from exc
    try:
        row = json.loads(data)
    except (ValueError, RecursionError) as exc:
        raise ValueError("Unreadable pending drop record. Do not repeat this load.") from exc
    _require(isinstance(row, dict) and _valid(row) and data == _encode(row), "invalid marker")
    return row


def remember(root: Path, pend: PendingDrop) -> None:
    """One replaceable marker per project/track. Never read or copy the sound itself."""
    if not (pend.queued or pend.submission_unconfirmed) or pend.editor_closed or not pend.receipt:
        return
    row = {key: getattr(pend, key) for key in _FIELDS}
    _require(_valid(row), "incomplete queued drop identity")
    path = _path(root, pend.project_id, pend.track_ref)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = None
    try:
        with NamedTemporaryFile(dir=path.parent, prefix=".pending-drop-", delete=False) as f:
            tmp = Path(f.name)
            f.write(_encode(row))
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    finally:
        if tmp is not None:
            tmp.unlink(missing_ok=True)


def forget(root: Path, pend: PendingDrop) -> None:
    """Do not remove a newer request's marker when finishing an old in-memory entry."""
    path = _path(root, pend.project_id, pend.track_ref)
    row = _read(path)
    if row is not None and all(row[k] == getattr(pend, k) for k in _FIELDS):
        path.unlink(missing_ok=True)


def _check_source(reply: dict, project: Project, request: int | None = None) -> None:
    _require(isinstance(reply, dict) and reply.get("ok") is True
             and reply.get("pid") == project.pid and reply.get("thread") == project.thread
             and reply.get("build_id") == project.build_id and _positive(reply.get("id"))
             and (request is None or reply["id"] == request), "host, build or request changed")


def _check_gate(gate: dict, project: Project, receipt: int) -> None:
    registry = gate.get("registry")
    _require(isinstance(registry, dict) and registry.get("available") is True
             and registry.get("active_project_root") == project.root
             and registry.get("busy") is False and registry.get("blocked") is False
             and gate.get("registry_stable") is True
             and gate.get("broker_matches_active_root") is True
             and gate.get("broker_project_root") == project.root, "project changed or busy")
    rows = gate.get("pending_receipts")
    _require(gate.get("pending_inventory_overflow") is False and isinstance(rows, list)
             and gate.get("pending_receipt_count") == len(rows)
             and all(isinstance(item, dict) and item.get("kind") for item in rows),
             "incomplete receipt inventory")
    owned = [item.get("receipt_id") for item in rows if item["kind"] == _KIND]
    _require(owned == [receipt] and _positive(owned[0]), "missing or ambiguous instrument receipt")


def _check_editor(reply: dict, pend: PendingDrop) -> None:
    window = reply.get("window")
    _require(reply.get("editor_receipt") == pend.editor_receipt and reply.get("parked_offscreen") is True
             and isinstance(window, dict) and window.get("handle") == pend.window
             and window.get("visible") is True and window.get("enabled") is True, "editor window changed")


def recover(root: Path, session: MailboxSession, project: Project, native_track: str,
            track_ref: str, cid: str) -> PendingDrop | None:
    """Return a verified candidate for finish_drop. Never submit a drop, close, settle or press anything."""
    row = _read(_path(root, project.id, track_ref))
    if row is None:
        return None
    pend = PendingDrop(**row)
    _require(pend.project_id == project.id and pend.track_ref == track_ref
             and pend.native_track == native_track and pend.cid.upper() == cid.upper(), "different instrument")

    def inspect(command: str) -> dict:
        reply = session.call(command, defer=False)
        _check_source(reply, project)
        return reply

    with fresh_reads():
        # Establish this session's live identity before using its exact archived_result lookup.
        _check_gate(inspect("inspect_native_project_activation_gate"), project, pend.receipt)
        opened = session.archived_result(pend.editor_receipt)
        _check_source(opened, project, pend.editor_receipt)
        _check_editor(opened, pend)
        slot = opened.get("after")
        _require(opened.get("operation") == "open_plugin_editor" and opened.get("section") == "Synth"
                 and isinstance(slot, dict) and slot.get("editor_open") is True
                 and str(slot.get("class_id")).upper() == pend.cid.upper(), "wrong editor origin")
        drop = session.archived_result(pend.drop_id)
        _check_source(drop, project, pend.drop_id)
        _require(drop.get("queued") is True and drop.get("editor_open") is True
                 and drop.get("window") == pend.window and _positive(drop.get("receipt_id"))
                 and drop["receipt_id"] == pend.receipt
                 and str(drop.get("file_sha256")).lower() == pend.file_sha256.lower(), "wrong drop origin")
        windows = inspect("inspect_plugin_windows")
        _require(windows.get("bridge_editor_window") == pend.window
                 and windows.get("bridge_editor_enabled") is True
                 and windows.get("disabled_visible_roots") == 0 and windows.get("input_sequence_running") is False
                 and windows.get("drop_in_progress") is False and windows.get("gesture_depth") == 0,
                 "editor changed or still busy; wait and retry finish_load")
        # The bridge already identified this same HWND. Never ask it to discover an unknown window.
        _check_editor(inspect(f"inspect_plugin_editor:editor_receipt={pend.editor_receipt}"), pend)
    return pend
