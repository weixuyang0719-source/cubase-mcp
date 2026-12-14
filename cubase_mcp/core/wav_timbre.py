"""Fast pure-Python WAV timbre, loudness, dynamics, spectral-band, and stereo analyzer.

Designed for sound selection and mix-render evaluation (media_preview, wav_export_verify,
audio_export_render) using Python stdlib only. Supports PCM 8/16/24/32-bit and IEEE float
32/64-bit (including WAVE_FORMAT_EXTENSIBLE), finishing in ~10-30 ms per file.
"""

from __future__ import annotations

import array
import cmath
import math
from pathlib import Path
import struct
from typing import Any

_NOTE_NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
_FFT_CACHE: dict[int, tuple[list[int], list[list[complex]], list[float]]] = {}


def _fft_plan(n: int) -> tuple[list[int], list[list[complex]], list[float]]:
    plan = _FFT_CACHE.get(n)
    if plan is not None:
        return plan
    bits = n.bit_length() - 1
    rev = [0] * n
    for i in range(n):
        x, r = i, 0
        for _ in range(bits):
            r = (r << 1) | (x & 1)
            x >>= 1
        rev[i] = r
    twiddles: list[list[complex]] = []
    size = 2
    while size <= n:
        half = size // 2
        step = -2.0 * math.pi / size
        twiddles.append([cmath.rect(1.0, step * k) for k in range(half)])
        size <<= 1
    hann = [0.5 * (1.0 - math.cos(2.0 * math.pi * i / (n - 1))) for i in range(n)]
    plan = (rev, twiddles, hann)
    _FFT_CACHE[n] = plan
    return plan


def _rfft_power(samples: list[float], n: int) -> list[float]:
    rev, twiddles, hann = _fft_plan(n)
    buf = [0j] * n
    lim = min(len(samples), n)
    for i in range(lim):
        buf[rev[i]] = complex(samples[i] * hann[i], 0.0)
    size = 2
    for tw in twiddles:
        half = size // 2
        for start in range(0, n, size):
            for k in range(half):
                u = buf[start + k]
                v = buf[start + k + half] * tw[k]
                buf[start + k] = u + v
                buf[start + k + half] = u - v
        size <<= 1
    half_n = n // 2 + 1
    return [c.real * c.real + c.imag * c.imag for c in buf[:half_n]]


def parse_wav_header(source: Path | bytes | memoryview) -> dict[str, Any] | None:
    """Parse RIFF/WAVE header without reading the whole audio payload when given a Path."""
    if isinstance(source, Path):
        try:
            with source.open("rb") as fh:
                riff = fh.read(12)
                if len(riff) < 12 or riff[:4] != b"RIFF" or riff[8:12] != b"WAVE":
                    return None
                fmt = None
                data_info = None
                file_size = source.stat().st_size
                while fh.tell() + 8 <= file_size:
                    hdr = fh.read(8)
                    if len(hdr) < 8:
                        break
                    tag, size = struct.unpack("<4sI", hdr)
                    start = fh.tell()
                    if tag == b"fmt " and size >= 16:
                        raw_fmt = fh.read(min(size, 40))
                        if len(raw_fmt) < 16:
                            return None
                        f = struct.unpack_from("<HHIIHH", raw_fmt, 0)
                        if f[0] == 0xFFFE and len(raw_fmt) >= 40:
                            f = (struct.unpack_from("<H", raw_fmt, 24)[0],) + f[1:]
                        fmt = f
                        fh.seek(start + size + (size & 1))
                    elif tag == b"data":
                        data_info = (start, min(size, max(0, file_size - start)))
                        break
                    else:
                        fh.seek(start + size + (size & 1))
        except OSError:
            return None
    else:
        mv = memoryview(source)
        if len(mv) < 12 or mv[:4] != b"RIFF" or mv[8:12] != b"WAVE":
            return None
        pos, fmt, data_info = 12, None, None
        while pos + 8 <= len(mv):
            tag, size = struct.unpack_from("<4sI", mv, pos)
            start = pos + 8
            pos = start + size + (size & 1)
            if start > len(mv):
                break
            if tag == b"fmt " and size >= 16 and start + 16 <= len(mv):
                f = struct.unpack_from("<HHIIHH", mv, start)
                if f[0] == 0xFFFE and size >= 40 and start + 40 <= len(mv):
                    f = (struct.unpack_from("<H", mv, start + 24)[0],) + f[1:]
                fmt = f
            elif tag == b"data":
                data_info = (start, min(size, len(mv) - start))
                break
    if fmt is None or data_info is None:
        return None
    code, channels, rate, _bitrate, align, bits = fmt
    if not ((code == 1 and bits in (8, 16, 24, 32)) or (code == 3 and bits in (32, 64))):
        return None
    if channels <= 0 or rate <= 0 or align != channels * (bits // 8):
        return None
    frames = data_info[1] // align
    if frames <= 0:
        return None
    return {
        "code": code,
        "encoding": "PCM" if code == 1 else "IEEE_FLOAT",
        "channels": channels,
        "sample_rate": rate,
        "align": align,
        "bits_per_sample": bits,
        "data_offset": data_info[0],
        "data_bytes": frames * align,
        "frames": frames,
        "duration_seconds": frames / rate,
    }


def wav_duration_seconds(path: Path) -> float | None:
    """Duration of any PCM (8/16/24/32) or IEEE float (32/64) WAV file; None when unreadable."""
    hdr = parse_wav_header(path)
    return hdr["duration_seconds"] if hdr is not None else None


def _decode_slice(raw: memoryview, code: int, bits: int, channels: int,
                  start_frame: int, count: int, stride: int = 1) -> tuple[list[float], list[float] | None]:
    """Decode `count` frames (optionally strided) into mono mix and optional right channel [-1, 1]."""
    sb = bits // 8
    align = channels * sb
    if count <= 0:
        return [], ([] if channels >= 2 else None)

    mono: list[float] = []
    right: list[float] | None = [] if channels >= 2 else None

    if code == 1 and bits == 16:
        arr = array.array("h")
        arr.frombytes(raw[start_frame * align:(start_frame + (count - 1) * stride + 1) * align])
        inv = 1.0 / 32768.0
        step = stride * channels
        if channels == 1:
            mono = [arr[i] * inv for i in range(0, len(arr), step)][:count]
        else:
            left_s = [arr[i] * inv for i in range(0, len(arr), step)][:count]
            right_s = [arr[i + 1] * inv for i in range(0, len(arr), step)][:count]
            mono = [0.5 * (l + r) for l, r in zip(left_s, right_s)]
            right = right_s
            return left_s, right  # return L and R directly for stereo correlation!
        return mono, None

    if code == 3 and bits in (32, 64):
        arr = array.array("f" if bits == 32 else "d")
        arr.frombytes(raw[start_frame * align:(start_frame + (count - 1) * stride + 1) * align])
        step = stride * channels
        if channels == 1:
            mono = [float(arr[i]) for i in range(0, len(arr), step)][:count]
            return mono, None
        left_s = [float(arr[i]) for i in range(0, len(arr), step)][:count]
        right_s = [float(arr[i + 1]) for i in range(0, len(arr), step)][:count]
        return left_s, right_s

    if code == 1 and bits == 32:
        arr = array.array("i")
        arr.frombytes(raw[start_frame * align:(start_frame + (count - 1) * stride + 1) * align])
        inv = 1.0 / 2147483648.0
        step = stride * channels
        if channels == 1:
            return [arr[i] * inv for i in range(0, len(arr), step)][:count], None
        left_s = [arr[i] * inv for i in range(0, len(arr), step)][:count]
        right_s = [arr[i + 1] * inv for i in range(0, len(arr), step)][:count]
        return left_s, right_s

    if code == 1 and bits == 24:
        inv = 1.0 / 8388608.0
        base = start_frame * align
        step = stride * align
        b_raw = raw
        if channels == 1:
            for k in range(count):
                off = base + k * step
                v = b_raw[off] | (b_raw[off + 1] << 8) | (b_raw[off + 2] << 16)
                if v & 0x800000:
                    v -= 0x1000000
                mono.append(v * inv)
            return mono, None
        left_s: list[float] = []
        right_s: list[float] = []
        for k in range(count):
            off = base + k * step
            vl = b_raw[off] | (b_raw[off + 1] << 8) | (b_raw[off + 2] << 16)
            if vl & 0x800000:
                vl -= 0x1000000
            vr = b_raw[off + 3] | (b_raw[off + 4] << 8) | (b_raw[off + 5] << 16)
            if vr & 0x800000:
                vr -= 0x1000000
            left_s.append(vl * inv)
            right_s.append(vr * inv)
        return left_s, right_s

    # 8-bit unsigned PCM
    inv = 1.0 / 128.0
    base = start_frame * align
    step = stride * align
    if channels == 1:
        return [(raw[base + k * step] - 128) * inv for k in range(count)], None
    left_s = [(raw[base + k * step] - 128) * inv for k in range(count)]
    right_s = [(raw[base + k * step + 1] - 128) * inv for k in range(count)]
    return left_s, right_s


def _dbfs(linear: float) -> float | None:
    if linear <= 1e-12:
        return None
    return round(20.0 * math.log10(linear), 1)


def _hz_to_note(hz: float) -> str:
    midi = round(69.0 + 12.0 * math.log2(hz / 440.0))
    name = _NOTE_NAMES[midi % 12]
    octave = (midi // 12) - 1
    return f"{name}{octave}"


def _estimate_pitch(window: list[float], sample_rate: int) -> tuple[float, str] | None:
    """Fast autocorrelation pitch estimate for strongly tonal frames (40..1200 Hz); None if percussive/noisy."""
    n = len(window)
    if n < 512:
        return None
    mean = sum(window) / n
    centered = [x - mean for x in window]
    energy = sum(x * x for x in centered)
    if energy <= 1e-8:
        return None
    # 4x box-averaged decimation (~11-12 kHz effective rate) avoids aliasing and is 16x faster for 40..1200 Hz.
    dec = 4 if sample_rate >= 32000 else 2
    ds = [sum(centered[i:i + dec]) / dec for i in range(0, n - dec + 1, dec)]
    sr = sample_rate / float(dec)
    m = len(ds)
    min_lag = max(2, int(sr / 1200.0))
    max_lag = min(m // 2, int(sr / 40.0))
    if max_lag <= min_lag + 2:
        return None
    span = m - max_lag
    e0 = sum(ds[i] * ds[i] for i in range(span))
    if e0 <= 1e-8:
        return None
    best_lag = 0
    best_r = 0.0
    corr_vals: list[tuple[int, float]] = []
    for lag in range(min_lag, max_lag + 1):
        dot = 0.0
        e1 = 0.0
        for i in range(span):
            a = ds[i]
            b = ds[i + lag]
            dot += a * b
            e1 += b * b
        denom = math.sqrt(e0 * e1)
        r = dot / denom if denom > 1e-12 else 0.0
        corr_vals.append((lag, r))
        if r > best_r:
            best_r = r
            best_lag = lag
    if best_r < 0.72 or best_lag <= 0:
        return None
    # Pick the earliest strong local peak (>= 0.92 * best_r) to avoid octave-down subharmonic errors.
    thresh = best_r * 0.92
    for idx in range(1, len(corr_vals) - 1):
        lag, r = corr_vals[idx]
        if r >= thresh and r >= corr_vals[idx - 1][1] and r >= corr_vals[idx + 1][1]:
            best_lag = lag
            break
    hz = sr / best_lag
    if not (38.0 <= hz <= 1250.0):
        return None
    return round(hz, 1), _hz_to_note(hz)


def analyze_wav_timbre(source: Path | bytes | memoryview, *, max_seconds: float = 15.0) -> dict[str, Any] | None:
    """Analyze loudness, dynamics, spectral bands, brightness, envelope, stereo width, and tonal pitch.

    Returns None when the source is not a valid readable PCM/IEEE-float WAV.
    """
    hdr = parse_wav_header(source)
    if hdr is None:
        return None

    code = hdr["code"]
    bits = hdr["bits_per_sample"]
    channels = hdr["channels"]
    rate = hdr["sample_rate"]
    align = hdr["align"]
    total_frames = hdr["frames"]
    max_frames = min(total_frames, max(1, int(rate * max_seconds)))
    need_bytes = max_frames * align

    if isinstance(source, Path):
        try:
            with source.open("rb") as fh:
                fh.seek(hdr["data_offset"])
                raw_bytes = fh.read(need_bytes)
        except OSError:
            return None
        raw = memoryview(raw_bytes)
    else:
        mv = memoryview(source)
        off = hdr["data_offset"]
        raw = mv[off:off + need_bytes]

    avail_frames = len(raw) // align
    if avail_frames <= 0:
        return None

    # 1) Fast overview scan (~16k samples across the analyzed span) for peak, RMS, envelope, stereo.
    target_overview = 16000
    stride = max(1, avail_frames // target_overview)
    overview_count = (avail_frames + stride - 1) // stride
    ch_a, ch_b = _decode_slice(raw, code, bits, channels, 0, overview_count, stride=stride)
    if not ch_a:
        return None

    peak = 0.0
    sum_sq = 0.0
    clipping = 0
    mono_ov: list[float] = []
    if ch_b is not None:
        ll = rr = lr = mid_sq = side_sq = 0.0
        for l, r in zip(ch_a, ch_b):
            al, ar = abs(l), abs(r)
            p = al if al > ar else ar
            if p > peak:
                peak = p
            if p >= 0.999:
                clipping += 1
            m = 0.5 * (l + r)
            s = 0.5 * (l - r)
            mono_ov.append(m)
            sum_sq += 0.5 * (l * l + r * r)
            ll += l * l
            rr += r * r
            lr += l * r
            mid_sq += m * m
            side_sq += s * s
        denom = math.sqrt(ll * rr)
        corr = round(max(-1.0, min(1.0, lr / denom)), 3) if denom > 1e-12 else 1.0
        side_ratio = math.sqrt(side_sq / mid_sq) if mid_sq > 1e-12 else 0.0
        if corr < -0.1:
            width = "phase_risk"
        elif side_ratio < 0.03:
            width = "mono"
        elif side_ratio < 0.22:
            width = "narrow"
        elif side_ratio < 0.65:
            width = "balanced"
        else:
            width = "wide"
        stereo_info: dict[str, Any] | None = {
            "correlation": corr,
            "side_mid_ratio": round(side_ratio, 3),
            "width": width,
        }
    else:
        for v in ch_a:
            av = abs(v)
            if av > peak:
                peak = av
            if av >= 0.999:
                clipping += 1
            sum_sq += v * v
        mono_ov = ch_a
        stereo_info = None

    if peak <= 1e-7:
        return {
            "silent": True,
            "peak_dbfs": None,
            "rms_dbfs": None,
            "duration_seconds": round(hdr["duration_seconds"], 3),
            "analyzed_seconds": round(avail_frames / rate, 3),
            "summary": "silent audio (no measurable signal)",
        }

    # Block RMS envelope (~20 ms blocks over overview samples)
    eff_rate = rate / stride
    blk = max(4, int(eff_rate * 0.02))
    block_rms: list[float] = []
    for i in range(0, len(mono_ov), blk):
        seg = mono_ov[i:i + blk]
        if seg:
            block_rms.append(math.sqrt(sum(x * x for x in seg) / len(seg)))

    active_thresh = max(1e-4, peak * 0.015)  # ~-36 dB below peak (or -80 dBFS floor)
    active_blocks = [i for i, r in enumerate(block_rms) if r >= active_thresh]
    if active_blocks:
        first_b, last_b = active_blocks[0], active_blocks[-1]
        active_dur = ((last_b - first_b + 1) * blk) / eff_rate
        active_rms_vals = [block_rms[i] for i in range(first_b, last_b + 1)]
        rms_active = math.sqrt(sum(r * r for r in active_rms_vals) / len(active_rms_vals))
        peak_blk_rms = max(active_rms_vals)
        # Measure initial onset attack to the FIRST strong transient peak (>= 55% of max block RMS),
        # so multi-hit loops are not misclassified as slow-attack pads.
        first_peak_rel = next(
            (i for i, v in enumerate(active_rms_vals)
             if v >= peak_blk_rms * 0.55 and (i + 1 >= len(active_rms_vals) or v >= active_rms_vals[i + 1])),
            max(range(len(active_rms_vals)), key=lambda i: active_rms_vals[i]),
        )
        attack_ms = round(max(0.0, first_peak_rel * blk / eff_rate * 1000.0), 1)
        tail_start = max(1, int(len(active_rms_vals) * 0.7))
        tail_rms = math.sqrt(sum(r * r for r in active_rms_vals[tail_start:]) / max(1, len(active_rms_vals) - tail_start))
        decay_ratio = tail_rms / peak_blk_rms if peak_blk_rms > 1e-12 else 0.0
    else:
        first_b, last_b = 0, max(0, len(block_rms) - 1)
        active_dur = avail_frames / rate
        attack_ms = 0.0
        rms_active = math.sqrt(sum_sq / len(mono_ov))
        decay_ratio = 1.0

    rms_total = math.sqrt(sum_sq / len(mono_ov))
    peak_dbfs = _dbfs(peak)
    rms_dbfs = _dbfs(rms_active)
    overall_rms_dbfs = _dbfs(rms_total)
    crest_db = round((peak_dbfs - rms_dbfs), 1) if (peak_dbfs is not None and rms_dbfs is not None) else None

    if active_dur <= 0.65 and (decay_ratio < 0.28 or (crest_db is not None and crest_db >= 11.0)):
        envelope = "percussive"
    elif attack_ms <= 65.0 and decay_ratio < 0.35:
        envelope = "plucked"
    elif attack_ms >= 150.0 and (crest_db is None or crest_db < 15.0):
        envelope = "pad_or_swell"
    elif active_dur > 1.2 and crest_db is not None and crest_db >= 13.0:
        envelope = "rhythmic"
    else:
        envelope = "sustained"

    # 2) Full-rate contiguous FFT windows over the active region (zero aliasing!).
    fft_n = 2048 if rate >= 32000 else 1024
    while fft_n > 256 and fft_n > avail_frames:
        fft_n //= 2
    # Select up to 6 active window start frames (including the loudest block).
    start_active_frame = min(max(0, first_b * blk * stride), max(0, avail_frames - fft_n))
    end_active_frame = min(max(start_active_frame, (last_b + 1) * blk * stride - fft_n), max(0, avail_frames - fft_n))
    n_win = 1 if end_active_frame <= start_active_frame else min(6, max(2, (end_active_frame - start_active_frame) // fft_n + 1))
    starts: list[int] = []
    if n_win == 1:
        starts = [start_active_frame]
    else:
        for k in range(n_win):
            starts.append(start_active_frame + (end_active_frame - start_active_frame) * k // (n_win - 1))

    acc_power = [0.0] * (fft_n // 2 + 1)
    loudest_win: list[float] | None = None
    loudest_e = -1.0
    for st in starts:
        cnt = min(fft_n, avail_frames - st)
        if cnt < 64:
            continue
        wa, wb = _decode_slice(raw, code, bits, channels, st, cnt, stride=1)
        win = [0.5 * (l + r) for l, r in zip(wa, wb)] if wb is not None else wa
        we = sum(x * x for x in win)
        if we > loudest_e:
            loudest_e = we
            loudest_win = win
        if we <= 1e-10:
            continue
        pw = _rfft_power(win, fft_n)
        for bi, val in enumerate(pw):
            acc_power[bi] += val

    bin_hz = rate / fft_n
    bands = {"sub": 0.0, "bass": 0.0, "low_mid": 0.0, "high_mid": 0.0, "high": 0.0}
    total_pw = 0.0
    weighted_hz = 0.0
    for bi in range(1, len(acc_power)):
        hz = bi * bin_hz
        pw = acc_power[bi]
        total_pw += pw
        weighted_hz += hz * pw
        if hz < 80.0:
            bands["sub"] += pw
        elif hz < 250.0:
            bands["bass"] += pw
        elif hz < 800.0:
            bands["low_mid"] += pw
        elif hz < 4000.0:
            bands["high_mid"] += pw
        else:
            bands["high"] += pw

    if total_pw > 1e-15:
        bands_pct = {k: round(100.0 * v / total_pw, 1) for k, v in bands.items()}
        centroid_hz = round(weighted_hz / total_pw, 1)
    else:
        bands_pct = {k: 0.0 for k in bands}
        centroid_hz = 0.0

    low_total = bands_pct["sub"] + bands_pct["bass"]
    if low_total >= 70.0 and centroid_hz < 450.0:
        brightness = "sub_heavy"
    elif centroid_hz < 750.0:
        brightness = "dark"
    elif centroid_hz < 1600.0:
        brightness = "warm"
    elif centroid_hz < 3200.0:
        brightness = "balanced"
    elif centroid_hz < 5500.0:
        brightness = "bright"
    else:
        brightness = "very_bright"

    pitch = _estimate_pitch(loudest_win, rate) if loudest_win is not None else None

    # Compact summary for fast comparison during sound selection / mixdown review.
    if channels == 1:
        ch_tag = "mono"
    elif stereo_info:
        w = stereo_info["width"]
        ch_tag = "centered stereo" if w == "mono" else f"{w} stereo"
    else:
        ch_tag = f"{channels}ch"
    parts = [f"{brightness} {envelope} {ch_tag}"]
    if peak_dbfs is not None and rms_dbfs is not None:
        parts.append(f"peak {peak_dbfs} dBFS, active RMS {rms_dbfs} dBFS")
    if centroid_hz > 0:
        parts.append(f"centroid {int(round(centroid_hz))} Hz")
    parts.append(f"sub/bass {round(low_total)}%, mid {round(bands_pct['low_mid'] + bands_pct['high_mid'])}%, high {round(bands_pct['high'])}%")
    if pitch is not None:
        parts.append(f"tonal ~{pitch[1]} ({pitch[0]} Hz)")
    if clipping > 0:
        parts.append("near-0 dBFS clipping detected")

    out: dict[str, Any] = {
        "silent": False,
        "peak_dbfs": peak_dbfs,
        "rms_dbfs": rms_dbfs,
        "overall_rms_dbfs": overall_rms_dbfs,
        "crest_db": crest_db,
        "clipping_detected": clipping > 0,
        "duration_seconds": round(hdr["duration_seconds"], 3),
        "active_duration_seconds": round(active_dur, 3),
        "attack_ms": attack_ms,
        "envelope": envelope,
        "spectral_centroid_hz": centroid_hz,
        "bands_pct": bands_pct,
        "brightness": brightness,
        "summary": "; ".join(parts),
    }
    if stereo_info is not None:
        out["stereo"] = stereo_info
    if pitch is not None:
        out["estimated_pitch_hz"] = pitch[0]
        out["estimated_note"] = pitch[1]
    if avail_frames < total_frames:
        out["analyzed_seconds"] = round(avail_frames / rate, 3)
    return out
