"""Set-based plan for Audio event edits and marker creates (d40, public-path speed).

Many `audio_event_edit` calls (set_fades / set_properties / duplicate / trim_left / trim_right / move) and
`markers_edit(action='create')` calls run as:

  1. ONE read-only transaction for the context: track tree (event identity), time grid + tempo, marker tracks,
     the batch gate (pending receipts, plug-in windows);
  2. ONE read-only transaction for the event state: one geometry read (Cubase returns every Audio event of the project
     with its state token) and the current fades of the events whose fades change;
  3. the writes as few transactions as the bridge allows (state tokens of an event edited twice are chained inside the
     transaction by `${k.state_token}` of a read item placed after the earlier write; marker starts come from
     in-transaction tick->seconds reads by `${k.project_seconds}`);
  4. ONE read-only transaction for the read-back: the same geometry read (all events), the fades / properties of the
     edited events, the marker tracks, and the batch gate again.

Build-40 bridge rules (measured d40 e2, build 6b5d4b0ba4e7e8b4) that split the writes into more transactions. Build 42
lifted ONLY the marker rule (History families: several create_marker per transaction, d42 live a2); the Audio-event
receipt rules stay (d42 live: a trim after a duplicate in one transaction -> previous_Audio_geometry_receipt_pending):
  - receipts are one slot: only the latest write's receipt is pending; a geometry edit (trim/move) or a marker create
    needs it released first, so the retain of the latest write goes right before it;
  - a geometry edit's own retain is refused inside the transaction, so a second geometry edit (or a marker after a
    geometry edit) starts the next transaction;
  - one create_marker per transaction, and nothing after it (a rolled-back create_marker leaks its receipt);
    build 42: up to MAX_MARKERS_PER_TXN (2) adjacent create_marker, the third is refused (d42 live m1).
Nothing is pre-checked that Cubase checks itself; the transaction reply says what was refused and nothing is reported
as applied before the independent read-back confirmed it.
"""
from __future__ import annotations

import math
import os
import struct
from dataclasses import dataclass, field
from typing import Any, Callable

from ..core import transaction as txn
from ..core.mailbox import BridgeError, MailboxSession, ModalDialogUp
from ..core.music import ProjectSeconds, ScoreGrid, resolve_tick
from ..musical_notation import TempoMap, format_tick_position, parse_position
from .audio_event_ops import duplicate_batch_size, _HANDLE, _TOKEN64, _replaces_fade


def _event_gain_matches(props: dict, target_db: float) -> bool:
    # Audio event gain is stored as a binary32 amplitude. It is independent
    # of the MixConsole fader's display precision.
    actual_db = props.get("gain_db")
    if type(actual_db) not in (float, int) or not math.isfinite(actual_db):
        return False
    if "gain_native_linear" not in props:
        return abs(actual_db - target_db) <= 1e-6
    actual = props["gain_native_linear"]
    if type(actual) not in (float, int) or not 0 < actual <= 3.4028235e38:
        return False
    expected = math.pow(10., float(target_db) * .05)
    return (struct.pack(">f", actual) == struct.pack(">f", expected)
            and abs(actual_db - target_db) <= 1e-6)

PLAN_AUDIO_ACTIONS = frozenset({"set_fades", "set_properties", "duplicate", "trim_left", "trim_right", "move"})
_GEOMETRY_ACTIONS = ("trim_left", "trim_right", "move")
_RETAIN = {
    "edit_audio_event_fades": ("retain_audio_event_fades", "audio_fades_request_id"),
    "edit_audio_event_properties": ("retain_audio_event_properties", "audio_properties_request_id"),
    "duplicate_audio_event": ("retain_duplicate_audio_event", "audio_duplicate_request_id"),
    "edit_audio_event_geometry": ("retain_audio_event_geometry_owned", "geometry_request_id"),
}
_TOL = 1e-3  # seconds: positions / lengths compared in the read-back
PLAN_FIRST_WRITE_ENDS = os.environ.get("CUBASE_MCP_PLAN_FIRST_WRITE_ENDS", "1") == "1"
SAME_FAMILY_BLOCK = os.environ.get("CUBASE_MCP_PLAN_SAME_FAMILY_BLOCK", "auto")  # auto: by capability


class PlanFallback(Exception):
    """The plan cannot run this set (nothing was written): the caller runs the calls one by one."""


def plannable(tool: str, args: dict[str, Any]) -> bool:
    """Calls the plan takes. Anything else runs as before (one call at a time)."""
    if not isinstance(args, dict):
        return False
    if tool == "audio_event_edit":
        action, event = args.get("action"), args.get("event")
        if action not in PLAN_AUDIO_ACTIONS or args.get("repeat") is not None or args.get("right_event") is not None:
            return False
        if isinstance(event, list):
            return action in ("set_fades", "set_properties") and bool(event) and all(isinstance(e, str) for e in event)
        if not isinstance(event, str):
            return False
        if action == "duplicate":
            pos = args.get("position")
            return pos is not None and (not isinstance(pos, list) or bool(pos))
        if action in _GEOMETRY_ACTIONS:
            return args.get("position") is not None and not isinstance(args.get("position"), list)
        if action == "set_fades":
            return args.get("fade_in_seconds") is not None or args.get("fade_out_seconds") is not None
        return args.get("gain_db") is not None or args.get("muted") is not None
    if tool == "markers_edit":
        if args.get("action") != "create" or args.get("start") is None or args.get("end") is not None:
            return False
        if args.get("marker_type") not in (None, "position") or args.get("track") is not None:
            return False
        try:
            return not isinstance(parse_position(args["start"], allow_seconds=True), ProjectSeconds)
        except (TypeError, ValueError):
            return False
    return False


# --------------------------------------------------------------------------------------------------------------------

@dataclass
class _Call:
    index: int
    tool: str
    args: dict[str, Any]
    result: dict[str, Any] = field(default_factory=dict)
    items: list[tuple[int, int, str]] = field(default_factory=list)  # (transaction, 1-based item, op) of its writes
    expect: dict[str, Any] = field(default_factory=dict)
    error: str | None = None
    ran: bool = False
    invalid: bool = False


@dataclass
class _Event:
    ref: str
    path: list[int]
    start: float
    end: float
    token: str | None           # literal state token (None: changed since; read it inside the transaction)
    fades: tuple[float, float]  # expected current fade in / out (seconds)
    touched: bool = False


MAX_MARKERS_PER_TXN = 2


class _Txn:
    def __init__(self) -> None:
        self.items: list[str] = []
        self.last_write: tuple[int, str] | None = None   # (item, op) whose receipt is the pending one
        self.geometry = False
        self.marker = False
        self.markers = 0                                  # create_marker items in this transaction
        self.writes = 0                                   # write items in this transaction
        self.token_reads: dict[str, int] = {}             # event ref -> read item after its latest write
        self.carried: tuple[int, str] | None = None       # a previous transaction's marker retain, sent as item 1

    def add(self, op: str) -> int:
        self.items.append(op)
        return len(self.items)


def _blocking(windows: dict) -> int:
    """Windows that block Cubase (a modal, or the main window disabled); an open plug-in editor does not."""
    n = sum(1 for w in windows.get("windows") or [] if isinstance(w, dict) and w.get("likely_modal"))
    return n + (1 if (windows.get("disabled_visible_roots") or 0) > 0 else 0)


def _first_float(value: Any) -> float | None:
    return float(value) if type(value) in (int, float) and math.isfinite(value) else None


class AudioPlan:
    def __init__(self, studio: Any, session: MailboxSession, project: Any, calls: list[tuple[str, dict[str, Any]]], *,
                 on_error: str = "keep", label: str = "MCP edits", checkpoint: Callable[[], None] | None = None) -> None:
        self.studio, self.session, self.project, self.w = studio, session, project, project.wire
        self.calls = [_Call(i, tool, dict(args)) for i, (tool, args) in enumerate(calls)]
        self.on_error, self.label, self.checkpoint = on_error, label, checkpoint
        self.exchanges = 0
        self.transactions: list[dict[str, Any]] = []
        self.events: dict[str, _Event] = {}
        self.grid: ScoreGrid | None = None
        self.tempo: TempoMap | None = None
        self.marker_track: str | None = None
        self.notes: list[str] = []
        # track -> earliest start of an event added / moved there by this plan: events starting at or after it may have
        # a stale event_path (Cubase orders a track's events by start)
        self.dirty: dict[tuple[int, ...], float] = {}
        self.paths: dict[str, list[int]] = {}
        self.rows_before: dict[str, dict] = {}
        self.carry: tuple[int, str] | None = None   # (transaction, retain wire) of a marker receipt still pending
        caps = set(getattr(session, "capabilities", ()) or ())
        if "transaction" not in caps:
            raise PlanFallback("the bridge has no transactions")
        # Audio-event receipts (one slot, geometry retain refused inside a transaction): still blocking on build 42;
        # lifted only by an explicit audio capability (none yet) or CUBASE_MCP_PLAN_SAME_FAMILY_BLOCK=0.
        audio_unblocked = "audio_receipts_unblocked" in caps
        self.block = SAME_FAMILY_BLOCK == "1" or (SAME_FAMILY_BLOCK == "auto" and not audio_unblocked)
        # markers (a History family): build 42 retires a create_marker receipt between items (d42 live a1/a2)
        markers_unblocked = "same_family_unblocked" in caps or "fold_history_entries" in caps
        self.marker_block = SAME_FAMILY_BLOCK == "1" or (SAME_FAMILY_BLOCK == "auto" and not markers_unblocked)
        self.can_fold = "fold_history_entries" in caps
        # build 42 (d42 live v1/v3): the receipt of a transaction's FIRST write is retired between items, so a retain of
        # it inside the same transaction is refused (exact_audio_duplicate_receipt_identity_required_no_control) and
        # the whole transaction rolls back; with a write before it (v2, script13) the retain works. Such a write ends
        # its transaction instead (the commit retires its receipt).
        self.first_write_retired = markers_unblocked and "first_write_receipt_retainable" not in caps

    # ---- exchanges ---------------------------------------------------------------------------------------------
    def _read(self, items: list[str]) -> list[dict[str, Any]]:
        if self.checkpoint is not None:
            self.checkpoint()
        reply, replies = txn.read_items(self.session, items)  # build 44: read_batch when advertised
        self.exchanges += 1
        if replies is None:
            raise PlanFallback(reply.get("error") or "the read transaction did not answer every item")
        return replies

    # ---- reads -------------------------------------------------------------------------------------------------
    def _context(self) -> None:
        markers = any(c.tool == "markers_edit" for c in self.calls)
        items = [f"inspect_project_track_tree:{self.w}", "inspect_time_grid",
                 "inspect_native_project_activation_gate", "inspect_plugin_windows"]
        if markers:
            items.append(f"inspect_marker_tracks:{self.w}")
        tree, frame, gate, windows, *rest = self._read(items)
        if tree.get("ok") is not True or frame.get("ok") is not True:
            raise PlanFallback(tree.get("error") or frame.get("error") or "context read refused")
        if gate.get("ok") is True and gate.get("pending_receipt_count") not in (0, None):
            raise PlanFallback("a receipt is pending")
        if windows.get("ok") is True and _blocking(windows):
            raise PlanFallback("a plug-in window or dialog is open")
        try:
            self.grid = ScoreGrid.from_native(frame)
        except ValueError as exc:
            raise PlanFallback(str(exc)) from None
        self.tempo = TempoMap.from_native_nodes(frame, ppq=self.grid.ppq)
        if self.tempo is None:
            raise PlanFallback("no tempo map")
        self.nodes = self.studio._audio_event_nodes(tree.get("nodes") or [])
        self.paths = {n["event_ref"]: list(n["event_path"]) for n in self.nodes}
        if markers:
            mt = rest[0]
            tracks = mt.get("tracks") if mt.get("ok") is True else None
            if not isinstance(tracks, list):
                raise PlanFallback("marker tracks not readable")
            if len(tracks) > 1:
                raise PlanFallback("several marker tracks: the call names one")
            self.marker_track = str(tracks[0]["track_ref"]) if tracks else None

    def _state(self) -> None:
        refs: dict[str, list[int]] = {}
        for c in self.calls:
            if c.tool != "audio_event_edit":
                continue
            targets = c.args["event"] if isinstance(c.args["event"], list) else [c.args["event"]]
            c.expect["refs"] = []
            try:
                for target in targets:
                    path, ref = self.studio._match_audio_event(self.project, target, self.nodes)
                    refs.setdefault(ref, path)
                    c.expect["refs"].append(ref)
            except (BridgeError, ValueError) as exc:
                # refused before anything is written; the run stops at this call (earlier calls still go out)
                c.error, c.invalid = str(exc), True
                c.result.update(status="refused", changed=False)
        if not refs:
            return
        first = next(iter(refs))
        fades_for = [r for r in refs if any(c.args.get("action") == "set_fades" and r in c.expect.get("refs", ())
                                            for c in self.calls if c.tool == "audio_event_edit")]
        items = [f"inspect_audio_event_geometry:{self._sel(first, refs[first])}"]
        items += [f"inspect_audio_event_fades:{self.w}:event_id={r}" for r in fades_for]
        geom, *fades = self._read(items)
        rows = {r.get("event_id"): r for r in geom.get("all_Audio_events") or [] if isinstance(r, dict)}
        if geom.get("ok") is not True or geom.get("two_complete_snapshots_stable") is not True or not rows:
            raise PlanFallback(geom.get("error") or "the Audio event snapshot was not verified")
        current = {}
        for r, reply in zip(fades_for, fades):
            props = reply.get("properties")
            if reply.get("ok") is not True or not isinstance(props, dict) or props.get("event_ref") != r:
                raise PlanFallback(reply.get("error") or f"fades of {r} not readable")
            current[r] = (float(props.get("fade_in_seconds") or 0.0), float(props.get("fade_out_seconds") or 0.0))
        for r, path in refs.items():
            row = rows.get(r)
            if row is None or not _TOKEN64.fullmatch(str(row.get("state_token") or "")):
                raise PlanFallback(f"audio event {r} is not in the verified snapshot")
            self.events[r] = _Event(r, path, float(row["project_start_seconds"]), float(row["project_end_seconds"]),
                                    row["state_token"], current.get(r, (0.0, 0.0)))
        self.rows_before = rows

    def _sel(self, ref: str, path: list[int] | None = None) -> str:
        path = path if path is not None else self.events[ref].path
        return f"{self.w}:event_path={'.'.join(map(str, path))}:event_id={ref}"

    def _passes_other(self, ev: _Event, target: float) -> bool:
        """Does a trim_left move ev's start past another event's start on the same track (order may change)?"""
        lo, hi = sorted((ev.start, target))
        for ref, path in self.paths.items():
            row = self.rows_before.get(ref) if ref != ev.ref else None
            if row and path[:-1] == ev.path[:-1] and lo <= float(row.get("project_start_seconds") or -1.0) <= hi:
                return True
        return False

    def _mark(self, ev: _Event, start: float) -> None:
        key = tuple(ev.path[:-1])
        self.dirty[key] = min(start, self.dirty.get(key, math.inf))

    def _stale(self, ev: _Event) -> bool:
        return self.dirty.get(tuple(ev.path[:-1]), math.inf) <= ev.start

    def _refresh_paths(self) -> None:
        """One tree read: current event paths (after duplicates / moves changed the order on a track)."""
        tree, = self._read([f"inspect_project_track_tree:{self.w}"])
        if tree.get("ok") is not True:
            raise _CallInvalid(tree.get("error") or "the track tree could not be re-read")
        self.nodes = self.studio._audio_event_nodes(tree.get("nodes") or [])
        self.paths = {n["event_ref"]: list(n["event_path"]) for n in self.nodes}
        for ref, ev in self.events.items():
            if ref in self.paths:
                ev.path = self.paths[ref]
        self.dirty.clear()

    def _seconds(self, spec: Any) -> tuple[float, int | float | None]:
        parsed = parse_position(spec, allow_seconds=True)
        if isinstance(parsed, ProjectSeconds):
            return float(parsed.project_seconds), None
        tick = resolve_tick(parsed, self.grid)
        if self.tempo is None:
            raise PlanFallback("no tempo map")
        return float(self.tempo.tick_to_seconds(float(tick))), tick

    # ---- compile + send ----------------------------------------------------------------------------------------
    def _token(self, t: _Txn, ev: _Event) -> str:
        if ev.ref in t.token_reads:
            return "${%d.state_token}" % t.token_reads[ev.ref]
        if ev.token is not None:
            return ev.token
        return "${%d.state_token}" % t.add(f"inspect_audio_event_fades:{self.w}:event_id={ev.ref}")

    def _wrote(self, t: _Txn, ev: _Event | None, j: int, op: str) -> None:
        t.last_write = (j, op)
        t.writes += 1
        if ev is not None:
            ev.token = None
            ev.touched = True
            t.token_reads.pop(ev.ref, None)

    def _clean_for(self, t: _Txn, geometry: bool, marker: bool) -> bool:
        """Before a geometry edit / marker create on build 40: release the pending receipt in the transaction, or say
        a new transaction is needed (False)."""
        if marker and not self.marker_block and t.marker and t.last_write is not None and t.last_write[1] == "create_marker":
            # build 42: marker after marker, the bridge retires the previous receipt between items, but refuses a
            # third create_marker in one transaction (d42 live m1: qualified_..._no_unresolved_marker_receipt_required)
            return t.markers < MAX_MARKERS_PER_TXN
        if not self.block:
            return True
        if t.marker or (geometry and t.geometry):
            return False
        if t.last_write is None:
            return True
        j, op = t.last_write
        if op == "edit_audio_event_geometry" or op == "create_marker":
            return False  # its retain is refused inside the transaction
        if self.first_write_retired:
            # build 42: the first write's receipt is retired between items; its retain would be refused.
            # build 49 (live d49 f7 script13): the bracket is sealed before a retain item too (items_timing
            # sealed_before:true, receipts.retired_between_items), so a retain after ANY earlier write is refused
            # (exact_audio_duplicate_receipt_identity_required_no_control) and the whole call rolls back. The bracket
            # retires the earlier write's receipt before the next item, so no retain item is needed: the next write
            # follows in the same transaction (a first write still ends its transaction, as on build 42).
            if t.writes == 1 and PLAN_FIRST_WRITE_ENDS:
                return False
            t.last_write = None
            return True
        rop, fld = _RETAIN[op]
        t.add(f"{rop}:{self.w}:expected_entry=${{{j}.owned_entry}}:expected_request_id=${{{j}.{fld}}}")
        t.last_write = None
        return True

    def _compile(self, c: _Call, t: _Txn) -> bool:
        """Append call c to transaction t. False: t must be sent first (a build-40 split)."""
        if c.invalid:
            raise _CallInvalid(c.error or "refused")
        a = c.args
        if c.tool == "markers_edit":
            if not self._clean_for(t, False, True):
                return False
            want, tick = self._seconds(a["start"])
            k = None
            if tick is not None:
                # Tick-first: Cubase maps the project tick itself (start_project_native, build 43+); no coordinate read.
                parts = [f"create_marker:{self.w}", f"track_ref={self.marker_track}", "type=position",
                         f"start_project_native={float(tick):.17g}"]
            else:
                k = t.add(f"inspect_project_native_coordinates:{self.w}:values=s{want:.17g}")
                parts = [f"create_marker:{self.w}", f"track_ref={self.marker_track}", "type=position",
                         "start_seconds=${%d.project_seconds}" % k]
            if a.get("description") is not None:
                from .transport_ops import _encode_marker_desc
                parts.append(f"description_utf8_hex={_encode_marker_desc(str(a['description']))}")
            j = t.add(":".join(parts))
            t.marker = True
            t.markers += 1
            self._wrote(t, None, j, "create_marker")
            c.items.append((len(self.transactions), j, "create_marker"))
            c.expect.update(coords_item=(len(self.transactions), k) if k is not None else None,
                            description=a.get("description"), seconds=want)
            return True
        action = a["action"]
        refs = c.expect["refs"]
        if action in _GEOMETRY_ACTIONS:
            ev = self.events[refs[0]]
            target, _ = self._seconds(a["position"])
            if action == "move" and abs(target - ev.start) <= 1e-9:
                # blind g8 (52.1): a move onto the event's own start is a success with nothing to write
                c.result = {"event_id": f"{self.project.id}.{ev.ref}", "action": action, "status": "no_change",
                            "project_start_seconds": ev.start,
                            "note": "The event is already at that position; nothing was changed."}
                return True
            if action != "move" and not (ev.start < target < ev.end):
                if target == (ev.end if action == "trim_right" else ev.start):
                    c.result = {"event_id": f"{self.project.id}.{ev.ref}", "action": action, "status": "no_change",
                                "note": "The event already ends/starts there; nothing was changed."}
                    return True
                # d58py: lengthening sets go call by call (_lengthening_check); this is an event that an earlier call
                # of this same set already changed, whose new bounds the plan cannot extend in the same transaction.
                raise _CallInvalid(f"{action} to {target:.3f}s lies outside the event ({ev.start:.3f}s..{ev.end:.3f}s) "
                                   "as an earlier call of this set left it; lengthen it in a separate call")
            if self._stale(ev) and t.items:
                return False  # its event path may have changed: send, then re-read the tree (run())
            if not self._clean_for(t, True, False):
                return False
            if self._stale(ev):
                self._refresh_paths()
            j = t.add(f"edit_audio_event_geometry:{self._sel(ev.ref)}:action={action}:position={target:.17g}"
                      f":token={self._token(t, ev)}")
            t.geometry = True
            self._wrote(t, ev, j, "edit_audio_event_geometry")
            c.items.append((len(self.transactions), j, "edit_audio_event_geometry"))
            length = ev.end - ev.start
            if action == "move" or (action == "trim_left" and self._passes_other(ev, target)):
                self._mark(ev, -math.inf)
            if action == "move":
                ev.start, ev.end = target, target + length
            elif action == "trim_left":
                ev.start = target
            else:
                ev.end = target
            c.expect.update(ref=ev.ref, edges={"start": ev.start, "end": ev.end} if action == "move"
                            else {("start" if action == "trim_left" else "end"): target})
            return True
        if t.marker and self.block:
            return False
        if action == "duplicate":
            ev = self.events[refs[0]]
            specs = a["position"] if isinstance(a["position"], list) else [a["position"]]
            secs = [self._seconds(s)[0] for s in specs]
            c.expect.update(ref=ev.ref, seconds=secs, length=ev.end - ev.start)
            self._mark(ev, min(secs))
            size = duplicate_batch_size(self.project)
            for i in range(0, len(secs), size):
                chunk = secs[i:i + size]
                j = t.add(f"duplicate_audio_event:{self.w}:event_id={ev.ref}:position_seconds="
                          + ",".join(f"{v:.17g}" for v in chunk) + f":token={self._token(t, ev)}")
                self._wrote(t, ev, j, "duplicate_audio_event")
                ev.touched = True
                c.items.append((len(self.transactions), j, "duplicate_audio_event"))
            return True
        if action == "set_fades":
            from ..facade import fades_clamped
            c.expect["fades"] = {}
            for r in refs:
                ev = self.events[r]
                fi, fo, fit = fades_clamped(ev.end - ev.start, {"fade_in_seconds": ev.fades[0], "fade_out_seconds": ev.fades[1]},
                                            a.get("fade_in_seconds"), a.get("fade_out_seconds"))
                if fit:
                    c.result.setdefault("clamped", {})[f"{self.project.id}.{r}"] = fit
                wanted = (fi, fo)
                if any(_replaces_fade(cur, req) for cur, req in zip(ev.fades, wanted)):
                    # replacing a non-zero fade with another non-zero length: clear, then set (two verified items)
                    clear = tuple(0.0 if req is not None else None for req in wanted)
                    self._fades_item(c, t, ev, clear)
                self._fades_item(c, t, ev, wanted)
                ev.fades = tuple(ev.fades[k] if wanted[k] is None else float(wanted[k]) for k in (0, 1))
                c.expect["fades"][r] = ev.fades
            return True
        # set_properties
        from ..core.lenient import clamp_level
        gain = a.get("gain_db")
        if gain is not None:
            gain, clamp = clamp_level(gain, "gain_db")
            if clamp:
                c.result["clamped"] = clamp
        muted = a.get("muted")
        c.expect["props"] = {}
        for r in refs:
            ev = self.events[r]
            gw = "keep" if gain is None else f"{float(gain):.17g}"
            mw = "keep" if muted is None else ("1" if muted else "0")
            j = t.add(f"edit_audio_event_properties:{self.w}:event_id={r}:gain_db={gw}:muted={mw}:token={self._token(t, ev)}")
            self._wrote(t, ev, j, "edit_audio_event_properties")
            c.items.append((len(self.transactions), j, "edit_audio_event_properties"))
            c.expect["props"][r] = (gain, muted)
        return True

    def _fades_item(self, c: _Call, t: _Txn, ev: _Event, pair: tuple) -> None:
        fi = "keep" if pair[0] is None else f"{float(pair[0]):.17g}"
        fo = "keep" if pair[1] is None else f"{float(pair[1]):.17g}"
        j = t.add(f"edit_audio_event_fades:{self.w}:event_id={ev.ref}:fade_in_seconds={fi}:fade_out_seconds={fo}"
                  f":fade_curve_shape=linear:token={self._token(t, ev)}")
        self._wrote(t, ev, j, "edit_audio_event_fades")
        c.items.append((len(self.transactions), j, "edit_audio_event_fades"))

    def _send(self, t: _Txn, members: list[_Call]) -> bool:
        """Send transaction t. True: committed with every item ok (go on)."""
        if not t.items:
            return True
        if self.checkpoint is not None:
            self.checkpoint()
        wire = txn.encode_transaction(t.items, undo="single", label=self.label, on_error=self.on_error)
        self.write_started = True
        try:
            reply = self.session.call(wire, writes=True)
        except BridgeError as exc:
            before_publish = (isinstance(exc.__cause__, MemoryError) and exc.outcome == "not_submitted"
                              and exc.request_id is None)
            for c in members:
                if before_publish:
                    c.error = str(exc)
                    c.result.update(status="not_submitted", outcome="not_submitted")
                else:
                    c.error, c.ran = f"outcome unknown: {exc}", True
                    c.result.update(status="incomplete", outcome="unknown")
                    if exc.request_id:
                        c.result["request_id"] = str(exc.request_id)
            self.transactions.append({"error": str(exc)})
            return False
        self.exchanges += 1
        index = len(self.transactions)
        summary = {k: reply.get(k) for k in ("id", "state", "count", "run", "ok_count", "failed_at", "undo_mode",
                                             "undo_entries", "history_entry", "history_drift", "keep_overridden", "receipts",
                                             "ambient_edits_left_applied_without_entry", "host_fault")}
        summary["items"] = len(t.items)
        summary["create_markers"] = t.markers
        self.transactions.append(summary)
        replies = reply.get("items") if isinstance(reply.get("items"), list) else []
        after_item = getattr(self.session, "_after_item", None)
        if after_item is not None and reply.get("state") == "committed":
            # the same bookkeeping as an op sent alone: the batch's cached reads are dropped, the call counts as written
            for op, r in zip(t.items, replies):
                if not op.startswith("inspect_") and isinstance(r, dict) and r.get("ok") is True:
                    after_item(op, True, r)
        self._replies = getattr(self, "_replies", {})
        self._replies[index] = replies
        state = reply.get("state")
        if state == "rolled_back_partial_outside_history" and reply.get("project_history_rolled_back") is True:
            # d42 live: build 42 lists this plan's own retain_* item as an "outside History item, receipt kept"; a
            # retain changes nothing, so when it is the only one listed and nothing stays pending, all was rolled back
            kept = reply.get("outside_history_items_not_undone_receipts_kept") or []
            idx = [int(x) for x in kept if str(x).isdigit()]
            if (idx and len(idx) == len(kept) and all(1 <= k <= len(t.items) and t.items[k - 1].startswith("retain_") for k in idx)
                    and not (reply.get("receipts") or {}).get("still_pending")):
                state = "rolled_back"
                summary["state_read_as"] = "rolled_back: only this plan's own retain items were listed outside History"
        unknown = reply.get("host_fault") is not None or state not in ("committed", "rolled_back") \
            or reply.get("ambient_edits_left_applied_without_entry") is True or bool(reply.get("history_drift"))
        for c in members:
            c.ran = True
            mine = [(j, op) for (ti, j, op) in c.items if ti == index]
            ran_ok = [j for j, _ in mine if j <= len(replies) and replies[j - 1].get("ok") is True]
            refused = next((replies[j - 1] for j, _ in mine if j <= len(replies) and replies[j - 1].get("ok") is not True), None)
            unrun = any(j > len(replies) for j, _ in mine)
            if unknown:
                c.error = f"transaction_outcome_unknown:{state or 'host_fault'}"
                c.result.update(status="incomplete", outcome="unknown")
            elif state == "rolled_back":
                if refused is not None:
                    c.error = f"{refused.get('error') or 'refused'} - rolled back; nothing of this transaction stayed"
                    c.result.update(status="refused", outcome="rolled_back")
                else:
                    c.error = (f"not applied: another edit of the same transaction was refused "
                               f"({reply.get('error') or 'refused'}); the transaction was rolled back")
                    c.result.update(status="not_applied", outcome="rolled_back")
            elif refused is not None or unrun:
                c.error = (refused or {}).get("error") or "not run: an earlier edit of this batch was refused"
                c.result.update(status="incomplete" if ran_ok else ("refused" if refused is not None else "not_run"))
        if t.carried is not None:
            if state == "committed" and len(replies) >= 1 and replies[0].get("ok") is True:
                self.carry = None   # the previous marker's receipt was released at the head of this transaction
        if unknown or state != "committed" or reply.get("ok") is not True:
            return False
        if not txn.receipts_settled(reply) and t.last_write is not None:
            j, op = t.last_write
            if op == "create_marker":
                # build 40 keeps a marker receipt pending after the commit: its retain goes at the head of the next
                # transaction (never after a create_marker in the same one), or alone at the end
                r = replies[j - 1] if j <= len(replies) else {}
                self.carry = (index, f"retain_marker_edit:{self.w}:mutation_request_id={r.get('mutation_request_id')}")
            elif op in _RETAIN:
                self._retain_after(index, j, op)
        return True

    def _new_txn(self) -> _Txn:
        t = _Txn()
        if self.carry is not None:
            t.add(self.carry[1])
            t.carried = self.carry
        return t

    def _release_carry(self) -> None:
        if self.carry is None:
            return
        index, wire = self.carry
        self.carry = None
        try:
            kept = self.session.call(wire, writes=True)
            self.exchanges += 1
            if kept.get("ok") is not True:
                self.notes.append(f"marker receipt of transaction {index + 1} not released: {kept.get('error')}")
        except BridgeError as exc:
            self.notes.append(f"marker receipt of transaction {index + 1} not released: {exc}")

    def _retain_after(self, index: int, j: int, op: str) -> None:
        r = self._replies[index][j - 1]
        if op == "create_marker":
            wire = f"retain_marker_edit:{self.w}:mutation_request_id={r.get('mutation_request_id')}"
        else:
            rop, fld = _RETAIN[op]
            wire = f"{rop}:{self.w}:expected_entry={r.get('owned_entry')}:expected_request_id={r.get(fld)}"
        try:
            kept = self.session.call(wire, writes=True)
            self.exchanges += 1
            if kept.get("ok") is not True:
                self.notes.append(f"receipt of transaction {index + 1} not released: {kept.get('error')}")
        except BridgeError as exc:
            self.notes.append(f"receipt of transaction {index + 1} not released: {exc}")

    # ---- read-back ---------------------------------------------------------------------------------------------
    def _read_back(self) -> None:
        clean = [r for r, ev in self.events.items() if not self._stale(ev)]
        any_ref = clean[0] if clean else next(iter(self.events), None)
        if any_ref is not None and not clean:
            self._refresh_paths()
        fades_refs = [r for c in self.calls if c.ran and "fades" in c.expect for r in c.expect["fades"]]
        props_refs = [r for c in self.calls if c.ran and "props" in c.expect for r in c.expect["props"]]
        items: list[str] = []
        if any_ref is not None:
            items.append(f"inspect_audio_event_geometry:{self._sel(any_ref)}")
        items += [f"inspect_audio_event_fades:{self.w}:event_id={r}" for r in fades_refs]
        items += [f"inspect_audio_event_properties:{self.w}:event_id={r}" for r in props_refs]
        markers = any(c.ran and c.tool == "markers_edit" for c in self.calls)
        if markers:
            items.append(f"inspect_marker_tracks:{self.w}")
        items += ["inspect_native_project_activation_gate", "inspect_plugin_windows"]
        replies = self._read(items)
        k = 0
        rows: dict[str, dict] = {}
        if any_ref is not None:
            geom = replies[0]
            rows = {r.get("event_id"): r for r in geom.get("all_Audio_events") or [] if isinstance(r, dict)}
            k = 1
        fades = {r: (replies[k + i].get("properties") or {}) for i, r in enumerate(fades_refs)}
        k += len(fades_refs)
        props = {r: (replies[k + i].get("properties") or {}) for i, r in enumerate(props_refs)}
        k += len(props_refs)
        marker_rows: list[dict] = []
        if markers:
            for tr in replies[k].get("tracks") or []:
                marker_rows += [m for m in tr.get("markers") or [] if isinstance(m, dict)]
            k += 1
        gate, windows = replies[k], replies[k + 1]
        self.gate_after = {"pending_receipt_count": gate.get("pending_receipt_count"),
                           "blocking_windows": _blocking(windows)}
        # an edge set by several calls is checked against the last call that set it (the earlier ones were superseded)
        self.final_edges: dict[tuple[str, str], float] = {}
        for c in self.calls:
            if c.ran and c.error is None and "edges" in c.expect:
                for edge, v in c.expect["edges"].items():
                    self.final_edges[(c.expect["ref"], edge)] = v
        # d55 g12: same for gain / mute / fades - a later call on the same event in the same plan supersedes an earlier
        # one (gain -5 then gain 0 read back 0: the first call is applied and superseded, not failed)
        self.final_props: dict[str, tuple] = {}
        self.final_fades: dict[str, tuple] = {}
        for c in self.calls:
            if c.ran and c.error is None:
                for r, (gain, muted) in (c.expect.get("props") or {}).items():
                    g0, m0 = self.final_props.get(r, (None, None))
                    self.final_props[r] = (g0 if gain is None else gain, m0 if muted is None else muted)
                for r, pair in (c.expect.get("fades") or {}).items():
                    self.final_fades[r] = pair
        for c in self.calls:
            if not c.ran or c.result.get("status") in ("refused", "not_applied", "no_change") or c.result.get("outcome") == "unknown":
                continue
            self._verify(c, rows, fades, props, marker_rows)

    def _verify(self, c: _Call, rows: dict, fades: dict, props: dict, markers: list[dict]) -> None:
        pid = self.project.id
        replies = self._replies
        item = lambda ti, j: replies.get(ti, [])[j - 1] if j <= len(replies.get(ti, [])) else {}  # noqa: E731
        if c.tool == "markers_edit":
            (ti, j, _), = c.items
            r = item(ti, j)
            eref = r.get("event_ref")
            row = next((m for m in markers if m.get("event_ref") == eref), None)
            got = _first_float(row.get("start_seconds")) if row else None
            ok = c.error is None and row is not None and got is not None and abs(got - c.expect["seconds"]) <= _TOL                 and (c.expect.get("description") is None or row.get("description") == c.expect["description"])
            c.result.update(status="applied" if ok else "incomplete", action="create", event_ref=eref,
                            id=f"{pid}.{eref}" if isinstance(eref, str) and _HANDLE.fullmatch(eref) else None,
                            marker_id=r.get("marker_id"), start_seconds=row.get("start_seconds") if row else None,
                            request_id=str(r.get("id")) if r.get("id") is not None else None)
            if not ok:
                c.error = c.error or "The marker was not found in the read-back."
            return
        action = c.args["action"]
        if action == "duplicate":
            created, copies, carried = [], [], []
            timings = []
            for ti, j, _ in c.items:
                r = item(ti, j)
                if isinstance(r.get("duplicate_timing_ms"), dict):
                    timings.append({"first_copy": len(created) + 1, "duplicate_timing_ms": r["duplicate_timing_ms"]})
                created += [x for x in r.get("new_event_refs") or [] if isinstance(x, str)]
                if isinstance(r.get("carried"), list):
                    carried += r["carried"]
            secs = c.expect["seconds"]
            source_path = self.events[c.expect["ref"]].path
            unique = len(set(created)) == len(created)
            for ref, want in zip(created, secs):
                row = rows.get(ref)
                got = _first_float(row.get("project_start_seconds")) if row else None
                path = row.get("event_path") if row else None
                rb = (unique and ref not in self.rows_before and isinstance(path, list) and bool(path)
                      and path[:-1] == list(source_path[:-1]) and got is not None and abs(got - want) <= _TOL)
                pos = None
                if got is not None and self.grid is not None and self.tempo is not None:
                    pos = format_tick_position(self.grid, self.tempo.seconds_to_tick(got))["formatted"]
                copies.append({"event_id": f"{pid}.{ref}", "start_seconds": got, "read_back": rb, "start_position": pos})
            read_back = sum(x["read_back"] for x in copies)
            fades_carried = all(isinstance(x, dict) and (x.get("copy") or x).get("fade_in_same_content_as_source") is not False
                                and (x.get("copy") or x).get("fade_out_same_content_as_source") is not False for x in carried)
            ok = c.error is None and len(created) == len(secs) and read_back == len(secs)
            c.result.update(status="applied" if ok else ("incomplete" if created else "refused"),
                            source_event_id=f"{pid}.{c.expect['ref']}", requested_copies=len(secs), created=len(created),
                            read_back=read_back, copies=copies, copy_fades_checked_by="duplicate reply (carried)",
                            copy_fades_same_as_source=fades_carried)
            if timings:
                if len(c.items) == 1:
                    c.result["duplicate_timing_ms"] = timings[0]["duplicate_timing_ms"]
                else:
                    c.result["duplicate_pages"] = timings
            if copies:
                c.result["first"], c.result["last"] = copies[0]["start_position"] or copies[0]["start_seconds"], \
                    copies[-1]["start_position"] or copies[-1]["start_seconds"]
            if not ok and c.error is None:
                c.error = f"{len(created)} copies were reported, but only {read_back} read back at their positions."
            return
        if action in _GEOMETRY_ACTIONS:
            row = rows.get(c.expect["ref"]) or {}
            s, e = _first_float(row.get("project_start_seconds")), _first_float(row.get("project_end_seconds"))
            got = {"start": s, "end": e}
            ok = c.error is None and all(
                got[edge] is not None and abs(got[edge] - self.final_edges.get((c.expect["ref"], edge), v)) <= _TOL
                for edge, v in c.expect["edges"].items())
            c.result.update(status="applied" if ok else "incomplete", event_id=f"{pid}.{c.expect['ref']}", action=action,
                            project_start_seconds=s, project_end_seconds=e)
            if not ok and c.error is None:
                c.error = "The read-back does not show the requested edge."
            return
        if action == "set_fades":
            out = []
            for r, (fi, fo) in c.expect["fades"].items():
                p = fades.get(r) or {}
                gi, go = _first_float(p.get("fade_in_seconds")), _first_float(p.get("fade_out_seconds"))
                ffi, ffo = self.final_fades.get(r, (fi, fo))
                rb = gi is not None and go is not None and abs(gi - ffi) <= _TOL and abs(go - ffo) <= _TOL
                out.append({"event_id": f"{pid}.{r}", "fade_in_seconds": gi, "fade_out_seconds": go, "read_back": rb,
                            **({"superseded_by_later_call": True} if (ffi, ffo) != (fi, fo) else {})})
            ok = c.error is None and all(x["read_back"] for x in out)
            c.result.update(status="applied" if ok else "incomplete", action="set_fades", events=out)
            if len(out) == 1:
                c.result.update(event_id=out[0]["event_id"], after={k: out[0][k] for k in ("fade_in_seconds", "fade_out_seconds")})
            if not ok and c.error is None:
                c.error = "The read-back does not show the requested fades."
            return
        out = []
        for r, (gain, muted) in c.expect["props"].items():
            p = props.get(r) or {}
            fg, fm = self.final_props.get(r, (gain, muted))
            want_g, want_m = (fg if gain is not None else None), (fm if muted is not None else None)
            rb = (want_m is None or p.get("muted") is want_m) and (
                want_g is None or _event_gain_matches(p, want_g))
            out.append({"event_id": f"{pid}.{r}", "gain_db": p.get("gain_db"), "muted": p.get("muted"), "read_back": rb,
                        **({"superseded_by_later_call": True} if (want_g, want_m) != (gain, muted) else {})})
        ok = c.error is None and all(x["read_back"] for x in out)
        c.result.update(status="applied" if ok else "incomplete", action="set_properties", events=out)
        if not ok and c.error is None:
            c.error = "The read-back does not show the requested properties."

    # ---- run ---------------------------------------------------------------------------------------------------
    def run(self) -> list[dict[str, Any]]:
        self.write_started = False
        try:
            return self._execute()
        except (PlanFallback, BridgeError, ModalDialogUp, _CallInvalid) as exc:
            if not self.write_started:
                raise
            # The facade retries a planning fallback call-by-call. Never replay a submitted write
            # when the *later* observation was incomplete, even if no transaction frame arrived.
            self.summary = {"exchanges": self.exchanges, "transactions": self.transactions,
                            "notes": self.notes, "readback_error": str(exc), "automatic_retry_allowed": False}
            results = []
            for c in self.calls:
                row = dict(c.result, status="incomplete", result_unknown=True, automatic_retry_allowed=False,
                           error=f"Plan already started. Do not replay. {exc}", readback_error=str(exc))
                # A later refusal is not the outcome of the preceding write.
                if getattr(exc, "request_id", None) is not None:
                    row["interrupted_request_id"] = str(exc.request_id)
                if getattr(exc, "pending_batch", None) is not None:
                    row.setdefault("pending_batch", exc.pending_batch)
                if isinstance(exc, ModalDialogUp):
                    row["modal_dialog_open"] = True
                reported = []
                for ti, j, op in c.items:
                    answers = getattr(self, "_replies", {}).get(ti, [])
                    if op == "duplicate_audio_event" and 0 < j <= len(answers) and isinstance(answers[j-1], dict):
                        refs = answers[j-1].get("new_event_refs")
                        if isinstance(refs, list):
                            reported.extend(f"{self.project.id}.{ref}" for ref in refs
                                            if isinstance(ref, str) and _HANDLE.fullmatch(ref))
                if reported:
                    row["reported_event_ids"] = reported
                results.append(row)
            return results

    def _execute(self) -> list[dict[str, Any]]:
        self._context()
        self._state()
        self._lengthening_check()
        markers =[c for c in self.calls if c.tool == "markers_edit"]
        if markers and self.marker_track is None:
            # Blind r35 behaviour: a marker was asked for and the project has no Marker track: make one first.
            from ..core.track_create import TrackSpec, create_tracks
            from .transport_ops import read_marker_tracks
            self.write_started = True
            made = create_tracks(self.session, self.project, [TrackSpec(kind="marker", name="Markers")], self.checkpoint)
            if made.get("status") != "applied":
                raise PlanFallback(f"creating the Marker track failed: {made.get('error')}")
            mt = read_marker_tracks(self.session, self.project)["tracks"]
            if len(mt) != 1:
                raise PlanFallback("marker track not found after creating it")
            self.marker_track = str(mt[0]["track_ref"])
            self.notes.append("No Marker track existed: one named 'Markers' was created first (its own Undo step).")
        t, members = self._new_txn(), []
        stopped = False
        for c in self.calls:
            try:
                while not self._compile(c, t):
                    if not t.items or (t.carried is not None and len(t.items) == 1):
                        raise _CallInvalid("internal: the call does not fit an empty transaction")
                    if not self._send(t, members):
                        stopped = True
                        break
                    self._after_txn(t)
                    t, members = self._new_txn(), []
            except (_CallInvalid, ValueError) as exc:
                # refused before anything of it was written; what was planned before it still goes out
                c.error, c.invalid = str(exc), True
                c.result.update(status="refused", changed=False)
                if len(t.items) > (1 if t.carried is not None else 0):
                    self._send(t, members)
                t, members = _Txn(), []
                stopped = True
            if stopped:
                break
            if c.items:
                members.append(c)
            elif c.result.get("status") == "no_change":
                c.ran = True
        if not stopped and len(t.items) > (1 if t.carried is not None else 0):
            self._send(t, members)
        self._release_carry()
        if self.exchanges or not any(c.result.get("status") == "not_submitted" for c in self.calls):
            self._read_back()
        fold = self._fold()
        out = []
        for c in self.calls:
            r = dict(c.result)
            if not c.ran and not c.invalid and r.get("status") != "not_submitted":
                r = {"status": "not_run", "error": "not run: an earlier call of this batch did not apply"}
            elif c.error and r.get("status") in (None, "applied"):
                r["status"] = "incomplete"
            if c.error:
                r["error"] = c.error
            out.append(r)
        self.summary = {"exchanges": self.exchanges, "transactions": self.transactions, "notes": self.notes,
                        "gate_after": getattr(self, "gate_after", None), "history_fold": fold,
                        "undo_entries": sum((x.get("undo_entries") or 0) for x in self.transactions if isinstance(x, dict))}
        return out

    def _lengthening_check(self) -> None:
        """d58py (d11): a trim that lengthens an event (reveals more of its recording) is Cubase's own extend, which
        the single-call path does with a clamp to the recording's edge. Such a set (nothing written yet) runs call by
        call there, so every event of it is lengthened or answered with its reachable end."""
        for c in self.calls:
            if c.tool != "audio_event_edit" or c.invalid or c.args.get("action") not in ("trim_left", "trim_right"):
                continue
            ev = self.events.get((c.expect.get("refs") or [None])[0])
            try:
                target = self._seconds(c.args["position"])[0] if ev is not None else None
            except (TypeError, ValueError, KeyError):
                continue
            if target is not None and (target > ev.end + 1e-9 if c.args["action"] == "trim_right"
                                       else target < ev.start - 1e-9):
                raise PlanFallback("lengthening runs event by event (each is clamped to its recording)")

    def _after_txn(self, t: _Txn) -> None:
        """Tokens of events edited in t are re-read inside the next transaction (they changed)."""
        for ev in self.events.values():
            if ev.touched:
                ev.token = None

    def _fold(self) -> dict[str, Any] | None:
        """Build 42: fold this plan's own History entries into one (one Undo for the whole set). Inside a tool call or
        cubase_batch the deferral scope folds at its end (server), so the plan only folds when it runs alone."""
        if txn.current() is not None:
            return None
        committed = [x for x in self.transactions if isinstance(x, dict) and x.get("state") == "committed"
                     and x.get("undo_entries")]
        entries = [x.get("history_entry") for x in committed]
        if len(entries) <= 1 or not self.can_fold:
            return None
        if any(x.get("undo_entries") != 1 or not isinstance(x.get("history_entry"), str) for x in committed):
            return {"ok": False, "skipped": "a committed transaction did not name exactly one history_entry"}
        return fold_history(self.session, entries, self.label)


class _CallInvalid(Exception):
    pass


def fold_history(session: MailboxSession, entries: list[str], label: str | None) -> dict[str, Any]:
    """Build 42 `fold_history_entries` (sent alone, d42 live check c): fold the listed own transaction entries into one
    named entry. The bridge refuses while a receipt is pending or when the top entries are not all listed. The reply
    decides; nothing is assumed."""
    try:
        reply = session.call(txn.fold_wire(entries, label), writes=True, defer=False)
    except (BridgeError, ValueError) as exc:
        return {"requested": len(entries), "ok": False, "error": str(exc)}
    keys = ("ok", "folded", "entries_listed", "entries_before", "entries_after", "resulting_entry", "label", "error",
            "blocking_position_from_top")
    return {"requested": len(entries), **{k: reply.get(k) for k in keys if reply.get(k) is not None},
            "ok": reply.get("ok") is True and reply.get("folded") is True}
