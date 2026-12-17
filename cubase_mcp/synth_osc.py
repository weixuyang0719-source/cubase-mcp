"""Typed Serum 2 WT controls, using selector labels observed on each oscillator."""

import math
import re

# (native name, controller text on A, B, C). Compressed only when all three agree.
SELECTORS = (
    (None, "Off"),
    ("kSync", "Sync"),
    ("kBendPos", "Bend +"),
    ("kBendNeg", "Bend -"),
    ("kBendPosNeg", "Bend +/-"),
    ("kPWM", "PWM"),
    ("kASYMPos", "Asym +"),
    ("kASYMNeg", "Asym -"),
    ("kASYMPosNeg", "Asym +/-"),
    ("kFlip", "Flip"),
    ("kDLM", "Mirror"),
    ("kRemap_1", "Remap 1"),
    ("kRemap_2", "Remap 2"),
    ("kRemap_3", "Remap 3"),
    ("kRemap_4", "Remap 4"),
    ("kQuantize", "Quantize"),
    ("kEvenOdd", "Odd/Even"),
    ("kFilterLPF", "LPF"),
    ("kFilterHPF", "HPF"),
    ("kDistTube", "Tube"),
    ("kDistSoftClip", "Soft Clip"),
    ("kDistHardClip", "Hard Clip"),
    ("kDistDiode1", "Diode 1"),
    ("kDistDiode2", "Diode 2"),
    ("kDistLinFold", "Linear Fold"),
    ("kDistSinFold", "Sine Fold"),
    ("kDistZeroSquare", "Zero-Square"),
    ("kDistAsym", "Asym"),
    ("kDistRectify", "Rectify"),
    ("kDistSineShaper", "Sine Shaper"),
    ("kDistStompBox", "Stomp Box"),
    ("kDistTapeSat", "Tape Sat."),
    ("kDistSoftSat", "Soft Sat."),
    ("kFM_OSC", "FM (B)", "FM (A)", "FM (A)"),
    ("kFM_OSC2", "FM (C)", "FM (C)", "FM (B)"),
    ("kFM_NOISE", "FM (Noise)"),
    ("kFM_SUB", "FM (Sub)"),
    ("kFM_FILT1", "FM (Filter 1)"),
    ("kFM_FILT2", "FM (Filter 2)"),
    ("kFMX_OSC", "FME (B)", "FME (A)", "FME (A)"),
    ("kFMX_OSC2", "FME (C)", "FME (C)", "FME (B)"),
    ("kFMX_NOISE", "FME (Noise)"),
    ("kFMX_SUB", "FME (Sub)"),
    ("kFMX_FILT1", "FME (Filter 1)"),
    ("kFMX_FILT2", "FME (Filter 2)"),
    ("kFMP_OSC", "FML (B)", "FML (A)", "FML (A)"),
    ("kFMP_OSC2", "FML (C)", "FML (C)", "FML (B)"),
    ("kFMP_NOISE", "FML (Noise)"),
    ("kFMP_SUB", "FML (Sub)"),
    ("kFMP_FILT1", "FML (Filter 1)"),
    ("kFMP_FILT2", "FML (Filter 2)"),
    ("kPD_OSC", "PD (B)", "PD (A)", "PD (A)"),
    ("kPD_OSC2", "PD (C)", "PD (C)", "PD (B)"),
    ("kPD_NOISE", "PD (Noise)"),
    ("kPD_SUB", "PD (Sub)"),
    ("kPD_FILT1", "PD (Filter 1)"),
    ("kPD_FILT2", "PD (Filter 2)"),
    ("kSelfPD", "PD (Self)"),
    ("kAM_OSC", "AM (B)", "AM (A)", "AM (A)"),
    ("kAM_OSC2", "AM (C)", "AM (C)", "AM (B)"),
    ("kAM_NOISE", "AM (Noise)"),
    ("kAM_SUB", "AM (Sub)"),
    ("kAM_FILT1", "AM (Filter 1)"),
    ("kAM_FILT2", "AM (Filter 2)"),
    ("kRM_OSC", "RM (B)", "RM (A)", "RM (A)"),
    ("kRM_OSC2", "RM (C)", "RM (C)", "RM (B)"),
    ("kRM_NOISE", "RM (Noise)"),
    ("kRM_SUB", "RM (Sub)"),
    ("kRM_FILT1", "RM (Filter 1)"),
    ("kRM_FILT2", "RM (Filter 2)"),
)


def catalog(index):
    return [(row[0], row[1 if len(row) == 2 else index + 1]) for row in SELECTORS]


def key(s):
    # Bend +, Bend - and Bend +/- are distinct labels.
    return re.sub(r"[\s_().]", "", str(s).casefold())


OSC_KEYS = frozenset(
    (
        "on",
        "level",
        "detune",
        "loop_start",
        "loop_end",
        "start",
        "end",
        "crossfade",
        "loop",
        "reverse",
        "pan",
        "voices",
    )
)
WT_KEYS = frozenset(("warp", "warp2", "frame", "position"))
FILTER_KEYS = frozenset(("type", "cutoff", "cutoff_hz", "mix", "drive", "resonance", "on", "keytrack"))


def reroute(o, typ, index, edit):
    """Send typed fields to the module that stores them. 2.0.20 named controls only.

    'Noise', 'Sub', 'WT A' or 'Sample A' address the body inside Oscillator N,
    while level / on / pan / voices and the sample window are stored on
    Oscillator N itself; warp and frame are stored on the WT body. Returns the
    edit left for the addressed module and a list of
    (owner type, owner index, owner module, owner edit, owner key). The owner
    write is the one target='Osc N' / 'WT N' would have made.
    """
    if typ == "Oscillator":
        parent = o.get(f"Oscillator{index}")
        moved = WT_KEYS & edit.keys()
        child = (
            next((k for k in parent or () if k.startswith("WTOsc")), None) if index in (0, 1, 2) else None
        )
        if not moved or child is None or not isinstance(parent[child], dict):
            return edit, []
        owner = ("WTOsc", index, parent[child], child)
    elif typ.endswith("Osc"):
        key = f"Oscillator{index}"
        parent = o.get(key)
        moved = OSC_KEYS & edit.keys()
        if not moved or not isinstance(parent, dict):
            return edit, []
        owner = ("Oscillator", index, parent, key)
    else:
        return edit, []
    rest = {k: v for k, v in edit.items() if k not in moved}
    part = {k: v for k, v in edit.items() if k in moved}
    return rest, [(owner[0], owner[1], owner[2], part, owner[3])]


def unused(typ, edit, version):
    """Top-level fields of a set / filter edit that nothing reads for this module type."""
    known = {"op", "target", "params"}
    named = version == "2.0.20"
    if typ == "Macro":
        known.add("name")
    elif typ == "VoiceFilter" and named:
        known |= FILTER_KEYS
    elif typ == "Oscillator":
        known.add("voices")
        if named:
            known |= OSC_KEYS
    elif typ == "WTOsc":
        known |= WT_KEYS
    elif typ == "LFO":
        known |= {"division", "hz", "points"}
    return sorted(k for k in edit if k not in known)


def selector(index, mode, src):
    if src is not None:
        # "Osc B" / "oscillator b" is the panel's "B".
        short = re.fullmatch(r"\s*osc(?:illator)?\s*([abc])\s*", str(src), re.I)
        if short:
            src = short[1].upper()
        mode = f"{mode} ({src})"
    options = catalog(index)
    matches = [v for v, name in options if name == mode or (v and v == mode)]
    if not matches:
        matches = [v for v, name in options if key(name) == key(mode)]
    if len(matches) != 1:
        raise ValueError(
            f"Warp source unavailable for WT {'ABC'[index]}. Choose a controller label: {[name for _, name in options]}"
        )
    return matches[0]


def waves(obj):
    return (
        len(obj["embeddedWTData"]) // 2048 if obj.get("embeddedWTData") else obj.get("numFrames", 0) // 2048
    )


def typed(typ, index, v, edit, values, version):
    """Optional musical units. Plain param keys remain available even on other versions."""
    if not {"warp", "warp2", "frame", "voices", "position"} & edit.keys():
        return
    if "voices" in edit:
        if typ != "Oscillator":
            raise ValueError("Use target='Osc A' for voices")
        n = edit["voices"]
        if type(n) is not int or not 1 <= n <= 16:
            raise ValueError("Serum 2 Unison has 1..16 voices")
        values["Unison"] = None if n == 1 else n
    if not {"warp", "warp2", "frame", "position"} & edit.keys():
        return
    if typ != "WTOsc" or index not in (0, 1, 2):
        raise ValueError("Use target='WT A', 'WT B' or 'WT C' for warp or frame")
    if "frame" in edit and "position" in edit:
        raise ValueError("Use frame (1-based) or position (0..1)")
    if "frame" in edit:
        count = waves(v)
        n = edit["frame"]
        if not count:
            raise ValueError("No known table length. Use position (0..1) or supply a wave.")
        if type(n) is not int or not 1 <= n <= count:
            raise ValueError(f"Select frame 1..{count} in this table")
        pos = (n - 1) / max(1, count - 1)
    elif "position" in edit:
        pos = float(edit["position"])
        if not 0 <= pos <= 1:
            raise ValueError("Use position in 0..1, or params.TablePos in native units")
    else:
        pos = None
    if pos is not None:
        values["TablePos"] = 1 + 255 * pos if pos else None
    for suffix in ("", "2"):
        name = "warp" + suffix
        if name not in edit:
            continue
        arg = edit[name]
        if not isinstance(arg, dict):
            arg = {"mode": arg}
        if "mode" in arg:
            if version != "2.0.20":
                raise ValueError(
                    "Named Warp choices qualified for Serum 2.0.20 only. Supply native params.WarpMenu on other versions."
                )
            values["WarpMenu" + suffix] = selector(index, arg["mode"], arg.get("source"))
        elif "source" in arg or not (arg.keys() & {"amount", "var"}):
            raise ValueError('Use warp={"mode":"FM","source":"B","amount":"28%"}')
        if "amount" in arg:
            amt = arg["amount"]
            amt = float(amt[:-1]) / 100 if isinstance(amt, str) and amt.endswith("%") else float(amt)
            if not 0 <= amt <= 1:
                raise ValueError("Warp amount is knob travel in 0..1 or a percent string")
            values["Warp" + suffix] = amt
        if "var" in arg:
            values["WarpVar" + suffix] = arg["var"]


def describe(v, index, p):
    opts = dict(catalog(index))

    def stage(suffix):
        value = p.get("kParamWarpMenu" + suffix)
        return dict(mode=opts.get(value), key=value, amount=p.get("kParamWarp" + suffix))

    pos = (p.get("kParamTablePos", 1) - 1) / 255
    count = waves(v)
    frame = min(count, 1 + math.floor(count * pos)) if count and 0 <= pos <= 1 else None
    return dict(warp=stage(""), warp2=stage("2"), position=round(pos, 10), frame=frame)
