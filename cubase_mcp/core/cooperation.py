"""D79. Cooperative handoff at *completed tool* boundaries only.

No sleeping/pumping during writes. Hints from verified replies carry no key
codes, cursor data or window titles. A hint is a reason to discard observations,
not proof of an edit. Native identity & value guards remain authoritative.
"""
from __future__ import annotations

from contextlib import contextmanager
from collections import deque
from contextvars import ContextVar
from dataclasses import dataclass, field
from functools import wraps
from math import isfinite
import os
import time

from . import batch_scope, transaction
from .aci_errors import receipt

_CURRENT: ContextVar[Turn | None] = ContextVar("cubase_turn", default=None)

# Playhead handover. Evidence is only ever a pair of qualified transport
# snapshots that reached this Turn anyway. Nothing here asks the host.
# These windows are evidence thresholds, not claims about the source of a seek.
STOPPED_JUMP_SECONDS = 0.02   # far above ms rounding of a reported position
PLAY_LEAD_SECONDS = 2.0       # reply latency allowance before "ahead of the clock"
PLAY_DRIFT = 0.01             # per elapsed second
SETTLE_SECONDS = 0.75         # our own stop/locate may still land after its reply
PLAYING_JUMP = True           # False: stopped evidence only (Arranger chain, external sync)
# Round 5. A step back while rolling is judged only against a cycle state
# (cycle_enabled, left, right) that this turn saw unchanged on both sides of it.
BACK_JUMP_SECONDS = 0.5       # smallest step back examined. Also the tolerance at the loop edges
REPLAY_SECONDS = 0.002        # a position already seen in this turn is a repeat, never a move
PLAYING_BACK_JUMP = True      # False: never judge a step back
# Round 5. Let the bridge compare the cursor itself, on its UI thread, right
# before our own locate or Play. Uses only selectors the bridge already has.
GUARD_OWN_TRANSPORT = True
BACK = "playhead_jumped_back_during_playback"
# Host writes known not to place the project cursor. Every other host write
# may move it and therefore suspends the comparison instead of pausing work.
PLAYHEAD_NEUTRAL = ("midi_", "mixer_")
PLAYHEAD_NEUTRAL_TOOLS = frozenset({"part_create"})
_clock = time.monotonic


def _playhead(row):
    """(seconds, stopped, rolling) of a complete transport snapshot, else None.

    A position_seconds without both flags in the same row is some other
    position (marker, event, write header) and is never used.
    """
    pos, play, rec = row.get("position_seconds"), row.get("playing"), row.get("recording")
    if (type(play) is not bool or type(rec) is not bool or type(pos) not in (int, float)
            or row.get("position_unit", "seconds") != "seconds"):
        return None
    try:
        pos = float(pos)
    except OverflowError:
        return None
    if not isfinite(pos):
        return None
    return pos, not play and not rec, play and not rec


def _loop(row):
    """(cycle_enabled, left, right) of a row that carries all three native values, else None."""
    on, left, right = row.get("cycle_enabled"), row.get("left_seconds"), row.get("right_seconds")
    if type(on) is not bool or type(left) not in (int, float) or type(right) not in (int, float):
        return None
    try:
        left, right = float(left), float(right)
    except OverflowError:
        return None
    return (on, left, right) if isfinite(left) and isfinite(right) else None


def _same_loop(a, b):
    return a[0] is b[0] and all(abs(a[i] - b[i]) <= STOPPED_JUMP_SECONDS for i in (1, 2))


def manual_back_jump(old, pos, lo, hi, loop) -> bool:
    """True only if no cycle wrap puts a rolling cursor at `pos` after `old`.

    lo..hi bounds the wall time between the two samples. `loop` held on both
    sides. Every doubtful case answers False: the work continues.
    """
    on, left, right = loop
    edge = BACK_JUMP_SECONDS
    if old - pos <= edge:
        return False
    if not on:
        return True
    span = right - left
    if span <= 0:
        return False                      # reversed or empty range: not modelled
    if old > right + edge:
        return True                       # already beyond the loop: playback runs on
    if pos < left - edge or pos > right + edge:
        return True                       # a wrap lands inside the loop
    lo = max(0.0, lo * (1 - PLAY_DRIFT) - PLAY_LEAD_SECONDS)
    hi = hi * (1 + PLAY_DRIFT) + PLAY_LEAD_SECONDS
    reach = max(0.0, right - old)         # run time up to the right locator
    if reach > hi:
        return True                       # could not have wrapped yet
    first = max(lo, reach)
    width = hi - first
    if width + 2 * edge >= span:
        return False                      # several cycles possible: any phase fits
    off = (pos - left - (old + first - right)) % span
    return width + edge < off < span - edge


if os.name == "nt":
    import ctypes
    from ctypes import wintypes as w

    # Cache the ABI layout only. A fresh buffer and a fresh GUI sample are
    # required at every boundary, including during the short release grace.
    class _GuiInfo(ctypes.Structure):
        _fields_ = [("size", w.DWORD), ("flags", w.DWORD), ("active", w.HWND),
                    ("focus", w.HWND), ("capture", w.HWND), ("owner", w.HWND),
                    ("move", w.HWND), ("caret", w.HWND), ("rect", w.RECT)]


_MENU_FLAGS = 0x04 | 0x08 | 0x10  # GUI_INMENUMODE, GUI_SYSTEMMENUMODE, GUI_POPUPMENUMODE
_MENU = "manual_menu_active"
_CAPTURE = "manual_capture_active"


def captured(thread: int) -> str | None:
    """Classify existing mouse capture on the observed host thread only.

    Custom plug-in popups can capture the mouse without entering a Windows
    menu loop. Capture alone does not identify a drag. No window or key data
    is retained, and menu flags without capture do not create a new gate.
    """
    if os.name != "nt" or not thread:
        return None
    info = _GuiInfo()
    info.size = ctypes.sizeof(info)
    try:
        if ctypes.windll.user32.GetGUIThreadInfo(w.DWORD(thread), ctypes.byref(info)) and info.capture:
            return _MENU if info.flags & _MENU_FLAGS or info.owner else _CAPTURE
    except (AttributeError, OSError, OverflowError):
        pass
    return None


def capture_reason(active):
    return _MENU if active == _MENU else _CAPTURE


def _release_delay(start, active):
    # A menu already owns the interaction. For unclassified capture, retain
    # the 8 x 15 ms release grace but charge timer overshoot to the budget.
    if not active or active == _MENU:
        return 0.0
    return max(0.0, min(.015, .120 - (time.monotonic() - start)))


def observed(reply: dict, identity) -> None:
    turn = _CURRENT.get()
    if turn is None:
        return
    if identity is not None:
        turn.ui_thread = getattr(identity, "thread", 0)
    timing = reply.get("timing")
    if not isinstance(timing, dict):
        return
    if timing.get("yield_for_ui") in (1, 2) or timing.get("gesture_active") is True:
        turn.refresh = True
    if timing.get("gesture_active") is True and identity is not None:
        turn.drag_thread = identity.thread
    if timing.get("yield_for_ui"):
        turn.yields += 1


def _offline_synth(args):
    jobs = args.get("jobs")
    if isinstance(jobs,dict):
        jobs = [jobs]
    if not isinstance(jobs,list) or not jobs:
        return False
    for j in jobs:
        if not isinstance(j,dict) or j.get("action","edit") not in (
                "guide","capabilities","inspect","tables","routes","plan","audition","edit","params","reload_check",
                "init","export","compare",
                "search","preview"):
            return False
        for obj in (j, j.get("compare")):
            if isinstance(obj,dict) and any(k in obj for k in (
                    "track","part","midi_track","scope","voices","editor_session","wire")):
                return False
    return True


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


unresolved_generation = 0

def unresolved(request_id=None):
    global unresolved_generation
    unresolved_generation += 1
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
    receipt_pending: bool = False
    review_write: bool = False
    pending_export: int | None = None
    yielded_drag: bool = False
    modal_open: bool = False
    ui_thread: int = 0
    recording: bool | None = None
    playing: bool | None = None
    takeover: str | None = None
    transport_origin: bool = False
    # Playhead baseline of this turn. Armed by before(), so direct tools keep their semantics.
    watch: bool = False
    mover: bool = False            # the running tool may itself place the cursor
    closed: bool = True            # the last tool reached finish()
    own_at: float = float("-inf")  # when our last possible cursor move ended
    cursor: float | None = None
    cursor_at: float = 0.0
    tool_start: float = 0.0
    cursor_earliest: float = 0.0
    cursor_stopped: bool = False
    cursor_rolling: bool = False
    cursor_trusted: bool = False   # settled and not produced by our own move
    cursor_pre: float | None = None  # trusted stopped position before our own command
    cursor_id: int = 0
    state_id: int = 0  # a read-batch header may only contain the Record flag
    cursor_scope: dict = field(default_factory=dict)
    # Round 5
    cursor_exact: bool = False     # self.cursor is the bridge's own double, not a summary
    cursor_guard: float | None = None  # exact trusted stopped position for one native compare-and-act
    cursor_seen: deque = field(default_factory=lambda: deque(maxlen=32))
    cursor_back: tuple | None = None   # a step back waiting for the cycle state after it
    loop: tuple | None = None      # settled (cycle_enabled, left, right), not from our own tool
    # A verified, completed scoped Stop. Its position can still change, e.g.
    # Return to Start Position on Stop. Only compare; never force restoration.
    stopped_sample: tuple[str, float, int] | None = None
    probe_stop: bool = False

    def _forget_playhead(self):
        self.cursor = self.cursor_pre = self.cursor_guard = self.cursor_back = self.loop = None
        self.cursor_stopped = self.cursor_rolling = self.cursor_trusted = self.cursor_exact = False
        self.cursor_seen.clear()
        self.stopped_sample = None
        self.probe_stop = False

    def stopped_guard(self):
        """One-shot. The exact stopped position this batch last trusted, for the
        tool that is about to place the cursor or start playback itself."""
        guard, self.cursor_guard = self.cursor_guard, None
        if not GUARD_OWN_TRANSPORT or self.takeover or not (self.watch and self.mover):
            return None
        return guard

    def hand_back(self, tool, reason):
        """A native guard refused our command before any write. Same receipt
        as a step withheld by before()."""
        self.takeover = self.takeover or reason
        self.refresh = True
        record = {"tool": tool, "reasons": [self.takeover]}
        self.deferred.append(record)
        return dict(status="not_run", outcome="not_submitted", deferred_by_user_activity=True,
                    collaboration=record, retryable=False, automatic_retry_allowed=False,
                    error="Not submitted. Control returned to the user. Keep completed items, including manual edits.")

    def _loop_seen(self, loop, now):
        if loop is None:
            return
        back, self.cursor_back = self.cursor_back, None
        if self.mover or now - self.own_at < SETTLE_SECONDS:
            self.loop = None  # may still reflect our own toggle or locator write
            return
        if (back is not None and not self.takeover and _same_loop(back[4], loop)
                and manual_back_jump(*back[:4], loop)):
            self.takeover = BACK
        self.loop = loop

    def _playhead_seen(self, reply, row, replay=False, loop_row=None):
        rid = reply.get("id")
        exact = type(rid) is int and rid > 0
        if exact:
            if rid <= self.cursor_id:
                return  # duplicate or late receipt: no evidence, no new baseline
        for key in ("active_root", "project_id"):
            value = reply.get(key)
            if isinstance(value, str) and value and self.cursor_scope.setdefault(key, value) != value:
                # Another timeline. The project guards own that decision.
                self.cursor_scope[key] = value
                self._forget_playhead()
        before = reply.get("before")
        spot = _playhead(row)
        pre = self.cursor_pre
        if isinstance(before, dict) or spot is not None:
            self.cursor_pre = None
        if pre is not None and isinstance(before, dict) and not self.takeover:
            # Our own move reports where the cursor was before it. Too late for
            # this command, in time for every later one.
            was = _playhead(before)
            if was is not None and was[1] and abs(was[0] - pre) > STOPPED_JUMP_SECONDS:
                self.takeover = "playhead_moved_while_stopped"
        if spot is None:
            return
        if exact:
            self.cursor_id = rid
        pos, stopped, rolling = spot
        now = _clock()
        old = self.cursor
        live = old is not None and self.cursor_trusted and not self.mover and not self.takeover
        both = old is not None and rolling and self.cursor_rolling
        # Only a sample known to be newer than the baseline can show a step
        # back: a numbered native reply, or a summary in a turn that never saw
        # a numbered one. A value seen before is a cached or repeated answer.
        back = both and old - pos > BACK_JUMP_SECONDS and not replay and (exact or not self.cursor_id)
        if back:
            self.cursor_back = (old, pos, max(0.0, self.tool_start - self.cursor_at),
                                now - self.cursor_earliest, self.loop) if (
                live and PLAYING_JUMP and PLAYING_BACK_JUMP and self.loop is not None) else None
        # The cycle state of this very sample, or of a later one, settles it.
        self._loop_seen(_loop(loop_row if isinstance(loop_row, dict) else row), now)
        if both:
            if not back:
                gap = now - self.cursor_at
                lead = pos - old - gap
                if lead < 0:
                    # Normal latency, a small or unproven step back, a repeated or
                    # cached reply. Keep the freshest baseline so staleness can
                    # never look like a jump.
                    return
                # The previous position may have been sampled near the beginning
                # of its tool, even if the reply arrived much later. Compare with
                # the largest elapsed time consistent with both observations.
                max_gap = max(gap, now - self.cursor_earliest)
                # Right locator before left with cycle on: forward skips are not modelled.
                skip = self.loop is not None and self.loop[0] and self.loop[1] > self.loop[2]
                if (live and PLAYING_JUMP and not skip
                        and pos - old > PLAY_LEAD_SECONDS + (1 + PLAY_DRIFT) * max_gap):
                    self.takeover = "playhead_jumped_during_playback"
            # else: a fresh sample behind the baseline is the new baseline
        elif live and stopped and self.cursor_stopped and abs(pos - old) > STOPPED_JUMP_SECONDS:
            self.takeover = "playhead_moved_while_stopped"
        if (not exact and stopped and self.cursor_stopped and self.cursor_exact and old is not None
                and abs(pos - old) <= STOPPED_JUMP_SECONDS):
            pos, exact = old, True  # a rounded summary of the same spot never replaces the native value
        self.cursor_trusted = not self.mover and (self.cursor_trusted or now - self.own_at >= SETTLE_SECONDS)
        self.cursor_earliest = self.tool_start
        self.cursor, self.cursor_at, self.cursor_stopped, self.cursor_rolling = pos, now, stopped, rolling
        self.cursor_exact = exact

    def transport_seen(self, reply, playhead=True):
        # Observations are from the current turn only. An existing recording
        # is not a lock. Only an observed handover interrupts the old sequence.
        rid = reply.get("id")
        if self.watch:
            # An archive may describe a *past* change of Play/Record. It cannot
            # establish a new playhead or poison the live replay suppression.
            if reply.get("recovered_from_archive") is True or (
                    type(rid) is int and 0 < rid and (rid <= self.cursor_id or rid < self.state_id)):
                return
            if type(rid) is int and rid > self.state_id:
                self.state_id = rid
        after = reply.get("after")
        row = after if isinstance(after, dict) else reply
        rec = row.get("recording", reply.get("recording"))
        play = row.get("playing", reply.get("playing"))
        if type(rec) is bool:
            if self.recording is False and rec and not self.takeover:
                self.takeover = "recording_started_during_batch"
            self.recording = rec
        if type(play) is bool:
            if (self.playing is not None and self.playing != play
                    and not self.transport_origin and not self.takeover):
                self.takeover = "playback_changed_during_batch"
            self.playing = play
        if playhead and self.watch:
            spot = _playhead(row)
            replay = spot is not None and any(abs(spot[0] - p) <= REPLAY_SECONDS for p in self.cursor_seen)
            if spot is not None:
                self.cursor_seen.append(spot[0])
            self._playhead_seen(reply, row, replay, reply.get("locators_and_punch"))
            if self.stopped_sample and spot and not self.mover and type(rid) is int and rid > self.stopped_sample[2]:
                # A qualified later native read supersedes the one-shot probe.
                # Do not attribute a change to a human, Cubase or another client.
                if not spot[1] or abs(spot[0] - self.stopped_sample[1]) > STOPPED_JUMP_SECONDS:
                    self.takeover = self.takeover or "transport_changed_after_stop"
                elif spot[1]:
                    self.cursor_trusted = True
                self.stopped_sample = None
                self.probe_stop = False
        if self.takeover:
            self.refresh = True

    def changed_project(self):
        self._forget_playhead()
        self.refresh = True
        self.takeover = self.takeover or "active_project_changed"

    @property
    def busy(self):
        return bool(self.takeover or self.modal_open or self.unknown or self.receipt_pending or self.review_write
                    or self.drag_thread or self.pending_export or "export_pending" in self.pause_prints)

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
        self.closed = True
        if self.mover:
            self.own_at = _clock()
        if not isinstance(result, dict):
            return
        transport = name in ("transport_read","transport_control")
        # A plain locate returns only before/after. A stop-move-resume result is
        # left to its in-tool observations: its `after` predates the resume.
        located = (name == "transport_control" and isinstance(result.get("after"),dict)
                   and "playback_pause" not in result)
        if isinstance(result.get("recording"),bool) or (transport and "playing" in result) or located:
            self.transport_seen(result, transport)
        if (located and args.get("action") == "set_position" and result.get("status") in ("applied","unchanged")
                and result.get("effect_verified") is True and self.cursor is not None
                and self.cursor_stopped and not self.takeover):
            # Natively verified while stopped: nothing of ours is still in flight.
            spot = _playhead(result["after"])
            if spot is not None and spot[1] and abs(spot[0] - self.cursor) <= STOPPED_JUMP_SECONDS:
                self.cursor_trusted = True
        if result.get("busy") is True and result.get("reason") == "modal_dialog_open":
            self.modal_handoff()
        if (self.unknown_request and result.get("recovered_from_archive") is True
                and result.get("outcome") == "retained" and str(result.get("request_id")) == self.unknown_request):
            self.unknown = False
            self.unknown_request = None
        if name in batch_scope.PROJECT_TOOLS and name != "project_save" and result.get("status") not in (
                "partial", "incomplete", "refused", "failed", "not_run", "templates_listed", "unknown", "not_submitted"):
            self.project_id = result.get("project_id") if name != "project_close" else None
            if scope:
                scope.resume_project_id = self.project_id if self.refreshes else None
            self.recording = self.playing = None
            self._forget_playhead()
            self.cursor_id = self.state_id = 0
            self.cursor_scope.clear()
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
        if self.write:
            risk = receipt(result)
            if risk.unknown:
                rid = result.get("unknown_request_id", result.get("request_id"))
                self.unknown_request = str(rid) if rid is not None else None
            self.unknown |= risk.unknown
            self.receipt_pending |= risk.pending
            self.review_write |= risk.review

    async def before(self, name, args, write):
        import anyio
        self.write = write
        local = name in ("media_search","wav_export_verify","mediabay_cache_search") or (
            name=="synth_patch" and _offline_synth(args))
        # A pure status read is an observation, not a transport action of ours.
        status = name == "transport_control" and args.get("action") == "status"
        self.transport_origin = name in ("transport_control","audio_listen","audio_export_render") and not status
        if self.mover and not self.closed:
            self.own_at = _clock()  # the previous tool raised. It ended no later than now
        self.cursor_back = None
        self.tool_start = _clock()
        self.watch, self.closed = True, False
        self.mover = self.transport_origin or bool(
            write and not local and not status
            and not (name.startswith(PLAYHEAD_NEUTRAL) or name in PLAYHEAD_NEUTRAL_TOOLS))
        self.cursor_pre = self.cursor_guard = None
        self.probe_stop = bool(self.stopped_sample and write and not local and not status and not self.mover)
        if self.mover:
            stopped, self.stopped_sample = self.stopped_sample, None
            if (stopped is not None and name == "transport_control" and
                    args.get("action") in ("set_position","set_locators","play","stop")):
                # A Stop may not yet be a settled baseline for jump detection.
                # Still pass its verified double to the native compare-and-act.
                self.cursor_guard = stopped[1]
            if self.cursor_trusted and self.cursor_stopped:
                self.cursor_pre = self.cursor
                if name == "transport_control" and self.cursor_exact:
                    self.cursor_guard = self.cursor
            self.cursor_trusted = False
            self.loop = self.cursor_back = None  # our tool may toggle Cycle, set locators or move the cursor
        # Catch input capture that started AFTER the previous reply was sampled.
        # The identity belongs to this turn. Poll no window titles or pointer data.
        if self.ui_thread and not self.drag_thread and not self.takeover and not local:
            if captured(self.ui_thread):
                self.drag_thread = self.ui_thread
        if self.refresh or self.drag_thread:
            if self.drag_thread:
                clock = time.monotonic()
                # Bounded grace, never inside a tool, lock or native call.
                active = captured(self.drag_thread)
                for _ in range(0 if self.yielded_drag else 8):
                    delay = _release_delay(clock, active)
                    if not delay:
                        break
                    await anyio.sleep(delay)
                    active = captured(self.drag_thread)
                if not active:
                    self.drag_thread = 0
                self.yielded_drag = bool(active)
                if active and not self.takeover:
                    self.takeover = capture_reason(active)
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
        if name == "audio_export_render" and (args.get("action") in ("mixdown_status","mixdown_poll")
                or (args.get("action")=="mixdown_cancel" and not self.takeover)):
            return None
        # External map files do not touch the host, even during a print.
        if (name == "expression_map" and args.get("action", "read") in ("read", "preview", "edit")
                and not (write and (self.unknown or self.receipt_pending or self.review_write))):
            return None
        if self.takeover and not local and not status and (write or name not in (
                "transport_read","cubase_status","project_history","mixdown_status")):
            reasons = [self.takeover]
            if self.unknown:
                reasons.append("previous_write_unknown")
            record = {"tool":name,"reasons":reasons}
            self.deferred.append(record)
            return dict(status="not_run",outcome="not_submitted",deferred_by_user_activity=True,
                        collaboration=record,retryable=False,automatic_retry_allowed=False,
                        error="Not submitted. Control returned to the user. Keep completed items, including manual edits.")
        if local and not (self.unknown or self.receipt_pending or self.review_write):
            return None
        if not write and (not self.pending_export or name in ("media_search", "wav_export_verify")):
            return None
        reasons = []
        if self.drag_thread:
            reasons.append(capture_reason(active))
        if self.unknown:
            reasons.append("previous_write_unknown")
        if self.receipt_pending:
            reasons.append("previous_receipt_pending")
        if self.review_write:
            reasons.append("previous_write_needs_review")
        if self.pending_export and (name != "audio_export_render" or args.get("action") != "mixdown_start"):
            reasons.append("export_pending")
        if name == "audio_export_render" and args.get("action") == "mixdown_start":
            reasons.extend(r for r in self.pause_prints
                           if not (r == "unexpected_silence" and args.get("expect_sound") is False))
        if not reasons:
            return None
        record = {"tool": name, "reasons": reasons}
        self.deferred.append(record)
        out = {"status": "not_run", "deferred_by_user_activity": True, "collaboration": record,
               "error": "Not submitted (" + ", ".join(reasons) + "). Check the affected targets before resuming."}
        if self.receipt_pending or self.review_write or self.unknown:
            out.update(retryable=False, automatic_retry_allowed=False)
        return out

    def summary(self):
        if not (self.takeover or self.modal_open or self.yields or self.refreshes or self.pause_prints or self.deferred
                or self.unknown or self.receipt_pending or self.review_write):
            return {}
        return {"ui_yields": self.yields, "handoffs": self.refreshes, "wait_ms": round(self.wait_ms, 1),
                **({"handed_back":self.takeover} if self.takeover else {}),
                **({"unresolved_request_id": self.unknown_request} if self.unknown and self.unknown_request else {}),
                "print_warnings": self.pause_prints, "deferred_groups": len(self.deferred),
                "outcome_unknown": self.unknown, "receipt_pending": self.receipt_pending,
                "previous_write_needs_review": self.review_write, "reasons": sorted(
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
                active = turn.drag_thread and captured(turn.drag_thread)
                for _ in range(8):
                    delay = _release_delay(clock, active)
                    if not delay:
                        break
                    time.sleep(delay)
                    active = captured(turn.drag_thread)
                turn.wait_ms = (time.monotonic() - clock) * 1000
                if isinstance(result, dict):
                    result = {**result, "collaboration": {**turn.summary(), "pause": bool(active),
                              **({"capture": capture_reason(active)} if active else {})}}
            return result
    return edit
