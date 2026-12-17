"""Translate Wire performance time to MCP points. Never invoke operations from a saved file."""

import json
import math
from pathlib import Path


def _num(value):
    if type(value) not in (float, int) or not math.isfinite(value):
        raise ValueError("Expected a finite number")
    return value


def _id(v):
    if type(v) is not int or v < 0:
        raise ValueError("Give an integer parameter_id")
    return v


def _points(path, origin, project_ppq, grid):
    points = []
    for p in path["points"]:
        local = _num(p["position"]["project_tick"] if "position" in p else p["project_tick"])
        t = _num(origin + (local * project_ppq / grid if grid != project_ppq else local))
        n = _num(p["normalized"])
        shape = p["curve_shape"]
        if shape not in ("linear", "step") or not 0 <= n <= 1:
            raise ValueError("Expected Wire linear or step points with normalized values")
        # The strict wire schema accepts this form (nested position objects are a runtime extension).
        points.append({"project_tick": t, "normalized": n, "curve_shape": shape})
    if not points:
        raise ValueError("The performance contains an empty path")
    return points


def plan(job):
    extra = set(job) - {
        "action",
        "automation_from",
        "start_tick",
        "ticks_per_quarter",
        "bindings",
        "plugin",
    }
    if extra:
        raise ValueError(
            f"automation_from reads an existing performance. Unexpected fields: {sorted(extra)}"
        )
    if not isinstance(job["automation_from"], str) or not job["automation_from"].strip():
        raise ValueError("Give the Wire output folder or its performance.json")
    root = Path(job["automation_from"]).expanduser()
    if root.is_dir():
        root = root / "performance.json"
    if root.suffix.lower() != ".json":
        raise ValueError("Give the Wire output folder or its performance.json")
    data = json.loads(root.read_bytes())
    if not isinstance(data, dict) or not isinstance(data.get("paths"), list) or not data["paths"]:
        raise ValueError("This performance has no motion paths")
    grid = _num(data.get("ticks_per_quarter"))
    tpq = _num(job.get("ticks_per_quarter", 480))
    origin = _num(job.get("start_tick", 0))
    if min(tpq, grid) <= 0:
        raise ValueError("Use positive ticks_per_quarter")
    bindings = job.get("bindings", {})
    if not isinstance(bindings, dict):
        raise TypeError("Key bindings by node.stage, e.g. voice.nexus or room.fx")
    steps, seen, needs = [], set(), []
    for i, path in enumerate(data["paths"]):
        try:
            node = path.get("node", "voice")
            stage = path["stage"]
            if not isinstance(node, str) or not node or stage not in ("nexus", "fx"):
                raise ValueError("Expected a Wire voice or effect target")
            # Never copy files, names, bindings, tool names or arbitrary arguments
            # from disk into executable steps. Only explicit caller IDs are usable.
            role = node + "." + stage
            src = _id(path["parameter_id"])
            entry = bindings.get(role)
            if entry is None:
                if role not in needs:
                    needs.append(role)
                entry = {"plugin_id": f"<instance-{needs.index(role) + 1}>"}
            if isinstance(entry, str):
                entry = {"plugin_id": entry}
            if not isinstance(entry, dict) or set(entry) - {"plugin_id", "parameter_ids"}:
                raise ValueError(
                    f"Bind {role} to a plugin ID or an object with plugin_id and parameter_ids"
                )
            pid = entry["plugin_id"]
            if not isinstance(pid, str) or not pid.strip():
                raise ValueError("Supply the active plugin ID")
            dest = _id(entry.get("parameter_ids", {}).get(str(src), src))
            if (pid, dest) in seen:
                raise ValueError("Two paths address the same plugin and parameter")
            seen.add((pid, dest))
            args = {
                "target": "plugin_parameter",
                "action": "add_points",
                "plugin_id": pid,
                "parameter_id": dest,
                "points": _points(path, origin, tpq, grid),
            }
            steps.append({"id": f"lane_{i + 1}", "tool": "automation_edit", "args": args})
        except (TypeError, ValueError, KeyError, AttributeError, OverflowError) as exc:
            raise ValueError(f"performance path {i}: {exc}") from exc
    return {
        "status": "ok",
        "route": "automation_plan",
        "cubase_changed": False,
        "scope": "Prepared only. Pass batch to cubase_batch to validate or submit. Bind the correct plugin IDs for this project.",
        "needs": needs,
        "start_tick": origin,
        "ticks_per_quarter": tpq,
        "batch": {"steps": steps, "validate_only": bool(needs), "stop_on_error": True},
    }
