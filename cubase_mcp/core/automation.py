"""Musical edits of existing native Volume and insert automation points."""

from __future__ import annotations

from collections import Counter
from collections.abc import Callable, Sequence
from dataclasses import dataclass, field, replace
from hashlib import sha256
from itertools import batched
import json
from math import isfinite, nextafter
import re
from struct import pack, unpack
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from pydantic import BaseModel, ConfigDict, Field, model_validator

from . import transaction as _txn
from .mailbox import BridgeError, MailboxSession
from .music import MusicalPosition, Position, ProjectPosition, ProjectSeconds, ScoreGrid, Tick, resolve_tick
from .project_time import map_automation_seconds, map_project_ticks
from .plugins import _channel_address, _parameter_address, _parameter_page, _plugin_address

if TYPE_CHECKING:
    from .host import Project


_TOKEN = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_SECONDS_KEY = re.compile(r"[0-9a-f]{160}")
_READ = "inspect_existing_automation_points"
_EDIT = "edit_existing_automation_points"
_RETAIN = "retain_existing_automation_points"
_UNDO = "undo_existing_automation_points"
_TIME_UNIT = "project_canonical_seconds"
_UNQUALIFIED = "context_scalar_unqualified"

AutomationCurveShape = Literal["step", "hold", "linear", "ramp", "bezier"]
ObservedCurveShape = Literal["step", "linear", "bezier"]


def validate_automation_curve(
    shape_kind: AutomationCurveShape | None,
    bezier_xyw: tuple[float, float, float] | None,
) -> None:
    if shape_kind is None and bezier_xyw is not None:
        raise ValueError("bezier_xyw is only allowed when shape_kind='bezier'.")
    if shape_kind not in ("step", "hold", "linear", "ramp", "bezier"):
        raise ValueError(f"Unsupported shape_kind {shape_kind!r}. Use step, hold, linear, ramp, or bezier.")
    if shape_kind == "bezier":
        if bezier_xyw is None or len(bezier_xyw) != 3:
            raise ValueError("shape_kind='bezier' requires bezier_xyw=(x, y, w) with x,y in [0,1] and w in [0.05,20].")
        x, y, w = (float(v) for v in bezier_xyw)
        if not (isfinite(x) and isfinite(y) and isfinite(w)):
            raise ValueError("bezier_xyw values must be finite.")
        if not (0.0 <= x <= 1.0 and 0.0 <= y <= 1.0 and 0.05 <= w <= 20.0):
            raise ValueError("bezier_xyw requires x,y in [0.0, 1.0] and w in [0.05, 20.0].")
    elif bezier_xyw is not None:
        raise ValueError("bezier_xyw is only allowed when shape_kind='bezier'.")


class AutomationPointEdit(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)

    id: str = Field(pattern=f"^{_TOKEN.pattern}$", description="An existing point ID from read_automation_points.")
    expected_revision: str = Field(pattern=r"^[0-9a-f]{64}$", description="The lane revision from which the point was read.")
    position: ProjectPosition | None = Field(default=None, description="New position in bars/beats, ticks or project seconds.")
    linear_gain: float | None = Field(default=None, ge=0, allow_inf_nan=False,
                                      description="New linear gain. One is unity and zero is silence.")

    @model_validator(mode="after")
    def require_change(self):
        if self.position is None and self.linear_gain is None:
            raise ValueError("Provide a project position, a linear gain, or both.")
        return self


class AutomationPoint(TypedDict):
    id: str
    project_seconds: float | None
    project_tick: NotRequired[Tick]
    context_scalar_time: float
    linear_gain: float | None
    native_float_value: float
    shape_kind: int
    shape_parameters: tuple[float, float, float]
    curve_shape: NotRequired[ObservedCurveShape]


class AutomationLane(TypedDict):
    channel_id: str
    lane_id: str
    parameter: Literal["volume"]
    revision: str
    time_unit: Literal["project_canonical_seconds", "context_scalar_unqualified"]
    editable: bool
    points: list[AutomationPoint]


class _EditOutcome(TypedDict):
    status: Literal["applied", "no_change", "incomplete"]
    outcome: Literal["applied", "no_change", "not_submitted", "unknown", "applied_pending", "restored", "restored_pending"]
    revision: str | None
    requested_project_tick: Tick | None
    request_id: str | None
    receipt_id: str | None
    retain_request_id: str | None
    error: str | None


class AutomationEditResult(_EditOutcome):
    channel_id: str
    lane_id: str
    point: AutomationPoint | None
    requested_project_seconds: float | None
    exact_requested_seconds: bool | None


@dataclass(frozen=True)
class _Point:
    id: str
    time: float
    native: float
    linear_gain: float | None
    flags: int
    property_store: str
    shape: int
    shape_vtable: str
    interpolator_vtable: str
    xyw: tuple[float, float, float]
    curve_shape: ObservedCurveShape | None = None
    step_index: int | None = None       # build 53+: rows of a stepped (switch/choice) plug-in parameter
    display_text: str | None = field(default=None, compare=False)
    project_tick: Tick | None = field(default=None, compare=False)  # build 53 (B8) read-back

    def stored_payload(self) -> tuple:
        return (self.id, pack(">d", self.time).hex(), pack(">f", self.native).hex(), self.flags, self.property_store,
                self.shape, self.shape_vtable, self.interpolator_vtable, pack(">fff", *self.xyw).hex())

    def public(self, qualified: bool) -> AutomationPoint:
        result: AutomationPoint = {
            "id": self.id, "project_seconds": self.time if qualified else None, "context_scalar_time": self.time,
            "linear_gain": self.linear_gain, "native_float_value": self.native,
            "shape_kind": self.shape, "shape_parameters": self.xyw,
        }
        if self.project_tick is not None:
            result["project_tick"] = self.project_tick
        if self.curve_shape is not None:
            result["curve_shape"] = self.curve_shape
        return result


@dataclass(frozen=True)
class _Lane:
    channel_id: str
    formal_project: str
    owner: str
    lane: str
    seconds_key: str | None
    native_key: int
    converter_ready: bool
    points: tuple[_Point, ...]

    @property
    def lane_id(self) -> str:
        return f"{self.channel_id}.volume.{self.lane}"

    @property
    def revision(self) -> str:
        key = (self.lane_id, self.formal_project, self.owner, self.seconds_key, self.native_key, self.converter_ready,
               [(point.stored_payload(), point.linear_gain) for point in self.points])
        return sha256(json.dumps(key, separators=(",", ":")).encode("ascii")).hexdigest()

    @property
    def editable(self) -> bool:
        return (self.seconds_key is not None and self.converter_ready
                and all(point.property_store == "0" for point in self.points))

    def public(self) -> AutomationLane:
        qualified = self.seconds_key is not None
        return {"channel_id": self.channel_id, "lane_id": self.lane_id, "parameter": "volume",
                "revision": self.revision, "time_unit": _TIME_UNIT if qualified else _UNQUALIFIED,
                "editable": self.editable, "points": [point.public(qualified) for point in self.points]}

    def policy_matches(self, other: _Lane) -> bool:
        return (self.lane_id, self.formal_project, self.owner, self.seconds_key, self.native_key, self.converter_ready) == (
            other.lane_id, other.formal_project, other.owner, other.seconds_key, other.native_key, other.converter_ready)


def _number(value: object) -> float | None:
    if type(value) not in (int, float):
        return None
    try:
        real = float(value)
    except OverflowError:
        return None
    return real if isfinite(real) else None


def _float32(value: object) -> float | None:
    number = _number(value)
    if number is None:
        return None
    try:
        pack(">f", number)
    except OverflowError:
        return None
    return number


def _token(value: object, *, zero: bool = False) -> bool:
    return isinstance(value, str) and (_TOKEN.fullmatch(value) is not None or (zero and value == "0"))


def observed_channel_shapes(rows: list[dict]) -> list[ObservedCurveShape | None]:
    """Reproduce p0_channel_automation_curve_wire.hpp::observedKind on APX frames.

    apxReadPoint only emits 1/2 after ccReadCurveShape matched this owner
    against the *actual host image* and read the same owner twice. Recover
    that image from the verified owner class, never a process-wide constant.
    The stored integer alone does not identify an interpolation mode.
    """
    result: list[ObservedCurveShape | None] = [None] * len(rows)
    image = None
    for i, row in enumerate(rows):
        if not isinstance(row, dict):
            continue
        kind, owner, interp = (row.get(k) for k in ("shape_kind", "shape_vtable", "interpolator_vtable"))
        if type(kind) is not int or kind not in (1, 2) or not _token(owner):
            continue
        base = int(owner, 16) - (0x61CFDC0 if kind == 1 else 0x5F91908)
        if base <= 0 or base & 0xFFFF:
            continue
        if image is not None and image != base:
            return [None] * len(rows)
        image = base
        if not _token(interp):
            continue
        if kind == 1:
            rva = int(interp, 16) - base
            if rva == 0x6668380:
                result[i] = "linear"
            elif rva == 0x66683C0:
                result[i] = "step"
        else:
            xyw = row.get("shape_xyw")
            if isinstance(xyw, (tuple, list)) and len(xyw) == 3 and all(_float32(x) is not None for x in xyw):
                result[i] = "bezier"
    return result


def channel_shape_rows(rows: list[dict]) -> list[dict]:
    """Enrich display copies only. Do not change a retained receipt or a cached preview."""
    return [dict(row, curve_shape=shape) if shape is not None else row
            for row, shape in zip(rows, observed_channel_shapes(rows), strict=True)]


def _rows(raw: object) -> tuple[_Point, ...] | None:
    if not isinstance(raw, list):
        return None
    points = []
    seen = set()
    shapes = observed_channel_shapes(raw)
    for index, row in enumerate(raw):
        if not isinstance(row, dict):
            return None
        point_id = row.get("point_id")
        time, native = _number(row.get("context_scalar_time")), _float32(row.get("native_float_value"))
        linear = _number(row.get("linear_gain"))
        flags, store, shape = (row.get(key) for key in
                               ("native_flags_field30", "generic_property_store_token", "shape_kind"))
        shape_vt, interpolator = row.get("shape_vtable"), row.get("interpolator_vtable")
        xyw = row.get("shape_xyw")
        if (not _token(point_id) or point_id in seen or type(row.get("index_observation")) is not int
                or row["index_observation"] != index or time is None or native is None
                or ("linear_gain" in row and (linear is None or linear < 0))
                or type(flags) is not int or not 0 <= flags <= 0xFFFFFFFF or not _token(store, zero=True)
                or row.get("generic_property_contents_verified") is not (store == "0")
                or type(shape) is not int or shape not in (0, 1, 2)
                or not _token(shape_vt, zero=True) or not _token(interpolator, zero=True)
                or not isinstance(xyw, list) or len(xyw) != 3 or any(_float32(value) is None for value in xyw)
                or (points and time < points[-1].time)):
            return None
        tick = row.get("project_tick")
        points.append(_Point(point_id, time, native, linear, flags, store, shape, shape_vt, interpolator, tuple(xyw),
                             curve_shape=shapes[index], project_tick=tick if _number(tick) is not None else None))
        seen.add(point_id)
    return tuple(points)


def _gate(session: MailboxSession, project: Project) -> None:
    reply = session.call("inspect_native_project_activation_gate")
    registry = reply.get("registry")
    if (reply.get("ok") is not True or reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or reply.get("registry_stable") is not True or reply.get("broker_matches_active_root") is not True
            or reply.get("broker_project_root") != project.root or not isinstance(registry, dict)
            or registry.get("available") is not True or registry.get("active_project_root") != project.root
            or registry.get("busy") is not False or registry.get("blocked") is not False):
        raise BridgeError("The active project changed while reading Volume automation.", request_id=reply.get("id"))


def _read_lane(session: MailboxSession, project: Project, channel_id: str, native: str) -> _Lane:
    reply = session.call(f"{_READ}:track_id={native}")
    points = _rows(reply.get("points"))
    formal, owner, lane = (reply.get(key) for key in ("project_root_token", "owner_identity_token", "lane_generic_token"))
    if (any(reply.get(key) is not True for key in ("ok", "read_only_project", "active_project_unchanged", "complete"))
            or reply.get("process_id") != project.pid or reply.get("pid") != project.pid
            or reply.get("thread") != project.thread or not all(_token(key) for key in (formal, owner, lane))
            or type(reply.get("native_parameter_key")) is not int or reply["native_parameter_key"] < 0 or points is None):
        error = reply.get("error")
        detail = f" ({error})" if isinstance(error, str) and error else ""
        raise BridgeError(f"Cubase could not verify the existing Volume automation lane{detail}.",
                          request_id=reply.get("id"))
    key = reply.get("project_seconds_context_key")
    if reply.get("time_unit") == _TIME_UNIT:
        if (not isinstance(key, str) or not _SECONDS_KEY.fullmatch(key)
                or int(key[128:144], 16) != int(owner, 16) or int(key[144:160], 16) != int(lane, 16)
                or not int(key[32:48], 16)):
            raise BridgeError("Cubase's Volume time context did not match the lane identity.", request_id=reply.get("id"))
    elif reply.get("time_unit") != _UNQUALIFIED or key is not None:
        raise BridgeError("Cubase returned inconsistent Volume automation timing.", request_id=reply.get("id"))
    # Deploy 33 sweep: no separate activation-gate read here - the reply itself carries pid/thread/formal root and
    # active_project_unchanged, and every Volume write wire carries pid + formal root + owner, checked by the DLL.
    conversion_ready = "conversion_error" in reply and reply["conversion_error"] in (None, "")
    return _Lane(channel_id, formal, owner, lane, key, reply["native_parameter_key"], conversion_ready, points)


def read_automation_points(session: MailboxSession, project: Project, channel_id: str) -> AutomationLane:
    """Read the existing Volume lane by an exact mixer channel ID."""
    return _read_lane(session, project, channel_id, _channel_address(project, channel_id)[0]).public()


def _qualified_grid(session: MailboxSession, project: Project) -> ScoreGrid:
    from .host import project_reads

    return ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])


def _position_tick(session: MailboxSession, project: Project, position: MusicalPosition,
                   grid: ScoreGrid | None) -> Tick:
    if grid is None and isinstance(position, Position):
        grid = _qualified_grid(session, project)
    return resolve_tick(position, grid)


def _map_positions(session: MailboxSession, project: Project, ticks: Sequence[Tick],
                   key: str | None = None) -> list[float]:
    return map_project_ticks(session, project, ticks, expected_interface=int(key[32:48], 16) if key else None)


def _map_position(session: MailboxSession, project: Project, tick: Tick, key: str | None = None) -> float:
    return _map_positions(session, project, (tick,), key)[0]


def _position_times(
    positions: Sequence[ProjectPosition], grid: ScoreGrid | None,
    to_seconds: Callable[[Sequence[Tick]], list[float]], *, tick_project: Project | None = None,
    mixed_tick_wire: bool = False,
) -> tuple[list[Tick | None], list[float] | None]:
    """None in the ticks list denotes explicit seconds. No seconds list means the writer may send native ticks."""
    ticks = [None if isinstance(pos, ProjectSeconds) else resolve_tick(pos, grid) for pos in positions]
    musical = [tick for tick in ticks if tick is not None]
    if (tick_project is not None and musical and (mixed_tick_wire or len(musical) == len(positions))
            and _tick_wire(tick_project, musical)):
        return ticks, None
    mapped = to_seconds(musical) if musical else []
    if len(mapped) != len(musical):
        raise BridgeError("Cubase returned an incomplete project time mapping.")
    values = iter(mapped)
    return ticks, [pos.project_seconds if isinstance(pos, ProjectSeconds) else next(values) for pos in positions]


def _convert_gain(session: MailboxSession, gain: float) -> float:
    from .host import checked

    reply = checked(session, f"convert_automation_volume_values:direction=linear_to_native:values={gain:.17g}")
    rows = reply.get("rows")
    if (reply.get("read_only") is not True or reply.get("write_invoked") is not False
            or reply.get("direction") != "linear_to_native" or not isinstance(rows, list)
            or len(rows) != 1 or not isinstance(rows[0], dict)):
        raise BridgeError("Cubase could not verify the Volume gain conversion.", request_id=reply.get("id"))
    row = rows[0]
    result = _float32(row.get("native_storage_float"))
    if (row.get("conversion_succeeded") is not True or row.get("input") != gain or row.get("index") != 0
            or result is None or row.get("converted") != result):
        raise BridgeError("Cubase could not convert this linear gain to Volume storage.", request_id=reply.get("id"))
    return result


def _empty_result(tick: Tick | None) -> _EditOutcome:
    return {"status": "incomplete", "outcome": "unknown", "revision": None, "requested_project_tick": tick,
            "request_id": None, "receipt_id": None, "retain_request_id": None, "error": None}


def _receipt(reply: dict, project: Project) -> int | None:
    receipt = reply.get("receipt_id")
    if type(receipt) is int and 0 < receipt <= 0xFFFFFFFFFFFFFFFF and reply.get("receipt_process_id") == project.pid:
        return receipt
    return None


def _submit(session: MailboxSession, project: Project, command: str, result: _EditOutcome,
            checkpoint: Callable[[], None] | None) -> tuple[dict, int | None] | None:
    try:
        # Pass 4: the point write and its receipt retain travel in one transaction when the bridge has transactions
        # (channel and plug-in lanes share this path); the retain reply is kept for _retain below.
        reply, pre = _txn.write_with_retain(session, command, lambda f: f"{_RETAIN}:{project.pid};{f('receipt_id')}",
                                            checkpoint)
    except (BridgeError, OSError) as error:
        if isinstance(error, BridgeError):
            result["request_id"] = str(error.request_id) if error.request_id is not None else None
            if error.outcome == "not_submitted":
                result["outcome"] = "not_submitted"
        result["error"] = str(error)
        return None
    result["request_id"] = str(reply["id"])
    settled = _txn.settled_text(reply)
    if settled:
        result.update(outcome="unknown" if _txn.outcome_unknown(reply) else "not_submitted", error=settled)
        return None
    receipt = _receipt(reply, project)
    result["receipt_id"] = str(receipt) if receipt is not None else None
    if receipt is not None and pre is not None:
        _PRE_RETAINED[(project.pid, receipt)] = pre
    return reply, receipt


_PRE_RETAINED: dict[tuple[int, int], dict] = {}  # (pid, receipt) -> retain that ran in the write's transaction

def _retain(session: MailboxSession, project: Project, receipt: int, result: _EditOutcome) -> bool:
    pre = _PRE_RETAINED.pop((project.pid, receipt), None)
    try:
        reply = _txn.retain_now(session, pre, f"{_RETAIN}:{project.pid};{receipt}")
    except (BridgeError, OSError) as error:
        request_id = error.request_id if isinstance(error, BridgeError) else None
        result["retain_request_id"] = str(request_id) if request_id is not None else None
        return False
    result["retain_request_id"] = str(reply.get("id") or result.get("request_id"))
    if _txn.by_transaction(reply):
        return True  # one receipt for the whole transaction, released with it
    if reply.get("retained_by_write") is True:
        # build 46 :retain=1 (build 52: transaction.LIVE_WRITES_52): the bridge retired this write's receipt after
        # its top-level ok:true, verified by the write itself (effect_verified + read-back above); as channel lanes
        return reply.get("ok") is True and reply.get("receipt_released") is True
    return (reply.get("ok") is True and reply.get("retained_effect_verified") is True
            and reply.get("receipt_released") is True and reply.get("native_undo_called") is False
            and reply.get("next_edit_allowed") is True)


def _restore(session: MailboxSession, project: Project, native: str, receipt: int,
             lane: _Lane, before: tuple[_Point, ...], result: AutomationEditResult) -> None:
    result["error"] = "The Volume edit did not match the original point frame. Restoration is unconfirmed."
    if _txn.retained(_PRE_RETAINED.get((project.pid, receipt))):
        _PRE_RETAINED.pop((project.pid, receipt), None)
        result["error"] = ("The Volume edit did not match the original point frame; it was finalized in the same "
                           "transaction, so it was not undone here. Use Edit > Undo or read the lane.")
        return
    try:
        reply = session.call(f"{_UNDO}:{project.pid};{receipt}", writes=True)
        if any(reply.get(flag) is not True for flag in ("ok", "native_undo_called", "full_ordered_known_before_restored")):
            return
        restored = _read_lane(session, project, lane.channel_id, native)
        if not restored.policy_matches(lane) or restored.points != before:
            return
    except (BridgeError, OSError):
        return
    result["revision"] = restored.revision
    if _retain(session, project, receipt, result):
        result.update(outcome="restored", error="Cubase restored the Volume point frame from before this edit.")
    else:
        result.update(outcome="restored_pending",
                      error="Cubase restored the Volume points. Finalizing the restored entry is unconfirmed.")


def _adjacent_seconds(requested: float, actual: float) -> bool:
    """Only the immediately adjacent representable double, including at a power-of-two boundary."""
    return actual >= 0 and actual != requested and nextafter(requested, actual) == actual


def verified_automation_times(session: MailboxSession, project: Project,
                              triples: Sequence[tuple[float, float, Tick | None]]) -> bool:
    """Call only for independently attributed rows. No nearest-point matching.

    The exact and single-ULP paths need no exchange. For larger discrepancies,
    ask Cubase what the requested seconds actually resolve to in this project.
    A numeric proximity, a matching display string or a matching tick alone
    never promotes an unconfirmed write.
    """
    shifted = [(req, actual, tick) for req, actual, tick in triples
               if req != actual and not _adjacent_seconds(req, actual)]
    if not shifted:
        return True
    if any(type(tick) not in (int, float) or not isfinite(tick) or tick < 0 for _, _, tick in shifted):
        return False
    coords = map_automation_seconds(session, project, [s for s, _, _ in shifted])
    return all(coords[req][0] == tick and
               (coords[req][1] == actual or _adjacent_seconds(coords[req][1], actual))
               for req, actual, tick in shifted)


def pattern_time_hits(want, expanded, result, rows, project_times) -> int:
    """Count each readback at most once. An attributed point cannot be replaced by an old neighbour."""
    seen = Counter()
    for row in rows:
        t = _number(row.get("project_seconds"))
        if t is not None:
            seen[(row.get("point_id") or row.get("id"), t)] += 1
    added = result.get("added") if isinstance(result.get("added"), list) else []
    curved = iter(result.get("curves_applied") or [])
    actuals = {r["point_id"]: r["project_seconds"] for r in result.get("canonical_times") or []}
    pending = Counter()
    hits = 0
    for i, req in enumerate(want):
        uid, sec = None, req
        if len(added) == len(want):
            uid = added[i].get("id")
            sec = added[i].get("project_seconds", req)
        elif expanded[i].curve_shape is not None:
            uid = next(curved, {}).get("point_id")
            sec = actuals.get(uid, req)
        if uid:
            if seen[uid, sec]:
                seen[uid, sec] -= 1
                hits += 1
        else:
            pending[req] += 1
    remaining = Counter()
    for (_, sec), count in seen.items():
        remaining[sec] += count
    exact = pending & remaining
    hits += exact.total()
    pending -= exact
    remaining -= exact
    for req in tuple(pending):
        # Preserve an unambiguous single representable step, including power-of-two edges.
        near = [t for t in (nextafter(req, -float("inf")), nextafter(req, float("inf"))) if remaining[t]]
        if len(near) == 1 and remaining[near[0]] == 1 and sum(
                pending[t] for t in (nextafter(near[0], -float("inf")), nextafter(near[0], float("inf")))) == 1:
            hits += 1
            del remaining[near[0]]
            del pending[req]
    # The legacy result may carry no IDs. Resolve all outstanding seconds together;
    # never consume a point just because it fell within a fixed time window.
    if pending and remaining:
        canonical = project_times(list(pending))
        for req, count in pending.items():
            if req in canonical:
                stamp = canonical[req][1]
                n = min(count, remaining[stamp])
                remaining[stamp] -= n
                hits += n
    return hits


def edit_automation_point(session: MailboxSession, project: Project, channel_id: str, edit: AutomationPointEdit,
                          grid: ScoreGrid | None = None,
                          checkpoint: Callable[[], None] | None = None) -> AutomationEditResult:
    """Edit one existing Volume point and retain the exact native receipt."""
    native = _channel_address(project, channel_id)[0]
    lane = _read_lane(session, project, channel_id, native)
    target = next((point for point in lane.points if point.id == edit.id), None)
    if lane.revision != edit.expected_revision or target is None:
        raise BridgeError("The Volume lane or point changed. Read the lane again before editing.")
    key = lane.seconds_key
    if key is None or not lane.editable:
        raise BridgeError("Cubase could not verify an editable project time context for this Volume lane.")
    tick, seconds = None, target.time
    if isinstance(edit.position, ProjectSeconds):
        seconds = edit.position.project_seconds
    elif edit.position is not None:
        tick = _position_tick(session, project, edit.position, grid)
        seconds = _map_position(session, project, tick, key)
    new_gain = _convert_gain(session, edit.linear_gain) if edit.linear_gain is not None else target.native
    moving = pack(">d", seconds) != pack(">d", target.time)
    changing = pack(">f", new_gain) != pack(">f", target.native)
    result: AutomationEditResult = {
        **_empty_result(tick), "channel_id": lane.channel_id, "lane_id": lane.lane_id, "point": None,
        "requested_project_seconds": seconds if edit.position is not None else None,
        "exact_requested_seconds": None,
    }
    if not moving and not changing:
        result.update(status="no_change", outcome="no_change", revision=lane.revision, point=target.public(True),
                      exact_requested_seconds=True if edit.position is not None else None)
        return result

    # APX compares its own staged frame. The original read is cross-checked against its owned before echo.
    # (Deploy 33: the wire carries pid + formal root + owner; the DLL refuses another project - no gate read first.)
    action = 4 if moving and changing else 3 if moving else 2
    desired_time = seconds if moving else 0
    requested_gain = edit.linear_gain if changing else 0
    command = (f"{_EDIT}:track_id={native}:wire={project.pid};{lane.formal_project};{lane.owner};"
               f"{action},{edit.id},{desired_time:.17g},{requested_gain:.17g};seconds={key}")
    submitted = _submit(session, project, command, result, checkpoint)
    if submitted is None:
        return result
    reply, receipt = submitted
    if not _verified_write(reply, key, receipt):
        if reply.get("failed_effect_undo_restored_before") is True:
            result["outcome"] = "restored"
        elif reply.get("submitted") is False and reply.get("submit_count") == 0 and receipt is None:
            result["outcome"] = "not_submitted"
        result["error"] = reply.get("error") or "Cubase did not verify this owned Volume edit."
        return result

    before, after = _rows(reply.get("before_points")), _rows(reply.get("after_points"))
    if before is None or after is None:
        result["error"] = "The owned Volume point response was incomplete."
        return result
    # Only the explicitly moved ID can use a proved canonical time. Preserve exact comparisons
    # for the old frame, all other rows, gain-only edits, and the independent read.
    actual = next((point for point in after if point.id == edit.id), None)  # _rows rejects duplicate IDs
    canonical = seconds
    if moving and actual is not None and actual.time != target.time and actual.time != seconds:
        try:
            if verified_automation_times(session, project, [(seconds, actual.time, actual.project_tick)]):
                canonical = actual.time
        except (BridgeError, OSError) as exc:
            result["error"] = f"Could not verify the moved point's project time: {exc}"
            return result
    expected = replace(target, time=canonical, native=new_gain)
    wanted = sorted((expected if point.id == edit.id else point for point in lane.points), key=lambda point: point.time)
    if (before != lane.points or any(a.stored_payload() != b.stored_payload() for a, b in zip(before, lane.points))
            or [point.stored_payload() for point in after] != [point.stored_payload() for point in wanted]):
        _restore(session, project, native, receipt, lane, before, result)
        return result
    try:
        observed = _read_lane(session, project, channel_id, native)
        if (not observed.policy_matches(lane) or observed.points != after
                or any(a.stored_payload() != b.stored_payload() for a, b in zip(observed.points, after))):
            raise BridgeError("The independently read Volume lane changed before finalization.")
        if tick is not None and _map_position(session, project, tick, key) != seconds:
            _restore(session, project, native, receipt, lane, before, result)
            return result
    except (BridgeError, OSError) as error:
        result["error"] = str(error)
        return result

    point = next(point for point in observed.points if point.id == edit.id)
    result.update(point=point.public(True), revision=observed.revision,
                  exact_requested_seconds=point.time == seconds if edit.position is not None else None)
    if _retain(session, project, receipt, result):
        result.update(status="applied", outcome="applied")
    else:
        result.update(outcome="applied_pending", error="Cubase applied the Volume edit. Finalizing its entry is unconfirmed.")
    return result


def _verified_write(reply: dict, key: str, receipt: int | None) -> bool:
    flags = ("ok", "submitted", "precommit_unchanged", "history_ownership", "effect_verified",
             "independent_fresh_readback", "single_existing_lane_only", "point_order_compared")
    return (receipt is not None and all(reply.get(flag) is True for flag in flags)
            and type(reply.get("submit_count")) is int and reply["submit_count"] == 1
            and type(reply.get("queued_edits")) is int and reply["queued_edits"] == 1
            and reply.get("project_seconds_context_key") == key and reply.get("time_unit") == _TIME_UNIT)



_PLUGIN_SCOPE = "inspect_mixer_automation_parameter_bindings"
_PLUGIN_READ = "preview_plugin_automation_points"
_PLUGIN_EDIT = "edit_plugin_automation_points"
_PLUGIN_CURVE = "edit_plugin_automation_curve"
_PLUGIN_TIME_UNIT = "project_seconds"
_PLUGIN_VALUE_UNIT = "SDK_normalized"
_PLUGIN_VALUE_DOMAIN = "continuous_parameter_float_0_32767"
# Build 53 (d53 FIX-RESPONSE, stepped add-on): a switch/choice parameter's lane stores its native value in the measured
# range native_min..native_max; a SDK_normalized wire value n is written as step k = min(N, floor(n*(N+1))) and read
# back with step_index / display_text. Codec = (step_count, native_min, native_max); continuous lanes use None.
_PLUGIN_STEPPED_DOMAIN = "stepped_parameter_float_measured_linear_range"
PluginCodec = tuple[int, float, float] | None


def plugin_step(normalized: float, steps: int) -> int:
    """The VST 3 rule the bridge applies: step k = min(N, floor(n * (N + 1)))."""
    return min(steps, int(normalized * (steps + 1)))


class PluginAutomationPointEdit(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)

    id: str = Field(pattern=f"^{_TOKEN.pattern}$", description="An existing point ID from read_plugin_automation_points.")
    expected_revision: str = Field(pattern=r"^[0-9a-f]{64}$", description="The lane revision from which the point was read.")
    position: ProjectPosition | None = Field(default=None, description="New position in bars/beats, ticks or project seconds.")
    normalized: float | None = Field(default=None, ge=0, le=1, allow_inf_nan=False,
                                      description="New value in the plugin SDK's normalized 0 to 1 domain.")

    @model_validator(mode="after")
    def require_change(self):
        if self.position is None and self.normalized is None:
            raise ValueError("Provide a project position, a normalized value, or both.")
        return self


class PluginAutomationPoint(TypedDict):
    id: str
    project_seconds: float
    project_tick: NotRequired[Tick]
    normalized: float
    shape_kind: int
    shape_parameters: tuple[float, float, float]
    curve_shape: NotRequired[ObservedCurveShape]
    stored_value_out_of_range: NotRequired[float]


class PluginAutomationLane(TypedDict):
    plugin_id: str
    parameter_id: int
    lane_id: str
    revision: str
    editable: bool
    time_unit: Literal["project_seconds"]
    value_unit: Literal["SDK_normalized"]
    points: list[PluginAutomationPoint]
    repair_hint: NotRequired[str]


class PluginAutomationEditResult(_EditOutcome):
    plugin_id: str
    parameter_id: int
    lane_id: str
    point: PluginAutomationPoint | None
    requested_project_seconds: float | None
    exact_requested_seconds: bool | None


class PluginAutomationCurveResult(_EditOutcome):
    plugin_id: str
    parameter_id: int
    lane_id: str
    point: PluginAutomationPoint | None
    requested_shape: AutomationCurveShape


@dataclass(frozen=True)
class _PluginScope:
    project: Project
    plugin_id: str
    parameter_id: int
    channel: str
    slot: int
    node: str
    controller: str
    # "Inserts" (slot 0..15), "Instrument" (the instrument slot, 0) or "Strips" (Channel Strip module 0..5, deploy 19):
    # the same native binding, lane, point and curve engines serve all three; only this selector differs.
    section: Literal["Inserts", "Instrument", "Strips"] = "Inserts"

    @property
    def binding_wire(self) -> str:
        return (f"{_PLUGIN_SCOPE}:{self.channel}:section={self.section}:slot={self.slot}:child=0:offset=0:limit=1:"
                f"parameter_id={self.parameter_id}")

    @property
    def wire(self) -> str:
        return f"{self.binding_wire}:load_receipt=0:{self.project.wire}"

    def verify_instance(self, session: MailboxSession) -> None:
        from .batch_scope import fresh_reads
        with fresh_reads():
            _, context = _parameter_page(session, self.project, self.channel, self.slot, 0, 1, section=self.section)
        if context["node_identity_token"] != self.node or context["controller_identity_token"] != self.controller:
            raise BridgeError("The plugin instance changed. Refresh plugins_read_slots.")


@dataclass(frozen=True)
class _PluginLane:
    scope: _PluginScope
    ref: str
    descriptor: str
    frame: str
    points: tuple[_Point, ...]
    owner: str | None = None
    collection: str | None = None
    codec: PluginCodec = None

    @property
    def id(self) -> str:
        return f"{self.scope.plugin_id}.parameter.{self.scope.parameter_id}.{self.ref}"

    @property
    def revision(self) -> str:
        return sha256(f"{self.id}:{self.descriptor}:{self.frame}".encode("ascii")).hexdigest()

    @property
    def editable(self) -> bool:
        return all(point.property_store == "0" for point in self.points)


def _plugin_scope(project: Project, plugin_id: str, parameter_id: int) -> _PluginScope:
    if type(parameter_id) is not int or not 0 <= parameter_id <= 0xFFFFFFFF:
        raise ValueError("Use a ParamID from the current plugin parameter listing.")
    # Insert ids (<channel>.insert.<slot>.<node>.<controller>) and instrument ids
    # (<channel>.instrument.0.<node>.<controller>) from plugins_read_slots.
    channel, section, slot, node, controller = _parameter_address(project, plugin_id)
    return _PluginScope(project, plugin_id, parameter_id, channel, slot, node, controller, section)


def _f32(value: float) -> float:
    return unpack(">f", pack(">f", value))[0]


def _stepped_row_ok(row: dict, normalized: float, native: float, codec: tuple[int, float, float]) -> bool:
    steps, low, high = codec
    k = row.get("step_index")
    # PPX prints native floats with 9 significant digits. Restore the binary32
    # endpoints before comparing them. A missing formatter string is not a bad step.
    return (type(k) is int and 0 <= k <= steps and low <= _f32(native) <= high
            and abs(normalized - k / steps) <= min(1e-6, .25 / steps)
            and abs(_f32(native) - _step_native_value(k, codec)) <= 1e-4 * max(1.0, high - low)
            and (row.get("display_text") is None or isinstance(row.get("display_text"), str)))


def _plugin_rows(raw: object, codec: PluginCodec = None) -> tuple[_Point, ...] | None:
    if not isinstance(raw, list):
        return None
    rows = []
    for index, row in enumerate(raw):
        if not isinstance(row, dict):
            return None
        normalized, native = _number(row.get("SDK_normalized")), _float32(row.get("native_float_value"))
        if normalized is None or not 0 <= normalized <= 1 or native is None:
            return None
        if codec is not None:
            if not _stepped_row_ok(row, normalized, native, codec):
                return None
            played = normalized  # a stepped lane plays step k = k/N of the parameter
        elif not 0 <= native <= 32767 or normalized != _f32(_f32(native) / 32767):
            return None
        else:
            played = min(native, 1.0)
        store = row.get("property_store")
        rows.append(row | {"index_observation": index, "context_scalar_time": row.get("project_seconds"),
                           # played value: the stored event value, which Cubase clamps to 0..1 at playback
                           "linear_gain": played, "native_flags_field30": row.get("native_flags"),
                           "generic_property_store_token": store, "generic_property_contents_verified": store == "0"})
    points = _rows(rows)
    if points is None:
        return None
    observed = []
    for point, row in zip(points, rows, strict=True):
        shape = row.get("curve_shape")
        if shape is not None and (shape not in ("linear", "step", "bezier") or
                                  point.shape != (2 if shape == "bezier" else 1)):
            return None
        observed.append(replace(point, curve_shape=shape, step_index=row.get("step_index") if codec else None,
                                display_text=row.get("display_text") if codec else None))
    return tuple(observed)


def _lane_codec(reply: dict, project: object) -> tuple[bool, PluginCodec]:
    """(domain accepted, codec) of a lane read: continuous always; stepped on build 53+ with a usable measured range."""
    domain = reply.get("native_value_domain")
    if domain == _PLUGIN_VALUE_DOMAIN:
        return True, None
    from .midi_caps import engine53
    steps, low, high = reply.get("step_count"), _number(reply.get("native_min")), _number(reply.get("native_max"))
    if (domain == _PLUGIN_STEPPED_DOMAIN and engine53(project) and type(steps) is int and steps > 0
            and low is not None and high is not None and low < high):
        try:
            lo, hi = _f32(low), _f32(high)
            if lo < hi and isfinite(_f32(hi - lo)):
                return True, (steps, lo, hi)
        except OverflowError:
            pass
    return False, None


def _read_plugin_lane(session: MailboxSession, scope: _PluginScope) -> _PluginLane:
    from .batch_scope import fresh_reads
    with fresh_reads():
        scope.verify_instance(session)
        reply = session.call(f"{_PLUGIN_READ}:{scope.wire}")
    ref, descriptor, frame = (reply.get(key) for key in ("lane_generic", "descriptor_canonical", "expected_frame"))
    domain_ok, codec = _lane_codec(reply, scope.project)
    points = _plugin_rows(reply.get("points"), codec)
    flags = ("ok", "read_only", "complete", "two_complete_frames_identical", "existing_lane_only")
    if (not all(reply.get(flag) is True for flag in flags)
            or reply.get("pid") != scope.project.pid or reply.get("thread") != scope.project.thread
            or reply.get("section") != scope.section or reply.get("slot") != scope.slot or reply.get("child") != 0
            or reply.get("time_unit") != _PLUGIN_TIME_UNIT or reply.get("value_unit") != _PLUGIN_VALUE_UNIT
            or not domain_ok
            or not all(_token(key) for key in (ref, descriptor, frame)) or points is None):
        error = reply.get("error")
        detail = f" ({error})" if isinstance(error, str) and error else ""
        raise BridgeError(f"Cubase could not verify an existing continuous plugin automation lane{detail}.",
                          request_id=reply.get("id"))
    owner, collection = None, None
    inline_verified = (reply.get("node_identity") == scope.node
                       and reply.get("controller_identity") == scope.controller)
    if (reply.get("node_identity") is not None or reply.get("controller_identity") is not None) and not inline_verified:
        raise BridgeError("The plugin instance changed. Refresh plugins_read_slots.", request_id=reply.get("id"))
    if scope.project.supports(_PLUGIN_CURVE):
        owner, collection = (reply.get(key) for key in ("owner_identity", "collection_identity"))
        if (not all(_token(value) for value in (owner, collection))
                or not inline_verified
                or type(reply.get("parameter_id")) is not int or reply["parameter_id"] != scope.parameter_id):
            raise BridgeError("Cubase could not join the plugin automation lane to its exact plugin and collection.",
                              request_id=reply.get("id"))
    if not inline_verified:
        scope.verify_instance(session)
    return _PluginLane(scope, ref, descriptor, frame, points, owner, collection, codec)


def _public_plugin_point(point: _Point) -> PluginAutomationPoint:
    result: PluginAutomationPoint = {"id": point.id, "project_seconds": point.time, "normalized": point.linear_gain,
                                     "shape_kind": point.shape, "shape_parameters": point.xyw}
    if point.project_tick is not None:
        result["project_tick"] = point.project_tick
    if point.curve_shape is not None:
        result["curve_shape"] = point.curve_shape
    if point.step_index is not None:
        result["step_index"] = point.step_index  # type: ignore[typeddict-unknown-key]
        result["option"] = point.display_text  # type: ignore[typeddict-unknown-key]
    if point.native > 1.0 and point.step_index is None:
        # Written by an older bridge client as normalized*32767: Cubase plays it as 1.0. Rewrite it with edit_point.
        result["stored_value_out_of_range"] = point.native
    return result


def read_plugin_automation_points(session: MailboxSession, project: Project, plugin_id: str,
                                  parameter_id: int) -> PluginAutomationLane:
    """Read points from a qualified existing continuous plugin automation lane."""
    lane = _read_plugin_lane(session, _plugin_scope(project, plugin_id, parameter_id))
    result: PluginAutomationLane = {
        "plugin_id": plugin_id, "parameter_id": parameter_id, "lane_id": lane.id, "revision": lane.revision,
        "editable": lane.editable, "time_unit": _PLUGIN_TIME_UNIT, "value_unit": _PLUGIN_VALUE_UNIT,
        "points": [_public_plugin_point(point) for point in lane.points]}
    legacy = [point.id for point in lane.points if point.native > 1.0 and point.step_index is None]
    if lane.codec is not None:
        result["steps"] = lane.codec[0] + 1  # type: ignore[typeddict-unknown-key]
    if legacy:
        result["repair_hint"] = (
            f"{len(legacy)} point(s) {legacy[:8]} hold a value above 1 (written by an older bridge client as "
            "normalized*32767) and play as 1.0. Use automation_edit(target='plugin_parameter', "
            "action='edit_points', edits=[{'point_id': ..., 'normalized': ...}, ...]) with intended 0..1 values "
            "for the lane. For one point use action='edit_point'.")
    return result


_PLUGIN_INVENTORY = "inspect_plugin_automation_lanes"
_INVENTORY_PAGE = 256
_LANE_STATES = frozenset({"present", "absent", "not_automatable", "owner_key_unavailable", "unreadable"})


class AutomatedPluginParameter(TypedDict):
    parameter_id: int
    title: str | None
    point_count: int | None
    writer_eligible: bool


class PluginAutomationInventory(TypedDict):
    plugin_id: str
    section: Literal["Inserts", "Instrument", "Strips"]
    parameter_count: int
    automated_parameters: list[AutomatedPluginParameter]
    lanes_not_checkable: int
    request_ids: list[str]


def read_plugin_automation_rows(session: MailboxSession, project: Project, plugin_id: str,
                                indices: dict[int, int]) -> list[AutomatedPluginParameter] | None:
    """Read adjacent requested indices in the same native page. Do not scan gaps.

    Every requested ID is checked at its expected SDK index. An unstable or
    incomplete packet returns None so callers can use the full lane inventory.
    """
    if not project.supports(_PLUGIN_INVENTORY) or not indices:
        return None
    native, section, slot, node, controller = _parameter_address(project, plugin_id)
    if any(type(i) is not int or not 0 <= i <= 65535 for i in indices.values()):
        return None
    groups = []
    for pid, index in sorted(indices.items(), key=lambda item: item[1]):
        if not groups or len(groups[-1]) == _INVENTORY_PAGE or index != groups[-1][-1][1] + 1:
            groups.append([])
        groups[-1].append((pid, index))
    automated: list[AutomatedPluginParameter] = []
    count = None
    for group in groups:
        offset = group[0][1]
        reply = session.call(f"{_PLUGIN_INVENTORY}:{project.wire}:track_id={native}:section={section}:slot={slot}:"
                             f"offset={offset}:limit={len(group)}")
        rows, total = reply.get("rows"), reply.get("parameter_count")
        if (reply.get("ok") is not True or reply.get("read_only") is not True or reply.get("create_called") is not False
                or reply.get("pid") != project.pid or reply.get("thread") != project.thread
                or reply.get("section") != section or reply.get("slot") != slot or reply.get("offset") != offset
                or reply.get("two_complete_scans_agree") is not True or reply.get("instance_unchanged") is not True
                or reply.get("node_identity") != node or reply.get("controller_identity") != controller
                or type(total) is not int or not offset + len(group) <= total <= 65536
                or (count is not None and count != total) or not isinstance(rows, list) or len(rows) != len(group)):
            return None
        count = total
        for (parameter_id, index), row in zip(group, rows):
            if (not isinstance(row, dict) or row.get("sdk_index") != index or row.get("parameter_id") != parameter_id
                    or row.get("lane") not in _LANE_STATES or row["lane"] == "owner_key_unavailable"):
                return None
            if row["lane"] == "present":
                points = row.get("point_count")
                automated.append({
                    "parameter_id": parameter_id,
                    "title": row.get("title") if row.get("title_complete") is True and isinstance(row.get("title"), str) else None,
                    "point_count": points if type(points) is int and points >= 0 else None,
                    "writer_eligible": row.get("writer_eligible") is True,
                })
    return automated


def read_plugin_automation_lanes(session: MailboxSession, project: Project, plugin_id: str, *, checkpoint=None) -> PluginAutomationInventory:
    """Every published parameter of one Insert/Instrument plugin that already has an automation lane (read only).

    Bridge op `inspect_plugin_automation_lanes` (deploy 18) pages the SDK parameters and looks each one's lane up in
    the plugin owner's formal collection with create=false; two scans must agree per page and the instance must be
    the one named by plugin_id. `lanes_not_checkable` counts automatable parameters whose owner key is unavailable."""
    native, section, slot, node, controller = _parameter_address(project, plugin_id)
    automated: list[AutomatedPluginParameter] = []
    request_ids: list[str] = []
    unknown, offset, count = 0, 0, None
    while True:
        if checkpoint:
            checkpoint()
        reply = session.call(f"{_PLUGIN_INVENTORY}:{project.wire}:track_id={native}:section={section}:slot={slot}:"
                             f"offset={offset}:limit={_INVENTORY_PAGE}")
        request_ids.append(str(reply.get("id")))
        rows = reply.get("rows")
        total = reply.get("parameter_count")
        if (reply.get("ok") is not True or reply.get("read_only") is not True or reply.get("create_called") is not False
                or reply.get("pid") != project.pid or reply.get("thread") != project.thread
                or reply.get("section") != section or reply.get("slot") != slot or reply.get("offset") != offset
                or reply.get("two_complete_scans_agree") is not True or reply.get("instance_unchanged") is not True
                or type(total) is not int or not 0 <= total <= 65536 or (count is not None and total != count)
                or not isinstance(rows, list) or len(rows) != max(0, min(total - offset, _INVENTORY_PAGE))
                or reply.get("has_more") is not (offset + len(rows) < total)):
            error = reply.get("error")
            detail = f" ({error})" if isinstance(error, str) and error else ""
            raise BridgeError(f"Cubase could not list this plugin's automation lanes{detail}.", request_id=reply.get("id"))
        if reply.get("node_identity") != node or reply.get("controller_identity") != controller:
            raise BridgeError("The plugin instance changed. Refresh plugins_read_slots.", request_id=reply.get("id"))
        count = total
        for index, row in enumerate(rows, start=offset):
            if not isinstance(row, dict) or row.get("sdk_index") != index or row.get("lane") not in _LANE_STATES:
                raise BridgeError("Cubase returned an invalid automation lane row.", request_id=reply.get("id"))
            if row["lane"] == "owner_key_unavailable":
                unknown += 1
            if row["lane"] != "present":
                continue
            points = row.get("point_count")
            automated.append({
                "parameter_id": row["parameter_id"],
                "title": row.get("title") if row.get("title_complete") is True and isinstance(row.get("title"), str) else None,
                "point_count": points if type(points) is int and points >= 0 else None,
                "writer_eligible": row.get("writer_eligible") is True,
            })
        if not reply["has_more"]:
            break
        offset += len(rows)
    return {"plugin_id": plugin_id, "section": section, "parameter_count": count or 0, "automated_parameters": automated,
            "lanes_not_checkable": unknown, "request_ids": request_ids}


_ENSURE_PLUGIN_LANE = "ensure_plugin_parameter_automation_lane"


class EnsurePluginAutomationLaneResult(TypedDict):
    plugin_id: str
    parameter_id: int
    status: Literal["created", "already_present", "incomplete"]
    outcome: Literal["created", "already_present", "not_submitted", "unknown"]
    lane_id: str | None
    revision: str | None
    editable: bool | None
    point_count: int | None
    request_id: str | None
    creation_observation_id: str | None
    error: str | None


def _created_lane_reference(reply: dict, scope: _PluginScope) -> str | None:
    observed = reply.get("creation_observation")
    native_key = reply.get("actual_native_key")
    flags = ("changed", "create_called", "mutation_submitted", "typed_empty_lane_verified",
             "same_owner_key_lookup_verified", "all_controller_parameters_unchanged", "channel_controls_unchanged",
             "project_instance_unchanged", "native_history_unchanged")
    if (not all(reply.get(flag) is True for flag in flags)
            or reply.get("read_only") is not False or reply.get("existing_lane_present_before") is not False
            or reply.get("load_receipt_used") is not False or reply.get("native_Undo_claimed") is not False
            or reply.get("owned_delete_available") is not False or not isinstance(observed, dict)
            or observed.get("kind") != "durable_creation_observation_not_Undo_or_delete_authority"
            or type(observed.get("request_id")) is not int or observed["request_id"] != reply["id"]
            or observed.get("pid") != scope.project.pid or observed.get("project") != scope.project.root
            or not _token(observed.get("owner")) or not _token(observed.get("lane"))
            or type(native_key) is not int or not 0 <= native_key <= 0xFFFFFFFF
            or type(observed.get("key")) is not int or observed["key"] != native_key):
        return None
    return observed["lane"]


def ensure_plugin_automation_lane(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int,
                                  checkpoint: Callable[[], None] | None = None) -> EnsurePluginAutomationLaneResult:
    """Ensure the native data lane of a continuous parameter on the exact loaded Insert or Instrument plugin."""
    scope = _plugin_scope(project, plugin_id, parameter_id)
    # D151 (core/target_guard.py): a bridge that advertises plugin_target_identity_v1 compares the node/controller of
    # this plugin_id with the instance it acquires in the same dispatch that creates the lane, so the separate
    # identity read before the write (and the window after it) is not needed. Older bridge: that read stays.
    from . import target_guard
    guard = target_guard.node_controller_prefix(project, scope.node, scope.controller)
    if guard is None:
        scope.verify_instance(session)
    result: EnsurePluginAutomationLaneResult = {
        "plugin_id": plugin_id, "parameter_id": parameter_id, "status": "incomplete", "outcome": "unknown",
        "lane_id": None, "revision": None, "editable": None, "point_count": None, "request_id": None,
        "creation_observation_id": None, "error": None,
    }
    binding = scope.binding_wire if guard is None else f"{guard}:{scope.binding_wire}"
    command = f"{_ENSURE_PLUGIN_LANE}:{project.wire}:create_if_missing=1:{binding}"
    try:
        try:
            reply = session.call(command, writes=True, checkpoint=checkpoint)
        except ValueError as refused:  # the mailbox words a first-write refusal as PreWriteRefusal
            code = target_guard.refusal_code(refused) if guard is not None else None
            if code is None:
                raise
            raise target_guard.refusal_error(code, getattr(refused, "reply", None),
                                             request_id=getattr(refused, "request_id", None)) from refused
        if guard is not None and reply.get("create_called") is not True:
            # Refused before any create: the same error the identity read raised (nothing was created anywhere).
            target_guard.raise_if_refused(reply)
    except (BridgeError, OSError) as error:
        if getattr(error, "target_changed", False):
            raise
        if isinstance(error, BridgeError):
            result["request_id"] = str(error.request_id) if error.request_id is not None else None
            if error.outcome == "not_submitted":
                result["outcome"] = "not_submitted"
        result["error"] = str(error)
        return result

    result["request_id"] = str(reply["id"])
    if reply.get("ok") is not True:
        if reply.get("create_called") is False and reply.get("mutation_submitted") is False:
            result["outcome"] = "not_submitted"
        result["error"] = reply.get("error") or "Cubase did not confirm the plugin automation lane."
        return result
    if (reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or reply.get("section") != scope.section or type(reply.get("slot")) is not int or reply["slot"] != scope.slot
            or type(reply.get("SDK_parameter_id")) is not int or reply["SDK_parameter_id"] != parameter_id):
        result["error"] = "Cubase reported a different plugin location or parameter."
        return result

    created_ref = _created_lane_reference(reply, scope)
    already_present = (reply.get("read_only") is True and reply.get("existing_lane_present") is True
                       and reply.get("changed") is False and reply.get("create_called") is False
                       and reply.get("mutation_submitted") is False and reply.get("typed_lane_role_verified") is True)
    if created_ref is None and not already_present:
        result["error"] = "Cubase did not verify creation or an existing exact automation lane."
        return result
    if created_ref is not None:
        result["creation_observation_id"] = result["request_id"]
    try:
        # Bind the trace to a fresh observation of the same plugin instance and lane.
        observed = _read_plugin_lane(session, scope)
        if created_ref is not None and (observed.ref != created_ref or observed.points):
            raise BridgeError("The new automation lane did not match the recorded empty lane.")
    except (BridgeError, OSError) as error:
        if "range_not_observed" in str(error) and (created_ref is not None or already_present):
            # Live d33 C9: build 32 creates/finds the lane of a stepped (switch/choice) parameter; Cubase's verified
            # point reader takes only continuous values, so the lane exists but its points cannot be read or written here.
            outcome = "created" if created_ref is not None else "already_present"
            result.update(status=outcome, outcome=outcome, editable=False,  # type: ignore[typeddict-item]
                          note="Lane is there; this is a stepped (switch/choice) parameter and this Cubase bridge "  # type: ignore[typeddict-unknown-key]
                               "reads and writes points only on continuous parameters. Draw its points in Cubase.")
            return result
        result["error"] = str(error)
        return result

    outcome = "created" if created_ref is not None else "already_present"
    result.update(status=outcome, outcome=outcome, lane_id=observed.id, revision=observed.revision,
                  editable=observed.editable, point_count=len(observed.points))
    return result


def _plugin_projection(before: tuple[_Point, ...], after: tuple[_Point, ...], target: _Point,
                       wanted_native: float, moving: bool) -> _Point | None:
    actual = next((point for point in after if point.id == target.id), None)
    if actual is None:
        return None
    # The original APX writer verifies the detached point's canonical result.
    # Its time can differ from the requested seconds by storage quantization.
    expected = replace(target, time=actual.time if moving else target.time, native=wanted_native)
    wanted = sorted((expected if point.id == target.id else point for point in before), key=lambda point: point.time)
    if [point.stored_payload() for point in after] != [point.stored_payload() for point in wanted]:
        return None
    return actual


def _continuous_target(reply: dict, codec: PluginCodec = None) -> bool:
    """The written parameter is the lane's kind: `continuous_only` before build 53; from build 53 (stepped writes exist)
    the bridge answers continuous_only=false and states the parameter's own step_count, 0 for a continuous one and the
    lane's N for a stepped one (d54.1 A1)."""
    if codec is None and reply.get("continuous_only") is True:
        return True
    want = 0 if codec is None else codec[0]
    return reply.get("continuous_only") is False and type(reply.get("step_count")) is int and reply["step_count"] == want


def _verified_plugin_write(reply: dict, receipt: int | None, count: int = 1, *, codec: PluginCodec = None) -> bool:
    flags = ("ok", "submitted", "precommit_unchanged", "history_ownership", "effect_verified",
             "independent_fresh_readback", "receipt_preserved")
    return (receipt is not None and all(reply.get(flag) is True for flag in flags) and _continuous_target(reply, codec)
            and type(reply.get("submit_count")) is int and reply["submit_count"] == 1
            and type(reply.get("queued_edits")) is int and reply["queued_edits"] == count
            and reply.get("automation_read_write_setter_called") is False
            and reply.get("original_plugin_load_receipt_consumed") is False
            and reply.get("time_unit") == _PLUGIN_TIME_UNIT and reply.get("value_unit") == _PLUGIN_VALUE_UNIT)


# Measured live on deploy 18 (diag_c): Cubase PLAYS the value stored in a plugin automation event directly as the
# 0..1 parameter value. The bridge's PPX codec, however, takes the parameter node's 0..32767 range and stores
# SDK_normalized * 32767, so every point above 1/32767 played back as 1.0. The bridge stays unchanged: the wire
# value sent is normalized / 32767, which makes the stored (played) value equal to the requested normalized value,
# and the public `normalized` of a point is its stored value (what Cubase plays; also what a GUI-drawn point holds).
_PLUGIN_STORAGE_SPAN = 32767


def _plugin_wire_value(normalized: float, codec: PluginCodec = None) -> float:
    """Value for the bridge's SDK_normalized field so that the lane stores exactly `normalized`. A stepped lane takes
    the plain normalized value and stores step k (plugin_step)."""
    return normalized if codec is not None else normalized / _PLUGIN_STORAGE_SPAN


def _step_native_value(index: int, codec: tuple[int, float, float]) -> float:
    # Match pluginLaneStepEncode / pluginLaneContinuousEncode, including every
    # rounding boundary. e.g. 1/3 * 32767 differs by one ULP if fused in double.
    steps, low, high = codec
    low, high = _f32(low), _f32(high)
    span = _f32(high - low)
    product = _f32(_f32(index / steps) * span)
    return _f32(product + low) + 0.0


def _plugin_native_value(normalized: float, codec: PluginCodec = None) -> float:
    if codec is not None:
        return _step_native_value(plugin_step(normalized, codec[0]), codec)
    # The PPX codec multiplies the binary32 wire value by the observed 32767 span.
    return _f32(_f32(_plugin_wire_value(normalized)) * _PLUGIN_STORAGE_SPAN) + 0.0


def _plugin_command(lane: _PluginLane, rows: Sequence[str]) -> str:
    return (f"{_PLUGIN_EDIT}:{lane.scope.wire}:expected_lane={lane.ref}:expected_descriptor={lane.descriptor}:"
            f"expected_frame={lane.frame}:time_unit={_PLUGIN_TIME_UNIT}:value_unit={_PLUGIN_VALUE_UNIT}:"
            f"edits={'|'.join(rows)}")


def _plugin_row(action: int, point_id: str, seconds: float, normalized: float, codec: PluginCodec = None) -> str:
    return f"{action},{point_id},{pack('>d', seconds).hex()},{pack('>d', _plugin_wire_value(normalized, codec)).hex()}"


def _plugin_readback(session: MailboxSession, lane: _PluginLane, after: tuple[_Point, ...],
                     ticks: Sequence[Tick], seconds: Sequence[float]) -> _PluginLane:
    observed = _read_plugin_lane(session, lane.scope)
    # A successful native edit can rebind the descriptor while preserving lane identity.
    if (observed.id != lane.id or observed.owner != lane.owner or observed.collection != lane.collection
            or observed.points != after):
        raise BridgeError("The independently read plugin automation lane changed before finalization.")
    # Only times derived from a music coordinate depend on the tempo map. Always check the full native frame above.
    if len(ticks) != len(seconds) or (ticks and _map_positions(session, lane.scope.project, ticks) != list(seconds)):
        raise BridgeError("The project's musical position changed before finalization.")
    return observed


def _require_plugin_curve_scope(lane: _PluginLane) -> None:
    if (not lane.scope.project.supports(_PLUGIN_CURVE) or
            not _token(lane.owner) or not _token(lane.collection) or not lane.editable):
        raise BridgeError("The current continuous plugin automation lane does not support exact curve editing.")


def _point_mismatches(want, got) -> list[dict]:
    """Per point: what was expected after the write and what the independent re-read shows."""
    want_by = {row.id: row for row in want or ()}
    got_by = {row.id: row for row in got or ()}
    out = []
    for pid in list(want_by) + [x for x in got_by if x not in want_by]:
        a, b = want_by.get(pid), got_by.get(pid)
        if a != b:
            out.append({"point_id": pid, "expected": _public_plugin_point(a) if a else None,
                        "read_back": _public_plugin_point(b) if b else None})
    return out[:16]


def _set_plugin_curve(
    session: MailboxSession, lane: _PluginLane, point_id: str, shape: AutomationCurveShape,
    xyw: tuple[float, float, float] | None, checkpoint: Callable[[], None] | None,
) -> tuple[PluginAutomationCurveResult, _PluginLane | None]:
    scope = lane.scope
    project = scope.project
    target = next((row for row in lane.points if row.id == point_id), None)
    result: PluginAutomationCurveResult = {
        **_empty_result(None), "plugin_id": scope.plugin_id, "parameter_id": scope.parameter_id,
        "lane_id": lane.id, "point": None, "requested_shape": shape,
    }
    if target is None or target.curve_shape is None:
        result.update(outcome="not_submitted", error="The exact point or its reversible native curve could not be verified.")
        return result, None
    command = (f"{_PLUGIN_CURVE}:{scope.wire}:expected_node={scope.node}:expected_controller={scope.controller}:"
               f"expected_owner={lane.owner}:expected_collection={lane.collection}:expected_lane={lane.ref}:"
               f"expected_descriptor={lane.descriptor}:expected_frame={lane.frame}:point_id={point_id}:shape_kind={shape}")
    if xyw is not None:
        command += ":shape_xyw=" + ",".join(format(float(value), ".9g") for value in xyw)
    submitted = _submit(session, project, command, result, checkpoint)
    if submitted is None:
        return result, None
    reply, receipt = submitted
    if reply.get("ok") is not True:
        if reply.get("submitted") is False and reply.get("submit_count") == 0 and receipt is None:
            result["outcome"] = "not_submitted"
        result["error"] = reply.get("error") or "Cubase did not verify the plugin automation curve edit."
        return result, None

    shape_kind = {"ramp": "linear", "hold": "step"}.get(shape, shape)
    expected_scope = {
        "pid": project.pid, "thread": project.thread, "expected_root": project.root, "point_id": point_id,
        "section": scope.section, "slot": scope.slot, "child": 0, "parameter_id": scope.parameter_id,
        "node_identity": scope.node, "controller_identity": scope.controller, "owner_identity": lane.owner,
        "collection_identity": lane.collection, "lane_generic": lane.ref, "descriptor_before": lane.descriptor,
        "frame_before": lane.frame, "curve_shape": shape_kind,
    }
    before, after = _plugin_rows(reply.get("before_points"), lane.codec), _plugin_rows(reply.get("canonical_after_points"), lane.codec)
    no_op = (receipt is None and reply.get("receipt_id") == 0 and reply.get("receipt_preserved") is False
             and reply.get("history_ownership") is False and reply.get("no_op") is True and reply.get("submitted") is False
             and reply.get("submit_count") == 0 and reply.get("queued_edits") == 1
             and reply.get("precommit_unchanged") is True and reply.get("effect_verified") is True
             and reply.get("independent_fresh_readback") is True and after == lane.points
             and reply.get("automation_read_write_setter_called") is False)
    if (any(reply.get(key) != value for key, value in expected_scope.items()) or before != lane.points
            or after is None or not (no_op or _verified_plugin_write(reply, receipt, codec=lane.codec))):
        result["error"] = "The plugin curve reply did not match its exact native owner, history, or point frame."
        return result, None
    actual = next((row for row in after if row.id == point_id), None)
    if (actual is None or actual.curve_shape != shape_kind or
            (xyw is not None and pack(">fff", *actual.xyw) != pack(">fff", *(value or 0.0 for value in xyw))) or
            replace(actual, shape=target.shape, shape_vtable=target.shape_vtable,
                    interpolator_vtable=target.interpolator_vtable, xyw=target.xyw,
                    curve_shape=target.curve_shape) != target or
            tuple(row for row in after if row.id != point_id) != tuple(row for row in lane.points if row.id != point_id)):
        result["error"] = "The plugin curve changed an unrelated point or failed to store the requested shape."
        return result, None

    try:
        observed = _read_plugin_lane(session, scope)
    except (BridgeError, OSError) as error:
        result["error"] = str(error)
        return result, None
    if observed.id != lane.id or observed.owner != lane.owner or observed.collection != lane.collection             or observed.points != after:
        # d55 blind d9: judged by content, reported per point (a frame digest alone is not a change)
        result["error"] = "The plugin automation lane changed before its independent curve readback."
        result["point_mismatches"] = _point_mismatches(after, observed.points)
        return result, None
    if no_op and observed.revision != lane.revision:
        # live d9 (build 55): the native frame digest moved across a no-op curve edit while every point read back
        # identical - same lane, same points: the requested state holds.
        result["note"] = "Cubase re-issued the lane's frame (revision changed); every point reads back as requested."
    result.update(revision=observed.revision, point=_public_plugin_point(actual))
    if no_op:
        result.update(status="no_change", outcome="no_change")
    elif receipt is not None and _retain(session, project, receipt, result):
        result.update(status="applied", outcome="applied")
    else:
        result.update(outcome="applied_pending", error="The curve was read back, but its history receipt is still pending.")
        return result, None
    return result, observed


def edit_plugin_automation_curve(
    session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, point_id: str,
    shape: AutomationCurveShape, *, bezier_xyw: tuple[float, float, float] | None = None,
    expected_revision: str | None = None, checkpoint: Callable[[], None] | None = None,
) -> PluginAutomationCurveResult:
    validate_automation_curve(shape, bezier_xyw)
    if not _token(point_id):
        raise ValueError("Use the point ID from the current plugin automation lane.")
    lane = _read_plugin_lane(session, _plugin_scope(project, plugin_id, parameter_id))
    if expected_revision is not None and lane.revision != expected_revision:
        raise BridgeError("The plugin automation lane changed. Read the lane again before changing its curve.")
    _require_plugin_curve_scope(lane)
    result, _ = _set_plugin_curve(session, lane, point_id, shape, bezier_xyw, checkpoint)
    return result


def edit_plugin_automation_point(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int,
                                  edit: PluginAutomationPointEdit, grid: ScoreGrid | None = None,
                                  checkpoint: Callable[[], None] | None = None) -> PluginAutomationEditResult:
    """Edit one existing continuous plugin point using the original lane frame CAS."""
    scope = _plugin_scope(project, plugin_id, parameter_id)
    lane = _read_plugin_lane(session, scope)
    target = next((point for point in lane.points if point.id == edit.id), None)
    if lane.revision != edit.expected_revision or target is None:
        raise BridgeError("The plugin automation lane or point changed. Read the lane again before editing.")
    if not lane.editable:
        raise BridgeError("Cubase cannot edit the complete contents of this plugin automation lane.")
    tick, seconds = None, None
    if isinstance(edit.position, ProjectSeconds):
        seconds = edit.position.project_seconds
    elif edit.position is not None:
        tick = _position_tick(session, project, edit.position, grid)
        seconds = _map_position(session, project, tick)
    wanted_native = _plugin_native_value(edit.normalized, lane.codec) if edit.normalized is not None else target.native
    moving = seconds is not None and seconds != target.time
    changing = pack(">f", wanted_native) != pack(">f", target.native)
    result: PluginAutomationEditResult = {
        **_empty_result(tick), "plugin_id": plugin_id, "parameter_id": parameter_id, "lane_id": lane.id, "point": None,
        "requested_project_seconds": seconds, "exact_requested_seconds": None,
    }
    if not moving and not changing:
        result.update(status="no_change", outcome="no_change", revision=lane.revision, point=_public_plugin_point(target),
                      exact_requested_seconds=target.time == seconds if seconds is not None else None)
        return result
    action = 4 if moving and changing else 3 if moving else 2
    command = _plugin_command(lane, (_plugin_row(action, edit.id, seconds if moving else 0,
                                                  edit.normalized if changing else 0, lane.codec),))
    submitted = _submit(session, project, command, result, checkpoint)
    if submitted is None:
        return result
    reply, receipt = submitted
    before, after = _plugin_rows(reply.get("before_points"), lane.codec), _plugin_rows(reply.get("canonical_after_points"), lane.codec)
    no_op = (reply.get("ok") is True and reply.get("no_op") is True
             and reply.get("submitted") is False and reply.get("submit_count") == 0 and receipt is None)
    if no_op and before == lane.points and after == before:
        result.update(status="no_change", outcome="no_change", revision=lane.revision, point=_public_plugin_point(target),
                      exact_requested_seconds=target.time == seconds if seconds is not None else None)
        return result
    if not _verified_plugin_write(reply, receipt, codec=lane.codec):
        if reply.get("submitted") is False and receipt is None:
            result["outcome"] = "not_submitted"
        result["error"] = reply.get("error") or "Cubase did not verify this owned plugin automation edit."
        return result
    actual = _plugin_projection(lane.points, after, target, wanted_native, moving) if after is not None else None
    if before != lane.points or actual is None:
        result["error"] = "The owned plugin edit did not match the requested point and complete frame."
        return result
    try:
        observed = _plugin_readback(session, lane, after, (tick,) if tick is not None else (),
                                    (seconds,) if tick is not None and seconds is not None else ())
    except (BridgeError, OSError) as error:
        result["error"] = str(error)
        return result
    result.update(point=_public_plugin_point(actual), revision=observed.revision,
                  exact_requested_seconds=actual.time == seconds if seconds is not None else None)
    if _retain(session, project, receipt, result):
        result.update(status="applied", outcome="applied")
    else:
        result.update(outcome="applied_pending",
                      error="Cubase applied the plugin automation edit. Finalizing its entry is unconfirmed.")
    return result



def _plugin_values_match(before: tuple[_Point, ...], after: tuple[_Point, ...],
                         wanted: dict[str, tuple[float, int | None]]) -> bool:
    """Only the requested stored values may change. Compare native bits, not printed decimals."""
    if len(before) != len(after):
        return False
    for old, actual in zip(before, after):
        native, step = wanted.get(old.id, (old.native, old.step_index))
        expected = replace(old, native=native) if old.id in wanted else old
        if (expected.stored_payload() != actual.stored_payload()
                or expected.curve_shape != actual.curve_shape or step != actual.step_index):
            return False
    return True


def _set_plugin_values_batch(
    session: MailboxSession, lane: _PluginLane, batch: tuple[str, ...],
    rows: dict[str, str], targets: dict[str, tuple[float, int | None]],
    checkpoint: Callable[[], None] | None,
) -> tuple[dict, _PluginLane | None]:
    from .prewrite_refusals import PreWriteRefusal
    project = lane.scope.project
    state = _empty_result(None)
    command = _plugin_command(lane, [rows[pid] for pid in batch])
    try:
        submitted = _submit(session, project, command, state, checkpoint)
    except PreWriteRefusal as exc:
        state.update(outcome="not_submitted", error=exc.code, request_id=str(exc.request_id))
        return state, None
    if submitted is None:
        return state, None
    reply, receipt = submitted
    try:
        identity = {"pid": project.pid, "thread": project.thread, "section": lane.scope.section,
                    "slot": lane.scope.slot, "child": 0, "parameter_id": lane.scope.parameter_id}
        matches = all(reply.get(key, value) == value for key, value in identity.items())
        state = {**state, **{key: reply[key] for key in ("submitted", "submit_count", "queued_edits",
                 "history_ownership", "effect_verified", "independent_fresh_readback", "transaction_request_id")
                 if key in reply}, "target_matches": matches}
        if not matches or not _verified_plugin_write(reply, receipt, len(batch), codec=lane.codec):
            if (reply.get("submitted") is False and receipt is None
                    and reply.get("submit_count") in (None, 0) and reply.get("effect_verified") is not True):
                state["outcome"] = "not_submitted"
            state["error"] = reply.get("error") or "Cubase did not verify the point values."
            return state, None
        before = _plugin_rows(reply.get("before_points"), lane.codec)
        after = _plugin_rows(reply.get("canonical_after_points"), lane.codec)
        if (before != lane.points or after is None
                or not _plugin_values_match(lane.points, after, {pid: targets[pid] for pid in batch})):
            state["error"] = "Cubase did not set exactly the requested values on exactly these points."
            return state, None
        try:
            observed = _plugin_readback(session, lane, after, (), ())
        except (BridgeError, OSError) as error:
            state["error"] = str(error)
            return state, None
        if observed.codec != lane.codec or observed.revision == lane.revision:
            state["error"] = "The plugin automation range or revision did not match the edit."
            return state, None
        state["revision"] = observed.revision
        try:
            kept = _retain(session, project, receipt, state)
        except PreWriteRefusal as exc:
            state.update(retain_request_id=str(exc.request_id), error=exc.code)
            kept = False
        if kept:
            state.update(status="applied", outcome="applied")
        else:
            state.update(outcome="applied_pending",
                         error=state["error"] or "Cubase applied the values. Finalizing the history entry is unconfirmed.")
        return state, observed
    finally:
        # A transaction may already have retained the write. Never replay the write or its retain
        # if a later frame disagrees. A standalone native receipt is left untouched on failure.
        if receipt is not None:
            _PRE_RETAINED.pop((project.pid, receipt), None)


def set_plugin_automation_values(
    session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, values: dict[str, float],
    *, expected_revision: str | None = None, checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Assign distinct existing point values, carrying each verified frame into the next native request."""
    requested = {}
    for pid, value in values.items():
        normalized = _number(value)
        if normalized is None or not 0 <= normalized <= 1:
            raise ValueError(f"Use a finite normalized value from 0 to 1 for plugin point {pid!r}.")
        requested[pid] = normalized
    scope = _plugin_scope(project, plugin_id, parameter_id)
    lane = _read_plugin_lane(session, scope)
    if expected_revision is not None and lane.revision != expected_revision:
        raise BridgeError("The plugin automation lane changed. Read the lane again before changing its points.")
    known = {point.id for point in lane.points}
    missing = [pid for pid in requested if pid not in known]
    if missing:
        raise ValueError(f"Use point IDs from the current plugin automation lane. Missing: {missing!r}.")

    rows: dict[str, str] = {}
    targets: dict[str, tuple[float, int | None]] = {}
    unchanged = []
    for point in lane.points:
        if point.id not in requested:
            continue
        value = requested[point.id]
        native = _plugin_native_value(value, lane.codec)
        step = plugin_step(value, lane.codec[0]) if lane.codec else None
        # A nine-digit PPX read restores the exact stored float. Re-encoding it through
        # the /32767 wire can round one ULP away. Never move a point on an unchanged read/write.
        exact_input = lane.codec is None and _f32(value) == _f32(point.native)
        if exact_input or (pack(">f", native) == pack(">f", point.native) and step == point.step_index):
            unchanged.append(point.id)
            continue
        targets[point.id] = native, step
        rows[point.id] = _plugin_row(2, point.id, 0.0, value, lane.codec)
    result: dict = {"plugin_id": plugin_id, "parameter_id": parameter_id, "lane_id": lane.id, "status": "incomplete",
                    "changed_point_ids": [], "unchanged_point_ids": unchanged, "batches": [], "revision": None,
                    "undo_steps": 0, "operation_count": 0, "unconfirmed_point_ids": [], "not_attempted_point_ids": []}
    if rows and not lane.editable:
        raise BridgeError("Cubase cannot edit the complete contents of this plugin automation lane.")
    pending = dict.fromkeys(rows)
    for batch in wire_groups(list(rows), rows.__getitem__, len(_plugin_command(lane, ())),
                             points_cap(project), point_wire_bytes(project)):
        state, observed = _set_plugin_values_batch(session, lane, batch, rows, targets, checkpoint)
        result["batches"].append({**state, "point_ids": list(batch)})
        if (state.get("submitted") is True and state.get("history_ownership") is True
                and state.get("submit_count") == 1 and state.get("target_matches") is True):
            result["undo_steps"] += 1
        if observed is not None:
            lane = observed
            result["operation_count"] += 1
            result["changed_point_ids"].extend(batch)
            for pid in batch:
                del pending[pid]
        if state["status"] != "applied":
            if state["outcome"] == "unknown":
                result.update(result_unknown=True, unconfirmed_point_ids=list(batch))
                for pid in batch:
                    del pending[pid]
            result.update(error=state["error"], failed_batch_outcome=state["outcome"],
                          not_attempted_point_ids=list(pending))
            if observed is not None:
                result.update(revision=lane.revision, points=[_public_plugin_point(point) for point in lane.points])
            return result
    result.update(status="applied" if rows else "no_change", revision=lane.revision,
                  points=[_public_plugin_point(point) for point in lane.points])
    return result


_PLUGIN_EDIT_CAPACITY = 32
# Build 52.1 (9fb8660ef72a6f94, FIX-RESPONSE "Build 52.1"): the plug-in, track-gain and channel point writers take
# any point count (R91: slot vectors), but all three still read an 8 KiB wire (~200 points per call). On build 52+
# a curve goes in as few calls as that wire allows (wire_groups); older bridges keep 32 points per call.
POINT_WIRE_BYTES = 8192 - 64  # margin under the native 8,192-byte wire field
_PLUGIN_ROWS_52 = 100  # delete / set-value rows (<= ~75 B each) per call on build 52+


# Live d52 (build 52.1): the plug-in writer takes 200 points in 0.94 s, but the track-gain and channel writers cost
# ~0.1 s per point on the main thread (200 points: 19.8 s / 18.8 s UI stall; native must_optimize). Those two send at
# most 64 points per call (~6.5 s) so no single call freezes Cubase for > 10 s.
SLOW_WRITER_POINTS_52 = 64


POINT_WIRE_BYTES_53 = 16 << 20   # build 53 (B7): the point ops read the dynamic wire (native ceiling 64 MiB)


def points_cap(project: object, *, slow_writer: bool = False) -> int:
    from .midi_caps import ENGINE_ROWS, engine52, engine53
    if not engine52(project):
        return _PLUGIN_EDIT_CAPACITY
    if engine53(project):
        return ENGINE_ROWS   # B6: gain / channel writers gate once per call, not per point
    return SLOW_WRITER_POINTS_52 if slow_writer else ENGINE_ROWS


def point_wire_bytes(project: object) -> int:
    from .midi_caps import engine53
    return POINT_WIRE_BYTES_53 if engine53(project) else POINT_WIRE_BYTES


def wire_groups(items: Sequence, row_text: Callable[[object], str], overhead: int, cap: int,
                limit: int = POINT_WIRE_BYTES) -> list[tuple]:
    """Consecutive groups of at most `cap` items whose '|'-joined rows plus `overhead` stay within `limit` bytes."""
    groups: list[tuple] = []
    group: list = []
    size = overhead
    for item in items:
        n = len(row_text(item)) + (1 if group else 0)
        if group and (size + n > limit or len(group) >= cap):
            groups.append(tuple(group))
            group, size, n = [], overhead, len(row_text(item))
        group.append(item)
        size += n
    if group:
        groups.append(tuple(group))
    return groups


def _plugin_capacity(project: object) -> int:
    """Rows per plug-in delete / set-value call: 32 up to build 51, 100 on build 52+ (8 KiB wire)."""
    from .midi_caps import engine52
    return _PLUGIN_ROWS_52 if engine52(project) else _PLUGIN_EDIT_CAPACITY


class DeletePluginAutomationPointsResult(TypedDict):
    lane_id: str
    revision: str
    deleted_point_ids: list[str]
    retain_request_ids: list[str]
    status: Literal["applied", "incomplete"]
    failed_batch: NotRequired[_EditOutcome]
    unfinalized_point_ids: NotRequired[list[str]]


def _delete_plugin_batch(
    session: MailboxSession, lane: _PluginLane, batch: tuple[str, ...], checkpoint: Callable[[], None] | None,
) -> tuple[_EditOutcome, _PluginLane | None]:
    state = _empty_result(None)
    project = lane.scope.project
    targets = set(batch)
    expected = tuple(point for point in lane.points if point.id not in targets)
    command = _plugin_command(lane, [_plugin_row(5, point_id, 0.0, 0.0, lane.codec) for point_id in batch])
    submitted = _submit(session, project, command, state, checkpoint)
    if submitted is None:
        return state, None
    reply, receipt = submitted
    if not _verified_plugin_write(reply, receipt, len(batch), codec=lane.codec):
        if reply.get("submitted") is False and receipt is None:
            state["outcome"] = "not_submitted"
        state["error"] = reply.get("error") or "Cubase did not verify the point deletion."
        return state, None
    before = _plugin_rows(reply.get("before_points"), lane.codec)
    after = _plugin_rows(reply.get("canonical_after_points"), lane.codec)
    if before != lane.points or after != expected:
        state["error"] = "Cubase did not verify removal of the requested points and preservation of other points."
        return state, None
    try:
        observed = _plugin_readback(session, lane, expected, (), ())
    except (BridgeError, OSError) as error:
        state["error"] = str(error)
        return state, None
    state["revision"] = observed.revision
    if _retain(session, project, receipt, state):
        state.update(status="applied", outcome="applied")
    else:
        state.update(outcome="applied_pending", error="Cubase verified deletion. Finalization is unconfirmed.")
    return state, observed


def delete_plugin_automation_points(
    session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, point_ids: list[str],
    *, expected_revision: str | None = None, checkpoint: Callable[[], None] | None = None,
) -> DeletePluginAutomationPointsResult:
    """Delete exact points from a continuous plugin automation lane."""
    if not point_ids or len(set(point_ids)) != len(point_ids) or any(not _TOKEN.fullmatch(id_) for id_ in point_ids):
        raise ValueError("Provide unique point IDs from automation_read.")
    lane = _read_plugin_lane(session, _plugin_scope(project, plugin_id, parameter_id))
    if (expected_revision is not None and lane.revision != expected_revision
            or not set(point_ids).issubset(point.id for point in lane.points)):
        raise BridgeError("The plugin automation lane or points changed. Read the lane again before deleting.")
    if not lane.editable:
        raise BridgeError("Cubase cannot edit the complete contents of this plugin automation lane.")

    result: DeletePluginAutomationPointsResult = {
        "lane_id": lane.id, "revision": lane.revision, "deleted_point_ids": [],
        "retain_request_ids": [], "status": "applied",
    }
    for batch in batched(point_ids, _plugin_capacity(project)):
        state, observed = _delete_plugin_batch(session, lane, batch, checkpoint)
        if observed is not None:
            lane = observed
            result["revision"] = lane.revision
        if state["outcome"] != "applied":
            result.update(status="incomplete", failed_batch=state)
            if state["outcome"] == "applied_pending":
                result["unfinalized_point_ids"] = list(batch)
            break
        result["deleted_point_ids"].extend(batch)
        result["retain_request_ids"].append(state["retain_request_id"])
    return result


class PluginAutomationPointInsert(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)

    position: ProjectPosition = Field(description="Project position for the new automation point.")
    normalized: float = Field(ge=0, le=1, allow_inf_nan=False,
                              description="Value in the plugin SDK's normalized 0 to 1 domain.")
    curve_shape: AutomationCurveShape | None = None
    bezier_xyw: tuple[float, float, float] | None = None

    @model_validator(mode="after")
    def validate_curve(self):
        if self.curve_shape is not None or self.bezier_xyw is not None:
            validate_automation_curve(self.curve_shape, self.bezier_xyw)
        return self


class AddedPluginAutomationPoint(PluginAutomationPoint):
    requested_project_tick: Tick | None
    requested_project_seconds: float
    exact_requested_seconds: bool


class PluginAutomationInsertBatch(TypedDict):
    insert_request_id: str
    receipt_id: str
    retain_request_id: str
    point_count: int


class PendingPluginAutomationInsert(TypedDict):
    insert_request_id: str
    receipt_id: str
    retain_request_id: str | None
    revision: str
    points: list[AddedPluginAutomationPoint]


class AddPluginAutomationPointsResult(TypedDict):
    plugin_id: str
    parameter_id: int
    lane_id: str
    status: Literal["applied", "incomplete"]
    revision: str
    added: list[AddedPluginAutomationPoint]
    operation_count: int
    batches: list[PluginAutomationInsertBatch]
    failed_batch_outcome: NotRequired[str]
    error: NotRequired[str]
    request_id: NotRequired[str | None]
    receipt_id: NotRequired[str | None]
    pending_batch: NotRequired[PendingPluginAutomationInsert]
    curves_applied: NotRequired[list[PluginAutomationCurveResult]]


@dataclass(frozen=True)
class _PluginInsert:
    tick: Tick | None       # None for explicit seconds: there is no musical request to re-map
    seconds: float | None   # None: sent as '<tick>t' (build 53 B8) and verified by the row's project_tick
    normalized: float

    @property
    def order(self) -> float:
        return float(self.tick) if self.seconds is None else self.seconds


def _tick_wire(project: object, ticks: Sequence[Tick]) -> bool:
    from .midi_caps import engine53
    return engine53(project) and all(float(tick) >= 0 and float(tick).is_integer() for tick in ticks)


def _plugin_insert_row(item: _PluginInsert, codec: PluginCodec) -> str:
    if item.seconds is not None:
        return _plugin_row(1, "0", item.seconds, item.normalized, codec)
    return f"1,0,{int(item.tick)}t,{pack('>d', _plugin_wire_value(item.normalized, codec)).hex()}"


def _added_points(lane: _PluginLane, after: tuple[_Point, ...],
                  ordered: list[tuple[int, _PluginInsert]]) -> list[AddedPluginAutomationPoint] | None:
    old_ids = {point.id for point in lane.points}
    preserved = tuple(point for point in after if point.id in old_ids)
    fresh = [point for point in after if point.id not in old_ids]
    if preserved != lane.points or len(fresh) != len(ordered):
        return None
    witnessed = {}
    for point, (index, requested) in zip(fresh, ordered):
        # PPX checks every detached point's actual canonical time and shape in order.
        if point.property_store != "0":
            return None
        if lane.codec is not None:
            if point.step_index != plugin_step(requested.normalized, lane.codec[0]):  # rows were checked by _plugin_rows
                return None
        elif pack(">f", point.native) != pack(">f", _plugin_native_value(requested.normalized, lane.codec)):
            return None
        if requested.seconds is None:
            if point.project_tick != int(requested.tick):
                return None
            exact = True  # the bridge wrote the exact canonical seconds of that tick
        else:
            exact = point.time == requested.seconds
        added: AddedPluginAutomationPoint = {
            **_public_plugin_point(point), "requested_project_tick": requested.tick,
            "requested_project_seconds": point.time if requested.seconds is None else requested.seconds,
            "exact_requested_seconds": exact,
        }
        witnessed[index] = added
    return [witnessed[index] for index in range(len(ordered))]


def _insert_plugin_batch(session: MailboxSession, lane: _PluginLane, batch: tuple[_PluginInsert, ...],
                         checkpoint: Callable[[], None] | None
                         ) -> tuple[_EditOutcome, _PluginLane | None, list[AddedPluginAutomationPoint]]:
    project = lane.scope.project
    # Match the native stable time ordering, including writes that share a canonical time.
    ordered = sorted(enumerate(batch), key=lambda item: item[1].order)
    rows = [_plugin_insert_row(item, lane.codec) for _, item in ordered]
    state = _empty_result(None)
    submitted = _submit(session, project, _plugin_command(lane, rows), state, checkpoint)
    if submitted is None:
        return state, None, []
    reply, receipt = submitted
    if not _verified_plugin_write(reply, receipt, len(batch), codec=lane.codec):
        if (reply.get("submitted") is False and receipt is None
                and reply.get("submit_count") in (None, 0) and reply.get("effect_verified") is not True):
            state["outcome"] = "not_submitted"
        state["error"] = reply.get("error") or "Cubase could not verify this plugin automation batch."
        return state, None, []
    before, after = _plugin_rows(reply.get("before_points"), lane.codec), _plugin_rows(reply.get("canonical_after_points"), lane.codec)
    added = _added_points(lane, after, ordered) if after is not None and before == lane.points else None
    if added is None:
        state["error"] = "The owned plugin automation effect did not preserve the original lane and requested values."
        return state, None, []
    try:
        mapped = [item for item in batch if item.tick is not None and item.seconds is not None]
        observed = _plugin_readback(session, lane, after, [item.tick for item in mapped],
                                    [item.seconds for item in mapped])
    except (BridgeError, OSError) as error:
        state["error"] = str(error)
        return state, None, []
    state["revision"] = observed.revision
    if _retain(session, project, receipt, state):
        state.update(status="applied", outcome="applied")
    else:
        state.update(outcome="applied_pending",
                     error="Cubase added the automation points. Finalizing that history entry is unconfirmed.")
    return state, observed, added


def add_plugin_automation_points(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int,
                                 expected_revision: str, points: list[PluginAutomationPointInsert],
                                 grid: ScoreGrid | None = None,
                                 checkpoint: Callable[[], None] | None = None) -> AddPluginAutomationPointsResult:
    """Add points to an exact existing plugin lane, including a verified empty lane."""
    if not points:
        raise ValueError("Provide at least one automation point to add.")
    scope = _plugin_scope(project, plugin_id, parameter_id)
    lane = _read_plugin_lane(session, scope)
    if lane.revision != expected_revision:
        raise BridgeError("The plugin automation lane changed. Read it again before adding points.")
    if not lane.editable:
        raise BridgeError("Cubase cannot edit the complete contents of this plugin automation lane.")
    if grid is None and any(isinstance(point.position, Position) for point in points):
        grid = _qualified_grid(session, project)
    ticks, times = _position_times([point.position for point in points], grid,
                                   lambda values: _map_positions(session, project, values), tick_project=project)
    # On B8 a pure tick write needs no coordinate query. A mixed batch uses one common seconds axis, even for ties.
    if any(point.curve_shape is not None for point in points):
        _require_plugin_curve_scope(lane)
        keys = ticks if times is None else times
        counts = Counter(keys)
        if any(point.curve_shape is not None and counts[key] != 1
               for point, key in zip(points, keys, strict=True)):
            raise ValueError("Each curved automation point requires a unique requested position.")
    planned = [_PluginInsert(tick, None if times is None else times[i], point.normalized)
               for i, (tick, point) in enumerate(zip(ticks, points, strict=True))]
    result: AddPluginAutomationPointsResult = {
        "plugin_id": plugin_id, "parameter_id": parameter_id, "lane_id": lane.id, "status": "applied",
        "revision": lane.revision, "added": [], "operation_count": 0, "batches": [],
    }
    for batch in wire_groups(planned, lambda it: _plugin_insert_row(it, lane.codec), 0,
                             points_cap(project), point_wire_bytes(project)):
        offset = len(result["added"])
        inputs = points[offset:offset + len(batch)]
        state, observed, added = _insert_plugin_batch(session, lane, batch, checkpoint)
        if state["outcome"] != "applied":
            result.update(status="incomplete", failed_batch_outcome=state["outcome"],
                          error=state["error"] or "Cubase could not complete this automation batch.",
                          request_id=state["request_id"], receipt_id=state["receipt_id"])
            if state["outcome"] == "applied_pending":
                result["pending_batch"] = {"insert_request_id": state["request_id"], "receipt_id": state["receipt_id"],
                                           "retain_request_id": state["retain_request_id"],
                                           "revision": state["revision"], "points": added}
            break
        lane = observed
        result["revision"] = lane.revision
        result["added"].extend(added)
        result["operation_count"] += 1
        result["batches"].append({"insert_request_id": state["request_id"], "receipt_id": state["receipt_id"],
                                  "retain_request_id": state["retain_request_id"], "point_count": len(added)})
        curved = [(point, inserted) for point, inserted in zip(inputs, added, strict=True)
                  if point.curve_shape is not None]
        # PPX already proved IDs and values in an independent frame. Verify shifted times against
        # the project mapper in one read and shape by the inserted ID, never by time proximity.
        shifted = [added_point for _, added_point in curved if added_point["exact_requested_seconds"] is not True]
        canonical_counts = Counter(p.time for p in lane.points) if shifted else {}
        try:
            verified = verified_automation_times(session, project, [
                (p["requested_project_seconds"], p["project_seconds"], p.get("project_tick")) for p in shifted])
        except (BridgeError, OSError) as exc:
            result.update(status="incomplete", failed_batch_outcome="curve_not_submitted",
                          error=f"Points added, but the project time map was not confirmed: {exc}")
            break
        if (any(inserted.get("curve_shape") is None for _, inserted in curved)
                or not verified or any(canonical_counts.get(p["project_seconds"]) != 1 for p in shifted)):
            result.update(status="incomplete", failed_batch_outcome="curve_not_submitted",
                          error="Cubase added the batch, but a new point's position or reversible curve was unconfirmed.")
            break
        for point, inserted in curved:
            assert point.curve_shape is not None
            curve, current = _set_plugin_curve(session, lane, inserted["id"], point.curve_shape, point.bezier_xyw, checkpoint)
            result.setdefault("curves_applied", []).append(curve)
            if curve.get("point") is not None:
                inserted.update(curve["point"])
                result["revision"] = curve["revision"]
            if current is None:
                result.update(status="incomplete", failed_batch_outcome=curve["outcome"],
                              error=curve["error"] or "Cubase added the points but did not finish their curves.",
                              request_id=curve["request_id"], receipt_id=curve["receipt_id"])
                return result
            lane = current
    return result
