"""Channel automation key enumeration, Volume lane creation, and batch point edits.

Supports:
- Baseline 57f1 operations: `inspect_channel_automation_keys`, `ensure_channel_volume_automation_lane`,
  and Volume point add/delete via `edit_existing_automation_points`.
- Capability-gated f9942696342500ec operations: `inspect_channel_automation_lane`,
  `preview_channel_automation_points`, `edit_channel_automation_points`, `retain_channel_automation_points`,
  and `undo_channel_automation_points` across 11 keys:
    - `volume`, `send0_level`..`send7_level` (value_unit=linear_gain; add/set_value/move/move_and_set/delete)
    - `pan`, `mute` (pan_normalized 0..1 or mute_binary 0/1; value writes require a qualified native preview)
"""

from __future__ import annotations

from collections import Counter
from collections.abc import Callable
from dataclasses import dataclass
from itertools import batched
import math
import re
import time
from typing import TYPE_CHECKING, Any, Literal, NotRequired, TypedDict

from ..core.automation import (
    AutomationCurveShape as ChannelAutoCurveShape,
    AutomationPoint,
    _EDIT,
    _RETAIN,
    _UNDO,
    _convert_gain,
    _float32,
    _f32,
    _adjacent_seconds,
    _gate,
    _map_positions,
    _position_times,
    _Lane,
    _read_lane,
    _receipt,
    _rows,
    validate_automation_curve as validate_channel_automation_curve,
    verified_automation_times,
    channel_shape_rows,
)
from ..core import transaction as txn
from ..core.mailbox import BridgeError, MailboxSession
from ..core.prewrite_refusals import PreWriteRefusal
from ..core.music import Position, ProjectPosition, ProjectSeconds, ScoreGrid
from ..core.plugins import _channel_address
from ..core.project_time import map_project_ticks

if TYPE_CHECKING:
    from ..core.host import Project

ChannelAutoKey = Literal[
    "volume",
    "pan",
    "mute",
    "send0_level",
    "send1_level",
    "send2_level",
    "send3_level",
    "send4_level",
    "send5_level",
    "send6_level",
    "send7_level",
]
_GAIN_KEYS = frozenset({"volume", *(f"send{i}_level" for i in range(8))})
_ALL_CHANNEL_AUTO_KEYS = frozenset({*_GAIN_KEYS, "pan", "mute"})

_P0_INSPECT = "inspect_channel_automation_lane"
_P0_PREVIEW = "preview_channel_automation_points"
_P0_EDIT = "edit_channel_automation_points"
_P0_RETAIN = "retain_channel_automation_points"
_P0_UNDO = "undo_channel_automation_points"
_P0_ENSURE_LANE = "ensure_channel_automation_lane"
_P0_RETAIN_LANE = "retain_channel_automation_lane"
_P0_UNDO_LANE = "undo_channel_automation_lane"
_P0_RECONCILE_LANE = "reconcile_channel_automation_lane"
_P0_LANE_RECEIPT_INSPECT = "inspect_channel_automation_lane_receipt"
_P0_CURVE_EDIT = "edit_channel_automation_curve"
_P0_CURVE_RETAIN = "retain_channel_automation_curve"
_P0_CURVE_UNDO = "undo_channel_automation_curve"

_LANE_RETAIN_ATTEMPTS = 4
_LANE_RETAIN_DELAY_S = 0.5

_TOKEN = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_BATCH_CAP = 32


@dataclass(frozen=True)
class VolumePointInsert:
    position: ProjectPosition
    linear_gain: float


@dataclass(frozen=True)
class ChannelAutoPointOp:
    """One atomic point edit on an f994+ channel automation lane."""

    action: Literal["add", "set_value", "move", "move_and_set", "delete"]
    point_id: str | None = None
    seconds: float | None = None
    tick: int | None = None
    linear_gain: float | None = None
    normalized: float | None = None


class ChannelAutomationKeysResult(TypedDict):
    channel_id: str
    keys: list[dict]


class EnsureVolumeLaneResult(TypedDict):
    channel_id: str
    status: Literal["created", "already_present"]
    formal_native_key: int | None
    request_id: str


class VolumeBatchMutationResult(TypedDict):
    channel_id: str
    lane_id: str
    status: Literal["applied", "incomplete"]
    revision: str | None
    points: list[AutomationPoint]
    operation_count: int
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


def supports_channel_automation_lane_read(project: Project) -> bool:
    return project.supports(_P0_INSPECT)


def supports_channel_automation_points(project: Project) -> bool:
    return all(project.supports(op) for op in (_P0_INSPECT, _P0_PREVIEW, _P0_EDIT, _P0_RETAIN, _P0_UNDO))


def supports_channel_automation_lane_create(project: Project) -> bool:
    return all(project.supports(op) for op in (_P0_ENSURE_LANE, _P0_RETAIN_LANE, _P0_UNDO_LANE))


def supports_channel_automation_curve_edit(project: Project) -> bool:
    return all(project.supports(op) for op in (_P0_PREVIEW, _P0_CURVE_EDIT, _P0_CURVE_RETAIN, _P0_CURVE_UNDO))


def validate_channel_automation_gain(parameter_key: ChannelAutoKey, gain: float, *, action: str = "add") -> None:
    if parameter_key not in _ALL_CHANNEL_AUTO_KEYS:
        raise ValueError(f"Unsupported channel automation parameter_key {parameter_key!r}.")
    if parameter_key not in _GAIN_KEYS:
        raise ValueError(f"Channel automation key {parameter_key!r} only supports move and delete (not {action!r}) on f994.")
    if type(gain) not in (int, float) or not math.isfinite(gain) or gain < 0.0:
        raise ValueError("linear_gain must be a finite nonnegative number.")


def channel_automation_value_unit(parameter_key: ChannelAutoKey) -> str:
    if parameter_key in _GAIN_KEYS:
        return "linear_gain"
    if parameter_key == "pan":
        return "pan_normalized"
    if parameter_key == "mute":
        return "mute_binary"
    raise ValueError(f"Unsupported channel automation parameter_key {parameter_key!r}.")


def validate_channel_automation_normalized(parameter_key: ChannelAutoKey, value: float) -> None:
    unit = channel_automation_value_unit(parameter_key)
    if unit == "linear_gain":
        raise ValueError("Volume and send levels use db or linear_gain, not normalized.")
    if type(value) not in (int, float) or not math.isfinite(value) or not 0.0 <= value <= 1.0:
        raise ValueError("Pan normalized must be in [0, 1]; Mute normalized must be 0 or 1.")
    if unit == "mute_binary" and value not in (0.0, 1.0):
        raise ValueError("Mute normalized must be 0 (off) or 1 (on).")


def _convert_channel_automation_gains(
    session: MailboxSession, direction: Literal["linear_to_native", "native_to_linear"], values: tuple[float, ...],
) -> tuple[float, ...]:
    from ..core.host import checked

    wire = f"convert_automation_volume_values:direction={direction}:values=" + ",".join(f"{value:.17g}" for value in values)
    reply = checked(session, wire)
    rows = reply.get("rows")
    if (reply.get("read_only") is not True or reply.get("write_invoked") is not False
            or reply.get("direction") != direction or not isinstance(rows, list) or len(rows) != len(values)):
        raise BridgeError("Cubase could not verify the channel automation gain conversion.", request_id=reply.get("id"))
    converted = []
    for index, (source, row) in enumerate(zip(values, rows, strict=True)):
        target = row.get("converted") if isinstance(row, dict) else None
        if (type(target) not in (int, float) or not math.isfinite(target)
                or row.get("conversion_succeeded") is not True or row.get("index") != index or row.get("input") != source):
            raise BridgeError("Cubase did not verify a converted channel automation gain.", request_id=reply.get("id"))
        converted.append(float(target))
    return tuple(converted)


def verify_channel_automation_add_gains(session: MailboxSession, project: Project, gains: list[float]) -> None:
    """Check the native fader representation before creating an otherwise unnecessary lane."""
    if not project.supports("convert_automation_volume_values"):
        return
    for batch in batched(dict.fromkeys(gains), 16):
        storage = _convert_channel_automation_gains(session, "linear_to_native", batch)
        if any(not 0.0 <= value <= 32767.0 for value in storage):
            raise ValueError("The requested automation gain is outside Cubase's representable fader range.")
        restored = _convert_channel_automation_gains(session, "native_to_linear", storage)
        if any(abs(actual - requested) > 8e-7 * requested for requested, actual in zip(batch, restored, strict=True)):
            raise ValueError("The requested automation gain is outside Cubase's representable fader range.")


def edit_channel_automation_curve(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    parameter_key: ChannelAutoKey,
    point_id: str,
    shape_kind: ChannelAutoCurveShape,
    *,
    bezier_xyw: tuple[float, float, float] | None = None,
    expected_frame: str | None = None,
    observed_frame: dict | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Set Step/Hold, Linear/Ramp, or Rational Bezier (x,y,w) curve shape on a channel automation point (10c8+ Ticket 1)."""
    if not isinstance(point_id, str) or not _TOKEN.fullmatch(point_id):
        raise ValueError(f"Invalid automation point_id: {point_id!r}.")
    validate_channel_automation_curve(shape_kind, bezier_xyw)


    native, _ = _channel_address(project, channel_id)
    scope = _scope_wire(project, native, parameter_key)
    prev = session.call(f"{_P0_PREVIEW}:{scope}")
    snap = prev.get("snapshot") if isinstance(prev.get("snapshot"), dict) else None
    if prev.get("ok") is not True or snap is None:
        raise BridgeError(
            prev.get("error") or f"Could not preview channel automation lane {parameter_key!r}.",
            request_id=prev.get("id"),
        )
    owner, lane, frame = snap.get("owner"), snap.get("lane"), snap.get("frame")
    if not all(isinstance(v, str) and _TOKEN.fullmatch(v) for v in (owner, lane, frame)):
        raise BridgeError("Cubase returned incomplete owner/lane/frame tokens for curve edit.")
    if expected_frame is not None and frame != expected_frame:
        return {"status": "incomplete", "error": "The automation lane changed before the new point could be shaped.",
                "point_id": point_id}

    wire = (
        f"{_P0_CURVE_EDIT}:{scope}:expected_owner={owner}:expected_lane={lane}:expected_frame={frame}"
        f":point_id={point_id}:shape_kind={shape_kind}"
    )
    if shape_kind == "bezier":
        assert bezier_xyw is not None
        x, y, w = (float(v) for v in bezier_xyw)
        wire += f":shape_xyw={x:.9g},{y:.9g},{w:.9g}"

    result: dict[str, Any] = {
        "channel_id": channel_id,
        "parameter_key": parameter_key,
        "point_id": point_id,
        "requested_shape": shape_kind,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"])
    result["shape_kind"] = reply.get("shape_kind")
    result["shape_xyw"] = reply.get("shape_xyw")
    if reply.get("ok") is True and reply.get("shape_kind") in ("linear", "step", "bezier"):
        # The curve command's own reply already uses observedKind, even for a no-op.
        result["curve_shape"] = reply["shape_kind"]
    if expected_frame is not None:
        after = reply.get("after")
        if isinstance(after, dict) and after.get("owner") == owner and after.get("lane") == lane:
            after_frame = after.get("frame")
            if isinstance(after_frame, str) and _TOKEN.fullmatch(after_frame):
                result["frame"] = after_frame
                if observed_frame is not None and reply.get("ok") is True and isinstance(after.get("points"), list):
                    observed_frame.clear()
                    observed_frame.update(after)
    if reply.get("ok") is True and reply.get("no_op") is True and reply.get("mutation_submitted") is False:
        result["status"] = "no_change"
        return result

    receipt = reply.get("receipt")
    if (
        reply.get("ok") is not True
        or reply.get("mutation_submitted") is not True
        or reply.get("effect_verified") is not True
        or reply.get("native_history_owned") is not True
        or type(receipt) is not int
        or receipt <= 0
    ):
        if reply.get("mutation_submitted") is True and type(receipt) is int and receipt > 0:
            try:
                session.call(f"{_P0_CURVE_UNDO}:{scope}:receipt={receipt}", writes=True)
                session.call(f"{_P0_CURVE_RETAIN}:{scope}:receipt={receipt}", writes=True)
            except BridgeError:
                pass
        err = reply.get("error")
        result["error"] = err if err else f"Cubase did not verify curve shape edit on {parameter_key!r}."
        return result

    try:
        kept = session.call(f"{_P0_CURVE_RETAIN}:{scope}:receipt={receipt}", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Automation curve updated (request {result['request_id']}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Automation curve updated, but receipt was not released."
        return result
    result["status"] = "applied"
    return result


def ensure_channel_automation_lane(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    parameter_key: ChannelAutoKey,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Create a missing hidden empty channel automation lane (1c8a+ bridge) across all 11 keys and retain it."""
    native, _ = _channel_address(project, channel_id)
    scope = _scope_wire(project, native, parameter_key)
    result: dict[str, Any] = {
        "channel_id": channel_id,
        "parameter_key": parameter_key,
        "status": "incomplete",
    }
    pre = None
    retain_ref = lambda f: f"{_P0_RETAIN_LANE}:{scope}:receipt={f('receipt')}"  # noqa: E731
    try:
        reply, pre = txn.write_with_retain(session, f"{_P0_ENSURE_LANE}:{scope}", retain_ref, checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"])
    result["after"] = reply.get("after")
    result["recovery_kind"] = reply.get("recovery_kind")
    if reply.get("ok") is True and reply.get("mutation_submitted") is False:
        if isinstance(pre, txn.LazyReply) and pre.pending:
            session.discard("not_sent_channel_lane_already_present")
        result["status"] = "already_present"
        return result

    receipt = reply.get("receipt")
    if isinstance(reply.get("verification"), dict):
        result["verification"] = reply["verification"]
    if (
        reply.get("ok") is not True
        or reply.get("mutation_submitted") is not True
        or reply.get("effect_verified") is not True
        or type(receipt) is not int
        or receipt <= 0
    ):
        if isinstance(pre, txn.LazyReply) and pre.pending:
            session.discard("not_sent_channel_lane_create_unverified")
        if reply.get("mutation_submitted") is True and type(receipt) is int and receipt > 0:
            return _settle_unverified_lane(session, scope, receipt, reply, result, parameter_key)
        err = reply.get("error")
        result["error"] = err if err else f"Cubase did not verify creating channel automation lane {parameter_key!r}."
        return result

    retain_ids: list[str] = []
    for attempt in range(_LANE_RETAIN_ATTEMPTS):
        try:
            kept = txn.retain_now(session, pre if attempt == 0 else None, f"{_P0_RETAIN_LANE}:{scope}:receipt={receipt}")
        except BridgeError as exc:
            result.update(
                retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=f"Channel automation lane created (request {result['request_id']}), but retain failed: {exc}",
            )
            return result
        retain_ids.append(str(kept["id"]))
        # Live 5b8b8a3b: the first retain right after creating send3_level returned
        # channel_lane_receipt_readback_incomplete (mutation_submitted=false) and a retain one
        # second later released the same receipt. Retain never mutates, so retry it briefly
        # instead of leaving the receipt pending (which blocks every later write).
        if (kept.get("ok") is True and kept.get("receipt_released") is True) or kept.get("mutation_submitted") is not False \
                or kept.get("error") != "channel_lane_receipt_readback_incomplete" or attempt + 1 == _LANE_RETAIN_ATTEMPTS:
            break
        time.sleep(_LANE_RETAIN_DELAY_S)
    if len(retain_ids) > 1:
        result["retain_attempt_request_ids"] = retain_ids
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Channel automation lane created, but receipt was not released."
        return result
    result["status"] = "created"
    return result


def _settle_unverified_lane(session: MailboxSession, scope: str, receipt: int, reply: dict, result: dict,
                            parameter_key: str) -> dict[str, Any]:
    """The lane was submitted but not proven created exactly. Never leave the receipt pending.

    Bridges with the v20 settle contract (reply carries `settle_contract`): retain settles exactly our own empty lane
    (identity, empty, exact child delta, history boundary) and reports display / value / Read differences; if retain
    cannot, undo removes our empty lane, and reconcile settles a restored baseline. Older bridges: undo, then
    reconcile, as before; whatever stays pending is reported with its receipt."""
    steps: list[dict] = []
    v20 = reply.get("settle_contract") == "v20_structural"
    order = (_P0_RETAIN_LANE, _P0_UNDO_LANE, _P0_RECONCILE_LANE) if v20 else (_P0_UNDO_LANE, _P0_RECONCILE_LANE)
    for op in order:
        try:
            r = session.call(f"{op}:{scope}:receipt={receipt}", writes=True)
        except BridgeError as exc:
            steps.append({"op": op, "error": str(exc), "request_id": str(exc.request_id) if exc.request_id else None})
            continue
        steps.append({"op": op, "request_id": str(r.get("id")), "ok": r.get("ok"), "released": r.get("receipt_released"),
                      "mode": (r.get("verification") or {}).get("mode"), "error": r.get("error")})
        if r.get("receipt_released") is True and r.get("ok") is True:
            result["settle_steps"] = steps
            result["verification"] = r.get("verification") or result.get("verification")
            if op == _P0_RETAIN_LANE:
                diffs = [k for k in ("value_same", "read_flag_same", "displayed_lane_same", "parent_flags_same")
                         if (r.get("verification") or {}).get(k) is False]
                result.update(status="created", settled_with_differences=diffs,
                              note=("Lane created and settled; Cubase also changed: " + ", ".join(diffs)) if diffs else
                              "Lane created and settled.")
            else:
                result.update(status="not_created",
                              error=f"Cubase did not verify creating lane {parameter_key!r}; the empty lane was removed "
                                    f"and the receipt settled ({op}). Nothing else changed.")
            return result
    result["settle_steps"] = steps
    result["error"] = (reply.get("error") or "unverified lane creation") + \
        f"; receipt {receipt} is still pending after {', '.join(s['op'] for s in steps)}."
    return result


def _scope_wire(project: Project, native_channel: str, parameter_key: str) -> str:
    if parameter_key not in _ALL_CHANNEL_AUTO_KEYS:
        raise ValueError(
            f"Unsupported channel automation parameter_key {parameter_key!r}. "
            f"Supported: {', '.join(sorted(_ALL_CHANNEL_AUTO_KEYS))}."
        )
    return f"{project.wire}:track_id={native_channel}:parameter_key={parameter_key}"


_FRAME_CHANGED = "channel_automation_target_or_point_frame_changed"


def preview_channel_lane(session: MailboxSession, project: Project, channel_id: str,
                         parameter_key: ChannelAutoKey) -> dict | None:
    """One native preview of an EXISTING lane (two identical complete point frames, owner/lane/frame tokens).

    Returns the raw preview reply when it proves the lane exists, else None (lane missing or no stable frame: the
    caller falls back to inspect_channel_automation_lane). Performance: the preview alone answers 'is there a lane,
    which points does it hold' and its tokens serve the following edit, so add_points/offset_points no longer pay
    for a separate inspect (~0.55 s) and a second preview (~1 s) of Cubase's UI thread."""
    try:
        if not project.supports(_P0_PREVIEW):
            return None
        native, _ = _channel_address(project, channel_id)
        from ..core.batch_scope import prefetch
        # build 52: the lane inspect the caller needs when there is no lane rides with the preview
        prefetch(session, f"{_P0_PREVIEW}:{_scope_wire(project, native, parameter_key)}",
                 f"{_P0_INSPECT}:{_scope_wire(project, native, parameter_key)}")
        prev = session.call(f"{_P0_PREVIEW}:{_scope_wire(project, native, parameter_key)}")
    except (BridgeError, ValueError):
        return None  # the inspect path that follows reports the real problem
    snap = prev.get("snapshot") if isinstance(prev.get("snapshot"), dict) else None
    if (prev.get("ok") is not True or snap is None or not isinstance(snap.get("points"), list)
            or not all(isinstance(snap.get(k), str) and _TOKEN.fullmatch(snap[k]) for k in ("owner", "lane", "frame"))):
        return None
    return prev


def lane_from_preview(channel_id: str, parameter_key: ChannelAutoKey, prev: dict) -> dict[str, Any]:
    """The read_channel_automation_lane(include_preview=True) shape built from one qualifying preview reply."""
    snap = prev["snapshot"]
    return {"channel_id": channel_id, "parameter_key": parameter_key, "lane_present": True, "lane_id": None,
            "points_complete": True, "frame": snap.get("frame"), "add_and_set_value": bool(prev.get("add_and_set_value")),
            "move_and_delete": bool(prev.get("move_and_delete")), "value_unit": prev.get("value_unit"),
            "points": channel_shape_rows(snap["points"])}


def read_channel_automation_lane(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    parameter_key: ChannelAutoKey,
    *,
    include_preview: bool = True,
) -> dict[str, Any]:
    """Read any supported channel automation lane (`volume`, `pan`, `mute`, `send0_level`..`send7_level`) on f994+."""
    native, _ = _channel_address(project, channel_id)
    scope = _scope_wire(project, native, parameter_key)
    reply = session.call(f"{_P0_INSPECT}:{scope}")
    if reply.get("ok") is not True:
        raise BridgeError(
            reply.get("error") or f"Cubase could not inspect channel automation lane {parameter_key!r}.",
            request_id=reply.get("id"),
        )
    if type(reply.get("lane_present")) is not bool:
        raise BridgeError("Cubase could not verify whether the channel automation lane exists.", request_id=reply.get("id"))
    out: dict[str, Any] = {
        "channel_id": channel_id,
        "parameter_key": reply.get("parameter_key", parameter_key),
        "formal_symbol": reply.get("formal_symbol"),
        "formal_native_key": reply.get("formal_native_key"),
        "send_slot": reply.get("send_slot"),
        "owner": reply.get("owner"),
        "lane_present": reply["lane_present"],
        "lane_id": reply.get("lane"),
        "points_complete": bool(reply.get("points_complete")),
        "time_unit": reply.get("time_unit"),
        "value_unit": reply.get("value_unit"),
        "points": reply.get("points") if isinstance(reply.get("points"), list) else [],
        "points_error": reply.get("points_error"),
    }
    if include_preview and out["lane_present"] and project.supports(_P0_PREVIEW):
        try:
            prev = session.call(f"{_P0_PREVIEW}:{scope}")
            if prev.get("ok") is True and isinstance(prev.get("snapshot"), dict):
                snap = prev["snapshot"]
                out["frame"] = snap.get("frame")
                out["add_and_set_value"] = bool(prev.get("add_and_set_value"))
                out["move_and_delete"] = bool(prev.get("move_and_delete"))
                out["value_unit"] = prev.get("value_unit")
                if isinstance(snap.get("points"), list):
                    out["points"] = snap["points"]
        except BridgeError:
            pass
    out["points"] = channel_shape_rows(out["points"])
    return out


def _channel_point_rows_by_id(points: Any) -> dict[str, dict] | None:
    if not isinstance(points, list):
        return None
    rows: dict[str, dict] = {}
    for row in points:
        if not isinstance(row, dict):
            return None
        point_id = row.get("point_id", row.get("id"))
        if not isinstance(point_id, str) or not _TOKEN.fullmatch(point_id) or point_id in rows:
            return None
        rows[point_id] = row
    return rows


def final_channel_curve_rows(original: list[dict], current: list[dict]) -> list[dict] | None:
    """Use the final APX frame. Its curve writer omits the gain converter by design."""
    old, new = _channel_point_rows_by_id(original), _channel_point_rows_by_id(current)
    if old is None or new is None or old.keys() != new.keys():
        return None
    refreshed = []
    for uid, row in new.items():
        prior = old[uid]
        if any(row.get(k) != prior.get(k) for k in ("native_float_value", "context_scalar_time")):
            return None
        if "linear_gain" in prior and "linear_gain" not in row:
            row = {**row, "linear_gain": prior["linear_gain"]}
        refreshed.append(row)
    return channel_shape_rows(refreshed)


def _unchanged_points(before, after):
    """Compare stored payloads by identity. Index and projected display fields may change."""
    keys = ("context_scalar_time", "native_float_value", "native_flags_field30", "generic_property_store_token",
            "shape_kind", "shape_vtable", "interpolator_vtable", "shape_xyw")
    return (before.keys() <= after.keys()
            and all(all(r.get(k) == after[p].get(k) for k in keys) for p, r in before.items()))


def _channel_value_matches(op, row):
    if op.linear_gain is not None:
        actual = row.get("linear_gain")
        # Same linear-gain codec bound as Cubase's verified channel writer.
        return type(actual) in (int, float) and abs(actual-op.linear_gain) <= 8e-7 * op.linear_gain
    actual = _float32(row.get("native_float_value"))
    return op.normalized is not None and actual is not None and _f32(actual) == _f32(op.normalized)


def bind_added_curves(session, project, ops, result, added, proven):
    """Match all additions before shaping any. No old or nearest point can become a target."""
    requests = [op.seconds for op in ops]
    if len(added) != len(ops) or any(t is None for t in requests):
        return None
    observed = [(row.get("context_scalar_time"), pid) for pid, row in added.items()]
    if any(type(t) not in (float, int) or not math.isfinite(t) or t < 0 for t, _ in observed):
        return None
    # The native writer builds the expected frame with a stable time sort.
    # Only strict singletons can be shaped. Duplicate unshaped points are irrelevant.
    pairs = sorted(observed, key=lambda pair: pair[0])
    ordered = sorted(range(len(ops)), key=requests.__getitem__)
    all_times = Counter(p.get("context_scalar_time") for p in result.get("points") or added.values())
    fresh_times = Counter(t for t, _ in observed)
    counts = Counter(requests)
    bindings, proofs = {}, []
    for index, (actual, pid) in zip(ordered, pairs, strict=True):
        req = requests[index]
        if counts[req] != 1:
            continue
        tick = added[pid].get("project_tick")
        if fresh_times[actual] != 1 or (req != actual and all_times[actual] != 1):
            continue
        if actual != req:
            if _adjacent_seconds(req, actual):
                if sum(counts[s] for s in (math.nextafter(actual, -math.inf), actual,
                                            math.nextafter(actual, math.inf))) != 1:
                    continue
            elif not proven:
                continue
            proofs.append((req, actual, tick))
        if proven and not _channel_value_matches(ops[index], added[pid]):
            return None
        bindings[req] = pid
    if not verified_automation_times(session, project, proofs):
        return None
    return bindings


def _write_channel_points(session, scope, owner, lane, frame, value_unit, rows, checkpoint):
    """Submit one existing-lane edit with its exact preview token and normal receipt handling."""
    wire = (f"{_P0_EDIT}:{scope}:expected_owner={owner}:expected_lane={lane}:expected_frame={frame}"
            f":time_unit=project_canonical_seconds:value_unit={value_unit}:edits={'|'.join(rows)}")
    return txn.write_with_retain(
        session, wire, lambda field: f"{_P0_RETAIN}:{scope}:receipt={field('receipt')}", checkpoint)


def _channel_set_row(point_id: str | None, value: float) -> str:
    if not isinstance(point_id, str) or not _TOKEN.fullmatch(point_id):
        raise ValueError("action='set_value' requires valid point_id.")
    return f"2,{point_id},0,{float(value):.17g}"


def _channel_value_snapshot(snapshot: object) -> dict[str, dict] | None:
    if (not isinstance(snapshot, dict) or
            not all(isinstance(snapshot.get(k), str) and _TOKEN.fullmatch(snapshot[k])
                    for k in ("owner", "lane", "frame"))):
        return None
    return _channel_point_rows_by_id(snapshot.get("points"))


def _channel_values_readback(reply, snapshot, previous, group, edits):
    """Confirm the identity of the batch and use its independent APX after frame, never a later preview."""
    before, after = reply.get("before"), reply.get("after")
    original, current = _channel_value_snapshot(before), _channel_value_snapshot(after)
    if (original is None or current is None or list(original) != list(previous) or list(current) != list(previous)
            or any(snapshot[k] != before[k] for k in ("owner", "lane", "frame"))
            or any(snapshot[k] != after[k] for k in ("owner", "lane"))
            or not _unchanged_points(previous, original)):
        return None
    # Keep the native proof and check that the reply belongs to exactly this selection.
    # Display fields such as project_tick may vary independently of the stored point.
    targets = set(group)
    fixed = ("context_scalar_time", "native_flags_field30", "generic_property_store_token",
             "shape_kind", "shape_vtable", "interpolator_vtable", "shape_xyw", "shape_parameters", "curve_shape")
    changed = []
    for pid, old in original.items():
        row = current[pid]
        if any(row.get(k) != old.get(k) for k in fixed):
            return None
        if pid not in targets:
            if any(row.get(k) != old.get(k) for k in ("native_float_value", "linear_gain")):
                return None
            continue
        if not _channel_value_matches(edits[pid], row):
            return None
        if any(row.get(k) != old.get(k) for k in ("native_float_value", "linear_gain")):
            changed.append(pid)
    return current, changed


def set_channel_automation_values(
    session: MailboxSession, project: Project, channel_id: str, parameter_key: ChannelAutoKey,
    values: dict[str, float], *, expected_frame: str | None = None, expected_revision: str | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Assign distinct values on an existing lane. One native aggregate per actual wire group.

    Each submission is conditional on the previous observed frame. Never rebase the edit onto
    user changes, including between wire groups. A supplied legacy Volume revision is checked
    after taking the first P0 frame, which the native writer guards again at submission.
    """
    from ..core.automation import point_wire_bytes, points_cap, wire_groups

    if not values:
        raise ValueError("Provide at least one automation point value.")
    if expected_revision is not None and parameter_key != "volume":
        raise ValueError("Use the channel automation frame for this lane. Legacy revisions apply only to Volume.")
    native, _ = _channel_address(project, channel_id)
    scope = _scope_wire(project, native, parameter_key)
    unit = channel_automation_value_unit(parameter_key)
    gain = unit == "linear_gain"
    edits, rows = {}, {}
    for pid, value in values.items():
        if gain:
            validate_channel_automation_gain(parameter_key, value, action="set_value")
        else:
            validate_channel_automation_normalized(parameter_key, value)
        rows[pid] = _channel_set_row(pid, value)
        edits[pid] = ChannelAutoPointOp("set_value", pid, linear_gain=value if gain else None,
                                        normalized=None if gain else value)

    result: dict[str, Any] = {
        "channel_id": channel_id, "parameter_key": parameter_key, "value_unit": unit,
        "status": "incomplete", "changed_point_ids": [], "unchanged_point_ids": [],
        "unconfirmed_point_ids": [], "not_attempted_point_ids": [], "operation_count": 0,
        "undo_steps": 0, "batches": [], "points": [], "frame": None,
    }
    pending = dict.fromkeys(values)
    state = {}

    def fail(error, outcome="not_submitted", *, unknown=()):
        # Earlier packets may have succeeded. Their IDs remain useful, their old
        # frame is not a read of the lane after this failure or manual edit.
        if outcome == "applied_pending":
            observe(snap, current)
            result["independent_readback"] = True
        if unknown:
            result["unconfirmed_point_ids"].extend(unknown)
            result["result_unknown"] = True
            for pid in unknown:
                pending.pop(pid, None)
        result.update(error=error, outcome=outcome, not_attempted_point_ids=list(pending))
        state.update(status="incomplete", error=error, outcome=outcome)
        return result

    def observe(snap, by_id):
        result.update(frame=snap["frame"], points=channel_shape_rows(
            [r if "point_id" in r else {**r, "point_id": pid} for pid, r in by_id.items()]))

    try:
        preview = session.call(f"{_P0_PREVIEW}:{scope}")
        snap = preview.get("snapshot")
        current = _channel_value_snapshot(snap)
        if preview.get("ok") is not True or current is None:
            result["request_id"] = str(preview.get("id"))
            return fail(preview.get("error") or "Could not read the existing channel automation lane.")
        if expected_frame is not None and snap["frame"] != expected_frame:
            return fail(_FRAME_CHANGED)
        if expected_revision is not None:
            lane = _read_lane(session, project, channel_id, native)
            if (lane.revision != expected_revision or lane.lane != snap["lane"] or lane.owner != snap["owner"]
                    or lane.points != _rows(snap["points"])):
                return fail(_FRAME_CHANGED)
    except (BridgeError, OSError) as exc:
        return fail(str(exc))

    if not values.keys() <= current.keys():
        raise ValueError("Use point IDs from the current channel automation lane.")
    for pid, op in edits.items():
        # Let the native converter decide near-equal gains. Do not suppress changes within a tolerance.
        if (current[pid].get("linear_gain") == op.linear_gain if gain else _channel_value_matches(op, current[pid])):
            result["unchanged_point_ids"].append(pid)
            del pending[pid]
    if not pending:
        observe(snap, current)
        result["status"] = "no_change"
        return result
    if not gain and (preview.get("add_and_set_value") is not True or preview.get("value_unit") != unit):
        return fail(f"The loaded bridge has no qualified {unit} write codec for this lane.")

    groups = wire_groups(tuple(pending), rows.__getitem__, 0, points_cap(project, slow_writer=True),
                         point_wire_bytes(project))
    for group in groups:
        state = {"point_ids": list(group), "status": "incomplete"}
        result["batches"].append(state)
        try:
            if checkpoint is not None:
                checkpoint()
            reply, pre = _write_channel_points(session, scope, snap["owner"], snap["lane"], snap["frame"],
                                               unit, [rows[k] for k in group], checkpoint)
        except PreWriteRefusal as exc:
            state["request_id"] = result["request_id"] = str(exc.request_id)
            return fail(exc.code)
        except (BridgeError, OSError) as exc:
            state["request_id"] = result["request_id"] = str(getattr(exc, "request_id", None))
            if getattr(exc, "outcome", None) == "not_submitted":
                return fail(str(exc))
            return fail(str(exc), "unknown", unknown=group)

        state["request_id"] = result["request_id"] = str(reply.get("id"))
        state.update({k: reply[k] for k in ("queued_edits", "mutation_submitted", "effect_verified",
                                            "independent_readback", "native_history_owned", "transaction_request_id")
                      if k in reply})
        if settled := txn.settled_text(reply):
            if txn.rolled_back(reply) and not txn.outcome_unknown(reply):
                return fail(settled, "rolled_back")
            return fail(settled, "unknown", unknown=group)
        submitted = reply.get("mutation_submitted") is True
        noop = reply.get("no_op") is True and reply.get("mutation_submitted") is False
        error = reply.get("error") or "Cubase did not confirm the requested channel automation values."
        if not submitted and not noop:
            if reply.get("mutation_submitted") is False or reply.get("error") == _FRAME_CHANGED:
                return fail(error)
            return fail(error, "unknown", unknown=group)
        if reply.get("error") == "automation_failed_effect_owned_undo_restored":
            return fail(error, "restored")
        take = txn.take_applied(reply)
        owned = reply.get("native_history_owned") is True
        receipt = reply.get("receipt")
        receipt_present = type(receipt) is int and receipt > 0
        if submitted and receipt_present and pre is None:
            state["pending_receipt"] = receipt
        proof = (reply.get("ok") is True and reply.get("effect_verified") is True
                 and reply.get("independent_readback") is True and reply.get("parameter_key") == parameter_key
                 and type(reply.get("queued_edits")) is int and reply.get("queued_edits") == len(group))
        checked = _channel_values_readback(reply, snap, current, group, edits) if proof else None
        if checked is None or (noop and checked[1]):
            if noop:
                return fail(error)
            return fail(error, "unknown", unknown=group)

        current, changed = checked
        snap = reply["after"]
        changed_set = set(changed)
        for pid in group:
            key = "changed_point_ids" if pid in changed_set else "unchanged_point_ids"
            result[key].append(pid)
            del pending[pid]
        state.update(frame=snap["frame"], changed_point_ids=changed)
        if noop:
            state.update(status="no_change", outcome="no_change")
            continue

        result["operation_count"] += 1
        if take:
            result["recording_note"] = txn.TAKE_NOTE
        elif not owned:
            return fail("Values were read back, but the native history receipt was not confirmed.", "applied_pending")
        else:
            result["undo_steps"] += 1
            try:
                if not txn.retained(pre):
                    if not receipt_present:
                        return fail("Values applied, but the history receipt is missing.", "applied_pending")
                    state["pending_receipt"] = receipt
                kept = txn.retain_now(session, pre, f"{_P0_RETAIN}:{scope}:receipt={receipt}")
                retained = txn.retained(kept)
            except (BridgeError, OSError, PreWriteRefusal) as exc:
                return fail(f"Values were applied, but the history receipt could not be finalized: {exc}",
                            "applied_pending")
            if not retained:
                detail = kept.get("error") if isinstance(kept, dict) else None
                return fail(detail or "Values applied, but receipt release was not confirmed.", "applied_pending")
            state.pop("pending_receipt", None)
            state["retain_request_id"] = str(kept.get("id") or state["request_id"])
        state.update(status="applied", outcome="applied")
    observe(snap, current)
    result["status"] = "applied" if result["changed_point_ids"] else "no_change"
    return result


def mutate_channel_automation_points(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    parameter_key: ChannelAutoKey,
    ops: list[ChannelAutoPointOp],
    *,
    capture_additions: bool = False,
    checkpoint: Callable[[], None] | None = None,
    first_preview: dict | None = None,
) -> dict[str, Any]:
    """Batch-apply add/set_value/move/move_and_set/delete edits on an existing f994+ channel automation lane.

    `first_preview`: a preview reply of this lane the caller just read (preview_channel_lane); the first batch uses
    its owner/lane/frame tokens instead of previewing again. The native edit still compares those tokens with two
    fresh captures before it writes; if the lane moved in between (refused before any write), the batch previews
    afresh and is sent once more, exactly as without the reuse."""
    if not ops:
        raise ValueError("Provide at least one channel automation point edit.")
    native, _ = _channel_address(project, channel_id)
    scope = _scope_wire(project, native, parameter_key)
    typed_unit = channel_automation_value_unit(parameter_key)
    is_gain = typed_unit == "linear_gain"

    action_code_map = {"add": 1, "set_value": 2, "move": 3, "move_and_set": 4, "delete": 5}
    rows_wire: list[str] = []
    for op in ops:
        code = action_code_map[op.action]
        value = op.linear_gain if is_gain else op.normalized
        other_value = op.normalized if is_gain else op.linear_gain
        if other_value is not None or (code not in (1, 2, 4) and value is not None):
            raise ValueError(f"Unexpected automation value for {parameter_key} {op.action}.")
        if code in (1, 2, 4):
            if value is None:
                raise ValueError(f"action={op.action!r} requires a {typed_unit} value.")
            if is_gain:
                validate_channel_automation_gain(parameter_key, value, action=op.action)
            else:
                validate_channel_automation_normalized(parameter_key, value)
        def _time_tok(o: ChannelAutoPointOp) -> str | None:
            if o.tick is not None:
                return f"{int(o.tick)}t"
            if o.seconds is not None:
                return f"{float(o.seconds):.17g}"
            return None

        if code == 1:
            t_tok = _time_tok(op)
            if t_tok is None:
                raise ValueError("action='add' requires seconds or tick.")
            rows_wire.append(f"1,0,{t_tok},{float(value):.17g}")
        elif code == 2:
            rows_wire.append(_channel_set_row(op.point_id, value))
        elif code == 3:
            t_tok = _time_tok(op)
            if not op.point_id or not _TOKEN.fullmatch(op.point_id) or t_tok is None:
                raise ValueError("action='move' requires valid point_id and seconds or tick.")
            rows_wire.append(f"3,{op.point_id},{t_tok},0")
        elif code == 4:
            t_tok = _time_tok(op)
            if not op.point_id or not _TOKEN.fullmatch(op.point_id) or t_tok is None:
                raise ValueError("action='move_and_set' requires valid point_id and seconds or tick.")
            rows_wire.append(f"4,{op.point_id},{t_tok},{float(value):.17g}")
        else:
            if not op.point_id or not _TOKEN.fullmatch(op.point_id):
                raise ValueError("action='delete' requires valid point_id.")
            rows_wire.append(f"5,{op.point_id},0,0")

    result: dict[str, Any] = {
        "channel_id": channel_id,
        "parameter_key": parameter_key,
        "status": "applied",
        "operation_count": 0,
        "points": [],
    }
    additions: dict[str, dict] = {}
    if capture_additions:
        result["added_points"] = additions
        result["addition_provenance"] = True
    previous_scope = None
    reuse = first_preview
    from ..core.automation import point_wire_bytes, points_cap, wire_groups
    # build 52.1: one call per 8 KiB of edits (the edits= field), not per 32 points
    for group in wire_groups(rows_wire, str, 0, points_cap(project, slow_writer=True), point_wire_bytes(project)):
        if checkpoint is not None:
            checkpoint()
        prev, reused = (reuse, True) if reuse is not None else (session.call(f"{_P0_PREVIEW}:{scope}"), False)
        reuse = None
        snap = prev.get("snapshot") if isinstance(prev.get("snapshot"), dict) else None
        if prev.get("ok") is not True or snap is None:
            result.update(
                status="incomplete",
                request_id=str(prev.get("id")),
                error=prev.get("error") or f"Could not preview channel automation lane {parameter_key!r}.",
            )
            return result
        owner = snap.get("owner")
        lane = snap.get("lane")
        frame = snap.get("frame")
        if not all(isinstance(x, str) and _TOKEN.fullmatch(x) for x in (owner, lane, frame)):
            result.update(status="incomplete", error="Cubase returned incomplete owner/lane/frame tokens.")
            return result

        value_unit = "linear_gain" if is_gain else "none"
        if capture_additions and previous_scope is not None and previous_scope != (owner, lane, frame):
            result.update(status="incomplete", error="The automation lane changed between point batches.")
            return result
        if not is_gain and any(row[0] in ("1", "2", "4") for row in group):
            if prev.get("add_and_set_value") is not True or prev.get("value_unit") != typed_unit:
                return {**result, "status": "incomplete", "request_id": str(prev.get("id")),
                        "error": f"The loaded bridge has no qualified {typed_unit} write codec for this lane."}
            value_unit = typed_unit
        pre = None
        try:
            try:
                # Pass 4: the point edit and its receipt retain in one transaction when the bridge has transactions.
                reply, pre = _write_channel_points(session, scope, owner, lane, frame, value_unit, group, checkpoint)
            except PreWriteRefusal as refusal:
                if not (reused and refusal.code == _FRAME_CHANGED):
                    raise
                reply = refusal.reply
            if (reused and reply.get("ok") is False and reply.get("error") == _FRAME_CHANGED
                    and reply.get("mutation_submitted") is not True):
                # The reused preview went stale (nothing was written): preview afresh and send once more.
                prev = session.call(f"{_P0_PREVIEW}:{scope}")
                snap = prev.get("snapshot") if isinstance(prev.get("snapshot"), dict) else None
                tokens = tuple((snap or {}).get(k) for k in ("owner", "lane", "frame"))
                if prev.get("ok") is not True or not all(isinstance(x, str) and _TOKEN.fullmatch(x) for x in tokens):
                    result.update(status="incomplete", request_id=str(prev.get("id")),
                                  error=prev.get("error") or f"Could not preview channel automation lane {parameter_key!r}.")
                    return result
                owner, lane, frame = tokens
                reply, pre = _write_channel_points(session, scope, owner, lane, frame, value_unit, group, checkpoint)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=str(exc),
            )
            return result

        req_id = str(reply["id"])
        result["request_id"] = req_id
        after_snap = reply.get("after") if isinstance(reply.get("after"), dict) else None
        if after_snap is not None and isinstance(after_snap.get("points"), list):
            result["points"] = channel_shape_rows(after_snap["points"])
            result["frame"] = after_snap.get("frame")
        if reply.get("ok") is True and reply.get("no_op") is True and reply.get("mutation_submitted") is False:
            if result["operation_count"] == 0:
                result["status"] = "no_change"
            continue
        settled = txn.settled_text(reply)
        if settled:
            result.update(status="incomplete", error=settled, result_unknown=txn.outcome_unknown(reply))
            return result

        receipt = reply.get("receipt")
        if (
            reply.get("ok") is not True
            or reply.get("mutation_submitted") is not True
            or reply.get("effect_verified") is not True
            or reply.get("native_history_owned") is not True
            or type(receipt) is not int
            or receipt <= 0
        ):
            if reply.get("mutation_submitted") is True and type(receipt) is int and receipt > 0 and not txn.retained(pre):
                try:
                    session.call(f"{_P0_UNDO}:{scope}:receipt={receipt}", writes=True)
                    session.call(f"{_P0_RETAIN}:{scope}:receipt={receipt}", writes=True)
                except BridgeError:
                    pass
            result.update(
                status="incomplete",
                error=reply.get("error") or f"Cubase did not verify channel automation edit on {parameter_key!r}.",
            )
            return result

        try:
            kept = txn.retain_now(session, pre, f"{_P0_RETAIN}:{scope}:receipt={receipt}")
        except BridgeError as exc:
            result.update(
                status="incomplete",
                retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=f"Channel automation updated (request {req_id}), but receipt finalization failed: {exc}",
            )
            return result
        result["retain_request_id"] = str(kept.get("id") or req_id)
        if kept.get("ok") is not True or kept.get("receipt_released") is not True:
            result.update(
                status="incomplete",
                error=kept.get("error") or "Channel automation updated, but receipt was not released.",
            )
            return result
        result["operation_count"] += 1
        result["status"] = "applied"
        if capture_additions:
            if (after_snap is None or after_snap.get("owner") != owner or after_snap.get("lane") != lane
                    or not isinstance(result.get("frame"), str) or not _TOKEN.fullmatch(result["frame"])):
                result.update(status="incomplete", error="The retained additions did not include the same complete lane frame.")
                return result
            before_rows = _channel_point_rows_by_id(snap.get("points"))
            after_rows = _channel_point_rows_by_id(after_snap.get("points"))
            if before_rows is None or after_rows is None or not before_rows.keys() <= after_rows.keys():
                result.update(status="incomplete", error="The retained additions did not include a complete point identity census.")
                return result
            if not _unchanged_points(before_rows, after_rows) or not _unchanged_points(additions, before_rows):
                result.update(status="incomplete", error="The automation lane changed while adding points.")
                return result
            before = reply.get("before")
            if before is not None and (not isinstance(before, dict) or
                    any(before.get(k) != snap.get(k) for k in ("owner", "lane", "frame"))):
                result.update(status="incomplete", error="The automation lane changed before the retained write.")
                return result
            result["addition_provenance"] &= (
                isinstance(before, dict) and reply.get("independent_readback") is True
                and reply.get("time_unit") == "project_canonical_seconds"
                and reply.get("parameter_key") == parameter_key and reply.get("queued_edits") == len(group))
            previous_scope = (owner, lane, after_snap["frame"])
            new_ids = after_rows.keys() - before_rows.keys()
            if len(new_ids) != len(group) or new_ids & additions.keys():
                result.update(status="incomplete", error="The retained additions did not identify exactly one new point per request.")
                return result
            additions.update({point_id: after_rows[point_id] for point_id in new_ids})
    return result


def read_channel_automation_keys(session: MailboxSession, project: Project, channel_id: str) -> ChannelAutomationKeysResult:
    """List automation parameter keys exposed by Cubase on a mixer channel."""
    native, _ = _channel_address(project, channel_id)
    reply = session.call(f"inspect_channel_automation_keys:track_id={native}")
    if reply.get("ok") is not True:
        raise BridgeError(
            reply.get("error") or "Cubase could not read channel automation keys.",
            request_id=reply.get("id"),
        )
    raw_keys = reply.get("keys") or reply.get("parameters") or []
    cleaned = [row for row in raw_keys if isinstance(row, dict)] if isinstance(raw_keys, list) else []
    return ChannelAutomationKeysResult(channel_id=channel_id, keys=cleaned)


def ensure_volume_automation_lane(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    checkpoint: Callable[[], None] | None = None,
) -> EnsureVolumeLaneResult:
    """Ensure the formal Volume automation data lane exists on an Audio channel."""
    native, _ = _channel_address(project, channel_id)
    reply = session.call(
        f"ensure_channel_volume_automation_lane:{project.wire}:track_id={native}",
        writes=True,
        checkpoint=checkpoint,
    )
    if reply.get("ok") is not True:
        raise BridgeError(
            reply.get("error") or "Cubase could not ensure the channel Volume automation lane.",
            request_id=reply.get("id"),
        )
    status: Literal["created", "already_present"] = "created" if reply.get("changed") is True else "already_present"
    key = reply.get("formal_native_key")
    return EnsureVolumeLaneResult(
        channel_id=channel_id,
        status=status,
        formal_native_key=key if type(key) is int else None,
        request_id=str(reply["id"]),
    )


def add_volume_automation_points(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    points: list[VolumePointInsert],
    *,
    grid: ScoreGrid | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> VolumeBatchMutationResult:
    """Add Volume points at musical positions or absolute project seconds in native batches."""
    if not points:
        raise ValueError("Provide at least one Volume automation point to add.")
    for pt in points:
        if type(pt.linear_gain) not in (int, float) or not math.isfinite(pt.linear_gain) or pt.linear_gain < 0:
            raise ValueError("linear_gain must be a finite nonnegative number.")

    native, _ = _channel_address(project, channel_id)
    if grid is None and any(isinstance(pt.position, Position) for pt in points):
        from ..core.host import project_reads
        # build 52: the lane read rides inside the same History-bracketed read (answered from this call's cache)
        extra = (f"inspect_existing_automation_points:track_id={native}",) if getattr(session, "build52", False) else ()
        grid = ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid", *extra)[0])
    lane = _read_lane(session, project, channel_id, native)
    if lane.seconds_key is None or not lane.editable:
        raise BridgeError("Cubase could not verify an editable project time context for this Volume lane.")

    ticks, seconds = _position_times([pt.position for pt in points], grid,
                                     lambda values: _map_positions(session, project, values, lane.seconds_key),
                                     tick_project=project, mixed_tick_wire=True)
    if seconds is None:
        # B8 only rewrites rows ending in 't'. APX accepts the other rows directly as decimal seconds.
        times = [f"{pt.position.project_seconds:.17g}" if isinstance(pt.position, ProjectSeconds) else f"{int(tick)}t"
                 for pt, tick in zip(points, ticks, strict=True)]
    else:
        times = [f"{sec:.17g}" for sec in seconds]
    # d42 step 5 (no pre-checking for Cubase): no separate gain-conversion read per point - the edit converts the
    # gain itself and its reply (effect_verified + after_points) says what was stored or why it was refused.
    rows_wire = [f"1,0,{time_},{float(pt.linear_gain):.17g}" for pt, time_ in zip(points, times)]
    return _run_volume_batches(session, project, channel_id, native, rows_wire, checkpoint, lane=lane)


def delete_volume_automation_points(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    point_ids: list[str],
    *,
    checkpoint: Callable[[], None] | None = None,
) -> VolumeBatchMutationResult:
    """Delete 1..N existing Volume automation points by ID (batched up to 32 per native submit)."""
    if not point_ids or len(set(point_ids)) != len(point_ids):
        raise ValueError("Provide unique Volume automation point IDs to delete.")
    for pid in point_ids:
        if not isinstance(pid, str) or not _TOKEN.fullmatch(pid):
            raise ValueError(f"Invalid Volume automation point ID: {pid!r}.")

    native, _ = _channel_address(project, channel_id)
    lane = _read_lane(session, project, channel_id, native)
    existing_ids = {pt.id for pt in lane.points}
    missing = [pid for pid in point_ids if pid not in existing_ids]
    if missing:
        raise BridgeError(f"Volume point IDs not found on lane: {', '.join(missing)}. Refresh automation_read.")

    rows_wire = [f"5,{pid},0,0" for pid in point_ids]
    return _run_volume_batches(session, project, channel_id, native, rows_wire, checkpoint, lane=lane)


def map_musical_positions_to_seconds(
    session: MailboxSession,
    project: Project,
    positions: list[ProjectPosition],
    grid: ScoreGrid | None = None,
) -> list[float]:
    """Pass project seconds through unchanged, mapping only musical positions via Cubase."""
    if grid is None and any(isinstance(pos, Position) for pos in positions):
        from ..core.host import project_reads
        grid = ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
    _, seconds = _position_times(positions, grid, lambda ticks: map_project_ticks(session, project, tuple(ticks)))
    assert seconds is not None  # No native tick wire requested for this helper.
    return seconds


def _run_volume_batches(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    native: str,
    rows_wire: list[str],
    checkpoint: Callable[[], None] | None,
    *,
    lane: _Lane | None = None,
) -> VolumeBatchMutationResult:
    # d42 step 5: the caller's lane read is the current one (no second read); each later batch uses the lane the
    # previous edit's own fresh read-back returned. No activation-gate pre-read: the edit wire carries pid + formal
    # root + owner and the DLL refuses a changed project itself.
    if lane is None:
        lane = _read_lane(session, project, channel_id, native)
    result: VolumeBatchMutationResult = {
        "channel_id": channel_id,
        "lane_id": lane.lane_id,
        "status": "applied",
        "revision": lane.revision,
        "points": [p.public(True) for p in lane.points],
        "operation_count": 0,
    }
    from ..core.automation import point_wire_bytes, points_cap, wire_groups
    # build 52.1: one call per 8 KiB wire= field (pid;project;owner;edits;seconds=...), not per 32 points
    overhead = len(f"{project.pid};{lane.formal_project};{lane.owner};;seconds={lane.seconds_key}")
    for group in wire_groups(rows_wire, str, overhead, points_cap(project, slow_writer=True), point_wire_bytes(project)):
        if checkpoint is not None:
            checkpoint()
        if lane.seconds_key is None or not lane.editable:
            result.update(status="incomplete", error="Volume lane is no longer editable.")
            return result
        edits_str = "|".join(group)
        command = (
            f"{_EDIT}:track_id={native}:wire={project.pid};{lane.formal_project};{lane.owner};"
            f"{edits_str};seconds={lane.seconds_key}"
        )
        try:
            # Build 52 (transaction.LIVE_WRITES_52): the edit and its History-backed retain go as ONE exchange
            # (:retain=1); older bridges: the write alone (pre is None) and the retain below, as before.
            reply, pre = txn.write_with_retain(
                session, command, lambda f: f"{_RETAIN}:{project.pid};{f('receipt_id')}", checkpoint)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=str(exc),
            )
            return result
        settled = txn.settled_text(reply)
        if settled:
            result.update(status="incomplete", request_id=str(reply.get("id")), error=settled)
            return result
        request_id = str(reply["id"])
        receipt = _receipt(reply, project)
        result["request_id"] = request_id
        if (
            reply.get("ok") is not True
            or reply.get("submitted") is not True
            or reply.get("effect_verified") is not True
            or receipt is None
        ):
            pending = isinstance(pre, txn.LazyReply) and pre.pending
            if pending:
                session.discard("not_sent_the_volume_edit_was_not_verified")  # undo first, never retain before it
            if not pending and txn.retained(pre):
                result["note"] = ("The edit was finalized together with its write, so it was not undone here; "
                                  "use Edit > Undo or read the lane.")
            elif reply.get("submitted") is True and receipt is not None:
                try:
                    session.call(f"{_UNDO}:{project.pid};{receipt}", writes=True)
                    session.call(f"{_RETAIN}:{project.pid};{receipt}", writes=True)
                except BridgeError:
                    pass
            result.update(
                status="incomplete",
                error=reply.get("error") or "Cubase did not verify the Volume automation edit.",
            )
            return result
        try:
            kept = txn.retain_now(session, pre, f"{_RETAIN}:{project.pid};{receipt}")
        except BridgeError as exc:
            result.update(
                status="incomplete",
                retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=f"Volume points updated (request {request_id}), but receipt finalization failed: {exc}",
            )
            return result
        result["retain_request_id"] = str(kept["id"])
        if kept.get("ok") is not True or kept.get("receipt_released") is not True:
            result.update(status="incomplete", error=kept.get("error") or "Volume receipt was not released.")
            return result
        after_points = _rows(reply.get("after_points")) if reply.get("independent_fresh_readback") is True else None
        if after_points is not None:
            # the edit's own fresh read-back (independent_fresh_readback) is the read-back; same lane identity
            after_lane = _Lane(lane.channel_id, lane.formal_project, lane.owner, lane.lane, lane.seconds_key,
                               lane.native_key, lane.converter_ready, after_points)
        else:
            after_lane = _read_lane(session, project, channel_id, native)
        lane = after_lane
        result["revision"] = after_lane.revision
        result["points"] = [p.public(True) for p in after_lane.points]
        result["operation_count"] += 1
    return result
