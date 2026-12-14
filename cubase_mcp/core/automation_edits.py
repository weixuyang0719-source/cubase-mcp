"""Value-only edits and compact readback for an existing automation lane."""
from __future__ import annotations

from typing import Literal

from pydantic import BaseModel, ConfigDict, Field, model_validator

from ..musical_notation import linear_to_db


class AutomationValueEdit(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False, json_schema_extra={
        "anyOf": [{"required": ["point_id"]}, {"required": ["id"]}]})

    point_id: str | None = None
    id: str | None = None
    db: float | Literal["negative_infinity"] | None = None
    linear_gain: float | None = Field(default=None, ge=0)
    normalized: float | None = Field(default=None, ge=0, le=1)
    option: str | None = None

    @model_validator(mode="after")
    def _resolve_id(self):
        if self.id is not None and self.point_id is not None and self.id != self.point_id:
            raise ValueError("id and point_id refer to different automation points.")
        if self.point_id is None:
            self.point_id = self.id
        if not self.point_id:
            raise ValueError("Supply point_id or id from automation_read.")
        return self


def value_edits(edits, kind: str, resolve_gain, validate_normalized):
    """Resolve every scalar before the first write. Text is resolved once per distinct display."""
    if not edits:
        raise ValueError("edit_points requires edits=[{'point_id': ..., 'db': ...}, ...] from automation_read.")
    values: dict[str, float | str] = {}
    for entry in edits:
        item = entry if isinstance(entry, AutomationValueEdit) else AutomationValueEdit.model_validate(entry)
        pid = item.point_id
        gain = item.db is not None or item.linear_gain is not None
        if kind == "plugin_parameter":
            if gain or (item.option is None) == (item.normalized is None):
                raise ValueError(f"Point {pid}: supply normalized (0..1) or an exact plug-in option/display value.")
            value = item.normalized if item.option is None else item.option
        elif kind in ("pan", "mute"):
            if gain or item.option is not None or item.normalized is None:
                raise ValueError(f"Point {pid}: {kind} needs normalized (pan 0..1, mute 0 or 1).")
            validate_normalized(kind, item.normalized)
            value = item.normalized
        else:
            if not gain or item.option is not None or item.normalized is not None:
                raise ValueError(f"Point {pid}: volume and send levels need db or linear_gain.")
            value = resolve_gain(item.db, item.linear_gain)
        if pid in values and values[pid] != value:
            raise ValueError(f"Conflicting edits for point {pid}. Supply one target value per point.")
        values[pid] = value
    return values


def point_receipt(result: dict, requested: dict, kind: str) -> dict:
    """Report only requested rows from the writer's verified frame, never echo input as observed."""
    out = dict(result)
    rows = out.pop("points", None) or []
    by_id = {row.get("point_id", row.get("id")): row for row in rows}
    points = []
    for pid in requested:
        row = by_id.get(pid)
        if row is None:
            continue
        point = {k: row[k] for k in ("project_tick", "project_seconds", "curve_shape", "shape_kind",
                                      "shape_parameters", "normalized", "option", "step_index",
                                      "stored_value_out_of_range") if k in row}
        point["point_id"] = point["id"] = pid
        if "shape_xyw" in row:
            point.setdefault("shape_parameters", row["shape_xyw"])
        if "project_seconds" not in point and "context_scalar_time" in row:
            point["project_seconds"] = row["context_scalar_time"]
        if kind in ("pan", "mute"):
            if "native_float_value" in row:
                point["normalized"] = row["native_float_value"]
        elif kind != "plugin_parameter":
            gain = row.get("linear_gain")
            if type(gain) in (int, float) and gain >= 0:
                point.update(linear_gain=gain, db=linear_to_db(gain))
        points.append(point)
    out.update(points=points, requested_count=len(requested),
               changed_count=len(out.get("changed_point_ids") or []))
    if out.get("status") in ("applied", "no_change"):
        key = "normalized" if kind in ("plugin_parameter", "pan", "mute") else "linear_gain"
        seen = {row["point_id"] for row in points if type(row.get(key)) in (int, float)}
        if len(seen) != len(requested):
            out.update(status="incomplete", unconfirmed_point_ids=[p for p in requested if p not in seen],
                       error="Incomplete value readback. Read the lane before any further edit.")
    batches = out.get("batches", [])
    if len(batches) == 1 and batches[0].get("request_id") is not None:
        out.setdefault("request_id", batches[0]["request_id"])
    return out
