"""One time curve can drive several VST3 controls in different processors.

Tracks, DAW automation and plug-in default values are never edited here.
Times are local to the audition. Internal FX links live in the actual Snap Heap preset.
"""

from __future__ import annotations

from math import isfinite
import re

from . import synth_nexus


def _num(n):
    if isinstance(n, bool) or not isfinite(float(n)):
        raise ValueError("Use a finite number")
    return float(n)


def _norm(v):
    x = _num(v)
    if not 0 <= x <= 1:
        raise ValueError("Gesture levels and target ranges are normalized (0..1)")
    return x


def _slot(key):
    m = re.fullmatch(r"(?:macro[: ]?|m)(\d+)", key, re.I)
    return int(m[1]) if m else None


def _fx(key, obj):
    if not obj:
        raise ValueError(f"No effects for gesture fx.{key}")
    cells = obj["model"]["macros"]
    key = key.strip()
    if key.isdecimal():
        return int(key)
    i = _slot(key)
    if i is None:
        ids = [j for j, x in enumerate(cells, 1) if x["name"].casefold() == key.casefold()]
        if len(ids) > 1:
            raise ValueError(f"Ambiguous FX macro {key}. Address it by slot e.g. fx.macro:2")
        if not ids:
            return key
        i = ids[0]
    if not 1 <= i <= len(cells):
        raise ValueError("Macro slot outside this Snap Heap rack")
    name = cells[i - 1]["name"]
    return name if name == f"Macro {i}" else f"{i}: {name}"


def _voice(key, names):
    key = key.strip()
    if key.isdecimal():
        return int(key)
    i = _slot(key)
    if i is not None:
        return synth_nexus._title(f"M{i}")
    named = [v for k, v in names.items() if k.casefold() == key.casefold()]
    if len(named) > 1:
        raise ValueError(f"Ambiguous NEXUS macro {key}. Use e.g. M2")
    return synth_nexus._title(named[0] if named else key)


def _path(target, fx, voice, names):
    if not isinstance(target, str) or not target.strip():
        raise ValueError("Address a gesture to e.g. nexus.M1 or fx.Air")
    head, sep, tail = target.strip().partition(".")
    if sep and head.casefold() in ("fx", "heap", "snap heap"):
        return "fx", _fx(tail, fx)
    if not voice:
        raise ValueError(f"A NEXUS target needs a voice: {target}")
    return "nexus", _voice(tail if sep and head.casefold() in ("voice", "nexus") else target, names)


def _samples(points, how, start, end, frames, resolution=32):
    """Keep every knot. Sample the interior of even very fast attacks."""

    def value(x):
        return min(1.0, max(0.0, start + (end - start) * x))

    for i, (a, x) in enumerate(points):
        if a >= frames:
            return
        yield a, value(x)
        if i + 1 == len(points) or how == "step":
            continue
        b, y = points[i + 1]
        if x != y and start != end:
            step = min(resolution, max(1, (b - a) // 16))
            for frame in range(a + step, min(frames, b), step):
                yield frame, value(x + (y - x) * (frame - a) / (b - a))
            last = frames - 1
            if b >= frames and last > a and (last - a) % step:
                yield last, value(x + (y - x) * (last - a) / (b - a))


def _points(g, fmt):
    raw = g.get("points")
    if not isinstance(raw, list) or not raw:
        raise ValueError("Give gesture points as [[tick,normalized],...], e.g. [[0,0],[960,1]]")
    scale = {
        "ticks": 60 * fmt["sample_rate"] / (fmt["ticks_per_quarter"] * fmt["bpm"]),
        "seconds": fmt["sample_rate"],
        "frames": 1,
    }.get(g.get("unit", "ticks"))
    if not scale:
        raise ValueError("Gesture unit is ticks, seconds or frames")
    out = []
    for entry in raw:
        if not isinstance(entry, (tuple, list)) or len(entry) != 2:
            raise ValueError("Each gesture point is [time,normalized]")
        t = _num(entry[0])
        x = _norm(entry[1])
        frame = round(t * scale)
        if t < 0 or (out and frame <= out[-1][0]):
            raise ValueError(
                "Gesture points must advance by at least one audio sample. Times start at zero."
            )
        out.append((frame, x))
    if out[0][0] >= fmt["frames"]:
        raise ValueError("The gesture starts after the excerpt. Increase seconds or fix the local time.")
    return out


def gestures(items, fmt, fx, voice=True, names=None):
    out = {"fx": [], "nexus": []}
    meta = []
    if items is None:
        return out, meta
    if isinstance(items, dict):
        items = [items]
    if not isinstance(items, list) or not items:
        raise ValueError("gesture takes an object or list")
    seen = set()
    for index, g in enumerate(items):
        try:
            if not isinstance(g, dict):
                raise ValueError("Use points and to")
            extra = set(g) - {"name", "unit", "points", "mode", "to", "resolution_frames"}
            if extra:
                raise ValueError(f"Unrecognized fields {sorted(extra)}")
            how = g.get("mode", "linear")
            if how not in ("linear", "step"):
                raise ValueError("Use mode linear or step")
            points = _points(g, fmt)
            unit = g.get("unit", "ticks")
            tick_scale = {
                "ticks": 1.0,
                "seconds": fmt["bpm"] * fmt["ticks_per_quarter"] / 60,
                "frames": fmt["bpm"] * fmt["ticks_per_quarter"] / (60 * fmt["sample_rate"]),
            }[unit]
            raw_times = [_num(entry[0]) * tick_scale for entry in g["points"]]
            res = g.get("resolution_frames", 32)
            if type(res) is not int or res < 1:
                raise ValueError("resolution_frames must be a positive integer")
            targets = g.get("to")
            if isinstance(targets, str):
                targets = {targets: [0.0, 1.0]}
            if not isinstance(targets, dict) or not targets:
                raise ValueError('Give a target, e.g. to={"nexus.M1":[.3,.9],"fx.Air":[1,0]}')
            for name, limits in targets.items():
                if not isinstance(limits, (list, tuple)) or len(limits) != 2:
                    raise ValueError(f"Use [start,end] for {name}")
                a, b = map(_norm, limits)
                scope, key = _path(name, fx, voice, names or {})
                if (scope, key) in seen:
                    raise ValueError(f"Use a single gesture per target ({name})")
                seen.add((scope, key))
                out[scope].append((key, _samples(points, how, a, b, fmt["frames"], res)))
                meta.append(
                    dict(
                        gesture=index,
                        name=g.get("name"),
                        stage=scope,
                        target=name,
                        control=key,
                        mode=how,
                        range=[a, b],
                        ticks=raw_times,
                        resolution_frames=res if how == "linear" else None,
                        keyframes=[[f, min(1.0, max(0.0, a + (b - a) * v))] for f, v in points],
                    )
                )
        except (TypeError, KeyError, OverflowError, ValueError) as e:
            raise ValueError(f"gesture[{index}]: {e}") from e
    return out, meta


def report(rows, fmt, info):
    for row in rows:
        match = next(v for v in info[row["stage"]]["motion"] if v["control"] == row["control"])
        row["parameter_id"] = match["parameter_id"]
        row["points"] = [
            dict(position={"project_tick": tick}, normalized=x, curve_shape=row["mode"])
            for tick, (_, x) in zip(row.pop("ticks"), row["keyframes"], strict=True)
        ]
    return dict(
        scope="offline VST3 performance. Saved voice and rack have their initial controls. No project automation was written.",
        interpolation="linear control events sampled up to resolution_frames apart or discrete steps. The plug-in determines smoothing.",
        origin="Excerpt start. Scale to the project PPQ and offset local ticks to insert.",
        ticks_per_quarter=fmt["ticks_per_quarter"],
        sample_rate=fmt["sample_rate"],
        frames=fmt["frames"],
        bpm=fmt["bpm"],
        paths=rows,
    )
