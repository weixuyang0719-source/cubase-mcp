"""Compact, optional raw audition metrics against one chosen take.

Use before synth_audition._save removes the temporary wave paths. Existing
hearing and ITU-R BS.1770 meter readings are reused, irrespective of trims.
All dBFS peaks are sample peaks, RMS is the mean power of the two channels.
An unavailable measurement never invalidates a render. Cancellation does.
"""

import io
import math
import struct
from pathlib import Path

from . import synth_hearing as hearing
from .core import loudness

_EDGES = (20, 100, 250, 500, 2000, 4000, 8000, 20000)
_CHUNK = 32768


def _phrase(fmt, blob, tick):
    """The first chord ends at its last release or the next attack, whichever comes first."""
    off = hearing._off(fmt, blob)
    first = second = end = None
    if off is not None:
        notes = io.BytesIO(blob)
        notes.readline()
        for i, row in enumerate(notes):
            if not i % 4096:
                tick()
            start, stop = map(int, row.split()[:2])
            if first is None or start < first:
                first, end, second = start, stop, first
            elif start == first:
                end = max(stop, end)
            elif second is None or start < second:
                second = start
    rate, frames = fmt["sample_rate"], fmt["frames"]
    if rate <= 0 or frames <= 0:
        raise ValueError("Invalid preview duration")
    hop = min(_CHUNK, max(1, round(rate * 0.0025)))
    stop = min(second, end) if second is not None else end
    edges = [e for e in _EDGES if e < rate / 2]
    if edges and edges[-1] != 20000:
        edges.append(min(rate / 2, 20000))
    meta = dict(
        sample_rate=rate,
        frames=frames,
        duration_ms=round(frames * 1000 / rate, 2),
        band_edges_hz=edges,
        first_on_frame=first,
        first_gate_end_frame=stop,
        onset_hop_ms=round(1000 * hop / rate, 4),
        onset_db=-40,
        rise_to_db=-3,
        last_off_frame=off,
        tail_window_ms=round(1000 * (frames - off) / rate, 2) if off else None,
    )
    if fmt.get("truncated_notes"):
        meta["forced_note_off"] = True
    return meta, hop


def _block(data, hop):
    """Keep the stored little-endian samples, square in double precision."""
    np = loudness._np
    if np is not None:
        raw = np.frombuffer(data, dtype="<f4")
        absolute = np.abs(raw)
        peak = float(absolute[::2].max()), float(absolute[1::2].max())
        power = np.square(raw, dtype=np.float64)
        windows = ()
        if hop:
            starts = np.arange(0, len(raw), 2 * hop)
            windows = np.add.reduceat(power, starts) / np.minimum(len(raw) - starts, 2 * hop)
        return peak, float(power.sum()), windows
    p0 = p1 = energy = local = 0.0
    windows = []
    count = 0
    for left, right in struct.iter_unpack("<ff", data):
        x, y = abs(left), abs(right)
        if x > p0:
            p0 = x
        if y > p1:
            p1 = y
        power = x * x + y * y
        energy += power
        if hop:
            local += power
            count += 1
            if count == hop:
                windows.append(local / (2 * count))
                count = 0
                local = 0.0
    if count:
        windows.append(local / (2 * count))
    return (p0, p1), energy, windows


def _blocks(f, start, stop, hop, tick):
    """Read bounded stereo float blocks. Optional per-hop joint mean square."""
    chunk = _CHUNK if not hop else _CHUNK // hop * hop
    f.seek(start * 8)
    for pos in range(start, stop, chunk):
        tick()
        n = min(chunk, stop - pos)
        data = f.read(n * 8)
        if len(data) != n * 8:
            raise ValueError("Incomplete preview")
        peak, energy, windows = _block(data, hop)
        if not math.isfinite(energy):
            raise ValueError("Non-finite PCM")
        yield pos, peak, energy, windows


def _attack(f, meta, hop, tick):
    # Detect a first rise on the first note, not a louder later attack. A
    # sustained signal already present at Note On is not a measured onset.
    first, stop = meta["first_on_frame"], meta["first_gate_end_frame"]
    if first is None:
        return {"onset_status": "no_notes"}
    if stop - first < 2:
        return {"onset_status": "gate_too_short"}
    if first:
        _, _, energy, _ = next(_blocks(f, max(0, first - hop), first, None, tick))
        pre = energy / (2 * min(first, hop))
    else:
        pre = 0.0
    ref = 0.0
    cached = None
    for pos, _, _, powers in _blocks(f, first, stop, hop, tick):
        ref = max(ref, float(max(powers)))
        if pos == first:
            cached = powers
    if not ref:
        return {"onset_status": "no_signal_in_first_gate"}
    if pre >= ref * 1e-4:
        return {"onset_status": "active_before_note"}

    # Keep just the opening chunk. Long, slow attacks may need a second
    # bounded scan up to the threshold. Long sustained notes usually don't.
    def windows():
        yield first, cached
        start = first + len(cached) * hop
        if start < stop:
            for pos, _, _, powers in _blocks(f, start, stop, hop, tick):
                yield pos, powers

    onset = None
    scale = 1000 / meta["sample_rate"]
    lo, hi = ref * 1e-4, ref * (10.0**-0.3)
    for pos, powers in windows():
        for i, power in enumerate(powers):
            if onset is None and power >= lo:
                onset = pos + i * hop
            if power >= hi:
                return dict(
                    onset_ms=round((onset - first) * scale, 3),
                    rise_ms=round((pos + i * hop - onset) * scale, 3),
                )
    return {"onset_status": "threshold_unavailable"}


def _bands(data, edges):
    bands = data.get("spectrum_pct")
    if not bands or len(edges) < 2:
        return None
    values = [bands[f"{a}-{b}"] for a, b in zip(_EDGES, _EDGES[1:]) if a < edges[-1]]
    # Older summaries exclude exactly the Nyquist bin when it coincides
    # with e.g. 8 kHz. Its mass is the residual of the same normalisation.
    if edges[-1] in _EDGES[:-1] and 100 - sum(values) > 1e-5:
        values[-1] = 100 - sum(values[:-1])
    return [round(v, 5) for v in values]


def _db(peak):
    return round(20.0 * math.log10(peak), 3) if peak else None


def _one(row, fmt, blob, meta, hop, tick):
    path = Path(row["wave"])
    frames = meta["frames"]
    if path.stat().st_size != 8 * frames:
        raise ValueError("Unexpected stereo PCM length")
    data = row.get("hearing") or hearing.summary(path, fmt, blob, tick)
    if data.get("status") == "unavailable":
        return dict(status="unavailable", reason=data.get("reason", "hearing"))
    p0 = p1 = energy = 0.0
    with path.open("rb") as f:
        for _, (left, right), power, _ in _blocks(f, 0, frames, None, tick):
            p0, p1 = max(p0, left), max(p1, right)
            energy += power
        attack = _attack(f, meta, hop, tick) if energy else {"onset_status": "silent"}
        if (
            energy
            and data.get("centroid_hz") is None
            and not data.get("spectrum_status")
            and data.get("lr_correlation") is None
        ):
            attack = {"onset_status": "no_ac_spectrum"}
    if bool(energy) != (data.get("status") == "ok"):
        raise ValueError("Rendered preview changed")
    lufs = row.get("raw_lufs")
    if lufs is not None and not math.isfinite(lufs):
        lufs = None
    tail = data.get("tail") or {}
    settle = tail.get("settle40_s")
    result = dict(
        status=data["status"],
        peak_lr_dbfs=[_db(p0), _db(p1)],
        rms_dbfs=_db(math.sqrt(energy / (2 * frames))),
        integrated_lufs=round(float(lufs), 3) if lufs is not None and energy else None,
        centroid_hz=data.get("centroid_hz"),
        high_pct=data.get("high_band_pct"),
        lr_correlation=data.get("lr_correlation"),
        side_pct=data.get("side_energy_pct"),
        bands_pct=_bands(data, meta["band_edges_hz"]),
        tail_pct=tail.get("energy_pct"),
        tail_ms=round(1000 * settle, 2) if settle is not None else None,
        tail_status=tail.get("status", "unavailable"),
        **attack,
    )
    if tail.get("resolution_ms") is not None:
        result.update(tail_hop_ms=tail["resolution_ms"], tail_hold_ms=tail["hold_ms"])
    if result["bands_pct"] is None and energy:
        result["spectrum_status"] = data.get("spectrum_status", "no_ac_spectrum")
    if result["integrated_lufs"] is None and energy:
        result["loudness_status"] = (
            "not_measured"
            if "raw_lufs" not in row
            else "too_short"
            if frames < round(meta["sample_rate"] * 0.4)
            else "no_reading"
        )
    return result


_DIFF = {
    "integrated_lufs": "loudness_lu",
    "rms_dbfs": "rms_db",
    "peak_lr_dbfs": "peak_lr_db",
    "centroid_hz": "centroid_hz",
    "high_pct": "high_pp",
    "bands_pct": "bands_pp",
    "lr_correlation": "lr_correlation",
    "side_pct": "side_pp",
    "onset_ms": "onset_ms",
    "rise_ms": "rise_ms",
    "tail_ms": "tail_ms",
    "tail_pct": "tail_pp",
}


def _delta(a, b):
    # Each value is a difference of reported numbers, never of the output trims.
    out = {}
    for field, key in _DIFF.items():
        x, y = a.get(field), b.get(field)
        if x is None or y is None:
            continue
        if isinstance(x, list):
            pair = [
                round(right - left, 5) if left is not None and right is not None else None
                for left, right in zip(x, y, strict=True)
            ]
            if any(v is not None for v in pair):
                out[key] = pair
        else:
            out[key] = round(y - x, 5)
    return out


def _reference(rows, option):
    if option is True:
        return 0
    if not isinstance(option, dict) or option.keys() - {"reference"}:
        return None
    ref = option.get("reference", 0)
    if type(ref) is int and 0 <= ref < len(rows):
        return ref
    if isinstance(ref, str):
        matches = [i for i, r in enumerate(rows) if r.get("label") == ref]
        if len(matches) == 1:
            return matches[0]
    return None


def report(rows, fmt, blob, options=True, cp=None):
    """Return compact raw metrics, or None when disabled. Never modify rows or audio."""
    if options is False or options is None:
        return None
    cancelled = False

    def tick():
        nonlocal cancelled
        if cp:
            try:
                cp()
            except Exception:
                cancelled = True
                raise

    try:
        tick()
        if not rows:
            return dict(status="unavailable", reason="no_renders")
        meta, hop = _phrase(fmt, blob, tick)
        ref = _reference(rows, options)
        segments = []
        for i, row in enumerate(rows):
            tick()
            try:
                item = _one(row, fmt, blob, meta, hop, tick)
            except Exception as exc:
                if cancelled:
                    raise
                item = dict(status="unavailable", reason=type(exc).__name__)
            if "tail_hop_ms" in item:
                meta.update(
                    tail_hop_ms=item.pop("tail_hop_ms"), tail_hold_ms=item.pop("tail_hold_ms"), tail_db=-40
                )
            segments.append(dict(index=i, label=row.get("label"), **item))
        result = dict(status="ok", basis="pre_gain_f32", reference_index=ref, **meta, segments=segments)
        if ref is None:
            result.update(
                status="partial",
                reference_status="invalid_or_ambiguous",
                hint='Use sound_report=true or {"reference":0} (zero-based rendered index or unique label).',
            )
        elif segments[ref]["status"] == "unavailable":
            result.update(status="partial", reference_status="unavailable")
        else:
            for i, take in enumerate(segments):
                if i != ref and take["status"] != "unavailable":
                    delta = _delta(segments[ref], take)
                    if delta:
                        take["delta"] = delta
        if any(s["status"] == "unavailable" for s in segments):
            result["status"] = (
                "partial" if any(s["status"] != "unavailable" for s in segments) else "unavailable"
            )
        return result
    except Exception as exc:
        if cancelled:
            raise
        return dict(status="unavailable", reason=type(exc).__name__)
