"""Read and edit Cubase tempo map and time-signature grid.

Supports:
- Baseline 57f1 read-only queries (`inspect_time_grid`, `inspect_tempo_map`).
- Capability-gated f9942696342500ec mutations:
  - Tempo: `set_tempo`, `set_fixed_tempo`, `edit_tempo_node`, `add_tempo_node`, `delete_tempo_node`
    with `retain_tempo_edit` / `undo_tempo_edit`.
  - Time signatures: `add_time_signature_event`, `edit_time_signature_event`, `delete_time_signature_event`
    with `retain_time_signature_edit` / `undo_time_signature_edit`.
"""

from __future__ import annotations

from collections.abc import Callable
import math
from typing import TYPE_CHECKING, Any, Literal

from ..core import transaction as txn
from ..core.mailbox import BridgeError, MailboxSession
from ..core.music import ScoreGrid
from ..musical_notation import TempoMap

if TYPE_CHECKING:
    from ..core.host import Project

TempoAction = Literal["set_tempo", "set_fixed_tempo", "edit_node", "add_node", "delete_node"]
TempoCurveKind = Literal["jump", "ramp"]
TimeSigAction = Literal["add", "edit", "delete"]

_TEMPO_OPS = ("set_tempo", "set_fixed_tempo", "edit_tempo_node", "add_tempo_node", "delete_tempo_node", "retain_tempo_edit", "undo_tempo_edit")
_TIMESIG_OPS = ("add_time_signature_event", "edit_time_signature_event", "delete_time_signature_event", "retain_time_signature_edit", "undo_time_signature_edit")
_VALID_DENOMS = frozenset((1, 2, 4, 8, 16, 32, 64, 128))


def supports_tempo_edit(project: Project) -> bool:
    return all(project.supports(op) for op in _TEMPO_OPS)


def supports_time_signature_edit(project: Project) -> bool:
    return all(project.supports(op) for op in _TIMESIG_OPS)


def read_grid_and_tempo(
    session: MailboxSession,
    project: Project | None = None,
    *,
    time_grid_frame: dict | None = None, scoped: bool = False,
) -> tuple[ScoreGrid | None, TempoMap | None]:
    """Read grid/tempo. When scoped, bracket missing frames with fresh activation gates."""
    def read(command: str) -> dict:
        if not scoped:
            return session.call(command)
        from ..core import batch_scope
        from ..core.host import _GATE, _project_from_gate, _read_frames
        if project is None:
            raise BridgeError("A scoped grid needs an active project.")
        commands = [_GATE, command, _GATE]
        with batch_scope.fresh_reads():
            frames = _read_frames(session, commands)
            if frames is None:
                frames = [session.call(op, defer=False) for op in commands]
        for gate in (frames[0], frames[-1]):
            if (gate.get("ok") is not True or gate.get("build_id") not in (None, project.build_id)
                    or _project_from_gate(gate, project.build_id, project.capabilities).id != project.id):
                raise BridgeError("The project changed during transport annotation.")
        return frames[1]

    frame = time_grid_frame
    if frame is None:
        try:
            frame = read("inspect_time_grid")
        except BridgeError:
            if scoped:
                return None, None
            frame = {}
    grid: ScoreGrid | None = None
    if isinstance(frame, dict) and frame.get("ok") is True:
        try:
            grid = ScoreGrid.from_native(frame)
        except ValueError:
            grid = None

    ppq = grid.ppq if grid is not None else (frame.get("ppq") if isinstance(frame, dict) and type(frame.get("ppq")) is int else 480)
    tempo = TempoMap.from_native_nodes(frame, ppq=ppq) if isinstance(frame, dict) else None
    if tempo is None:
        try:
            tmap = read("inspect_tempo_map")
            if isinstance(tmap, dict) and tmap.get("ok") is True:
                tempo = TempoMap.from_native_nodes(tmap, ppq=ppq)
        except BridgeError:
            pass
    return grid, tempo


_TEMPO_REFUSAL_HINTS = {
    "fixed_tempo_mode_required": (
        "This project follows the tempo track (Cubase's default), so set_fixed_tempo does not apply. "
        "Use action='set_tempo' with the same bpm: it sets the tempo track's tempo when the track has one tempo "
        "node. Fixed-tempo mode can only be switched on in Cubase's transport bar."
    ),
    "multiple_tempo_nodes_use_edit_tempo_node_with_position": (
        "The tempo track has several tempo nodes, so one project-wide bpm is ambiguous. Read them with "
        "project_overview, then use action='edit_node' with the node's position and bpm."
    ),
}


def tempo_refusal_message(action: str, reply: dict[str, Any]) -> str | None:
    """Actionable text for a tempo edit the bridge refused before submitting anything to Cubase."""
    if reply.get("ok") is not False or reply.get("submitted") is not False or reply.get("submit_count") != 0:
        return None
    code = str(reply.get("error") or "refused")
    hint = _TEMPO_REFUSAL_HINTS.get(code, "Read the current tempo state with project_overview and adjust the request.")
    return f"tempo_edit(action={action!r}) was refused before any change ({code}); nothing was written. {hint}"


def edit_tempo(
    session: MailboxSession,
    project: Project,
    action: TempoAction,
    *,
    bpm: float | None = None,
    project_tick: float | None = None,
    seconds: float | None = None,
    curve_type: TempoCurveKind | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Edit fixed tempo or tempo-track nodes and settle the verified native receipt (f994+)."""
    op_map = {
        "set_tempo": "set_tempo",
        "set_fixed_tempo": "set_fixed_tempo",
        "edit_node": "edit_tempo_node",
        "add_node": "add_tempo_node",
        "delete_node": "delete_tempo_node",
    }
    native_op = op_map[action]
    if not (project.supports(native_op) and project.supports("retain_tempo_edit") and project.supports("undo_tempo_edit")):
        raise BridgeError(f"The loaded Cubase bridge does not advertise {native_op} (requires f994+).")

    if bpm is not None and (type(bpm) not in (int, float) or not math.isfinite(bpm) or not 6.0 <= float(bpm) <= 60000.0):
        raise ValueError("bpm must be a finite number in [6, 60000].")
    if curve_type is not None and curve_type not in ("jump", "ramp"):
        raise ValueError("curve_type must be 'jump' or 'ramp'.")

    parts = [f"{native_op}:{project.wire}"]
    if action in ("set_tempo", "set_fixed_tempo"):
        if bpm is None:
            raise ValueError(f"action={action!r} requires bpm (6..60000).")
        parts.append(f"bpm={float(bpm):.17g}")
    else:
        if (project_tick is None) == (seconds is None):
            raise ValueError(f"action={action!r} requires exactly one of project_tick or seconds.")
        if project_tick is not None:
            if not math.isfinite(project_tick) or project_tick < 0:
                raise ValueError("project_tick must be finite and >= 0.")
            parts.append(f"project_tick={float(project_tick):.17g}")
        else:
            assert seconds is not None
            if not math.isfinite(seconds) or seconds < 0:
                raise ValueError("seconds must be finite and >= 0.")
            parts.append(f"seconds={float(seconds):.17g}")

        if action == "add_node":
            if bpm is None:
                raise ValueError("action='add_node' requires bpm (6..60000).")
            parts.append(f"bpm={float(bpm):.17g}")
            parts.append(f"curve_type={curve_type or 'jump'}")
        elif action == "edit_node":
            if bpm is None and curve_type is None:
                raise ValueError("action='edit_node' requires bpm and/or curve_type ('jump' or 'ramp').")
            if bpm is not None:
                parts.append(f"bpm={float(bpm):.17g}")
            if curve_type is not None:
                parts.append(f"curve_type={curve_type}")
        elif action == "delete_node":
            if bpm is not None or curve_type is not None:
                raise ValueError("action='delete_node' does not accept bpm or curve_type.")

    wire = ":".join(parts)
    result: dict[str, Any] = {"project_id": project.id, "action": action, "status": "incomplete"}
    try:
        reply, pre = txn.write_with_retain(session, wire, lambda f: f"retain_tempo_edit:{project.wire}:mutation_request_id={f('mutation_request_id')}", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = str(reply["id"])
    result["request_id"] = req_id
    if reply.get("after") is not None:
        result["after"] = reply["after"]
    if reply.get("ok") is True and reply.get("no_op") is True and reply.get("submitted") is False:
        result["status"] = "no_change"
        return result

    refusal = tempo_refusal_message(action, reply)
    if refusal:
        raise ValueError(refusal)

    mut_id = str(reply.get("mutation_request_id") or "")
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or reply.get("history_ownership") is not True
        or reply.get("retain_available") is not True
        or mut_id != req_id
    ):
        if reply.get("submitted") is True and reply.get("undo_available") is True and mut_id:
            try:
                txn.undo_unless(session, reply, pre, f"undo_tempo_edit:{project.wire}:mutation_request_id={mut_id}")
            except BridgeError:
                pass
        err = reply.get("error")
        result["error"] = err if err else f"Cubase did not verify tempo action {action!r}."
        return result

    try:
        kept = txn.retain_now(session, pre, f"retain_tempo_edit:{project.wire}:mutation_request_id={mut_id}")
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Tempo updated (request {req_id}), but receipt finalization failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Tempo updated, but receipt was not released."
        return result
    result["status"] = "applied"
    if reply.get("resolved_project_tick") is not None:
        result["resolved_project_tick"] = reply["resolved_project_tick"]
    return result


def edit_time_signature(
    session: MailboxSession,
    project: Project,
    action: TimeSigAction,
    bar_index_zero_based: int,
    *,
    numerator: int | None = None,
    denominator: int | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Add, edit, or delete a time-signature event at a 0-based bar_index and retain the receipt (f994+)."""
    op_map = {
        "add": "add_time_signature_event",
        "edit": "edit_time_signature_event",
        "delete": "delete_time_signature_event",
    }
    native_op = op_map[action]
    if not (
        project.supports(native_op)
        and project.supports("retain_time_signature_edit")
        and project.supports("undo_time_signature_edit")
    ):
        raise BridgeError(f"The loaded Cubase bridge does not advertise {native_op} (requires f994+).")

    if type(bar_index_zero_based) is not int or bar_index_zero_based < 0:
        raise ValueError("bar_index_zero_based must be a non-negative integer.")
    if action in ("add", "delete") and bar_index_zero_based == 0:
        raise ValueError(f"Cannot {action} the initial bar 1 (bar_index=0) time signature; use action='edit' instead.")

    if action in ("add", "edit"):
        if type(numerator) is not int or not 1 <= numerator <= 64:
            raise ValueError("numerator must be an integer in 1..64.")
        if type(denominator) is not int or denominator not in _VALID_DENOMS:
            raise ValueError("denominator must be a power of two in {1, 2, 4, 8, 16, 32, 64, 128}.")
        wire = (
            f"{native_op}:{project.wire}:bar_index={bar_index_zero_based}"
            f":numerator={numerator}:denominator={denominator}"
        )
    else:
        wire = f"{native_op}:{project.wire}:bar_index={bar_index_zero_based}"

    result: dict[str, Any] = {
        "project_id": project.id,
        "action": action,
        "bar": bar_index_zero_based + 1,
        "bar_index_zero_based": bar_index_zero_based,
        "status": "incomplete",
    }
    try:
        reply, pre = txn.write_with_retain(session, wire, lambda f: f"retain_time_signature_edit:{project.wire}:mutation_request_id={f('mutation_request_id')}", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = str(reply["id"])
    result["request_id"] = req_id
    if reply.get("after") is not None:
        result["after"] = reply["after"]
    if reply.get("ok") is True and reply.get("no_op") is True and reply.get("submitted") is False:
        result["status"] = "no_change"
        return result

    mut_id = str(reply.get("mutation_request_id") or "")
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or reply.get("history_ownership") is not True
        or reply.get("retain_available") is not True
        or mut_id != req_id
    ):
        if reply.get("submitted") is True and reply.get("undo_available") is True and mut_id:
            try:
                txn.undo_unless(session, reply, pre, f"undo_time_signature_edit:{project.wire}:mutation_request_id={mut_id}")
            except BridgeError:
                pass
        err = reply.get("error")
        result["error"] = err if err else f"Cubase did not verify time signature {action!r}."
        return result

    try:
        kept = txn.retain_now(session, pre, f"retain_time_signature_edit:{project.wire}:mutation_request_id={mut_id}")
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Time signature updated (request {req_id}), but receipt finalization failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Time signature updated, but receipt was not released."
        return result
    result["status"] = "applied"
    return result
