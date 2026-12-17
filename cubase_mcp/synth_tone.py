"""Verified 2.0.20 controller units. Native params remain accessible."""

import re
import math

# Stored type code and literal public VST3 label. None means the default.
FILTERS = (
    ("MgL6", "MG Low 6"),
    (None, "MG Low 12"),
    ("MgL18", "MG Low 18"),
    ("MgL24", "MG Low 24"),
    ("L6", "Low 6"),
    ("L12", "Low 12"),
    ("L18", "Low 18"),
    ("L24", "Low 24"),
    ("H6", "High 6"),
    ("H12", "High 12"),
    ("H18", "High 18"),
    ("H24", "High 24"),
    ("B12", "Band 12"),
    ("B24", "Band 24"),
    ("P12", "Peak 12"),
    ("P24", "Peak 24"),
    ("N12", "Notch 12"),
    ("N24", "Notch 24"),
    ("LH6", "LH 6"),
    ("LH12", "LH 12"),
    ("LB12", "LB 12"),
    ("LP12", "LP 12"),
    ("LN12", "LN 12"),
    ("HB12", "HB 12"),
    ("HP12", "HP 12"),
    ("HN12", "HN 12"),
    ("BP12", "BP 12"),
    ("BN12", "BN 12"),
    ("PP12", "PP 12"),
    ("PN12", "PN 12"),
    ("NN12", "NN 12"),
    ("LBH12", "L/B/H 12"),
    ("LBH24", "L/B/H 24"),
    ("LPH12", "L/P/H 12"),
    ("LPH24", "L/P/H 24"),
    ("LNH12", "L/N/H 12"),
    ("LNH24", "L/N/H 24"),
    ("BPN12", "B/P/N 12"),
    ("BPN24", "B/P/N 24"),
    ("CombP", "Cmb +"),
    ("CombN", "Cmb -"),
    ("CombL6P", "Cmb L6+"),
    ("CombL6N", "Cmb L6-"),
    ("CombH6P", "Cmb H6+"),
    ("CombH6N", "Cmb H6-"),
    ("CombHL6P", "Cmb HL6+"),
    ("CombHL6N", "Cmb HL6-"),
    ("FlangeP", "Flg +"),
    ("FlangeN", "Flg -"),
    ("FlangeL6P", "Flg L6+"),
    ("FlangeL6N", "Flg L6-"),
    ("FlangeH6P", "Flg H6+"),
    ("FlangeH6N", "Flg H6-"),
    ("FlangeHL6P", "Flg HL6+"),
    ("FlangeHL6N", "Flg HL6-"),
    ("Phase12P", "Phs 12+"),
    ("Phase12N", "Phs 12-"),
    ("Phase24P", "Phs 24+"),
    ("Phase24N", "Phs 24-"),
    ("Phase36P", "Phs 36+"),
    ("Phase36N", "Phs 36-"),
    ("Phase48P", "Phs 48+"),
    ("Phase48N", "Phs 48-"),
    ("Phase48L6P", "Phs 48L6+"),
    ("Phase48L6N", "Phs 48L6-"),
    ("Phase48H6P", "Phs 48H6+"),
    ("Phase48H6N", "Phs 48H6-"),
    ("Phase48HL6P", "Phs 48HL6+"),
    ("Phase48HL6N", "Phs 48HL6-"),
    ("FlangePhase12HL6P", "FPhs 12HL6+"),
    ("FlangePhase12HL6N", "FPhs 12HL6-"),
    ("LEQ6", "Low EQ 6"),
    ("LEQ12", "Low EQ 12"),
    ("BEQ12", "Band EQ 12"),
    ("HEQ6", "High EQ 6"),
    ("HEQ12", "High EQ 12"),
    ("RM", "Ring Mod"),
    ("RMT", "Ring Modx2"),
    ("SNH1", "SampHold"),
    ("SNH2", "SampHold-"),
    ("Combs", "Combs"),
    ("Allpasses", "Allpasses"),
    ("Reverb1", "Reverb"),
    ("Scream", "French LP"),
    ("ZDF_A", "German LP"),
    ("ADD_BASS", "Add Bass"),
    ("FormantONE", "Formant-I"),
    ("FormantTWO", "Formant-II"),
    ("FormantTWB", "Formant-III"),
    ("BandReject", "Bandreject"),
    ("DistComb1LP", "Dist.Comb 1 LP"),
    ("DistComb1BP", "Dist.Comb 1 BP"),
    ("DistComb2LP", "Dist.Comb 2 LP"),
    ("DistComb2BP", "Dist.Comb 2 BP"),
    ("Scream3LP", "Scream LP"),
    ("Scream3BP", "Scream BP"),
    ("Wsp", "Wsp"),
    ("DJMixer", "DJ Mixer"),
    ("Diffuser", "Diffusor"),
    ("LadderMg", "MG Ladder"),
    ("LadderAcid", "Acid Ladder"),
    ("LadderEMS", "EMS Ladder"),
    ("DirtyMg", "MG Dirty"),
    ("PZ_SVF", "PZ SVF"),
    ("Comb2", "Comb 2"),
    ("Exp", "Exp MM"),
    ("ExpBPF", "Exp BPF"),
)

FILTER_NAMES = dict(FILTERS)
LOOPS = {
    None: "One-shot",
    "kForward": "Fwd Loop",
    "kReverse": "Rev Loop",
    "kPingPong": "Fwd/Rev Loop",
    "kTailed": "Tailed",
}
SHAPES = {
    None: "Sine",
    "kRoundRect": "RoundRect",
    "kTriangle": "Triangle",
    "kSaw": "Saw",
    "kSquare": "Square",
    "kPulse": "Pulse",
}
BUSES = {
    "kRoutingDestFilter": "Filter",
    "kRoutingDestDirect": "Direct",
    "kRoutingDestMaster": "Master",
    "kRoutingDestNone": "None",
}
SLOTS = ("Osc A", "Osc B", "Osc C", "Noise", "Sub", "Filter 1", "Filter 2")
TYPES = {
    None: "Wavetable",
    "kOsc_Sample": "Sample",
    "kOsc_Granular": "Granular",
    "kOsc_Spectral": "Spectral",
    "kOsc_MultiSample": "MultiSample",
}


def key(t):
    return re.sub(r"[\s_]", "", str(t)).casefold()


def mapped(table, choice):
    # Hyphens matter. "Cmb -" and "Cmb +" must remain distinct.
    for name, label in table.items():
        if key(choice) == key(label):
            return name
    if choice in table:
        return choice
    raise ValueError(f"Unrecognized choice {choice!r}. Ask for options or use an explicit native parameter.")


def get(row, name):
    return row["params"].get("kParam" + name)


def calibrated(tag):
    return (27.52, 51.2) if tag == "ADD_BASS" else (0.0, 136.8)


def hertz(t, f):
    lo, span = calibrated(t)
    return 440 * math.pow(2, (lo + float(f) * span - 69) / 12)


def as_hz(s):
    # "1200", "1200 Hz", "1.2k", "1.2 kHz": the cutoff field is always Hz, like its numeric form.
    m = re.fullmatch(r"([0-9]+\.?[0-9]*|\.[0-9]+)\s*(k?)(?:hz)?", str(s).strip(), re.I)
    if not m:
        raise ValueError("Use Hz or kHz, e.g. '1200 Hz' or '1.2 kHz', or params.Freq for the native value")
    return float(m[1]) * (1000 if m[2] else 1)


def position(t, s):
    n = float(s) if isinstance(s, (float, int)) else as_hz(s)
    if t not in FILTER_NAMES:
        raise ValueError("Filter curve unknown. Use params.Freq in native units.")
    first, last = hertz(t, 0), hertz(t, 1)
    if n == round(first) and n <= first:
        return 0.0
    if n == round(last) and n >= last:
        return 1.0
    if not first <= n <= last:
        raise ValueError(
            f"{FILTER_NAMES[t]} nominal control range {round(first)}..{round(last)} Hz. The project sample rate may cap the display."
        )
    lo, span = calibrated(t)
    return (69 + 12 * math.log2(n / 440) - lo) / span


FLAGS = {"on": 1, "true": 1, "off": 0, "false": 0}


def pc(v):
    return float(str(v).strip().removesuffix("%"))


def flag(v):
    # true/false, 1/0 and "on"/"off" name the same two states. Anything else stays an error.
    if type(v) is bool or (type(v) is int and v in (0, 1)):
        return int(v)
    if isinstance(v, str) and v.strip().casefold() in FLAGS:
        return FLAGS[v.strip().casefold()]
    raise ValueError("Use true/false (1/0 and 'on'/'off' are accepted)")


def percent(v):
    n = pc(v)
    if not 0 <= n <= 100:
        raise ValueError("Use panel percent in 0..100")
    return n


def filter_values(p, e, params):
    if "type" in e:
        params["Type"] = mapped(FILTER_NAMES, e["type"])
    t = params.get("Type", params.get("kParamType", p.get("kParamType")))
    if "cutoff" in e or "cutoff_hz" in e:
        if set(params).intersection(("Freq", "kParamFreq")):
            raise ValueError("Use one cutoff setting")
        params["Freq"] = position(t, e.get("cutoff", e.get("cutoff_hz")))
    for n in ("Freq", "kParamFreq"):
        if isinstance(params.get(n), str) and params[n].lower().strip().endswith("hz"):
            params[n] = position(t, params[n])
    for key, name in (("mix", "Wet"), ("drive", "Drive"), ("resonance", "Reso")):
        if key in e:
            params[name] = percent(e[key])
    if "on" in e:
        params["Enable"] = flag(e["on"])
    if "keytrack" in e:
        params["KeyTrack"] = flag(e["keytrack"])
    remove_defaults(
        params,
        {
            "Type": None,
            "Enable": 0,
            "KeyTrack": 0,
            "Freq": 0.5,
            "Drive": 0,
            "Reso": 10,
            "Wet": 100,
            "Stereo": 50,
            "LevelOut": 0.5,
            "Var": 0,
        },
    )


def route(e):
    target = key(e["target"])
    lookup = {key(name): i for i, name in enumerate(SLOTS)}
    lookup.update({"a": 0, "b": 1, "c": 2})
    if target not in lookup:
        raise ValueError("Use Osc A/B/C, Noise, Sub, Filter 1 or Filter 2")
    i = lookup[target]
    vals = dict(e.get("params", {}))
    if "destination" in e:
        vals["RoutingDest"] = mapped(BUSES, e["destination"])
    if "balance" in e:
        if i >= 5:
            raise ValueError("Filter balance is an oscillator control")
        vals["FilterBalance"] = pc(e["balance"])
    for bus in (1, 2):
        if "bus" + str(bus) in e:
            vals[f"FXBus{bus}Level"] = percent(e["bus" + str(bus)])
    if "via_env1" in e:
        vals["ViaEnv1"] = flag(e["via_env1"])
    remove_defaults(
        vals,
        {
            "RoutingDest": "kRoutingDestFilter" if i == 0 else "kRoutingDestMaster",
            "FilterBalance": -100,
            "FXBus1Level": 0,
            "FXBus2Level": 0,
            "ViaEnv1": 1,
        },
    )
    return "Route " + str(i + 1), vals


def remove_defaults(vals, defaults):
    for k, v in defaults.items():
        if k in vals and vals[k] == v:
            vals[k] = None


def oscillator(e, index, params):
    if "on" in e:
        params["Enable"] = flag(e["on"])
    if "level" in e:
        val = e["level"]
        if str(val).strip().lower().endswith("db"):
            params["Volume"] = 10 ** (float(val.strip()[:-2]) / 20.0)
        else:
            params["Volume"] = (percent(val) / 100) ** 2
    if "detune" in e:
        params["Detune"] = (percent(e["detune"]) / 100) ** 2
    for member, control in [
        ("loop_start", "LoopStart"),
        ("loop_end", "LoopEnd"),
        ("start", "Start"),
        ("end", "End"),
        ("crossfade", "LoopCrossfade"),
    ]:
        if member in e:
            params[control] = percent(e[member])
    if "loop" in e:
        params["LoopMode"] = mapped(LOOPS, e["loop"])
    if "reverse" in e:
        params["Reverse"] = flag(e["reverse"])
    if "pan" in e:
        params["Pan"] = float(e["pan"])
    remove_defaults(
        params,
        dict(
            Enable=int(index == 0),
            Detune=0.25,
            Volume=0.0625 if index == 3 else 0.5625,
            Start=0,
            End=100,
            LoopStart=0,
            LoopEnd=100,
            LoopCrossfade=0,
            Reverse=0,
            Pan=0,
        ),
    )


def voice_name(i, p):
    if i >= 3:
        return "Noise" if i == 3 else "Sub"
    return TYPES.get(p.get("kParamType"), p.get("kParamType"))


def active_features(osc, mods, modules):
    src = {}
    layers = {}
    for k, v in osc.items():
        i = int(k[10:])
        p = v["params"]
        t = voice_name(i, p)
        active_code = ("WT" if t == "Wavetable" else str(t)) + "Osc"
        layers[i] = active_code
        vol = p.get("kParamVolume", 0.0625 if i == 3 else 0.5625)
        row = dict(
            type=t, on=bool(p.get("kParamEnable", int(i == 0))), level_percent=100 * math.sqrt(max(0, vol))
        )
        if i <= 2:
            row.update(loop=LOOPS.get(p.get("kParamLoopMode")), voices=int(p.get("kParamUnison", 1)))
        elif i == 4:
            row["shape"] = SHAPES.get(v["SubOsc4"]["params"].get("kParamShape"))
        src[SLOTS[i]] = row
    silent = []
    for slot, link in mods.items():
        dest = link["destination"]
        kind = dest.get("destModuleTypeString")
        idx = dest.get("destModuleID")
        if (
            kind in ("WTOsc", "GranularOsc", "SampleOsc", "SpectralOsc", "MultiSampleOsc")
            and idx in layers
            and layers[idx] != kind
        ):
            silent.append(
                dict(slot=slot, target=link["target"], active=layers[idx], reason="other_oscillator_mode")
            )
    filters = {}
    for i in (0, 1):
        k = f"VoiceFilter{i}"
        if k not in modules:
            continue
        p = modules[k]["params"]
        tag = p.get("kParamType")
        row = dict(type=FILTER_NAMES.get(tag, tag), on=bool(p.get("kParamEnable", 0)))
        if tag in FILTER_NAMES:
            row["nominal_hz"] = hertz(tag, p.get("kParamFreq", 0.5))
        filters[str(i + 1)] = row
    out = {}
    for i, slot in enumerate(SLOTS):
        k = f"RoutingSlot{i}"
        if k not in modules:
            continue
        p = modules[k]["params"]
        default = "kRoutingDestFilter" if i == 0 else "kRoutingDestMaster"
        tag = p.get("kParamRoutingDest", default)
        row = dict(
            destination=BUSES.get(tag, tag),
            bus1=p.get("kParamFXBus1Level", 0),
            bus2=p.get("kParamFXBus2Level", 0),
            via_env1=bool(p.get("kParamViaEnv1", 1)),
        )
        if i < 5:
            row["balance"] = p.get("kParamFilterBalance", -100)
        out[slot] = row
    return dict(voices=src, filters=filters, source_routes=out, inactive_matrix_targets=silent)
