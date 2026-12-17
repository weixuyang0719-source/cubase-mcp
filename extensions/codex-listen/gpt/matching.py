"""Level-match stereo float audition copies. No stream capture, gain writes or DSP dependencies."""
import math


def _measure(pcm, sr):
    """Complete K-weighted 400 ms blocks, 100 ms hop. Reset between discontinuous ranges."""
    if len(pcm) == 0 or len(pcm) % 8 or not math.isfinite(sr) or sr <= 2 * 1681.9744509555319:
        raise ValueError("invalid_stereo_pcm_or_rate")
    # De Man retuning of the two BS.1770 K-weighting sections for this rate.
    k = math.tan(math.pi * 1681.9744509555319 / sr)
    h = 10.0 ** (3.99984385397 / 20.0)
    m = h ** 0.499666774155
    q = k / 0.7071752369554193
    d = 1.0 + q + k*k
    b0, b1, b2 = (h + m*q + k*k)/d, 2.0*(k*k-h)/d, (h-m*q+k*k)/d
    a1, a2 = 2.0*(k*k-1.0)/d, (1.0-q+k*k)/d
    k = math.tan(math.pi * 38.13547087613982 / sr)
    q = k / 0.5003270373253953
    d = 1.0 + q + k*k
    c1, c2 = 2.0*(k*k-1.0)/d, (1.0-q+k*k)/d
    ls1 = ls2 = lr1 = lr2 = rs1 = rs2 = rr1 = rr2 = 0.0
    n = len(pcm)//8
    values = memoryview(pcm).cast("f")
    peak = 0.0
    energies = []
    partial = 0.0
    i = 0
    # Keep each 100 ms sum local. Subtracting total energy loses quiet tails.
    while i < n:
        end = min(n, round((len(energies)+1)*sr/10.0))
        power = 0.0
        for j in range(2*i, 2*end, 2):
            left, right = values[j], values[j+1]
            peak = max(peak, abs(left), abs(right))
            x = b0*left + ls1
            ls1, ls2 = b1*left - a1*x + ls2, b2*left - a2*x
            y = x + lr1
            lr1, lr2 = lr2 - 2.0*x - c1*y, x - c2*y
            x = b0*right + rs1
            rs1, rs2 = b1*right - a1*x + rs2, b2*right - a2*x
            z = x + rr1
            rr1, rr2 = rr2 - 2.0*x - c1*z, x - c2*z
            power += y*y + z*z
        if not math.isfinite(power):
            raise ValueError("nonfinite_audio")
        if end == round((len(energies)+1)*sr/10.0):
            energies.append((power, end-i))
        else:
            partial = power
        i = end
    blocks = [sum(p for p, _ in energies[i:i+4])/sum(f for _, f in energies[i:i+4])
              for i in range(len(energies)-3)]
    if not blocks:
        blocks = [(partial + sum(p for p, _ in energies))/n]
    return blocks, peak, n < round(0.4*sr)


def _level(blocks, short, gain=0.0):
    # Strictly shorter than 400 ms uses a separate non-integrated metric.
    if short:
        power = blocks[0]
    else:
        threshold = 10.0**((-70.0 + 0.691 - gain)/10.0)
        absolute = [b for b in blocks if b >= threshold]
        if not absolute:
            return None
        gate = sum(absolute)/(10.0*len(absolute))
        relative = [b for b in absolute if b >= gate]
        power = sum(relative)/len(relative)
    return -0.691 + 10*math.log10(power) + gain if power > 0 else None


def _scale(raw, db):
    if db == 0:
        return raw
    out = bytearray(raw)
    v = memoryview(out).cast("f")
    factor = 10.0**(db/20.0)
    for i, value in enumerate(v):
        v[i] = value * factor
    return bytes(out)


def match(a, b, sr):
    """Attenuate only, one static gain per stereo take. Keep raw pins immutable."""
    metrics = [_measure(raw, sr) for raw in (a, b)]
    short = metrics[0][2]
    if len(a) != len(b) or metrics[1][2] != short:
        raise ValueError("ranges_differ")
    before = [_level(blocks, short) for blocks, _, _ in metrics]
    peak = [20*math.log10(p) if p else None for _, p, _ in metrics]
    info = dict(method="K_weighted_short_ungated" if short else "BS1770_K_gated_400ms",
                unit="dB_K_short" if short else "LUFS", input=before, output=before,
                sample_peak_dbfs=peak, gain_db=[0.0, 0.0], matched=False)
    if None in peak or None in before:
        info["reason"] = "silent" if None in peak else "below_gate"
        return a, b, info
    # A sample-peak ceiling, not a true-peak limiter. Re-evaluate the absolute
    # loudness gate after attenuation, without ever changing a user's project.
    limits = [min(0.0, -1.0-p) for p in peak]
    target = min(x+limit for x, limit in zip(before, limits))
    gain = [min(limit, target-x) for limit, x in zip(limits, before)]
    for _ in range(8):
        output = [_level(m[0], short, db) for m, db in zip(metrics, gain)]
        if None in output:
            info["reason"] = "below_gate_after_trim"
            return a, b, info
        if abs(output[0]-output[1]) <= 0.01:
            info.update(output=output, gain_db=gain, matched=True)
            return _scale(a, gain[0]), _scale(b, gain[1]), info
        gain = [db + min(output)-x for db, x in zip(gain, output)]
    info["reason"] = "gate_unstable"
    return a, b, info
