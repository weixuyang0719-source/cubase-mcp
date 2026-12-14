"""Integrated loudness (ITU-R BS.1770-4 / EBU R128) and true peak of a rendered WAV (g7: the model's top request).

The measurement is offline and deterministic: Cubase renders the range (audio_export_render mixdown) and this module
reads the file. K-weighting = the BS.1770 high-shelf + RLB high-pass biquads (designed for the file's rate), 400 ms
blocks with 75 % overlap, absolute gate -70 LUFS, relative gate -10 LU. True peak = 4x oversampled peak (windowed-sinc
polyphase interpolation, BS.1770-4 Annex 2 style). numpy (and scipy when present) make it fast; without numpy the
loudness is computed in pure Python and the peak reported is the sample peak (said so in the result).
"""
from __future__ import annotations

from collections import deque
import math
import struct
from pathlib import Path
from typing import Any, BinaryIO

from .resource_pressure import numeric_import

with numeric_import():
    try:  # optional accelerators (not declared dependencies)
        import numpy as _np
    except Exception:  # noqa: BLE001
        _np = None
    _lfilter = None
    if _np is not None:
        try:
            from scipy.signal import lfilter as _lfilter
        except Exception:  # noqa: BLE001
            pass

_ABS_GATE = -70.0
_REL_GATE = -10.0
_OVERSAMPLE = 4
_TAPS_PER_PHASE = 12
_CHUNK_FRAMES = 16384


def _header(f: BinaryIO, path: Path) -> tuple[int, int, int, int, int]:
    """Scan chunk headers, skipping metadata and samples. Leave f at the first frame."""
    riff = f.read(12)
    if riff[:4] not in (b"RIFF", b"RF64") or riff[8:12] != b"WAVE":
        raise ValueError(f"{path} is not a WAV file.")
    length = f.seek(0, 2)
    pos, fmt, data, ds64 = 12, None, None, None
    while pos + 8 <= length:
        f.seek(pos)
        cid, size = struct.unpack("<4sI", f.read(8))
        pos += 8
        if cid == b"fmt ":
            fmt = f.read(min(size, 40))
        elif cid == b"ds64" and riff[:4] == b"RF64" and size >= 16 and pos + 16 <= length:
            ds64 = struct.unpack("<QQ", f.read(16))[1]
        elif cid == b"data":
            if size == 0xFFFFFFFF:
                size = ds64 if ds64 is not None else length - pos
            data = (pos, min(size, length - pos))
        pos += size + (size & 1)
    if fmt is None or len(fmt) < 16 or data is None:
        raise ValueError(f"{path}: no valid fmt/data chunk.")
    tag, channels, rate, _, _, bits = struct.unpack_from("<HHIIHH", fmt, 0)
    if tag == 0xFFFE and len(fmt) >= 26:
        tag = struct.unpack_from("<H", fmt, 24)[0]
    if (tag, bits) not in ((1, 16), (1, 24), (1, 32), (3, 32), (3, 64)):
        raise ValueError(f"{path}: unsupported WAV format {tag}, {bits}-bit samples.")
    if not channels or round(0.1 * rate) <= 0:
        raise ValueError(f"{path}: invalid channel count or sample rate.")
    width = bits // 8
    f.seek(data[0])
    return rate, channels, tag, width, data[1] // (width * channels)


def read_wav(path: Path) -> tuple[int, list[list[float]] | Any]:
    """Explicit full read for array consumers. Range metering uses bounded chunks below."""
    with Path(path).open("rb") as f:
        rate, channels, tag, width, frames = _header(f, path)
        return rate, _decode(f.read(frames * channels * width), channels, tag, width)


def _decode(raw: bytes, channels: int, tag: int, width: int) -> list:
    if _np is not None:
        if tag == 3:
            arr = _np.frombuffer(raw, dtype="<f4" if width == 4 else "<f8").astype(_np.float64)
        elif width == 2:
            arr = _np.frombuffer(raw, dtype="<i2") / 32768.0
        elif width == 3:
            b = _np.frombuffer(raw, dtype=_np.uint8).reshape(-1, 3).astype(_np.int32)
            v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
            arr = _np.where(v >= 1 << 23, v - (1 << 24), v) / float(1 << 23)
        else:  # signed PCM32, validated by _header
            arr = _np.frombuffer(raw, dtype="<i4") / 2147483648.0
        arr = arr.reshape(-1, channels)
        return [arr[:, c].copy() for c in range(channels)]
    out: list[list[float]] = [[] for _ in range(channels)]
    if tag == 3:
        code = "<f" if width == 4 else "<d"
        vals = [v[0] for v in struct.iter_unpack(code, raw)]
    elif width == 2:
        vals = [v[0] / 32768.0 for v in struct.iter_unpack("<h", raw)]
    elif width == 3:
        vals = []
        for i in range(0, len(raw), 3):
            v = raw[i] | (raw[i + 1] << 8) | (raw[i + 2] << 16)
            vals.append((v - (1 << 24) if v >= 1 << 23 else v) / float(1 << 23))
    else:  # signed PCM32
        vals = [v[0] / 2147483648.0 for v in struct.iter_unpack("<i", raw)]
    for i, v in enumerate(vals):
        out[i % channels].append(v)
    return out


def _k_weighting(rate: int) -> list[tuple[list[float], list[float]]]:
    """BS.1770 stage 1 (high shelf, ~+4 dB) and stage 2 (RLB high-pass) biquads for `rate` (b, a with a0 = 1).
    The libebur128 design: at 48 kHz it reproduces the ITU-R BS.1770 coefficient tables."""
    f0, gain_db, q = 1681.974450955533, 3.999843853973347, 0.7071752369554196
    k = math.tan(math.pi * f0 / rate)
    vh = 10 ** (gain_db / 20.0)
    vb = vh ** 0.4996667741545416
    a0 = 1.0 + k / q + k * k
    shelf = ([(vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0],
             [1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0])
    f0, q = 38.13547087602444, 0.5003270373238773
    k = math.tan(math.pi * f0 / rate)
    a0 = 1.0 + k / q + k * k
    highpass = ([1.0, -2.0, 1.0], [1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0])
    return [shelf, highpass]


def _biquad_chunk(x, b, a, state):
    if _lfilter is not None and _np is not None:
        return _lfilter(b, a, x, zi=state if state is not None else _np.zeros(2))
    b0, b1, b2 = b
    _, a1, a2 = a
    x1, x2, y1, y2 = state or (0.0, 0.0, 0.0, 0.0)
    y = []
    for v in (x.tolist() if _np is not None and hasattr(x, "tolist") else x):
        o = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1, y2, y1 = x1, v, y1, o
        y.append(o)
    return (_np.asarray(y) if _np is not None else y), (x1, x2, y1, y2)


def _biquad(x, b: list[float], a: list[float]):
    if not len(x):
        return x
    return _biquad_chunk(x, b, a, None)[0]


def _block_powers(sq, rate: int) -> list[float]:
    block, step = int(round(0.4 * rate)), int(round(0.1 * rate))
    n = len(sq)
    if n < block:
        return []
    if _np is not None:
        c = _np.concatenate(([0.0], _np.cumsum(sq)))
        starts = _np.arange(0, n - block + 1, step)
        return list((c[starts + block] - c[starts]) / block)
    c = [0.0]
    for v in sq:
        c.append(c[-1] + v)
    return [(c[s + block] - c[s]) / block for s in range(0, n - block + 1, step)]


def integrated_loudness(rate: int, channels: list) -> float | None:
    """BS.1770-4 gated integrated loudness in LUFS; None when every block is below the absolute gate (silence)."""
    weights = [1.0, 1.0, 1.0, 1.41, 1.41][:len(channels)] + [1.0] * max(0, len(channels) - 5)
    per_channel = []
    for ch in channels:
        y = ch
        for b, a in _k_weighting(rate):
            y = _biquad(y, b, a)
        sq = y * y if _np is not None else [v * v for v in y]
        per_channel.append(_block_powers(sq, rate))
    if not per_channel or not per_channel[0]:
        return None
    blocks = [sum(w * p[j] for w, p in zip(weights, per_channel)) for j in range(len(per_channel[0]))]

    return _gate(blocks)


def _gate(blocks: list[float]) -> float | None:
    def lufs(z: float) -> float:
        return -0.691 + 10 * math.log10(z) if z > 0 else -math.inf

    above = [z for z in blocks if lufs(z) > _ABS_GATE]
    if not above:
        return None
    rel = lufs(sum(above) / len(above)) + _REL_GATE
    gated = [z for z in above if lufs(z) > rel]
    return lufs(sum(gated) / len(gated)) if gated else None


def _interp_filter() -> list[float]:
    n = _OVERSAMPLE * _TAPS_PER_PHASE
    mid = (n - 1) / 2
    taps = []
    for i in range(n):
        t = (i - mid) / _OVERSAMPLE
        sinc = 1.0 if t == 0 else math.sin(math.pi * t) / (math.pi * t)
        window = 0.5 - 0.5 * math.cos(2 * math.pi * (i + 0.5) / n)  # Hann
        taps.append(sinc * window)
    return taps


def true_peak(channels: list) -> tuple[float, str]:
    """(max absolute value, method): 4x oversampled when numpy is present, else the sample peak."""
    if _np is None:
        return max((max((abs(v) for v in ch), default=0.0) for ch in channels), default=0.0), "sample_peak"
    h = _np.asarray(_interp_filter())
    peak = 0.0
    for ch in channels:
        x = _np.asarray(ch, dtype=_np.float64)
        if not len(x):
            continue
        up = _np.zeros(len(x) * _OVERSAMPLE)
        up[::_OVERSAMPLE] = x
        y = _np.convolve(up, h, mode="full")
        peak = max(peak, float(_np.max(_np.abs(y))), float(_np.max(_np.abs(x))))
    return peak, f"{_OVERSAMPLE}x_oversampled"


def _peak_chunk(x, tail, phases, final):
    # Phase k of the old zero-stuffed convolution is x * h[k::4]. The
    # preceding 11 input frames are enough to evaluate each new output.
    # Flush the actual end once, never zero-pad an internal chunk boundary.
    buffered = _np.concatenate((tail, x, _np.zeros(len(tail)))) if final else _np.concatenate((tail, x))
    peak = max(float(_np.max(_np.abs(_np.convolve(buffered, h, mode="valid")))) for h in phases)
    return peak, buffered[-len(tail):].copy()


def _stream(f: BinaryIO, rate: int, channels: int, tag: int, width: int, frames: int):
    """Keep filter delay, pending 400 ms window starts and one power per completed hop."""
    block, step = round(0.4 * rate), round(0.1 * rate)
    filters = _k_weighting(rate)
    states = [[None, None] for _ in range(channels)]
    sums = [0.0] * channels
    starts = [deque() for _ in range(channels)]
    powers = []
    if _np is not None:
        phases = _np.asarray(_interp_filter()).reshape(-1, _OVERSAMPLE).T.copy()
        tails = [_np.zeros(_TAPS_PER_PHASE - 1) for _ in range(channels)]
    peak = sample_peak = 0.0
    chunk = max(1, min(_CHUNK_FRAMES, 65536 // channels))
    for base in range(0, frames, chunk):
        n = min(chunk, frames - base)
        count = n * width * channels
        raw = f.read(count)
        if len(raw) != count:
            raise ValueError("WAV file changed or became unreadable during measurement.")
        decoded = _decode(raw, channels, tag, width)
        # Starts are in [base, base+n) and ends in (base, base+n]. Keep the
        # two rounded lengths independent, e.g. at 11025 Hz block != 4 * step.
        offsets = range((-base) % step, n, step)
        first = max(1, block - base)
        ends = range(first + (block - base - first) % step, n + 1, step)
        j = len(powers)
        powers.extend([0.0] * len(ends))
        for i, x in enumerate(decoded):
            if _np is not None:
                sample_peak = max(sample_peak, float(_np.max(_np.abs(x))))
                local, tails[i] = _peak_chunk(x, tails[i], phases, base + n == frames)
                peak = max(peak, local)
            else:
                sample_peak = max(sample_peak, max(map(abs, x)))
            y = x
            for k, (b, a) in enumerate(filters):
                y, states[i][k] = _biquad_chunk(y, b, a, states[i][k])
            # Prefixing each chunk with the preceding cumulative sum preserves
            # addition order even across a hop that starts in a different chunk.
            if _np is not None:
                c = _np.empty(n + 1)
                c[0] = sums[i]
                _np.multiply(y, y, out=c[1:])
                _np.cumsum(c, out=c)
            else:
                c = [sums[i]]
                for v in y:
                    c.append(c[-1] + v * v)
            sums[i] = c[-1]
            pending = starts[i]
            pending.extend(c[o] for o in offsets)
            weight = 1.41 if i in (3, 4) else 1.0
            for index, end in enumerate(ends, j):
                powers[index] += weight * ((c[end] - pending.popleft()) / block)
        del decoded
    return _gate(powers), max(sample_peak, peak), sample_peak


def analyze_wav(path: Path) -> dict[str, Any]:
    with Path(path).open("rb") as f:
        rate, channels, tag, width, frames = _header(f, path)
        lufs, tp, sample_peak = _stream(f, rate, channels, tag, width, frames)
    method = f"{_OVERSAMPLE}x_oversampled" if _np is not None else "sample_peak"

    def db(v: float) -> float | None:
        return round(20 * math.log10(v), 2) if v > 0 else None
    return {
        "integrated_lufs": round(lufs, 2) if lufs is not None else None,
        "true_peak_dbtp": db(tp),
        "sample_peak_dbfs": db(sample_peak),
        "true_peak_method": method,
        "seconds": round(frames / rate, 3) if rate else None,
        "sample_rate": rate,
        "channels": channels,
        "standard": "ITU-R BS.1770-4 (K-weighted, gated -70 LUFS / -10 LU)",
        **({"silent": True} if lufs is None else {}),
    }
