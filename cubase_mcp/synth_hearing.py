"""Optional diagnostics on a single unscaled float32 stereo audition.

Spectra share the two channels' power, 20 Hz to min(20 kHz, Nyquist), with
50% overlap and a sine window. The tail is *all* sound after the final
rendered Note Off, including releases, delays, arpeggiators and noise.
No dry/wet separation, RT60 or perceptual quality judgement is implied.
"""

import hashlib
import io
import math
from array import array
from collections import deque
from pathlib import Path


def _off(fmt, notes):
    if fmt.get("phrase_sha256") and hashlib.sha256(notes).hexdigest() != fmt["phrase_sha256"]:
        raise ValueError("phrase mismatch")
    rows = io.BytesIO(notes)
    header = rows.readline().split()
    n = fmt["frames"]
    if list(map(int, header[:2])) != [fmt["sample_rate"], n] or fmt.get("channels", 2) != 2:
        raise ValueError("unexpected preview layout")
    last = count = 0
    for row in rows:
        first, end, _, _, _ = map(int, row.split())
        if not 0 <= first < end <= n:
            raise ValueError("note beyond preview")
        last, count = max(last, end), count + 1
    if fmt.get("notes", count) != count:
        raise ValueError("missing notes")
    return last or None


def _spectral(np, rate, hop):
    # Audio is not downmixed: anti-phase content remains visible.
    if np is None:
        return None
    size = 2 * hop
    window = np.sin(math.pi * (np.arange(size) + 0.5) / size)
    work = np.zeros((2, size), dtype=np.float64)
    power = np.zeros(hop + 1, dtype=np.float64)
    freq = np.fft.rfftfreq(size, d=1.0 / rate)

    pending = 0

    def add():
        bins = np.fft.rfft(work * window)
        power[:] += (bins.real**2 + bins.imag**2).sum(axis=0)
        work[:, :hop] = work[:, hop:]
        work[:, hop:] = 0.0

    def measure(left, right):
        # Note Off can split a block. Never insert a gap into the spectrum.
        nonlocal pending
        i = 0
        while i < len(left):
            n = min(hop - pending, len(left) - i)
            at = hop + pending
            work[0, at : at + n] = left[i : i + n]
            work[1, at : at + n] = right[i : i + n]
            i += n
            pending += n
            if pending == hop:
                add()
                pending = 0

    def finish():
        if pending:
            add()
        add()
        power[-1] *= 0.5
        power[(freq < 20) | (freq > 20000)] = 0
        mass = float(power.sum())
        if mass <= 0:
            return None, None, None
        centroid = round(float((power * freq).sum()) / mass, 1)
        bright = round(100 * float(power[freq >= 4000].sum()) / mass, 3) if rate > 8000 else None
        limits = (20, 100, 250, 500, 2000, 4000, 8000, 20000)
        pct = {
            f"{lo}-{hi}": round(
                float(
                    100 * power[(freq >= lo) & ((freq < hi) if hi < 20000 else (freq <= hi))].sum() / mass
                ),
                6,
            )
            for lo, hi in zip(limits, limits[1:])
            if lo < rate / 2
        }
        return centroid, bright, pct

    return measure, finish


def _tail(rate, hop, total, off, count, energy, powers, recent, forced):
    if off is None:
        return dict(status="no_notes")
    tail = dict(
        last_off_frame=off,
        observed_s=round(count / rate, 5),
        energy_pct=round(100 * energy / total, 5) if total and count else None,
        settle40_s=None,
        below_s=None,
    )
    if forced:
        tail["forced_note_off"] = True
    if not total or not count:
        return dict(tail, status="silent" if not total else "no_window")
    # Local reference keeps a much louder earlier passage out of the gate.
    # Include the tail peak for delayed-onset sounds with no dry signal.
    ref = max(max(recent, default=0.0), max(powers, default=0.0))
    if not ref:
        return dict(tail, status="silent_at_release")
    last = next((i + 1 for i in range(len(powers) - 1, -1, -1) if powers[i] >= ref * 1e-4), 0)
    edge = min(count, last * hop)
    quiet = count - edge
    hold = math.ceil(rate * 0.1)
    tail.update(below_s=round(quiet / rate, 5), resolution_ms=round(1000 * hop / rate, 2), hold_ms=100)
    if count >= hold:
        # A finite end-of-window level remains useful for a clipped tail.
        last_frames = 1 + (count - 1) % hop
        end_power = powers[-1] * last_frames
        if len(powers) > 1:
            end_power += powers[-2] * hop
            last_frames += hop
        tail["end_db_rel"] = (
            round(10 * math.log10(end_power / (ref * last_frames)), 2) if end_power else None
        )
    if count < hold:
        status = "too_short"
    elif not quiet:
        status = "end_active"
    elif quiet < hold:
        status = "hold_incomplete"
    else:
        status = "settled"
        tail["settle40_s"] = round(edge / rate, 5)
    return dict(tail, status=status)


def _measure(path, fmt, notes, tick):
    from .core import loudness

    np = loudness._np
    rate, frames = fmt["sample_rate"], fmt["frames"]
    off = _off(fmt, notes)
    path = Path(path)
    if frames <= 0 or rate <= 0 or path.stat().st_size != frames * 8:
        raise ValueError("unexpected PCM size")
    hop = 1 << max(2, min(12, round(math.log2(rate * 0.020))))
    spectrum = _spectral(np, rate, hop)
    ll = rr = lr = left_sum = right_sum = tail_energy = 0.0
    recent = deque(maxlen=math.ceil(0.25 * rate / hop))
    # Only one double per tail block (about 350 bytes/s), no full PCM copy.
    powers = array("d")
    boundary = off or frames
    with path.open("rb") as f:
        for start, stop in ((0, boundary), (boundary, frames)):
            for index, pos in enumerate(range(start, stop, hop)):
                if index % 16 == 0:
                    tick()
                n = min(hop, stop - pos)
                raw = f.read(n * 8)
                if len(raw) != n * 8:
                    raise ValueError("incomplete PCM")
                left, right = loudness._decode(raw, 2, 3, 4)
                if np is not None:
                    a, b = float((left * left).sum()), float((right * right).sum())
                    lr += float((left * right).sum())
                    left_sum += float(left.sum())
                    right_sum += float(right.sum())
                    spectrum[0](left, right)
                else:
                    a, b = sum(x * x for x in left), sum(x * x for x in right)
                    lr += sum(x * y for x, y in zip(left, right))
                    left_sum += sum(left)
                    right_sum += sum(right)
                if not math.isfinite(a + b):
                    raise ValueError("non-finite PCM")
                ll += a
                rr += b
                if pos < boundary:
                    recent.append((a + b) / n)
                else:
                    powers.append((a + b) / n)
                    tail_energy += a + b
    total = ll + rr
    side = 50 * (1 - 2 * lr / total) if total else None
    var_l, var_r = ll - left_sum**2 / frames, rr - right_sum**2 / frames
    corr = None
    if var_l > 1e-12 * ll and var_r > 1e-12 * rr:
        corr = (lr - left_sum * right_sum / frames) / math.sqrt(var_l * var_r)
        corr = round(max(-1.0, min(1.0, corr)), 5)
    varying = var_l > 1e-12 * ll or var_r > 1e-12 * rr
    centroid, high, bands = spectrum[1]() if spectrum and varying and frames >= hop else (None, None, None)
    result = dict(
        status="ok" if total else "silent",
        centroid_hz=centroid,
        high_band_pct=high,
        side_energy_pct=round(min(100.0, max(0.0, side)), 4) if total else None,
        lr_correlation=corr,
        tail=_tail(
            rate, hop, total, off, frames - boundary, tail_energy, powers, recent, fmt.get("truncated_notes")
        ),
    )
    if bands:
        result["spectrum_pct"] = bands
    if np is None:
        result["spectrum_status"] = "numpy_unavailable"
    elif frames < hop:
        result["spectrum_status"] = "too_short"
    return result


def _delta(reference, take, checkpoint):
    from .core.loudness import _np as np

    aa = bb = ab = diff = 0.0
    g0, g1 = (10 ** (q["gain_db"] / 20.0) for q in (reference, take))
    identical = True
    with reference["wave"].open("rb") as a, take["wave"].open("rb") as b:
        while True:
            if checkpoint:
                checkpoint()
            x, y = a.read(8 * 32768), b.read(8 * 32768)
            if len(x) != len(y):
                raise ValueError("Different preview lengths")
            if not x:
                break
            identical &= x == y
            if np is not None:
                s = np.frombuffer(x, dtype="<f4").astype("float64") * g0
                t = np.frombuffer(y, dtype="<f4").astype("float64") * g1
                aa += float((s * s).sum())
                bb += float((t * t).sum())
                ab += float((s * t).sum())
                diff += float(((t - s) ** 2).sum())
            else:
                for u, v in zip(array("f", x), array("f", y), strict=True):
                    p = u * g0
                    q = v * g1
                    aa += p * p
                    bb += q * q
                    ab += p * q
                    diff += (p - q) ** 2
    if not math.isfinite(aa + bb + diff):
        raise ValueError("Nonfinite audio")
    result = dict(
        status="ok",
        reference=reference["label"],
        identical_raw_samples=identical,
        identical_after_level_match=diff == 0.0,
        same_input_preset=reference.get("input_sha256") == take.get("input_sha256"),
        normalized_dot=round(max(-1.0, min(1.0, ab / math.sqrt(aa * bb))), 6) if min(aa, bb) > 0 else None,
        difference_db_re_reference=round(10 * math.log10(diff / aa), 3) if min(diff, aa) > 0 else None,
    )
    if result["same_input_preset"] and not identical:
        result["repeat_variation"] = True
    if aa == 0:
        result["silent_reference"] = True
    old, new = (r.get("hearing", {}) for r in (reference, take))
    left, right = (r.get("spectrum_pct") or {} for r in (old, new))
    if left and left.keys() == right.keys():
        result["spectrum_delta_pp"] = {k: round(right[k] - v, 5) for k, v in left.items()}
    for label, field in (("centroid_delta_hz", "centroid_hz"), ("side_delta_pp", "side_energy_pct")):
        if old.get(field) is not None and new.get(field) is not None:
            result[label] = round(new[field] - old[field], 4)
    tails = [q.get("tail", {}).get("energy_pct") for q in (old, new)]
    if None not in tails:
        result["tail_delta_pp"] = round(tails[1] - tails[0], 5)
    return result


def compare(rows, checkpoint=None):
    """No peak alignment, delay correction or phase rotation. Units are explicit."""
    cancelled = False

    def tick():
        nonlocal cancelled
        if checkpoint:
            try:
                checkpoint()
            except Exception:
                cancelled = True
                raise

    for take in rows[1:]:
        tick()
        try:
            take["vs_first"] = _delta(rows[0], take, tick)
        except Exception as exc:
            if cancelled:
                raise
            take["vs_first"] = dict(status="unavailable", reason=type(exc).__name__)


def summary(path, fmt, notes, checkpoint=None):
    """Report the raw preview; measurement failure never invalidates an audition."""
    cancelled = False

    def tick():
        nonlocal cancelled
        if checkpoint:
            try:
                checkpoint()
            except Exception:
                cancelled = True
                raise

    try:
        return _measure(path, fmt, notes, tick)
    except Exception as exc:
        if cancelled:
            raise
        return dict(status="unavailable", reason=type(exc).__name__)
