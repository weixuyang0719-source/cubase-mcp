"""Serum 2.0.20 time controls. Read-only unit/step measurements made via IEditController.

Time is stored in plain processor units; the choice of tempo mode changes
its interpretation. The LFO controller omits disabled dotted/triplet steps
by pointing at the preceding value on a 42-interval scale.
"""

import math
import re


def _clock():
    grid = []
    for s in [32, 16, 8, 4, 2, 1]:
        label = f"{s} bar" if s > 1 else "bar"
        dot = f"{s * 0.75:g} bar" if s > 1 else "1/2."
        grid.extend((label, dot, label + " t"))
    for d in (2, 4, 8, 16, 32, 64, 128, 256):
        grid.extend((f"1/{d}", f"1/{2 * d}.", f"1/{d} t"))
    return tuple(grid + ["fast"])


LFO = _clock()
ENV = tuple(["fast", "1/1024", "1/512 t", "1/1024.", "1/512"] + list(reversed(LFO[:-1])))
ENV_FIELDS = ("Attack", "Hold", "Decay", "Release")
LFO_FIELDS = ("Rate", "Rise", "Delay")
NAMES = {
    "attackcurve": "Curve1",
    "decaycurve": "Curve2",
    "releasecurve": "Curve3",
    "attack": "Attack",
    "hold": "Hold",
    "decay": "Decay",
    "release": "Release",
    "sustain": "Sustain",
    "start": "Start",
    "end": "End",
    "curve1": "Curve1",
    "curve2": "Curve2",
    "curve3": "Curve3",
    "phase": "Phase",
    "beatsync": "BeatSync",
    "sync": "BeatSync",
    "rate": "Rate",
    "rise": "Rise",
    "delay": "Delay",
    "smooth": "Smooth",
    "rate10x": "Rate10x",
    "dotted": "Dotted",
    "triplets": "Triplets",
    "mode": "Mode",
}


def key(s):
    short = s.removeprefix("kParam")
    return NAMES.get(re.sub(r"[\s_-]", "", short).lower(), short)


def label(raw):
    txt = re.sub(r"\s+", "", str(raw)).lower().replace("bars", "bar")
    txt = txt.replace("triplet", "t").replace("dotted", ".")
    if txt in ("fast", "off"):
        return "Off" if txt == "off" else "fast"
    if not ("/" in txt or "bar" in txt):
        return None
    tail = txt[-1] if txt[-1] in ".dt" else ""
    if tail:
        txt = txt[:-1]
    if txt in ("1", "1/1", "1bar", "bar"):
        txt = "bar"
    if txt.endswith("bar"):
        n = txt[:-3]
        txt = n + " bar" if n else "bar"
        if tail in ("d", "."):
            return f"{float(n or 1) * 1.5:g} bar"
    return txt + (" t" if tail == "t" else "." if tail else "")


def current(p, k, default=0):
    return p.get("kParam" + k, default)


def normal_time(text):
    value = text.strip().lower()
    for suffix, scale in (("ms", 0.001), ("s", 1.0)):
        if value.endswith(suffix):
            return float(value[: -len(suffix)]) * scale
    return None


def prepare(typ, prior, values, edit):
    if typ not in ("Env", "LFO"):
        return values, {}
    data = {key(k): v for k, v in values.items()}
    original = bool(current(prior, "BeatSync", int(typ == "LFO")))
    mode = None
    requested = {}
    if typ == "LFO":
        if "division" in edit:
            data["Rate"] = edit["division"]
        if "hz" in edit:
            if "division" in edit:
                raise ValueError("Choose a clock division or Hz for LFO Rate")
            data["Rate"] = str(edit["hz"]) + " Hz"
    fields = ENV_FIELDS if typ == "Env" else LFO_FIELDS
    for name in fields:
        value = data.get(name)
        if not isinstance(value, str):
            continue
        step = label(value)
        if typ == "LFO" and name != "Rate" and step == "Off":
            # Off is plain 0 with BeatSync on (step 42 -> 4 * 0 / 42) and a zero
            # time with it off. It names no clock mode, so it neither flips the
            # shared switch nor conflicts with an Hz / ms request beside it.
            data[name] = 0.0
            requested[name] = value
            continue
        if step is not None:
            if typ == "Env":
                if step not in ENV:
                    raise ValueError(f"Unknown ENV step {value!r}. Use one of {ENV}")
                data[name] = 32 * (ENV.index(step) / 46) ** 5
            else:
                display = step
                if name != "Rate" and step == "Off":
                    display = "fast"
                if display not in LFO or (name != "Rate" and step == "fast"):
                    raise ValueError(f"Unknown LFO step {step!r}. Use one of {LFO} or Off for Delay/Rise")
                k = LFO.index(display)
                flag = {1: "Dotted", 2: "Triplets"}.get(k % 3)
                if flag:
                    if flag in data and not data[flag]:
                        raise ValueError(f"{step} requires {flag} on")
                    data[flag] = 1
                data[name] = 100 * (k / 42) ** 4 if name == "Rate" else 4 * ((42 - k) / 42)
            request_sync = True
        else:
            if name == "Rate" and value.strip().casefold().endswith("hz"):
                hz = float(value.strip()[:-2])
                if hz > 100 and "Rate10x" not in data:
                    data["Rate10x"] = 1
                data[name] = hz / (10 if data.get("Rate10x", current(prior, "Rate10x")) else 1)
            else:
                secs = normal_time(value)
                if name == "Rate" or secs is None:
                    raise ValueError(
                        "Use Hz, a division or a native numeric Rate"
                        if name == "Rate"
                        else f"Use ms/s, a division or a native numeric value for {name}"
                    )
                data[name] = secs
            request_sync = False
        requested[name] = value
        if mode is not None and mode != request_sync:
            raise ValueError("The same module shares one BeatSync switch across its times.")
        mode = request_sync
    if mode is not None:
        if "BeatSync" in data and bool(data["BeatSync"]) != mode:
            raise ValueError("BeatSync conflicts with the requested time units.")
        if original != mode or "BeatSync" in data:
            data["BeatSync"] = int(mode)
    if "BeatSync" in data and bool(data["BeatSync"]) != original:
        return data, dict(
            clock_changed=True,
            beat_sync=bool(data["BeatSync"]),
            also_affects=[v for v in fields if v not in requested and v not in data],
        )
    return data, {}


def defaults(key):
    if key.startswith("Env"):
        return {
            "Attack": 0.001 if key == "Env0" else 32 * 0.11**5,
            "Hold": 0.0,
            "Decay": 1.0,
            "Release": 32 * 0.215**5,
            "Sustain": 1.0,
            **({"Start": 0.0, "End": 0.0} if key in ("Env1", "Env2", "Env3") else {}),
            "Curve1": 60.0 if key == "Env0" else 40.0,
            "Curve2": 60.0,
            "Curve3": 60.0,
            "BeatSync": 0,
        }
    return {
        "Rate": 6.25,
        "Rise": 0.0,
        "Delay": 0.0,
        "BeatSync": 1,
        "Dotted": 0,
        "Triplets": 0,
        "Rate10x": 0,
    }


def time_labels(typ, p, tag="", verified=False):
    if verified:
        p = {"kParam" + k: v for k, v in defaults(tag).items()} | p
    synced = bool(current(p, "BeatSync", int(typ == "LFO")))
    out = dict(beat_sync=synced)
    if typ == "Env":
        vals = {k: float(current(p, k)) for k in ENV_FIELDS if "kParam" + k in p}
        if synced:
            out["divisions"] = {k: ENV[round(46 * (v / 32) ** 0.2)] for k, v in vals.items() if 0 <= v <= 32}
        else:
            out["milliseconds"] = {k: round(v * 1000, 6) for k, v in vals.items()}
    elif typ == "LFO":
        rate = float(current(p, "Rate", 6.25))
        if not synced:
            out["hz"] = round(rate * (10 if current(p, "Rate10x") else 1), 8)
            out["milliseconds"] = {
                k: round(float(current(p, k)) * 1000, 6) for k in ("Rise", "Delay") if "kParam" + k in p
            }
        elif 0 <= rate <= 100:

            def step(normalized, other=False):
                if not 0 <= normalized <= 1:
                    return None
                pos = math.floor(normalized * 42 + 0.5)
                if other:
                    pos = 42 - pos
                if pos % 3 == 2 and not current(p, "Triplets"):
                    pos -= 1
                if pos % 3 == 1 and not current(p, "Dotted"):
                    pos -= 1
                return "Off" if other and pos == 42 else LFO[pos]

            out["division"] = step((rate / 100) ** 0.25)
            out["divisions"] = {
                name: step(float(current(p, name)) / 4, True)
                for name in ("Rise", "Delay")
                if "kParam" + name in p
            }
    return out
