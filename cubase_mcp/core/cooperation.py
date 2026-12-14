"""D79. Cooperative handoff at *completed tool* boundaries only.

No sleeping/pumping during writes. Hints from verified replies carry no key
codes, cursor data or window titles. A hint is a reason to discard observations,
not proof of an edit. Native identity & value guards remain authoritative.
"""
from __future__ import annotations

from contextlib import contextmanager
from contextvars import ContextVar
from dataclasses import dataclass, field
from functools import wraps
import os
import time

from . import batch_scope, transaction

_CURRENT: ContextVar[Turn | None] = ContextVar("cubase_turn", default=None)


def captured(thread: int) -> bool:
    """Follow only an already observed Cubase drag. No query to the mailbox."""
    if os.name != "nt" or not thread:
        return False
    import ctypes
    from ctypes import wintypes as w

    class GuiInfo(ctypes.Structure):
        _fields_ = [("size", w.DWORD), ("flags", w.DWORD), ("active", w.HWND),
                    ("focus", w.HWND), ("capture", w.HWND), ("owner", w.HWND),
                    ("move", w.HWND), ("caret", w.HWND), ("rect", w.RECT)]
    info = GuiInfo()
    info.size = ctypes.sizeof(info)
    try:
        return bool(ctypes.windll.user32.GetGUIThreadInfo(w.DWORD(thread), ctypes.byref(info)) and info.capture)
    except (AttributeError, OSError, OverflowError):
        return False


def observed(reply: dict, identity) -> None:
    turn = _CURRENT.get()
    if turn is None:
        return
    timing = reply.get("timing")
    if not isinstance(timing, dict):
        return
    if timing.get("yield_for_ui") in (1, 2) or timing.get("gesture_active") is True:
        turn.refresh = True
    if timing.get("gesture_active") is True and identity is not None:
        turn.drag_thread = identity.thread
    if timing.get("yield_for_ui"):
        turn.yields += 1


def paused(result) -> bool:
    return isinstance(result, dict) and result.get("status") in ("not_run", "busy") and result.get("deferred_by_user_activity") is True


@contextmanager
def handoffs():
    turn = Turn()
    token = _CURRENT.set(turn)
    try:
        yield turn
    finally:
        _CURRENT.reset(token)


def current():
    return _CURRENT.get()


def unresolved(request_id=None):
    turn = current()
    if turn is not None:
        turn.unknown = True
        turn.unknown_request = str(request_id) if request_id else None


def verify_part(project, parts, target) -> None:
    """Do not let a stale part name fall through to auto-create on a track."""
    turn = current()
    if not turn or not turn.write or not target or not turn.previous:
        return
    old = turn.previous.get(target)
    if not old:
        return
    if target.startswith(project.id + "."):
        ids = [p.id for p in parts if p.id == target]
    else:
        ids = [p.id for p in parts if p.node.get("name") == target] or [
            p.id for p in parts if (p.node.get("name") or "").casefold() == target.casefold()]
    if ids != [old]:
        raise RuntimeError(f"Part {target!r} changed or disappeared during handoff. Read the arrangement again.")


def remember_notes(raw: dict) -> None:
    turn = current()
    if turn and raw.get("part_id"):
        turn.observations[raw["part_id"]] = {
            n["id"]: (n["pitch"], n["velocity"], n["channel"], n["start_tick"], n["duration_ticks"])
            for n in raw.get("notes", ())}


def verify_notes(part_id, edits, notes) -> None:
    turn = current()
    if not turn or not turn.refreshes:
        return
    old = turn.observations.get(part_id, {})
    for edit in edits:
        if edit.id not in old:
            continue
        row = notes.get(edit.id)
        if row is None or old[edit.id] != (row["note_pitch"], row["note_velocity_projection"],
                                            row["channel_zero_based"] + 1, row["stored_start_native"],
                                            row["stored_length_native"]):
            raise ValueError(f"Note {edit.id} changed during handoff. Read that note again before editing it.")


@dataclass
class Turn:
    refresh: bool = False
    drag_thread: int = 0
    refreshes: int = 0
    yields: int = 0
    write: bool = False
    wait_ms: float = 0
    previous: dict = field(default_factory=dict)
    names: dict = field(default_factory=dict)
    observations: dict = field(default_factory=dict)
    pause_prints: list = field(default_factory=list)
    deferred: list = field(default_factory=list)
    project_id: str | None = None
    unknown: bool = False
    unknown_request: str | None = None
    pending_export: int | None = None
    yielded_drag: bool = False
    modal_open: bool = False

    @property
    def busy(self):
        return bool(self.modal_open or self.unknown or self.drag_thread or self.pending_export or "export_pending" in self.pause_prints)

    def modal_handoff(self):
        # Only this batch yields. Do not remember a window across independent calls.
        self.modal_open = self.refresh = True

    def invalidate(self):
        from .host import forget_active_project
        scope = batch_scope.current()
        if scope is not None:
            project_id = getattr(scope.project, "id", None) or self.project_id
            if project_id:
                scope.resume_project_id = project_id
            scope.reset()
        forget_active_project()
        # Do not join our entries across a possible human undo boundary.
        transaction.handoff()
        self.previous = self.names.copy()
        self.refresh = False
        self.refreshes += 1

    def finish(self, name, args, result):
        scope = batch_scope.current()
        if scope is not None and scope.project is not None:
            self.project_id = getattr(scope.project, "id", None) or self.project_id
        if not isinstance(result, dict):
            return
        if result.get("busy") is True and result.get("reason") == "modal_dialog_open":
            self.modal_handoff()
        if (self.unknown_request and result.get("recovered_from_archive") is True
                and result.get("outcome") == "retained" and str(result.get("request_id")) == self.unknown_request):
            self.unknown = False
            self.unknown_request = None
        if name in batch_scope.PROJECT_TOOLS and name != "project_save" and result.get("status") not in (
                "incomplete", "refused", "failed", "not_run", "templates_listed", "unknown", "not_submitted"):
            self.project_id = result.get("project_id") if name != "project_close" else None
            if scope:
                scope.resume_project_id = self.project_id if self.refreshes else None
            self.names.clear()
            self.previous.clear()
            self.observations.clear()
            self.pause_prints.clear()
        part_id = result.get("part_id")
        if isinstance(part_id, str):
            self.names[part_id] = part_id
            alias = args.get("name" if name == "part_create" else "part")
            if isinstance(alias, str) and name in ("midi_read_notes", "midi_read_controls", "part_create"):
                self.names[alias] = part_id
                if self.refreshes:
                    self.previous[alias] = part_id
            if self.write and name.startswith("midi_") and result.get("status") not in ("refused", "not_run"):
                self.observations.pop(part_id, None)
        collab = result.get("collaboration")
        if name == "audio_export_render":
            if args.get("action") == "mixdown_start" and result.get("status") == "running" and result.get("job_id"):
                self.pending_export = result["job_id"]
                if self.unknown_request == str(self.pending_export):
                    # The timed-out request now has an explicit pollable identity.
                    self.unknown = False
                    self.unknown_request = None
                if "export_pending" not in self.pause_prints:
                    self.pause_prints.append("export_pending")
            if (self.pending_export and args.get("action") == "mixdown_poll"
                    and args.get("job_id") == self.pending_export and result.get("terminal") is True):
                self.pending_export = None
                self.pause_prints = [r for r in self.pause_prints if r != "export_pending"]
        if isinstance(collab, dict) and collab.get("pause") is True:
            for reason in collab.get("reasons") or ["mix_context_changed"]:
                if reason not in self.pause_prints:
                    self.pause_prints.append(reason)
            self.refresh = True
        if self.write and (result.get("result_unknown") is True or result.get("status") == "unknown"
                           or result.get("outcome") == "unknown"):
            self.unknown = True

    async def before(self, name, args, write):
        import anyio
        self.write = write
        if self.refresh or self.drag_thread:
            if self.drag_thread:
                clock = time.monotonic()
                # Bounded grace, never inside a tool, lock or native call.
                for _ in range(0 if self.yielded_drag else 8):
                    if not captured(self.drag_thread):
                        self.drag_thread = 0
                        break
                    await anyio.sleep(0.015)
                if self.drag_thread and not captured(self.drag_thread):
                    self.drag_thread = 0
                self.yielded_drag = bool(self.drag_thread)
                self.wait_ms += (time.monotonic() - clock) * 1000
            self.invalidate()
        if name == "track_preset" and args.get("action", "search") in ("search", "job"):
            return None
        if self.modal_open and name not in ("media_search", "wav_export_verify") and not (
                name == "expression_map" and args.get("action", "read") in ("read", "preview", "edit")):
            record = {"tool": name, "reasons": ["modal_dialog_open"]}
            self.deferred.append(record)
            return {"status": "not_run", "deferred_by_user_activity": True, "collaboration": record,
                    "busy": True, "reason": "modal_dialog_open",
                    "error": "Not submitted. Leave the dialog to the user and resume after they finish."}
        if name == "audio_export_render" and args.get("action") in ("mixdown_status", "mixdown_poll", "mixdown_cancel"):
            return None
        # External map files do not touch the host, even during a print.
        if name == "expression_map" and args.get("action", "read") in ("read", "preview", "edit"):
            return None
        if not write and (not self.pending_export or name in ("media_search", "wav_export_verify")):
            return None
        reasons = []
        if self.drag_thread:
            reasons.append("manual_drag_active")
        if self.unknown:
            reasons.append("previous_write_unknown")
        if self.pending_export and (name != "audio_export_render" or args.get("action") != "mixdown_start"):
            reasons.append("export_pending")
        if name == "audio_export_render" and args.get("action") == "mixdown_start":
            reasons.extend(r for r in self.pause_prints
                           if not (r == "unexpected_silence" and args.get("expect_sound") is False))
        if not reasons:
            return None
        record = {"tool": name, "reasons": reasons}
        self.deferred.append(record)
        return {"status": "not_run", "deferred_by_user_activity": True, "collaboration": record,
                "error": "Not submitted (" + ", ".join(reasons) + "). Check just this target before resuming."}

    def summary(self):
        if not (self.modal_open or self.yields or self.refreshes or self.pause_prints or self.deferred or self.unknown):
            return {}
        return {"ui_yields": self.yields, "handoffs": self.refreshes, "wait_ms": round(self.wait_ms, 1),
                "print_warnings": self.pause_prints, "deferred_groups": len(self.deferred),
                "outcome_unknown": self.unknown, "reasons": sorted(
                    {r for d in self.deferred for r in d["reasons"]} | ({"modal_dialog_open"} if self.modal_open else set()))}


def direct_edit(fn):
    """Direct Studio MIDI loops have no outer MCP batch. Relinquish on
    a captured drag after the WHOLE tool returns and the mailbox unlocks."""
    @wraps(fn)
    def edit(*args, **kwargs):
        if _CURRENT.get() is not None or batch_scope.current() is not None:
            return fn(*args, **kwargs)
        with handoffs() as turn:
            result = fn(*args, **kwargs)
            if turn.refresh:
                turn.invalidate()
                clock = time.monotonic()
                for _ in range(8):
                    if not turn.drag_thread or not captured(turn.drag_thread):
                        break
                    time.sleep(.015)
                turn.wait_ms = (time.monotonic() - clock) * 1000
                if isinstance(result, dict):
                    result = {**result, "collaboration": {**turn.summary(),
                              "pause": bool(turn.drag_thread and captured(turn.drag_thread))}}
            return result
    return edit
