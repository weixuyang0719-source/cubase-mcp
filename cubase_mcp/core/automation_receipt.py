"""Public automation views. No I/O, request-value substitution or status decisions."""

from __future__ import annotations

from decimal import Decimal
from math import isfinite

from ..musical_notation import format_tick_position, linear_to_db, tick_literal
from .music import ScoreGrid


def _finite(value) -> bool:
    try:
        return type(value) in (int, float) and isfinite(value)
    except OverflowError:
        # A diagnostic coming back after a write must not turn into a formatting failure.
        return False


def _bbt(row: dict, grid: ScoreGrid | None) -> str | None:
    tick = row.get("project_tick")
    if grid is not None and _finite(tick) and tick >= 0:
        return format_tick_position(grid, tick)["formatted"]
    return None


def annotate_positions(result: dict, grid: ScoreGrid | None) -> dict:
    """Reuse the grid already used by this edit. Never mutate a shared bridge row."""
    if grid is not None and isinstance(result.get("points"), list):
        result["points"] = [
            {**row, "position": position}
            if isinstance(row, dict) and "position" not in row and (position := _bbt(row, grid))
            else row
            for row in result["points"]
        ]
    return result


_INTERNAL = frozenset({
    "index_observation", "native_flags_field30", "generic_property_store_token",
    "shape_vtable", "interpolator_vtable",
})


def _point(raw: dict, lane: dict, grid: ScoreGrid | None) -> dict:
    # Keep unrecognized fields, including future warnings and plugin display/step metadata.
    row = {k: v for k, v in raw.items() if k not in _INTERNAL}
    if row.get("generic_property_contents_verified") is True:
        del row["generic_property_contents_verified"]
    key = lane.get("parameter_key")
    gain = row.get("linear_gain")
    native = row.get("native_float_value")
    # Raw fader storage is NOT linear gain. Old snapshots sometimes lack the conversion.
    if key not in ("pan", "mute") and _finite(gain) and gain >= 0:
        if "db" not in row:
            row["db"] = linear_to_db(gain)
        row.pop("native_float_value", None)
    elif key in ("pan", "mute") and _finite(native):
        unit = "pan_normalized" if key == "pan" else "mute_binary"
        if (lane.get("value_unit") == unit or
                ("value_unit" not in lane and lane.get("status") in ("applied", "no_change"))):
            if 0 <= native <= 1 and (key == "pan" or native in (0, 1)):
                row.setdefault("normalized", native)
                if row["normalized"] == native:
                    row.pop("native_float_value")

    sec = row.get("context_scalar_time")
    if _finite(sec):
        # Channel mutations use the canonical-seconds wire. Never relabel an unqualified
        # read or a failed write's arbitrary scalar as a project position.
        if lane.get("time_unit") in ("project_canonical_seconds", "project_seconds") or (
            "time_unit" not in lane and key and lane.get("status") in ("applied", "no_change")
            and lane.get("frame") and lane.get("channel_id")
        ):
            row.setdefault("project_seconds", sec)
        if row.get("project_seconds") == sec:
            del row["context_scalar_time"]
    seconds = row.get("project_seconds")
    tick = row.get("project_tick")
    if "position" not in row:
        if _finite(tick) and tick >= 0:
            row["position"] = _bbt(row, grid) or tick_literal(tick)
        elif _finite(seconds) and seconds >= 0:
            row["position"] = f"{Decimal(str(seconds)):f}s"
    elif row.get("position") and isinstance(row.get("at"), dict) and row["at"].get("bbt") == row["position"]:
        # Keep the documented at object, exact_position, project_seconds and project_tick.
        for k in ("bar", "beat", "tick"):
            row.pop(k, None)
    if row.get("curve_shape") in ("step", "hold", "linear", "ramp"):
        for k in ("shape_xyw", "shape_parameters"):
            if row.get(k) in (None, (0, 0, 0), [0, 0, 0]):
                row.pop(k, None)
    if row.get("curve_shape") is not None:
        row.pop("shape_kind", None)
    return row


def _curve(raw: dict, lane: dict, grid: ScoreGrid | None) -> dict:
    # A later curve can fail after earlier changes. Keep each result, ID and outcome.
    curve = dict(raw)
    for k in ("channel_id", "parameter_key", "send_number", "plugin_id", "parameter_id", "lane_id", "frame"):
        if k in lane and curve.get(k) == lane[k]:
            curve.pop(k, None)
    if isinstance(curve.get("point"), dict):
        curve["point"] = _point(curve["point"], lane, grid)
    if curve.get("shape_kind") == curve.get("curve_shape"):
        curve.pop("shape_kind", None)
    if curve.get("shape_xyw") is None:
        curve.pop("shape_xyw", None)
    return curve


def automation_receipt(result: dict, *, detail: bool = False, grid: ScoreGrid | None = None) -> dict:
    """Compact only known automation payloads, after receipt handling and readback.

    detail=True returns the original result, including all native diagnostics.
    Geometry, identity and concurrency fields are kept at their original precision.
    """
    if detail or not isinstance(result, dict):
        return result
    out = dict(result)
    # Only remove a redundant zero-based lane index. Surface contradictions.
    if type(out.get("send_number")) is int and out.get("send_slot") == out["send_number"] - 1:
        del out["send_slot"]
    if isinstance(result.get("points"), list):
        for k in ("formal_symbol", "formal_native_key", "owner"):
            out.pop(k, None)
        if not out.get("points_error"):
            out.pop("points_error", None)
    for key in ("points", "added"):
        if isinstance(result.get(key), list):
            out[key] = [_point(p, result, grid) if isinstance(p, dict) else p for p in result[key]]
    if isinstance(result.get("point"), dict):
        out["point"] = _point(result["point"], result, grid)
    if isinstance(result.get("curves_applied"), list):
        out["curves_applied"] = [
            _curve(c, result, grid) if isinstance(c, dict) else c for c in result["curves_applied"]
        ]
    return out
