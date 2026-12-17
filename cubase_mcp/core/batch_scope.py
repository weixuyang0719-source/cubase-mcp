"""State shared by the tool calls of one cubase_batch (steps or code) - deploy 29 Part D.

What used to be re-read before every nested call is read once per batch:
- the active project (status + activation gate): the DLL itself refuses an op whose expected_pid/expected_root is not
  the active project (`expected_active_root_mismatch`) and refuses writes while one of its receipts is pending, so
  repeating that census before every inner call only re-checks what Cubase/the DLL enforce. It is re-read after any
  failure and after a call that opens/switches/closes/creates a project.
- a few context reads (time grid, tick->seconds coordinates, automation bindings, track tree), each invalidated by any
  write that can change it (and every write invalidates the track tree). Read-backs that verify a write are never
  served from here: a write clears the reads it could affect before anything is read again.

Also records per-exchange timings (Python side: published -> reply observed; DLL side: main_thread_us).
"""
from __future__ import annotations

from collections import deque
from contextlib import contextmanager
from contextvars import ContextVar
import copy
from dataclasses import dataclass, field
from typing import Any, Iterator

# op name -> which write ops (by name fragment) make a cached reply stale
# d44: menu commands (dispatch_command: Edit > Undo ...) and UI-lane actions (ui_*: dialog answers, clicks) can
# change anything, so they invalidate every cached read.
_ANY = ("dispatch", "command", "ui_", "transaction", "apply_to_set")
_TEMPO = ("tempo", "time_signature", "history", "project", "import_midi_file", "undo_", "redo_") + _ANY
_STRUCTURE = ("track", "insert_plugin", "load_instrument", "remove_plugin", "reorder", "unload", "plugin_automation",
              "insert", "strip", "automation_lane", "render_in_place", "import", "clear_",
              "load", "project", "history", "module", "channel", "sidechain", "routing", "undo_", "redo_") + _ANY
_PLUGIN_BINDINGS = _STRUCTURE + ("plugin", "instrument", "preset", "drop_file")
_AUTOMATION = ("automation", "plugin", "instrument", "insert", "parameter", "strip", "channel", "track", "mixer",
               "volume", "pan", "load", "clear_") + _TEMPO
_AUDIO_GEOM_MUTATORS = ("audio_event_geometry", "audio_event_properties", "duplicate_audio_event", "split_audio_event",
                        "delete_audio_events", "crossfade", "import", "render_in_place", "track",
                        "tempo", "time_signature", "project", "undo_", "redo_", "history") + _ANY
CACHEABLE: dict[str, tuple[str, ...] | None] = {
    "inspect_time_grid": _TEMPO,
    "inspect_project_native_coordinates": _TEMPO,
    "inspect_mixer_automation_parameter_bindings": _PLUGIN_BINDINGS,
    "inspect_project_track_tree": None,  # None: every write invalidates it
    # d44 (per tool call too): the MixConsole channel census; any write drops it, so a read-back after a write always
    # goes to Cubase
    "inspect_mixer_channel_state": None,
}
# Build 52 prep (x1 under 100), used only when the bridge is build 52 (Scope.build52, set by host.active_project):
# reads a tool call repeats, or that prefetch() sends ahead in the same exchange as the read it is waiting for.
# Point/lane reads drop on any automation, plug-in, channel, track or tempo write; the rest on any write (None), so
# every read-back after a write still goes to Cubase. Older bridges keep exactly the d50 cache.
CACHEABLE_52: dict[str, tuple[str, ...] | None] = {
    "inspect_native_project_activation_gate": None,
    "transport_status": None,
    "inspect_project_track_row_selection": None,
    "inspect_project_track_mixer_identity": _STRUCTURE,
    "inspect_instrument_load": None,
    "inspect_mixer_field_raw": None,
    "inspect_audio_event_geometry": _AUDIO_GEOM_MUTATORS,
    "inspect_audio_event_fades": None,
    "inspect_marker_tracks": None,
    "inspect_headless_audio_export_signal_path": None,
    "inspect_native_project_path": ("save", "project") + _ANY,
    "preview_plugin_automation_points": _AUTOMATION,
    "inspect_existing_automation_points": _AUTOMATION,
    "inspect_channel_automation_lane": _AUTOMATION,
    "preview_channel_automation_points": _AUTOMATION,
}
# tools after which the active project must be resolved again
PROJECT_TOOLS = frozenset({"project_create", "project_switch", "project_close", "project_open", "project_save"})


@dataclass
class Scope:
    project: Any = None          # host.Project resolved once
    identity: Any = None         # mailbox.HostIdentity of the replies that resolved it
    reads: dict[str, dict] = field(default_factory=dict)
    hits: int = 0
    misses: int = 0
    census: int = 0
    exchanges: int = 0       # real Cubase exchanges made inside this batch
    writes: int = 0
    per_call: bool = False   # d44: one tool call's read cache only (the project is not held here)
    build52: bool = False    # host.active_project: the bridge is build 52 (CACHEABLE_52 applies)
    resume_project_id: str | None = None  # survives invalidation after a handoff

    # One cubase_batch only. Paths are hints for native ID-checked detail reads, never event data.
    audio_paths: dict[str, tuple[int, ...]] = field(default_factory=dict)

    def reset(self) -> None:
        self.audio_paths.clear()
        self.project = self.identity = None
        self.reads.clear()


_SCOPE: ContextVar[Scope | None] = ContextVar("cubase_batch_scope", default=None)


_FRESH_READS: ContextVar[bool] = ContextVar("cubase_fresh_reads", default=False)


@contextmanager
def fresh_reads() -> Iterator[None]:
    """Observe the host again even if an outer batch has memoized reads."""
    token = _FRESH_READS.set(True)
    try:
        yield
    finally:
        _FRESH_READS.reset(token)


def needs_fresh_reads() -> bool:
    return _FRESH_READS.get()


def current() -> Scope | None:
    return _SCOPE.get()


@contextmanager
def batch() -> Iterator[Scope]:
    """One scope for the calls of one batch; a nested batch reuses the outer one."""
    outer = _SCOPE.get()
    if outer is not None:
        yield outer
        return
    scope = Scope()
    token = _SCOPE.set(scope)
    try:
        yield scope
    finally:
        _SCOPE.reset(token)


@contextmanager
def tool_call() -> Iterator[Scope]:
    """d44: the context reads of ONE tool call (time grid, coordinates, bindings, track tree, MixConsole census) are
    read once until a write can change them - what a cubase_batch already did for its calls (inside one, the batch
    scope is used as is). The active project stays the host's per-mailbox cache, not this scope's."""
    outer = _SCOPE.get()
    if outer is not None:
        yield outer
        return
    scope = Scope(per_call=True)
    token = _SCOPE.set(scope)
    try:
        yield scope
    finally:
        _SCOPE.reset(token)


def _cacheable(scope: Scope | None, op: str) -> bool:
    return not needs_fresh_reads() and scope is not None and (op in CACHEABLE or (scope.build52 and op in CACHEABLE_52))


def _stale_by(scope: Scope, op: str) -> tuple[str, ...] | None:
    return CACHEABLE[op] if op in CACHEABLE else CACHEABLE_52.get(op)


def _lookup(command: str) -> dict | None:
    """Scope-owned data. Only cached_read may return a copy to a caller."""
    scope = _SCOPE.get()
    if not _cacheable(scope, command.partition(":")[0]):
        return None
    hit = scope.reads.get(command)
    if hit is None:
        scope.misses += 1
        return None
    scope.hits += 1
    return hit


def has_cached_read(command: str) -> bool:
    """Probe for prefetch/deferral, without cloning a potentially large reply to discard it."""
    return _lookup(command) is not None


def cached_read(command: str) -> dict | None:
    hit = _lookup(command)
    if hit is None:
        return None
    try:
        return copy.deepcopy(hit)
    except MemoryError:
        # The cached snapshot was private. Transfer ownership once, never return
        # a mutable object that a later call can still hit.
        scope = _SCOPE.get()
        if scope is None or scope.reads.get(command) is not hit:
            raise
        return scope.reads.pop(command)


def prefetch(session: Any, *commands: str) -> None:
    """Build 52 prep: queue reads the tool call is about to make so they ride in the NEXT exchange (read_batch or the
    transaction the queue sends anyway); the later identical read is answered from this call's cache. Only inside a
    tool call with a deferral queue (a real MailboxSession on a bridge with transactions); otherwise nothing is sent."""
    from . import transaction as _txn
    scope = _SCOPE.get()
    if (scope is None or not scope.build52 or _txn.current() is None or not hasattr(type(session), "_deferral_queue")
            or "transaction" not in set(getattr(session, "capabilities", None) or ())):
        return
    for command in commands:
        if _cacheable(scope, command.partition(":")[0]) and not has_cached_read(command):
            session.call(command)


def store_read(command: str, reply: dict) -> None:
    scope = _SCOPE.get()
    if _cacheable(scope, command.partition(":")[0]) and reply.get("ok") is True:
        try:
            scope.reads[command] = copy.deepcopy(reply)
        except MemoryError:
            # An optional duplicate must not destroy the verified answer or leave
            # an earlier value under this command.
            scope.reads.pop(command, None)


def note_write(operation: str) -> None:
    """A write was published: drop every cached read it can change."""
    scope = _SCOPE.get()
    if scope is None:
        return
    scope.writes += 1
    scope.audio_paths.clear()
    if operation.startswith("fold_history"):
        return
    try:
        for command in list(scope.reads):
            stale_by = _stale_by(scope, command.partition(":")[0])
            if stale_by is None or any(fragment in operation for fragment in stale_by):
                del scope.reads[command]
    except MemoryError:
        # Publication already happened. Invalidating all is safer than stale state
        # or losing the receipt during housekeeping.
        scope.reads.clear()


def forget(op: str) -> None:
    """d58py: drop cached replies of one read op (a state that moves on its own, e.g. the transport after Play)."""
    scope = _SCOPE.get()
    if scope is not None:
        if op == "inspect_project_track_tree":
            scope.audio_paths.clear()
        for command in [c for c in scope.reads if c.partition(":")[0] == op]:
            del scope.reads[command]


def note_failure() -> None:
    """Any failed call: resolve the project and every context read again."""
    scope = _SCOPE.get()
    if scope is not None:
        scope.reset()


# ---- timings ----------------------------------------------------------------------------------------------------
TIMINGS: deque[dict] = deque(maxlen=4000)


@dataclass
class Timing:
    exchanges: int = 0
    native_ms: float = 0
    round_trip_ms: float = 0
    measured: int = 0
    max_native: tuple[float, str] | None = None
    max_tick_gap: float | None = None
    pumped: int | None = None
    yielded: int = 0
    slowest: list = field(default_factory=list)

    def add(self, row: dict) -> None:
        self.exchanges += 1
        op = row.get("op") or "?"
        trip = row.get("published_to_observed_ms") or 0.0
        self.round_trip_ms += trip
        self.slowest = sorted([*self.slowest, (trip, op)], reverse=True)[:3]
        native = row.get("native_handler_ms")
        if native is not None:
            self.native_ms += native
            self.measured += 1
            self.max_native = max(self.max_native or (0, ""), (native, op))
        pumped = row.get("ui_pumped_ticks")
        if pumped is not None:
            self.pumped = (self.pumped or 0) + pumped
        # Without a nested tick there was no timer-gap sample, even if the
        # native counter is zero. Neither metric measures mouse response.
        if pumped and row.get("ui_max_stall_ms") is not None:
            self.max_tick_gap = max(self.max_tick_gap or 0, row["ui_max_stall_ms"])
        self.yielded += int(bool(row.get("yield_for_ui")))

    def summary(self) -> dict:
        return {"exchanges": self.exchanges, "native_ms": round(self.native_ms, 1),
                "native_measured": self.measured, "round_trip_ms": round(self.round_trip_ms, 1),
                "slowest": [[op, round(ms, 1)] for ms, op in self.slowest],
                "max_handler_ms": self.max_native[0] if self.max_native else None,
                "max_handler_op": self.max_native[1] if self.max_native else None,
                "max_nested_timer_gap_ms": self.max_tick_gap, "ui_pumped_ticks": self.pumped,
                "ui_yields": self.yielded}


_CAPTURES: ContextVar[tuple] = ContextVar("cubase_timing_captures", default=())


@contextmanager
def timing_capture(enabled: bool = True) -> Iterator[Timing | None]:
    """Constant space per observer. The context follows AnyIO worker calls,
    and direct Studio callers can record a sequence without enabling MCP timing."""
    if not enabled:
        yield None
        return
    capture = Timing()
    token = _CAPTURES.set((*_CAPTURES.get(), capture))
    try:
        yield capture
    finally:
        _CAPTURES.reset(token)


def record_timing(operation: str, published_ns: int, observed_ns: int, staged_ns: int, reply: dict) -> None:
    scope = _SCOPE.get()
    if scope is not None:
        scope.exchanges += 1
    metadata = reply.get("timing")
    if not isinstance(metadata, dict):
        metadata = {}
    row = {
        "op": operation, "staged_to_published_ms": (published_ns - staged_ns) / 1e6,
        "published_to_observed_ms": (observed_ns - published_ns) / 1e6,
        "native_handler_ms": (reply.get("main_thread_us") / 1000.0) if isinstance(reply.get("main_thread_us"), (int, float)) else None,
        "ui_max_stall_ms": reply["ui_max_stall_us"] / 1000.0 if type(reply.get("ui_max_stall_us")) in (int, float) else None,
        "ui_pumped_ticks": reply.get("ui_pumped_ticks") if type(reply.get("ui_pumped_ticks")) is int else None,
        "yield_for_ui": metadata.get("yield_for_ui", 0),
    }
    TIMINGS.append(row)
    for observer in _CAPTURES.get():
        observer.add(row)
