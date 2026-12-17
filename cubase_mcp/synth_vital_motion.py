"""Vital 1.5.5. Readable controls in addition to native scalar settings.

The built-in clock, sync, destination and Frame labels use the installed
VST3's serialized values and corresponding parameter strings. User points
are phase, level (bottom=0), then optional power. File ordinates go down.
"""

import math
import re
import base64
import array
from pathlib import Path
from .synth_wave import samples
from .synth_vital_tables import oscillator
from .synth_codec import sha

CLOCK = ("Seconds", "Tempo", "Tempo Dotted", "Tempo Triplets", "Keytrack")
MODE = ("Trigger", "Sync", "Envelope", "Sustain Envelope", "Loop Point", "Loop Hold", "Point Cycle")
DIVISIONS = (
    "Freeze",
    "32/1",
    "16/1",
    "8/1",
    "4/1",
    "2/1",
    "1/1",
    "1/2",
    "1/4",
    "1/8",
    "1/16",
    "1/32",
    "1/64",
)
DESTINATIONS = (
    "FILTER 1",
    "FILTER 2",
    "FILTER 1+2",
    "EFFECTS",
    "DIRECT OUT",
    "CHORUS",
    "COMPRESSOR",
    "DELAY",
    "DISTORTION",
    "EQUALIZER",
    "FX FILTER",
    "FLANGER",
    "PHASER",
    "REVERB",
    "Shelf",
)


def choices():
    return dict(
        sync=list(CLOCK),
        mode=list(MODE),
        division=list(DIVISIONS),
        suffixes=["T", "D"],
        delay_style=["Mono", "Stereo", "Ping Pong", "Mid Ping Pong"],
        fx_clocks={
            "delay/aux": list(DIVISIONS[4:]),
            "chorus/flanger/phaser": list(DIVISIONS[:11]),
            "formats": ["1/8D", "1/16T", "240ms", "2.4Hz"],
        },
        destination_display=list(DESTINATIONS),
        frame="0..256, fractional allowed",
        points="phase, level (bottom 0), curve power",
    )


def opt(v, table):
    if isinstance(v, (float, int)) and 0 <= v < len(table) and int(v) == v:
        return table[int(v)]
    return None


def number(v, table):
    if not isinstance(v, str):
        return v
    for i, label in enumerate(table):
        if label.casefold() == v.strip().casefold():
            return i
    raise ValueError("Use one of: " + ", ".join(table))


def unit(x):
    x = float(x)
    if not 0 <= x <= 1:
        raise ValueError("Use a fraction in 0..1")
    return x


def timing(row, tag, v):
    label = str(v).strip().lower().replace(" ", "")
    units = re.fullmatch(r"([0-9]*\.?[0-9]+)(hz|ms|s)", label)
    if units:
        n = float(units[1])
        if not math.isfinite(n) or n <= 0:
            raise ValueError("Expected positive Hz or a positive period")
        hz = n if units[2] == "hz" else (1000 if units[2] == "ms" else 1) / n
        row[tag + "sync"] = 0
        row[tag + "frequency"] = math.log2(hz)
        return
    if label == "keytrack":
        row[tag + "sync"] = 4
        return
    kind = 3 if label.endswith("t") else 2 if label.endswith("d") else 1
    row[tag + "sync"] = kind
    row[tag + "tempo"] = number(label[:-1] if kind != 1 else label, DIVISIONS)


def lfo(s, e):
    n = e.get("number", 1)
    if type(n) is not int or not 1 <= n <= len(s.get("lfos", [])):
        raise ValueError("Use the 1-based LFO number")
    shape = s["lfos"][n - 1]
    tag = "lfo_%d_" % n
    p = {tag + k: v for k, v in e.get("params", {}).items()}
    if "rate" in e:
        timing(p, tag, e["rate"])
    if "mode" in e:
        p[tag + "sync_type"] = number(e["mode"], MODE)
    if "phase" in e:
        p[tag + "phase"] = unit(e["phase"])
    if "smooth" in e:
        if type(e["smooth"]) is not bool:
            raise ValueError("Use boolean smooth for curve interpolation")
        shape["smooth"] = e["smooth"]
    if "name" in e:
        if not isinstance(e["name"], str):
            raise ValueError("Supply a text LFO name")
        shape["name"] = e["name"]
    if "points" in e:
        rows = e["points"]
        if not isinstance(rows, list) or not 1 <= len(rows) <= 100:
            raise ValueError("Vital LineGenerator has 100 slots, provide a nonempty points list")
        xy = []
        powers = []
        for i, row in enumerate(rows):
            if not isinstance(row, (list, tuple)) or len(row) not in (2, 3):
                raise ValueError(f"point[{i}] expects [phase, level, optional power]")
            x, y = unit(row[0]), unit(row[1])
            power = float(row[2]) if len(row) == 3 else 0.0
            if xy and x < xy[-2] or not math.isfinite(power):
                raise ValueError(f"point[{i}] needs nondecreasing phase and a finite curve power")
            xy.extend((x, 1 - y))
            powers.append(power)
        shape.update(points=xy, powers=powers, num_points=len(powers))
    return p


def lfos(s):
    out = {}
    for i, shape in enumerate(s.get("lfos", ()), 1):
        tag = "lfo_%d_" % i
        x = shape.get("points", [])
        powers = shape.get("powers", [])
        nodes = [[x[j * 2], 1 - x[j * 2 + 1], p] for j, p in enumerate(powers) if j * 2 + 1 < len(x)]
        item = dict(
            name=shape.get("name"),
            points=nodes,
            smooth=shape.get("smooth", False),
            num_points=shape.get("num_points"),
            phase=s.get(tag + "phase"),
            mode=opt(s.get(tag + "sync_type"), MODE),
            sync=opt(s.get(tag + "sync"), CLOCK),
        )
        kind = s.get(tag + "sync")
        div = opt(s.get(tag + "tempo"), DIVISIONS)
        if kind in (1, 2, 3) and div:
            item["rate"] = div + {1: "", 2: "D", 3: "T"}[kind]
        if kind == 0 and tag + "frequency" in s:
            item["rate_hz"] = 2 ** s[tag + "frequency"]
        out[str(i)] = item
    return out


def source(e):
    return oscillator(e.get("number", e.get("target", "A")))


def voice(e, tag, params):
    if "destination" in e:
        params[tag + "destination"] = number(e["destination"], DESTINATIONS)
    if "on" in e:
        params[tag + "on"] = e["on"]
    if "random_phase" in e:
        params[tag + "random_phase"] = e["random_phase"]
    if tag != "sample_":
        if "frame" in e and "position" in e:
            raise ValueError("Use the displayed frame or normalized position, not both")
        if "frame" in e:
            params[tag + "wave_frame"] = e["frame"]
        if "position" in e:
            params[tag + "wave_frame"] = unit(e["position"]) * 256
        if "voices" in e:
            params[tag + "unison_voices"] = e["voices"]
    return params


def sample(s, e):
    vals, info = samples(e["path"])
    ch = info["channels"]
    n = len(vals) // ch
    mode = e.get("channel", "native")
    if mode == "native":
        if ch > 2:
            raise ValueError("For multichannel samples choose mix or a 1-based channel")
        waves = [vals[i::ch] for i in range(ch)]
    elif mode == "mix":
        waves = [[sum(vals[i : i + ch]) / ch for i in range(0, len(vals), ch)]]
    elif type(mode) is int and 1 <= mode <= ch:
        waves = [vals[mode - 1 :: ch]]
    else:
        raise ValueError("Use native, mix, or an existing 1-based sample channel")

    def encode(wave):
        pcm = array.array("h", (min(32767, max(-32768, round(v * 32768))) for v in wave))
        return base64.b64encode(pcm.tobytes()).decode("ascii")

    patch = s["sample"]
    name = e.get("name", Path(e["path"]).stem)
    if not isinstance(name, str):
        raise ValueError("Use a text sample name")
    patch.update(length=n, name=name, sample_rate=info["source_rate"], samples=encode(waves[0]))
    if len(waves) == 2:
        patch["samples_stereo"] = encode(waves[1])
    else:
        patch.pop("samples_stereo", None)
    return dict(
        **info,
        embedded_channels=len(waves),
        frames=n,
        sample_format="PCM16",
        clipped_samples=sum(1 for w in waves for v in w if abs(v) > 1),
    )


def sample_info(s):
    q = s.get("sample", {})
    if not q:
        return {}
    payloads = [q[k] for k in ("samples", "samples_stereo") if k in q]
    return dict(
        name=q.get("name"),
        length=q.get("length"),
        rate=q.get("sample_rate"),
        channels=len(payloads),
        pcm_sha256=[sha(base64.b64decode(w)) for w in payloads],
    )


def motion_review(s):
    return dict(
        lfos=lfos(s),
        sample=sample_info(s),
        macro_values={k: v for k, v in s.items() if k.startswith("macro_control_")},
        env_times_ms={
            k: v**4 * 1000
            for k, v in s.items()
            if re.fullmatch(r"env_\d+_(attack|decay|delay|hold|release)", k)
        },
        source_routing={
            k[:-12]: opt(v, DESTINATIONS)
            for k, v in s.items()
            if re.fullmatch(r"(osc_\d+|sample)_destination", k)
        },
    )
