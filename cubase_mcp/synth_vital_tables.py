"""Compose Vital Wave Source keyframes, or copy an existing native editor.

The on-disk editor has integral keyframe addresses. Vital 1.5.5 independently
loaded 0 through 256 and reported the same addresses. The oscillator Frame
knob remains fractional. No sampling or interpolation is done on a native copy.
"""

import base64
from copy import deepcopy
from pathlib import Path
import struct

from .synth_codec import VITAL, decode, sha
from .synth_wave import read


def oscillator(value):
    if type(value) is int and 1 <= value <= 3:
        return value
    v = str(value).strip().casefold().replace("_", " ")
    for prefix in ("oscillator", "osc", "wt"):
        if v.startswith(prefix):
            v = v[len(prefix) :].strip()
            break
    if v in ("a", "b", "c", "1", "2", "3"):
        return {"a": 1, "b": 2, "c": 3}.get(v, int(v) if v.isdigit() else None)
    raise ValueError("Use oscillator A, B, C or 1, 2, 3")


def _select(records, frames):
    if frames is None:
        return records
    if not isinstance(frames, (list, tuple)) or not frames:
        raise ValueError("frames is a nonempty list of 1-based WAV cycle numbers")
    out = []
    for k in frames:
        if type(k) is not int or not 1 <= k <= len(records):
            raise ValueError(f"frames requested {k!r} from a source with {len(records)} cycles (1-based)")
        out.append(records[k - 1])
    return out


def _cycles(e, paths):
    sources, records = [], []
    for spec in paths:
        q = spec if isinstance(spec, dict) else {"path": spec}
        samples, info = read(
            q["path"],
            q.get("frame_samples", e.get("frame_samples", 2048)),
            q.get("channel", e.get("channel", "mix")),
        )
        selected = _select([(samples, k) for k in range(info["frames"])], q.get("frames"))
        if "frames" in q:
            info["frames_selected"] = q["frames"]
        records.extend(selected)
        sources.append(info)
    if not records:
        raise ValueError("Supply at least one WAV path")
    info = dict(sources[0]) if len(sources) == 1 else dict(sources=sources, frames=len(records))
    if e.get("frames") is not None:
        info["frames_selected"] = e["frames"]
        records = _select(records, e["frames"])
    if len(records) > 257:
        if "positions" in e or "frames" in e or any("frames_selected" in v for v in sources):
            raise ValueError(
                "Choose at most 257 explicit source cycles, or omit frames/positions for an evenly spaced scan"
            )
        chosen = [round(i * (len(records) - 1) / 256) for i in range(257)]
        info.update(
            source_cycles=len(records),
            frames_selected=[i + 1 for i in chosen],
            sampling="nearest_257_across_all_cycles_including_endpoints",
        )
        records = [records[i] for i in chosen]
    n = len(records)
    if "positions" in e:
        positions = e["positions"]
        if not isinstance(positions, (list, tuple)) or len(positions) != n:
            raise ValueError(f"Provide {n} keyframe positions, one per selected cycle")
        if any(type(v) is not int or not 0 <= v <= 256 for v in positions) or len(set(positions)) != n:
            raise ValueError(
                "Keyframe positions are distinct integers 0..256. Use frame for the fractional oscillator knob."
            )
    else:
        # Keep old patch geometry for existing <=256 frame WAVs.
        positions = [round((256 if n == 257 else 255) * k / max(1, n - 1)) for k in range(n)]
    packed = []
    for pos, (samples, i) in sorted(zip(positions, records), key=lambda item: item[0]):
        raw = struct.pack("<2048f", *samples[i * 2048 : (i + 1) * 2048])
        packed.append(dict(position=pos, wave_data=base64.b64encode(raw).decode("ascii")))
    info.update(embedded_frames=n, positions=[r["position"] for r in packed])
    return info, packed


def assign(s, index, e):
    """index is zero-based; from_osc and native OSC names in public jobs are one-based."""
    src = e.get("path")
    native = isinstance(src, (str, Path)) and Path(src).suffix.casefold() in (".vital", ".vstpreset")
    if native or src is None and "from_osc" in e:
        for key in ("frames", "positions", "channel", "frame_samples"):
            if key in e:
                raise ValueError(f"{key} selects WAV cycles. Omit it to copy a complete Vital table.")
        ref = oscillator(e.get("from_osc", 1))
        data = s
        info = dict(mode="native_table_copy", from_osc=ref)
        if native:
            raw = Path(src).read_bytes()
            family, state, _ = decode(raw)
            if family != VITAL:
                raise ValueError("Use a Vital .vital, Vital .vstpreset or one or more WAV files")
            data = state["settings"]
            info.update(source=str(Path(src).resolve()), sha256=sha(raw))
        # A deep copy preserves native groups, modifiers and future metadata
        # without letting later edits modify the source oscillator's objects.
        table = deepcopy(data["wavetables"][ref - 1])
    else:
        if src is None:
            raise ValueError("Use a wave path, path list, query, or from_osc to copy a native table")
        if "from_osc" in e:
            raise ValueError("from_osc picks a table inside a Vital file. Use frames for a WAV.")
        paths = src if isinstance(src, list) else [src]
        info, nodes = _cycles(e, paths)
        first = paths[0]
        name = Path(first["path"] if isinstance(first, dict) else first).stem
        table = dict(s["wavetables"][index])
        table.update(
            name=name,
            author="",
            groups=[
                dict(
                    components=[
                        dict(type="Wave Source", interpolation=1, interpolation_style=1, keyframes=nodes)
                    ]
                )
            ],
        )
    for k in ("name", "author", "full_normalize", "remove_all_dc"):
        if k in e:
            cls = str if k in ("name", "author") else bool
            if not isinstance(e[k], cls):
                raise ValueError(f"Use {cls.__name__} for wavetable {k}")
            table[k] = e[k]
    s["wavetables"][index] = table
    return dict(info, oscillator=index + 1, name=table.get("name"))
