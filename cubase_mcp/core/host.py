"""Cubase 15.0.30 host adapter for the known bridge builds."""

from collections.abc import Callable
from contextvars import ContextVar
from dataclasses import dataclass
from itertools import batched
import json
from math import isfinite
from pathlib import Path, PureWindowsPath
import re
from typing import Literal

from .arrangement import ArrangementPage, read_arrangement
from .audio_import import ImportAudioResult, import_local_wav
from . import batch_scope
from .automation import (
    AddPluginAutomationPointsResult, AutomationEditResult, AutomationLane, AutomationPointEdit,
    EnsurePluginAutomationLaneResult, PluginAutomationEditResult, PluginAutomationLane, PluginAutomationPointEdit,
    PluginAutomationPointInsert, add_plugin_automation_points, edit_automation_point, edit_plugin_automation_point,
    ensure_plugin_automation_lane, read_automation_points, read_plugin_automation_points,
)
from .contracts import ProjectDocument
from .control_insert import ControlPoint, add_control_points
from .control_move import ControlMove, move_control_points
from .control_values import ControlValueEdit, edit_control_values
from .editor_selection import EditorSelection, SelectionDomain, read_editor_selection
from .instruments import InstrumentLoadResult, InstrumentSlots, load_instrument, read_instrument_slots
from .mailbox import BridgeError, MailboxSession, NativeMailbox, RecordedWrite
from .media import LocalMedia
from .midi_lanes import MidiLaneKind, MidiLanesResult, read_midi_lanes
from .midi_lane_edits import AddMidiLanePointsResult, MidiLanePoint, add_midi_lane_points
from .midi_undo import MidiUndoResult, undo_midi_batch
from .midi_values import queue_midi_write, read_event_payload, retain_midi_batch, retained_in_transaction
from .mixer import MixerState, read_mixer_state
from .mixer_sends import MixerSend, MixerSendEdit, edit_mixer_send, mixer_send
from .mixer_write import MixerEdit, MixerEditResult, edit_mixer
from .music import MusicalPosition, Note, Position, ProjectPosition, ScoreGrid, Tick, resolve_tick
from .note_edits import NoteEdit, edit_note_values
from .part_create import CreatePartResult, create_midi_part
from .plugins import InsertSlots, PluginInsertResult, PluginParameters, insert_plugin, read_insert_slots, read_plugin_parameters
from .project_save import ProjectSaveResult, project_save_destination, save_project_copy
from .recovery import exact_tick, inserted_notes_match
from .routing import RouteKind, RoutingResult, RoutingState, read_routing, set_routing_destination
from .sidechain import PluginSidechain, SidechainResult, connect_sidechain, read_plugin_sidechain
from .timeline import read_part_timeline
from .track_create import CreateTracksResult, TrackSpec, UndoTrackCreationResult, create_tracks, undo_track_creation
from .transport import TransportAction, TransportResult, transport


BUILD = "1d65c4524b2dc8e6"
CC_TIME_BUILD = "2a7c79f125daa872"
UNDO_BUILD = "57f1f7d8b214bd5f"
PROJECT_PATH_BUILD = "8ad70169ef1ef67e"
HEX_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
TRACK_ROWS = "inspect_project_track_row_selection"


def checked(session: MailboxSession, command: str, *, writes: bool = False,
            checkpoint: Callable[[], None] | None = None, record: RecordedWrite | None = None) -> dict:
    return require_ok(session.call(command, writes=writes, checkpoint=checkpoint, record=record), command, writes)


def require_ok(reply: dict, command: str, writes: bool = True) -> dict:
    """checked()'s answer for a reply already received (e.g. a write that travelled in a transaction)."""
    from . import transaction as _txn
    if writes and _txn.settled_text(reply):
        raise BridgeError(f"{command.partition(':')[0]}: {_txn.settled_text(reply)} Request {reply['id']}.",
                          outcome="unknown" if _txn.outcome_unknown(reply) else "not_submitted",
                          request_id=reply["id"])
    if reply.get("ok") is not True:
        action = command.partition(":")[0]
        reason = reply.get("error") or reply.get("reason") or "native operation refused"
        outcome = "not_submitted"
        if writes:
            if reply.get("failed_effect_undo_restored_before") is True:
                outcome = "restored"
            elif reply.get("submitted") is not False and reply.get("executed") is not False:
                outcome = "unknown"
        if reason == "project_native_known_idle_history_required" and not writes:
            # live d49 take: the coordinate read (bars/beats -> project time) needs an idle History, which a running
            # recording keeps busy; nothing was written
            raise BridgeError(
                f"Nothing was written: Cubase cannot map bar/beat positions to project time while it records (or while "
                f"its History is busy). Stop the take (transport_control stop) and retry. ({action}: {reason}, request "
                f"{reply['id']}.)", outcome="not_submitted", request_id=reply["id"])
        raise BridgeError(f"{action}: {reason}. Request {reply['id']}.", outcome=outcome,
                          request_id=reply["id"])
    return reply


@dataclass(frozen=True)
class Project:
    pid: int
    thread: int
    root: str
    build_id: str = BUILD
    capabilities: frozenset[str] = frozenset()

    @property
    def wire(self) -> str:
        return f"expected_pid={self.pid}:expected_root={self.root}"

    @property
    def id(self) -> str:
        return f"{self.pid}.{self.thread}.{self.root}"

    def supports(self, operation: str, *, fallback_builds: tuple[str, ...] = ()) -> bool:
        if self.capabilities:
            return operation in self.capabilities
        return self.build_id in fallback_builds


@dataclass(frozen=True)
class Part:
    node: dict
    project: Project

    @property
    def ref(self) -> str:
        return self.node["event_ref"]

    @property
    def id(self) -> str:
        return f"{self.project.id}.{self.ref}"

    @property
    def path(self) -> str:
        return ".".join(map(str, self.node["event_path"]))

    def selector(self) -> str:
        return f"part_path={self.path}:part_id={self.ref}"


# g7: status + activation gate were two exchanges wherever the project census ran (and in cubase_status). A bridge that
# advertises read_batch (build 44) answers both in one; known per mailbox after the first status reply.
_READ_BATCH_BRIDGE: dict[str, bool] = {}
_GATE = "inspect_native_project_activation_gate"


def _remember_batch(session: MailboxSession, supported: bool) -> None:
    # Only a mailbox path is stable across sessions. Python can immediately
    # recycle id(session), handing another transport the previous one's flags.
    key = _cache_key(session)
    if key is not None:
        _READ_BATCH_BRIDGE[key] = supported
    else:
        try:
            session._cubase_batch_supported = supported
        except AttributeError:
            pass  # a stateless, slotted adapter can always use standalone reads


def _read_frames(session: MailboxSession, commands: list[str]) -> list[dict] | None:
    from . import transaction as _txn
    key = _cache_key(session)
    supported = (_READ_BATCH_BRIDGE.get(key) if key is not None
                 else getattr(session, "_cubase_batch_supported", False))
    if _txn.READ_BATCH and supported is True:
        reply = session.call(_txn.encode_read_batch(commands), defer=False)
        items = reply.get("items")
        if (reply.get("read_batch") is True and isinstance(items, list) and len(items) == len(commands)
                and all(isinstance(i, dict) for i in items)):
            head = {k: reply[k] for k in ("id", "pid", "thread") if k in reply}
            return [{**head, **item} for item in items]
        _remember_batch(session, False)
    return None


def status_and_gate(session: MailboxSession) -> tuple[dict, dict]:
    """Allow status to report the Hub or a busy registry while retiring any previous binding."""
    status, gate, _ = _census(session, diagnostics=True)
    return status, gate


def read_bridge_status(session: MailboxSession, status: dict | None = None) -> dict:
    status = checked(session, "status") if status is None else require_ok(status, "status", writes=False)
    build = status.get("build_id")
    if (status.get("bridge_variant") != "multi_candidate_v1"
            or not isinstance(build, str) or not re.fullmatch(r"[0-9a-f]{8,64}", build)):
        raise BridgeError("This server expects a supported Cubase 15.0.30 multi_candidate_v1 bridge build.")
    return status


# Shared across tool calls. Scoped operations still carry expected_pid/expected_root. A fresh observation
# (including cubase_status and project_overview) must also replace the remembered mailbox identity.
_PROJECT_CACHE: dict[str, tuple[Project, object]] = {}
_PROJECT_OBSERVERS: list[Callable[[bool, Project | None, Project | None], None]] = []
_LAST_OBSERVED_PROJECT: Project | None = None
CACHED_PROJECT_USED: ContextVar[bool] = ContextVar("cubase_cached_project_used", default=False)
STALE_PROJECT_CODES = (
    "expected_active_root_mismatch", "expected_active_project_root_mismatch", "expected_pid_mismatch",
    "current_project_root_mismatch", "audio_export_pid_mismatch", "activation_expected_pid_mismatch",
    "host_expected_pid_mismatch", "read_batch_pid_mismatch", "menu_owner_expected_pid_mismatch",
    "expected_audio_duplicate_project_changed", "exact_current_project_root_required",
)


def register_project_observer(callback: Callable[[bool, Project | None, Project | None], None]) -> None:
    """Register a process-wide cache invalidation hook for project switch / host reconnect."""
    if callback not in _PROJECT_OBSERVERS:
        _PROJECT_OBSERVERS.append(callback)


def forget_active_project() -> None:
    _PROJECT_CACHE.clear()


def _cache_key(session: MailboxSession) -> str | None:
    request = getattr(session, "request", None)
    return str(request) if isinstance(request, Path) else None


def _observe_project(session: MailboxSession, project: Project | None) -> None:
    global _LAST_OBSERVED_PROJECT
    key = _cache_key(session)
    previous = _PROJECT_CACHE.get(key) if key else None
    prior_project = previous[0] if previous else _LAST_OBSERVED_PROJECT
    scope = batch_scope.current()
    if scope and (project is None or (scope.project and scope.project != project)
                  or (previous and previous[0] != project)):
        # Pin completed batch steps, not e.g. a display-preference lookup before the first step.
        from . import cooperation
        turn = cooperation.current()
        prior = turn.project_id if turn else None
        if not prior and scope.writes and scope.project is not None:
            prior = scope.project.id
        if prior and (project is None or prior != project.id):
            scope.resume_project_id = scope.resume_project_id or prior
        scope.reset()
    if key:
        if project is None:
            _PROJECT_CACHE.pop(key, None)
        else:
            _PROJECT_CACHE[key] = (project, session.identity)
    if project is not None and prior_project is not None and prior_project.id != project.id:
        host_changed = (prior_project.pid, prior_project.thread) != (project.pid, project.thread)
        for observer in list(_PROJECT_OBSERVERS):
            try:
                observer(host_changed, prior_project, project)
            except Exception:  # noqa: BLE001 - cache cleanup must never abort a live observation
                pass
    if project is not None:
        _LAST_OBSERVED_PROJECT = project


def stale_project_error(text: str) -> bool:
    return any(code in text for code in STALE_PROJECT_CODES)


def active_project(session: MailboxSession) -> Project:
    return _bound_project(session, _active_project(session))


def _bound_project(session: MailboxSession, project: Project) -> Project:
    expected = getattr(session, "expected_project_id", None)
    if expected is not None and project.id != expected:
        raise BridgeError("The attached project is no longer active. Reattach the intended project before continuing.")
    scope = batch_scope.current()
    if scope and scope.resume_project_id and scope.resume_project_id != project.id:
        from . import cooperation
        if turn := cooperation.current():
            turn.changed_project()
        scope.reset()
        forget_active_project()
        raise BridgeError("The active project changed during handoff. Resume in the intended project.")
    if scope is not None and not scope.per_call:
        from . import cooperation
        turn = cooperation.current()
        if turn is not None and turn.probe_stop:
            from ..adapters.transport_ops import observe_after_stop
            observe_after_stop(session, project, turn)
    return project


def _active_project(session: MailboxSession) -> Project:
    # Deploy 29 Part D: inside one cubase_batch the project is resolved once; every op carries expected_pid/root
    # and the DLL refuses it if that is no longer the active project, so the per-call census only repeated that.
    scope = batch_scope.current()
    if scope is not None and scope.per_call:
        scope = None  # a single tool call's read cache: the project census stays _PROJECT_CACHE's
    if batch_scope.needs_fresh_reads():
        project = _resolve_active_project(session)
        _note_capabilities(session, project)
        return project
    if scope is not None and scope.project is not None:
        expected = getattr(session, "expected_project_id", None)
        if expected is None or scope.project.id == expected:
            if session.identity is None:
                session.identity = scope.identity
            _note_capabilities(session, scope.project)
            return scope.project
        scope.reset()
    key = _cache_key(session)
    cached = _PROJECT_CACHE.get(key) if key else None
    expected = getattr(session, "expected_project_id", None)
    if cached is not None and (expected is None or cached[0].id == expected):
        project = cached[0]
        if session.identity is None:
            session.identity = cached[1]
        CACHED_PROJECT_USED.set(True)
    else:
        project = _resolve_active_project(session)
        if scope is not None:
            scope.census += 1
    if scope is not None:
        scope.project, scope.identity = project, session.identity
    _note_capabilities(session, project)
    return project


def _note_capabilities(session: MailboxSession, project: Project) -> None:
    try:
        session.capabilities = project.capabilities  # transactions (core/transaction.py) need the advertised op
    except AttributeError:
        pass
    try:
        from .midi_caps import engine52
        session.build52 = engine52(project)
    except AttributeError:
        pass
    from . import batch_scope as _bs
    scope = _bs.current()
    if scope is not None:
        from .midi_caps import engine52
        scope.build52 = engine52(project)


def _resolve_active_project(session: MailboxSession) -> Project:
    _, _, project = _census(session)
    assert project is not None
    return project


def _bridge_capabilities(status: dict) -> frozenset[str]:
    """Read actual operations and strictly advertised wire extensions on both paths."""
    ops = status.get("diagnostic_operations")
    if not isinstance(ops, list):
        return frozenset()
    extensions = {"empty_insert_load_v1": "insert_plugin_suppress_editor_window",
                  "mixer_serial_groups_v1": "inspect_mixer_scopes",
                  "track_row_views_v1": TRACK_ROWS,
                  "audio_duplicate_batch_v2": "duplicate_audio_event",
                  "audio_large_geometry": "inspect_audio_event_geometry",
                  "audio_geometry_page_v1": "inspect_audio_event_geometry",
                  "audio_geometry_detail_v1": "inspect_audio_event_source_files",
                  "audio_import_track_ref": "import_wav_to_track_headless",
                  # D151 (core/target_guard.py): Insert writes, the display probe and the lane ensure accept an
                  # expected root/node/controller guard that the bridge checks where it acquires its target.
                  "plugin_target_identity_v1": "set_plugin_parameter"}
    caps = {op for op in ops if isinstance(op, str) and op not in extensions}
    # D91 ships both guarded import by ref and dynamic graph capture, but no large duplicate parser.
    for flag, operation in extensions.items():
        legacy = (status.get("build_id") == "bc038de974a91478" and flag not in status
                  and flag in {"audio_large_geometry", "audio_import_track_ref"})
        if operation in caps and (status.get(flag) is True or legacy):
            caps.add(flag)
    return frozenset(caps)


def _census(session: MailboxSession, *, diagnostics: bool = False) -> tuple[dict, dict, Project | None]:
    # A previously prefetched gate must not be paired with a new status, including on legacy bridges.
    with batch_scope.fresh_reads():
        status = gate = None
        try:
            frames = _read_frames(session, ["status", _GATE])
            if frames is None:
                status = session.call("status") if diagnostics else read_bridge_status(session)
                _remember_batch(session, "read_batch" in _bridge_capabilities(status))
                gate = session.call(_GATE) if diagnostics else checked(session, _GATE)
            else:
                status, gate = frames
            if diagnostics or frames is not None:
                read_bridge_status(session, status)
                require_ok(gate, _GATE, writes=False)
            caps = _bridge_capabilities(status)
            if any(k in status and status[k] != gate.get(k) for k in ("pid", "thread")):
                raise BridgeError("Cubase changed during the active project read.")
            project = _project_from_gate(gate, status["build_id"], caps)
        except BridgeError:
            _observe_project(session, None)
            if not diagnostics or status is None or gate is None:
                raise
            return status, gate, None
    _observe_project(session, project)
    return status, gate, project


def _project_from_gate(gate: dict, build: str, caps: frozenset[str]) -> Project:
    registry = gate.get("registry") or {}
    root = registry.get("active_project_root")
    if (not isinstance(root, str) or not HEX_HANDLE.fullmatch(root)
            or registry.get("available") is not True or registry.get("busy") or registry.get("blocked")
            or gate.get("registry_stable") is not True
            or gate.get("broker_matches_active_root") is not True or root != gate.get("broker_project_root")):
        # Blind r23: say what to do next instead of only "activate a project".
        projects = [p.get("project_root_token") for p in registry.get("open_projects") or [] if isinstance(p, dict)]
        if registry.get("busy") or registry.get("blocked") or gate.get("registry_stable") is not True:
            hint = "Cubase is busy switching or opening a project; call cubase_status and retry in a moment."
        elif not projects:
            hint = ("No project is open (Cubase is at the Hub). Create one with project_create(name=..., directory=...) or "
                    "open one with project_switch(open_path=<.cpr>), then retry.")
        else:
            hint = (f"{len(projects)} project(s) are open but none is active: call project_switch(target_root="
                    f"{projects[0]!r}) (open roots: {', '.join(map(str, projects[:6]))}), then retry.")
        raise BridgeError(f"Cubase did not resolve one stable active project. {hint}")
    if any(type(gate.get(k)) is not int or gate[k] <= 0 for k in ("pid", "thread")):
        raise BridgeError("Cubase did not report the active project's host identity.")
    return Project(gate["pid"], gate["thread"], root, build, caps)


def transport_context(session: MailboxSession) -> tuple[Project, dict | None, dict | None]:
    return transport_frames(session, with_positions=False)[:3]


def transport_frames(session: MailboxSession, *, with_positions: bool) -> tuple[Project, dict | None, dict | None, dict | None]:
    """Native transport_status has no root. Observe the gate in the same exchange as transport and grid.

    Include scoped locators only for an already known project. On a project
    switch, discard the old scoped response and let the caller read current locators.
    """
    cached = _PROJECT_CACHE.get(_cache_key(session))
    if cached:
        known = cached[0]
        commands = [_GATE, "transport_status", "inspect_time_grid"]
        if with_positions and known.supports("inspect_native_transport_positions"):
            commands.append(f"inspect_native_transport_positions:{known.wire}")
        frames = _read_frames(session, commands)
        if frames is not None:
            gate, frame, grid = frames[:3]
            if (gate.get("pid"), gate.get("thread")) == (known.pid, known.thread):
                try:
                    require_ok(gate, _GATE, writes=False)
                    project = _project_from_gate(gate, known.build_id, known.capabilities)
                except BridgeError:
                    _observe_project(session, None)
                    raise
                _observe_project(session, project)
                _bound_project(session, project)
                _note_capabilities(session, project)
                locators = frames[3] if len(frames) == 4 and project.id == known.id else None
                # read_batch's top-level acknowledgement does not carry playing,
                # position or the per-item cycle state. Preserve the actual native
                # position before the facade turns it into a display summary.
                from . import cooperation
                turn = cooperation.current()
                if (turn is not None and turn.watch and project.id == known.id
                        and frame.get("ok") is True and frame.get("read_only") is True
                        and frame.get("position_unit") == "seconds"):
                    evidence = {**frame, "project_id":project.id}
                    if (locators is not None and locators.get("ok") is True
                            and locators.get("verified") is True and locators.get("submitted") is False
                            and locators.get("active_root",project.root) == project.root):
                        evidence["locators_and_punch"] = locators.get("after")
                    turn.transport_seen(evidence)
                return project, frame, grid, locators
    # First contact, no read_batch, or a new host. Re-establish capabilities before using its transport.
    with batch_scope.fresh_reads():
        return active_project(session), None, None, None


_IDLE_HISTORY = re.compile(r"^(inspect_[a-z_]+): ([a-z_]*idle[a-z_]*history_required[a-z_]*)")


def _idle_history_refusal(exc: BridgeError) -> re.Match | None:
    """A native READ refused because the History is not idle (a recording take groups it): nothing was written."""
    return _IDLE_HISTORY.match(str(exc)) if getattr(exc, "outcome", None) == "not_submitted" else None


def _take_refusal(session: MailboxSession, answer: dict, exc: BridgeError) -> dict:
    """d44 step 4: midi_add_notes during a take answered `incomplete` with no write sent. Say what refused and why."""
    match = _idle_history_refusal(exc)
    recording = None
    try:
        frame = session.call("transport_status", defer=False)
        value = frame.get("recording")
        recording = value if type(value) is bool else None
    except BridgeError:
        pass
    why = ("Cubase is recording a take" if recording else
           "Cubase's History is grouped or busy" if recording is False else "Cubase may be recording a take")
    return {**answer, "status": "refused", "written": 0, "recording": recording,
            "refused_by": match.group(1) if match else None, "native_error": match.group(2) if match else str(exc),
            "error": (f"{why}: the MIDI part's insert target ({match.group(1) if match else 'native read'}) can only be "
                      "read while the project History is idle, so no note was written. Add the notes after the "
                      "take stops (transport_stop), then retry.")}


_TOPS = "inspect_project_history_tops"
_TOPS_KEYS = ("root", "undo_entry", "redo_entry", "inhibited_or_active_group", "undo_state", "redo_state")


def _project_reads_bracketed(session: MailboxSession, project: Project, operations: tuple[str, ...]) -> list[dict] | None:
    """Build 44: the reads between two History-top reads, in one read_batch exchange. Same root and same tops before and after = nothing changed between them
    (what inspect_project_read_batch proved; it refuses large projects: d44 G5). None: read_batch refused as a whole."""
    from . import transaction as _txn
    commands = [_TOPS, *operations, _TOPS]
    # never queued: read_batch cannot ride inside a transaction (transaction_item_read_batch_refused); anything this
    # tool call queued before goes first (session.call keeps the order)
    reply = session.call(_txn.encode_read_batch(commands), defer=False)
    replies = reply.get("items")
    if reply.get("read_batch") is not True or not isinstance(replies, list):
        return None
    if len(replies) != len(commands):
        raise BridgeError("The active project changed or its context read was incomplete.")
    first, last = replies[0], replies[-1]
    expected_root = str(project.root).lower().removeprefix("0x")
    if any(isinstance(item, dict) and item.get("ok") is True and isinstance(item.get("root"), str)
           and item["root"].lower().removeprefix("0x") != expected_root for item in (first, last)):
        # An independent next call can resolve the new project. Never retarget or replay this operation.
        _observe_project(session, None)
        raise BridgeError("The active project changed during the context read. Read project_overview again.")
    if (first.get("ok") is not True or last.get("ok") is not True
            or any(first.get(k) != last.get(k) for k in _TOPS_KEYS)
            or str(first.get("root") or "").lower().removeprefix("0x") != expected_root):
        raise BridgeError("The active project changed or its context read was incomplete.")
    results = replies[1:-1]
    for operation, result in zip(operations, results):
        if not isinstance(result, dict) or result.get("ok") is not True:
            detail = result.get("error") if isinstance(result, dict) else None
            raise BridgeError(f"{operation.partition(':')[0]}: {detail or 'native read refused'}.")
    from . import batch_scope as _bs
    for operation, result in zip(operations, results):
        _bs.store_read(operation, {**{k: reply.get(k) for k in ("pid", "thread", "protocol")}, **result})
    return [dict(r) for r in results]


def project_reads(session: MailboxSession, project: Project, *operations: str) -> list[dict]:
    from . import transaction as _txn
    if (_txn.READ_BATCH and "read_batch" in project.capabilities and _TOPS in project.capabilities
            and all(_txn.read_batchable(op) for op in (_TOPS, *operations))):
        results = _project_reads_bracketed(session, project, operations)
        if results is not None:
            return results
    commands = ",".join(operation.encode("ascii").hex() for operation in operations)
    reply = checked(session, f"inspect_project_read_batch:{project.wire}:requests={commands}")
    rows = reply.get("replies") or []
    if (reply.get("same_project_and_history_verified") is not True
            or reply.get("batch_capture_complete") is not True
            or reply.get("requested_count") != len(operations)
            or reply.get("captured_count") != len(operations) or len(rows) != len(operations)
            or [row.get("operation") for row in rows] != list(operations)):
        raise BridgeError("The active project changed or its context read was incomplete.")
    try:
        results = [json.loads(row["native_reply_json"]) for row in rows]
    except (TypeError, KeyError, ValueError) as exc:
        raise BridgeError("The native read batch returned an invalid payload.") from exc
    for operation, result in zip(operations, results):
        if not isinstance(result, dict) or result.get("ok") is not True:
            detail = result.get("error") if isinstance(result, dict) else None
            raise BridgeError(f"{operation.partition(':')[0]}: {detail or 'native read refused'}.")
    return results


def midi_parts(rows: dict, project: Project) -> list[Part]:
    return [Part(node, project) for node in rows.get("tree") or []
            if (node.get("typed_content_identity") or {}).get("kind") == "midi_part"
            and node.get("event_path") and HEX_HANDLE.fullmatch(node.get("event_ref") or "")]


def selected_parts(session: MailboxSession, parts: list[Part]) -> list[str] | None:
    if not parts:
        return []
    seed = parts[0]
    reply = session.call(f"inspect_project_selected_objects:part_path={seed.path}")
    flags = ("ok", "active_project_unchanged", "fresh_Part_unchanged",
             "window_owner_tree_unchanged", "owned_units_current_and_view_binding_unchanged")
    if (any(reply.get(flag) is not True for flag in flags)
            or not seed.node.get("native_primary_ref")
            or reply.get("part_primary_token") != seed.node["native_primary_ref"]):
        return None
    ids_by_primary = {part.node.get("native_primary_ref"): part.id for part in parts}
    selections = set()
    for root in reply.get("roots") or []:
        for view in root.get("track_views") or []:
            if not view.get("unit_is_current"):
                continue
            rows = view.get("rows") or []
            if not view.get("complete") or any(row.get("selected_known") is not True for row in rows):
                return None
            selected = {row["primary_token"] for row in rows
                        if row.get("selected") and row.get("concrete_MIDI_Part_role")}
            if not selected.issubset(ids_by_primary):
                return None
            selections.add(frozenset(ids_by_primary[token] for token in selected))
    return sorted(selections.pop()) if len(selections) == 1 else None


def choose_part(session: MailboxSession, parts: list[Part], part_id: str | None) -> Part:
    if part_id is None:
        if not parts:
            raise BridgeError(
                "The active project has no MIDI parts yet. Create one with part_create(track=<Instrument or MIDI "
                "track>, name=..., start=..., end=...) and pass the part_id it returns."
            )
        selected = selected_parts(session, parts)
        if selected is None or len(selected) != 1:
            raise BridgeError(
                "Select exactly one MIDI part in the Project window, or pass a part ID from arrangement_read "
                "or part_create."
            )
        part_id = selected[0]
    for part in parts:
        if part.id == part_id:
            return part
    raise BridgeError(
        "This MIDI part ID is stale or belongs to a different project. Call arrangement_read and pass a current "
        "part ID."
    )


def track_rows_wire(project: Project, view: str, offset: int = 0, limit: int = 32) -> str:
    """Keep full reads for older bridges, filtered pages and arbitrary size coordinates."""
    wire = f"{TRACK_ROWS}:{project.wire}"
    if "track_row_views_v1" not in (getattr(project, "capabilities", None) or ()):
        return wire
    if view in ("tracks", "midi"):
        return f"{wire}:view={view}"
    if (view == "page" and type(offset) is int and 0 <= offset < 2**64
            and type(limit) is int and 0 < limit < 2**64):
        return f"{wire}:view=page:offset={offset}:limit={limit}"
    return wire


def current_midi_parts(session: MailboxSession) -> tuple[Project, list[Part]]:
    project = active_project(session)
    rows = checked(session, track_rows_wire(project, "midi"))
    return project, midi_parts(rows, project)


def timed_midi_target(session: MailboxSession, part_id: str | None, needs_grid: bool, *,
                      required_build: str | None = None,
                      required_operation: str | None = None,
                      resolve: Callable[[MailboxSession, Project, list[Part]], Part] | None = None,
                      ) -> tuple[Part, ScoreGrid | None]:
    project = active_project(session)
    if required_operation is not None:
        fallback = (UNDO_BUILD, PROJECT_PATH_BUILD) + ((required_build,) if required_build else ())
    elif required_build is not None and not project.capabilities and project.build_id not in (
            required_build, UNDO_BUILD, PROJECT_PATH_BUILD):
        raise BridgeError("The loaded Cubase bridge does not support this MIDI operation.")
    rows, grid = project_track_grid(session, project, needs_grid, view="midi")
    parts = midi_parts(rows, project)
    return (resolve(session, project, parts) if resolve else choose_part(session, parts, part_id)), grid


def project_track_grid(session: MailboxSession, project: Project, needs_grid: bool, *,
                       view: str = "all") -> tuple[dict, ScoreGrid | None]:
    track_command = track_rows_wire(project, view)
    if needs_grid:
        rows, native_grid = project_reads(session, project, track_command, "inspect_time_grid")
        return rows, ScoreGrid.from_native(native_grid)
    return checked(session, track_command), None


def choose_audio_track(rows: dict, project: Project, track_id: str | None) -> dict:
    if track_id is None and rows.get("selected_set_complete") is not True:
        raise BridgeError("Cubase did not verify the current track selection. Provide an audio track ID.")
    refs = set(rows.get("selected_track_refs") or [])
    tracks = [node for node in rows.get("tree") or []
              if node.get("formal_track_compatible") is True
              and node.get("native_concrete_class_verified") is True
              and node.get("native_concrete_class") == "MAudioTrackEvent"
              and isinstance(node.get("event_ref"), str) and HEX_HANDLE.fullmatch(node["event_ref"])
              and node.get("event_path")
              and (node["event_ref"] in refs if track_id is None else f"{project.id}.{node['event_ref']}" == track_id)]
    if len(tracks) != 1:
        raise BridgeError("Select one audio track in Cubase or provide its current project track ID.")
    return tracks[0]


def midi_read_target(session: MailboxSession, part_id: str | None, scope: str,
                     domain: SelectionDomain) -> tuple[Part, EditorSelection | None]:
    project, parts = current_midi_parts(session)
    if scope != "editor_selection":
        return choose_part(session, parts, part_id), None
    selection = read_editor_selection(session, project, parts, domain)
    if selection.status != "complete" or selection.part is None:
        raise BridgeError(selection.reason or "Open the Key Editor with the intended MIDI part active.")
    if part_id is not None and selection.part.id != part_id:
        raise BridgeError("The requested part is not the active part in the Key Editor.")
    return selection.part, selection


def selected_editor_events(reply: dict, events: list[dict], selection: EditorSelection | None) -> list[dict]:
    if selection is None:
        return events
    event_ids = reply.get("selected_event_ids")
    if reply.get("editor_selection_complete") is not True or not isinstance(event_ids, list):
        raise BridgeError("Cubase did not verify the editor selection with the MIDI snapshot.")
    selected = set(event_ids)
    matched = [event for event in events if event["event_id"] in selected]
    if {event["event_id"] for event in matched} != set(selection.event_ids):
        raise BridgeError("The editor event selection changed while reading. Read it again.")
    return matched


def event_read_result(session: MailboxSession, part: Part, reply: dict, events: list[dict]) -> dict:
    result = {"part_id": part.id, "part_name": part.node.get("name"), "complete": True,
              "timing_unit": "part_local_native_tick"}
    if timeline := read_part_timeline(session.call, part.project, part, reply):
        result["part_bounds"] = {
            "project_start_tick": timeline.project_start_tick,
            "project_end_tick": timeline.project_end_tick,
            "content_origin_tick": timeline.content_origin_tick,
        }
        for event in events:
            projected = timeline.project_note_bounds(event["start_tick"], event.get("duration_ticks", 0))
            if projected is None:
                continue
            if "duration_ticks" in event:
                event["project_start_tick"], event["project_end_tick"] = projected
            else:
                event["project_tick"] = projected[0]
    return result


@dataclass(frozen=True)
class MappedTick:
    seconds: float
    part_tick: float


def map_ticks(session: MailboxSession, part: Part, ticks: set[Tick], *,
              cc_roundtrips: dict[Tick, Tick] | None = None) -> dict[Tick, MappedTick]:
    output = {}
    # 64 values per query even on an unbounded bridge: live d50, one 4,000-value inspect_midi_native_coordinates
    # (2,000-note insert) crashed Cubase 15 (dump Cubase15.exe.178452.dmp). Do not lift without a native fix.
    # Build 52 fixed it (vector rows; contract-tested to 10,000 values): midi_caps.coordinate_chunk lifts the chunk there.
    from .midi_caps import coordinate_chunk
    for batch in batched(sorted(ticks), coordinate_chunk(part.project)):
        values = ",".join(map(str, batch))
        reply = checked(session,
                        f"inspect_midi_native_coordinates:space=project_absolute:{part.selector()}:values={values}")
        rows = reply.get("results") or []
        identity = reply.get("part_resolution") or {}
        if (reply.get("anchor_unchanged") is not True or reply.get("current_project_unchanged") is not True
                or identity.get("object_id") != part.ref or identity.get("index_path") != part.node["event_path"]
                or len(rows) != len(batch)
                or [item.get("requested_native") for item in rows] != list(batch)):
            raise BridgeError("Cubase's time mapping no longer matches the requested part.")
        for coordinate, row in zip(batch, rows):
            seconds, local = row.get("project_seconds"), row.get("native_context_local_coordinate")
            returned = row.get("returned_native_absolute")
            roundtrip_matches = row.get("native_roundtrip_exact") is True or exact_tick(returned, coordinate)
            # Only the s: CC writer checks against a measured inverse, never an inferred rounded target.
            # The original seconds go on the wire. All other callers retain their original strict check.
            if (cc_roundtrips is not None and row.get("native_roundtrip_exact") is False
                    and type(returned) in (int, float) and isfinite(returned)
                    and row.get("native_absolute_coordinate") == coordinate
                    and abs(returned - coordinate) <= 0.00050000001
                    and abs(returned - round(returned, 3)) <= 1e-9):
                cc_roundtrips[coordinate] = returned
                roundtrip_matches = True
            if (row.get("ok") is not True or not roundtrip_matches
                    or any(type(value) not in (int, float) or not isfinite(value)
                           for value in (seconds, local))):
                raise BridgeError(f"Cubase could not map project tick {coordinate} exactly.")
            output[coordinate] = MappedTick(seconds, local)
    return output


class Cubase:
    def __init__(self, mailbox: NativeMailbox, media: LocalMedia | None = None,
                 project_output_root: Path | None = None) -> None:
        self.mailbox = mailbox
        self.media = media if media is not None else LocalMedia(())
        self.project_output_root = project_output_root

    def midi_request_status(self, request_id: str) -> dict:
        return self.mailbox.request_status(request_id)

    def undo_midi_edit(self, retain_request_id: str, checkpoint: Callable[[], None] | None = None) -> MidiUndoResult:
        with self.mailbox.session() as session:
            project = active_project(session)
            return undo_midi_batch(self.mailbox, session, project, retain_request_id, checkpoint)

    def mixer_state(self) -> MixerState:
        with self.mailbox.session() as session:
            return read_mixer_state(session, active_project(session))

    def edit_mixer(self, edits: list[MixerEdit], checkpoint: Callable[[], None] | None = None) -> MixerEditResult:
        with self.mailbox.session() as session:
            return edit_mixer(session, active_project(session), edits, checkpoint)

    def mixer_routing(self, channel_id: str, route: RouteKind, send_number: int | None = None,
                      prepare_choices: bool = False, checkpoint: Callable[[], None] | None = None) -> RoutingState:
        with self.mailbox.session() as session:
            return read_routing(session, active_project(session), channel_id, route, send_number,
                                prepare_choices, checkpoint)

    def set_routing_destination(self, route_id: str, expected_destination_id: str, choice_id: str,
                                checkpoint: Callable[[], None] | None = None) -> RoutingResult:
        with self.mailbox.session() as session:
            return set_routing_destination(session, active_project(session), route_id, expected_destination_id,
                                           choice_id, checkpoint)

    def mixer_send(self, channel_id: str, send_number: int) -> MixerSend:
        with self.mailbox.session() as session:
            return mixer_send(session, active_project(session), channel_id, send_number)

    def edit_mixer_send(self, channel_id: str, send_number: int, enabled: bool | None = None,
                        level_db: float | None = None,
                        checkpoint: Callable[[], None] | None = None) -> MixerSendEdit:
        with self.mailbox.session() as session:
            return edit_mixer_send(session, active_project(session), channel_id, send_number, enabled, level_db, checkpoint)

    def read_plugin_sidechain(self, plugin_id: str) -> PluginSidechain:
        with self.mailbox.session() as session:
            return read_plugin_sidechain(session, active_project(session), plugin_id)

    def connect_sidechain(self, plugin_id: str, input_number: int, route_id: str, expected_destination_id: str,
                          level_db: float | None = None, checkpoint: Callable[[], None] | None = None) -> SidechainResult:
        with self.mailbox.session() as session:
            return connect_sidechain(session, active_project(session), plugin_id, input_number, route_id,
                                     expected_destination_id, level_db, checkpoint)

    def read_insert_slots(self, channel_id: str | None = None) -> InsertSlots:
        with self.mailbox.session() as session:
            return read_insert_slots(session, active_project(session), channel_id)

    def read_plugin_parameters(self, plugin_id: str, offset: int, limit: int) -> PluginParameters:
        with self.mailbox.session() as session:
            return read_plugin_parameters(session, active_project(session), plugin_id, offset, limit)

    def insert_plugin(self, channel_id: str, slot_index: int, class_id: str,
                      checkpoint: Callable[[], None] | None = None) -> PluginInsertResult:
        with self.mailbox.session() as session:
            return insert_plugin(session, active_project(session), channel_id, slot_index, class_id, checkpoint)

    def read_instrument_slots(self, channel_id: str | None = None) -> InstrumentSlots:
        with self.mailbox.session() as session:
            return read_instrument_slots(session, active_project(session), channel_id)

    def load_instrument(self, slot_id: str, class_id: str,
                        checkpoint: Callable[[], None] | None = None) -> InstrumentLoadResult:
        with self.mailbox.session() as session:
            return load_instrument(session, active_project(session), slot_id, class_id, checkpoint)

    def read_automation_points(self, channel_id: str) -> AutomationLane:
        with self.mailbox.session() as session:
            return read_automation_points(session, active_project(session), channel_id)

    def edit_automation_point(self, channel_id: str, edit: AutomationPointEdit,
                              checkpoint: Callable[[], None] | None = None) -> AutomationEditResult:
        with self.mailbox.session() as session:
            project = active_project(session)
            grid = ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0]) if isinstance(edit.position, Position) else None
            return edit_automation_point(session, project, channel_id, edit, grid, checkpoint)

    def read_plugin_automation_points(self, plugin_id: str, parameter_id: int) -> PluginAutomationLane:
        with self.mailbox.session() as session:
            return read_plugin_automation_points(session, active_project(session), plugin_id, parameter_id)

    def ensure_plugin_automation_lane(self, plugin_id: str, parameter_id: int,
                                      checkpoint: Callable[[], None] | None = None) -> EnsurePluginAutomationLaneResult:
        with self.mailbox.session() as session:
            return ensure_plugin_automation_lane(session, active_project(session), plugin_id, parameter_id, checkpoint)

    def edit_plugin_automation_point(self, plugin_id: str, parameter_id: int, edit: PluginAutomationPointEdit,
                                      checkpoint: Callable[[], None] | None = None) -> PluginAutomationEditResult:
        with self.mailbox.session() as session:
            project = active_project(session)
            grid = ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0]) if isinstance(edit.position, Position) else None
            return edit_plugin_automation_point(session, project, plugin_id, parameter_id, edit, grid, checkpoint)

    def add_plugin_automation_points(self, plugin_id: str, parameter_id: int, expected_revision: str,
                                     points: list[PluginAutomationPointInsert],
                                     checkpoint: Callable[[], None] | None = None) -> AddPluginAutomationPointsResult:
        with self.mailbox.session() as session:
            return add_plugin_automation_points(session, active_project(session), plugin_id, parameter_id,
                                                expected_revision, points, checkpoint=checkpoint)

    def transport(self, action: TransportAction, checkpoint: Callable[[], None] | None = None) -> TransportResult:
        with self.mailbox.session() as session:
            active_project(session)
            return transport(session, action, checkpoint)

    def create_tracks(self, project_id: str, tracks: list[TrackSpec],
                      checkpoint: Callable[[], None] | None = None) -> CreateTracksResult:
        with self.mailbox.session() as session:
            project = active_project(session)
            if project.id != project_id:
                raise BridgeError("The active project changed. Call project_overview before adding tracks.")
            return create_tracks(session, project, tracks, checkpoint)

    def undo_track_creation(self, creation_request_id: str,
                            checkpoint: Callable[[], None] | None = None) -> UndoTrackCreationResult:
        with self.mailbox.session() as session:
            return undo_track_creation(session, active_project(session), creation_request_id, checkpoint)

    def create_midi_part(self, name: str, start: ProjectPosition, end: ProjectPosition,
                         track_id: str | None = None, allow_overlap: bool = True,
                         checkpoint: Callable[[], None] | None = None) -> CreatePartResult:
        with self.mailbox.session() as session:
            return create_midi_part(session, active_project(session), track_id, name, start, end,
                                    allow_overlap, checkpoint)

    def save_project_copy(self, project_id: str, name: str,
                          checkpoint: Callable[[], None] | None = None) -> ProjectSaveResult:
        destination = project_save_destination(self.project_output_root, name)
        with self.mailbox.session() as session:
            project = active_project(session)
            if project.id != project_id:
                raise BridgeError("The active project changed. Call project_overview before saving.")
            return save_project_copy(session, project, destination, checkpoint)

    def import_audio(self, media_id: str, position: MusicalPosition, track_id: str | None = None,
                     checkpoint: Callable[[], None] | None = None) -> ImportAudioResult:
        source = self.media.resolve(media_id)
        with self.mailbox.session() as session:
            project = active_project(session)
            rows, grid = project_track_grid(session, project, isinstance(position, Position))
            track = choose_audio_track(rows, project, track_id)
            return import_local_wav(session, project, track, source, position, grid, checkpoint)

    def project_context(self, identity_only: bool = False) -> dict:
        with self.mailbox.session() as session:
            project = active_project(session)
            if identity_only:
                return {"project": {"name": None, "id": project.id}}
            rows, grid = project_reads(session, project, f"{TRACK_ROWS}:{project.wire}", "inspect_time_grid")
            parts = midi_parts(rows, project)
            selection = selected_parts(session, parts)
            nodes = rows.get("tree") or []
            tracks_by_ref = {node["event_ref"]: node for node in nodes if node.get("formal_track_compatible")}
            selected = set(rows.get("selected_track_refs") or [])
            tracks = []
            for ref, node in tracks_by_ref.items():
                track = {"id": f"{project.id}.{ref}", "name": node.get("name"), "kind": node.get("native_class_family"),
                         "selected": ref in selected if rows.get("selected_set_complete") is True else None}
                parent_ref = node.get("parent_event_ref")
                if parent_ref in tracks_by_ref:
                    track["parent_track_id"] = f"{project.id}.{parent_ref}"
                tracks.append(track)
            audio_items = []
            for node in nodes:
                identity = node.get("typed_content_identity") or {}
                kind = identity.get("kind")
                if kind not in ("audio_event", "audio_part"):
                    continue
                ref, parent_ref, path = node.get("event_ref"), node.get("parent_event_ref"), node.get("event_path")
                parent = tracks_by_ref.get(parent_ref)
                if (parent is not None and isinstance(path, list) and path[:-1] == parent.get("event_path")
                        and identity.get("generic_event_id") == ref and identity.get("parent_event_ref") == parent_ref):
                    audio_items.append({"id": f"{project.id}.{ref}", "track_id": f"{project.id}.{parent_ref}",
                                        "name": node.get("name"), "kind": kind})
            try:
                grid_summary = ScoreGrid.from_native(grid).describe()
            except ValueError:
                grid_summary = None
            return {
                "project": {"name": next((node["name"] for node in nodes
                                          if node.get("event_path") == [] and node.get("name_complete")), None),
                            "id": project.id},
                "tracks": tracks,
                "parts": [{"id": part.id, "name": part.node.get("name"),
                           "track_id": f"{project.id}.{part.node['parent_event_ref']}"}
                          for part in parts],
                "audio_items": audio_items,
                "audio_inventory_scope": "direct_track_children",
                "selected_part_ids": selection,
                "track_tree_complete": rows.get("formal_track_traversal_complete") is True,
                "grid": grid_summary,
            }

    def read_project_document(self) -> ProjectDocument:
        with self.mailbox.session() as session:
            project = active_project(session)
            reply = checked(session, f"inspect_native_project_path:{project.wire}")
            if reply.get("project_root") != project.root or reply.get("native_path_verified") is not True:
                raise BridgeError("Cubase did not verify a document path for the active project.")
            state, path = reply.get("path_state"), reply.get("path")
            if state == "unsaved" and "path" in reply and path is None:
                return {"project_id": project.id, "status": "unsaved", "path": None}
            if state == "saved" and isinstance(path, str) and "\x00" not in path:
                windows_path = PureWindowsPath(path)
                if windows_path.is_absolute() and windows_path.suffix.lower() == ".cpr":
                    return {"project_id": project.id, "status": "saved", "path": path}
            raise BridgeError("Cubase did not return a complete project document identity.")

    def read_arrangement(self, track_ids: list[str] | None = None, offset: int = 0,
                         limit: int = 32) -> ArrangementPage:
        with self.mailbox.session() as session:
            return read_arrangement(session, active_project(session), track_ids, offset, limit)

    def read_midi_notes(self, part_id: str | None = None, scope: str = "part") -> dict:
        with self.mailbox.session() as session:
            part, selection = midi_read_target(session, part_id, scope, "notes")
            from . import midi_read_fast  # build 51: one read_midi_parts request (no family snapshot)
            if selection is None and (fast := midi_read_fast.notes(session, part)) is not None:
                return fast
            reply = read_event_payload(session, part, selection.view_token if selection else None)
            rows = [note for note in reply["payload"]["events"] if note.get("kind") == 1]
            if reply.get("note_count") != len(rows):
                raise BridgeError("Cubase did not return a complete note snapshot for this part.")
            notes = [{"id": note["event_id"], "pitch": note["note_pitch"],
                      "velocity": note["note_velocity_projection"], "channel": note["channel_zero_based"] + 1,
                      "start_tick": note["stored_start_native"], "duration_ticks": note["stored_length_native"]}
                     for note in selected_editor_events(reply, rows, selection)]
            result = event_read_result(session, part, reply, notes)
            if selection:
                result["selection_scope"] = "editor_selection"
            return result | {"notes": notes, "note_count": len(notes)}

    def read_midi_controls(self, part_id: str | None = None, controller: int | None = None,
                          scope: str = "part") -> dict:
        with self.mailbox.session() as session:
            part, selection = midi_read_target(session, part_id, scope, "controllers")
            from . import midi_read_fast  # build 51: one read_midi_parts request (no family snapshot)
            if selection is None and (fast := midi_read_fast.controls(session, part, controller)) is not None:
                return fast
            reply = read_event_payload(session, part, selection.view_token if selection else None)
            cc = [event for event in reply["payload"]["events"] if event.get("kind") == 2]
            if reply.get("cc_count") != len(cc):
                raise BridgeError("Cubase did not return a complete Control Change snapshot for this part.")
            controls = []
            for event in selected_editor_events(reply, cc, selection):
                if controller is not None and event["CC_number"] != controller:
                    continue
                point = {"id": event["event_id"], "controller": event["CC_number"],
                         "value": event["CC_value_integer_projection"], "channel": event["channel_zero_based"] + 1,
                         "start_tick": event["stored_start_native"]}
                shape = event.get("CC_shape")
                if isinstance(shape, dict) and shape.get("semantic") in ("linear", "bezier_parameters", "hold"):
                    point["shape"] = shape["semantic"]
                controls.append(point)
            result = event_read_result(session, part, reply, controls)
            if selection:
                result["selection_scope"] = "editor_selection"
            return result | {"controls": controls, "control_count": len(controls)}

    def read_midi_lanes(self, part_id: str | None = None, kind: MidiLaneKind | None = None,
                        scope: str = "part") -> MidiLanesResult:
        with self.mailbox.session() as session:
            part, selection = midi_read_target(session, part_id, scope, "events")
            return read_midi_lanes(session, part, kind, selection)

    def edit_midi_notes(self, part_id: str, edits: list[NoteEdit],
                       checkpoint: Callable[[], None] | None = None) -> dict:
        with self.mailbox.session() as session:
            _, parts = current_midi_parts(session)
            part = choose_part(session, parts, part_id)
            return edit_note_values(session, part, edits, checkpoint)

    def edit_midi_controls(self, part_id: str, edits: list[ControlValueEdit],
                          checkpoint: Callable[[], None] | None = None) -> dict:
        with self.mailbox.session() as session:
            _, parts = current_midi_parts(session)
            part = choose_part(session, parts, part_id)
            return edit_control_values(session, part, edits, checkpoint)

    def add_midi_controls(self, controls: list[ControlPoint], part_id: str | None = None,
                          checkpoint: Callable[[], None] | None = None, *,
                          resolve: Callable[[MailboxSession, Project, list[Part]], Part] | None = None) -> dict:
        """`resolve` (facade): pick the part from this session's own track rows (name or ID), so one tool call does one
        status/gate/track-rows round instead of two. Same insert, verification and retain path."""
        with self.mailbox.session() as session:
            part, grid = timed_midi_target(
                session, part_id, any(isinstance(point.position, Position) for point in controls),
                required_build=CC_TIME_BUILD, required_operation="insert_midi_family_into_existing_part",
                resolve=resolve,
            )
            return add_control_points(session, part, controls, grid, checkpoint)

    def add_midi_lane_points(self, points: list[MidiLanePoint], part_id: str | None = None,
                            checkpoint: Callable[[], None] | None = None) -> AddMidiLanePointsResult:
        with self.mailbox.session() as session:
            part, grid = timed_midi_target(
                session, part_id, any(isinstance(point.position, Position) for point in points),
                required_build=UNDO_BUILD, required_operation="insert_midi_family_into_existing_part",
            )
            return add_midi_lane_points(session, part, points, grid, checkpoint)

    def move_midi_controls(self, part_id: str, moves: list[ControlMove],
                           checkpoint: Callable[[], None] | None = None) -> dict:
        with self.mailbox.session() as session:
            part, grid = timed_midi_target(
                session, part_id, any(isinstance(move.position, Position) for move in moves),
                required_build=CC_TIME_BUILD, required_operation="edit_linked_midi_event_times",
            )
            return move_control_points(session, part, moves, grid, checkpoint)

    def add_midi_notes(self, notes: list[Note], part_id: str | None = None,
                       checkpoint: Callable[[], None] | None = None) -> dict:
        if not notes:
            raise ValueError("Provide at least one note.")
        with self.mailbox.session() as session:
            needs_grid = any(isinstance(note.start, Position) or isinstance(note.end, Position) for note in notes)
            part, grid = timed_midi_target(session, part_id, needs_grid)
            return self.add_midi_notes_resolved(session, part, grid, notes, checkpoint)

    def add_midi_notes_resolved(self, session: MailboxSession, part: Part, grid: ScoreGrid | None, notes: list[Note],
                                checkpoint: Callable[[], None] | None = None) -> dict:
        """add_midi_notes inside a session whose caller already resolved the part and grid (performance: one
        status/gate/track-rows round per tool call instead of two). Same insert-target, write and retain checks."""
        if not notes:
            raise ValueError("Provide at least one note.")
        edits = []
        for note in notes:
            start = resolve_tick(note.start, grid)
            end = resolve_tick(note.end, grid) if note.end is not None else start + note.duration_ticks
            if end <= start:
                raise ValueError("Every note must end after its start.")
            edits.append((note, start, end))
        from . import midi_fast  # build 51: one edit_midi_part_events request in ticks (no seconds mapping)
        if (fast := midi_fast.add_notes(session, part, edits, checkpoint)) is not None:
            return fast
        mapped = map_ticks(session, part, {tick for _, start, end in edits for tick in (start, end)})
        if any(mapped[end].seconds <= mapped[start].seconds for _, start, end in edits):
            raise BridgeError("Cubase returned a non-positive note duration.")
        answer = {"part_id": part.id, "added": [], "operation_count": 0, "batches": []}
        # All inputs are prepared before the first write. Build 46 still verifies at most 32 inserted events and refuses
        # an argument over 7,000 bytes; the build-47 large insert (capability) lifts both (control_insert).
        for batch in _note_insert_batches(part, mapped, edits):
            if checkpoint is not None:
                checkpoint()
            try:
                added, batch_requests = self._add_batch(session, part, mapped, batch, checkpoint)
            except BridgeError as exc:
                if not answer["operation_count"] and _idle_history_refusal(exc):
                    return _take_refusal(session, answer, exc)
                failure = {**answer, "status": "incomplete", "error": str(exc),
                           "failed_batch_outcome": exc.outcome,
                           "request_id": str(exc.request_id) if exc.request_id is not None else None}
                if exc.pending_batch is not None:
                    failure["pending_batch"] = exc.pending_batch
                return failure
            answer["added"].extend(added)
            answer["batches"].append(batch_requests)
            answer["operation_count"] += 1
        return {**answer, "status": "applied"}

    def _add_batch(self, session: MailboxSession, part: Part,
                   mapped: dict[Tick, MappedTick], edits: tuple,
                   checkpoint: Callable[[], None] | None) -> tuple[list[dict], dict]:
        project = part.project
        state = checked(session, f"inspect_musical_insert_target:{project.wire}:{part.selector()}")
        observation = state.get("observation") or {}
        digest = observation.get("observation_sha256") or ""
        if (not re.fullmatch(r"[0-9a-f]{64}", digest) or observation.get("shared_alias_count") != 1):
            raise BridgeError("The part is linked or Cubase did not verify exclusive part ownership.")
        payload = ";".join(_note_row(note, start, end, mapped) for note, start, end in edits)
        expected = [{"pitch": note.pitch, "velocity": note.velocity, "channel": note.channel - 1,
                     "start_tick": mapped[start].part_tick,
                     "duration_ticks": mapped[end].part_tick - mapped[start].part_tick}
                    for note, start, end in edits]
        wire = f"insert_into_existing_midi_part:{part.selector()}:expected_observation_sha256={digest}:events={payload}"
        # Pass 4: insert + its retain in one transaction (journal keyed by the transaction) when available.
        reply = require_ok(queue_midi_write(
            session, wire, lambda f: f"retain_existing_midi_part_insert:receipt_id={f('receipt_id')}:expected_pid={project.pid}",
            checkpoint, record=RecordedWrite(project.root, part.ref, {"kind": "note_insert", "events": expected})), wire)
        receipt = reply.get("receipt_id")
        flags = ("submitted", "history_ownership", "effect_verified", "independent_fresh_readback", "undo_available")
        if (any(reply.get(flag) is not True for flag in flags)
                or reply.get("submit_count") != 1 or type(receipt) is not int or receipt <= 0
                or reply.get("receipt_process_id") != project.pid or reply.get("project_root_token") != project.root
                or reply.get("part_id") != part.ref):
            raise BridgeError("The bridge did not verify the submitted edit.",
                              outcome="unknown", request_id=reply["id"])
        if not inserted_notes_match(expected, reply):
            if retained_in_transaction(reply["id"]):
                raise BridgeError("Cubase placed different notes or positions than requested; the insert was finalized "
                                  "in the same transaction, so it was not undone here. Use Edit > Undo or read the part.",
                                  outcome="unknown", request_id=reply["id"])
            try:
                restored = checked(session, f"undo_existing_midi_part_insert:receipt_id={receipt}:"
                                   f"expected_pid={project.pid}", writes=True)
            except BridgeError as exc:
                raise BridgeError("Cubase placed different notes or positions. Restoration is unconfirmed.",
                                  outcome="unknown", request_id=exc.request_id) from exc
            if restored.get("restored_before_snapshot") is not True or restored.get("native_undo_verified") is not True:
                raise BridgeError("The notes disagreed with the requested result. Restoration is unconfirmed.",
                                  outcome="unknown", request_id=restored["id"])
            raise BridgeError("Cubase placed different notes or positions than requested. The edit was undone.",
                              outcome="restored", request_id=restored["id"])
        observed = reply["musical_observation"]["events"]
        added = [{"id": row["event_id"], "pitch": note.pitch, "velocity": note.velocity,
                  "channel": note.channel, "start": note.start.model_dump(), "duration_ticks": end - start}
                 for row, (note, start, end) in zip(observed, edits)]
        retained = retain_midi_batch(session, reply["id"], added, "notes", part=part, insert_receipt=receipt)
        return added, {"insert_request_id": str(reply["id"]), "retain_request_id": retained}


def _note_row(note, start: Tick, end: Tick, mapped: dict[Tick, MappedTick]) -> str:
    return (f"note,{note.pitch},{note.velocity},{mapped[start].seconds:.17g},"
            f"{mapped[end].seconds - mapped[start].seconds:.17g},{note.channel - 1}")


def _note_insert_batches(part: Part, mapped: dict[Tick, MappedTick], edits: list) -> list[tuple]:
    from .control_insert import _insert_item_limit, _insert_wire_limit
    limit = _insert_wire_limit(part.project)
    if limit <= 0:
        return list(batched(edits, 32))
    items = _insert_item_limit(part.project)
    head = len(f"{part.selector()}:expected_observation_sha256={'0' * 64}:events=")
    out: list[tuple] = []
    current: list = []
    size = head
    for edit in edits:
        width = len(_note_row(*edit, mapped)) + (1 if current else 0)
        if current and (size + width > limit or len(current) >= items):
            out.append(tuple(current))
            current, size, width = [], head, width - 1
        current.append(edit)
        size += width
    if current:
        out.append(tuple(current))
    return out
