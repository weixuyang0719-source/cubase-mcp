"""Measured Spire 1.5.16 Win64 VST3 profile. No plug-in or host state is synthesized here.

Parameter IDs, labels and non-menu order were checked against the live panel.
Keep absolute raw normalized values accessible, including off-grid values.
"""

import base64
import json
import zlib
import hashlib
import math
import struct
from functools import lru_cache
from pathlib import Path

FILE_SHA256 = "a540ebc83570caa7fa2f3be68c3421d595517608e7db8314ede61487b4b16808"
VERSION = "1.5.16"
UNITS = frozenset(("label", "voices", "code999", "octaves", "semitones", "wt_mix"))
OSC = ("Classic", "Noise", "FM", "AMSync", "SawPWM", "HardFM", "Vowel")


def series(name, n):
    return tuple(f"{name}{i}" for i in range(1, n + 1))


WAVES = (
    "Sin",
    "Tri",
    "TriSine",
    *series("Para ", 4),
    *series("Bass ", 4),
    *series("Piano A", 4),
    *series("Violin ", 3),
    "Oboe",
    "Sitar",
    *series("Bayan ", 2),
    *series("Guitar ", 3),
    *series("Organ ", 3),
    *series("Brass ", 2),
    *series("Vocal ", 6),
    *series("Robo ", 3),
    *series("Synth ", 3),
    *series("Inter ", 2),
    *series("FM ", 3),
    *series("Alarm ", 2),
)
VOICES = tuple(f"{k} Voice" if k == 1 else f"{k} Voices" for k in range(1, 10))
UNISON = (
    "1 Octave",
    "2 Octave",
    "3 Octave",
    "Major3rd",
    "Minor3rd",
    "Major7th",
    "Dom7th",
    "Min-Maj7th",
    "Minor7th",
    "Minor9th",
    "Major9th",
    "Dom9th",
    "Half-Dim7th",
    "Dim7th",
    "Sus2",
    "Sus4",
    "Perfect5th",
    "Perfect4th",
)
# Random Unipolar is code 30, not 16 beside Random Bipolar as in the popup.
SOURCES = (
    "off",
    *series("Osc", 4),
    *series("Env", 4),
    *series("LFO", 4),
    "Velocity",
    "KeyFollow",
    "Random Bipolar",
    "PitchWheel",
    "ModWheel",
    "Aftertouch",
    "FootPedal",
    "Breath",
    "Expression",
    "Sustain",
    "Stepper1",
    "Stepper2",
    "ArpStep",
    *series("Mod", 4),
    "Random Unipolar",
    "Constant 10%",
    "Constant 50%",
)


def group(names, params):
    return tuple(f"{s} {t}" for s in names for t in params.split())


TARGETS = (
    "off",
    *group(series("Osc", 4), "Amp"),
    *group(
        series("Osc", 4),
        "Pitch CtrlA CtrlB Phase WTMix Detune Density Wide Pan Bend&FL",
    ),
    "Cutoff 1",
    "Reso 1",
    "Cutoff 2",
    "Reso 2",
    "Filt Balance",
    *group(series("Env", 4), "Att Dec Sus Slt Sll Rel Amt1 Amt2"),
    *group(series("LFO", 4), "Rate Sym Phase Form Amp Amt1 Amt2"),
    *group(["Shp"], "Drive Bit S.Rate HiCut LowCut DryWet"),
    *group(["Phs"], "Freq F.Back Spread Rate Depth DryWet"),
    *group(["Chr"], "Delay F.Back Rate Depth Wide HiCut LowCut DryWet"),
    *group(["Del"], "DelayL DelayR F.Back Color Wide Modulate Rate DryWet"),
    *group(["Rev"], "Predelay Decay Damp Color Wide DryWet"),
    "X-Comp",
    "Main Volume",
    *group(("EQ Low", "EQ Mid", "EQ Hi"), "Freq Q Level"),
    *group(series("Slot", 15), "Amt1 Amt2 Amt3 Amt4"),
    "Gate",
    "Swing",
    *series("Mod", 4),
    "Glide",
    "Stepper1 Rate",
    "Stepper2 Rate",
    *group(series("Osc", 4), "Wave"),
    "All Osc Pitch",
    "All LFO Rate",
)
OPTIONS = {
    "osc_type": OSC,
    "wave": WAVES,
    "unison": UNISON,
    "voices": VOICES,
    "source": SOURCES,
    "target": TARGETS,
}
NAMES = {}
KINDS = {}


def _register(i, name, kind):
    NAMES[i] = name
    KINDS[i] = kind


for j in range(4):
    for key, suffix, kind in (
        (25, "type", "osc_type"),
        (26, "oct", "octaves"),
        (27, "note", "semitones"),
        (28, "fine", "fine"),
        (32, "wave", "wave"),
        (33, "wtmix", "wt_mix"),
        (36, "ucnt", "voices"),
        (37, "uoct", "unison"),
    ):
        _register(key + 19 * j, f"osc{j + 1}_{suffix}", kind)
    for bank, base in (("env", 123), ("lfo", 187)):
        for target in (0, 1):
            for off, param in enumerate(("target", "amt", "vel")):
                _register(
                    base + 16 * j + target * 3 + off,
                    f"{bank}{j + 1}_{param}{target + 1}",
                    param,
                )

for j in range(15):
    for lane in (1, 2):
        _register(287 + 10 * j + lane, f"slot{j + 1}_Src{lane}", "source")
    for lane in range(1, 5):
        _register(288 + 10 * j + 2 * lane, f"slot{j + 1}_Amt{lane}", "amt")
        _register(289 + 10 * j + 2 * lane, f"slot{j + 1}_Trg{lane}", "target")

# SDK observed continuous values. Discrete delay times, sync, filter/mode and other
# unverified controls remain available via the native parameter path.
for base, prefix, suffixes in [
    (243, "shp", "drive bit sr hicut lowcut wet"),
    (251, "phs", "freq fback spread rate depth wet"),
    (258, "chr", "delay"),
    (260, "chr", "fback rate depth wide hicut lowcut wet"),
    (273, "del", "rate fback wide modulate color wet"),
    (283, "rev", "damp wide decay color wet"),
]:
    for off, suffix in enumerate(suffixes.split()):
        _register(base + off, f"{prefix}_{suffix}", "normalized")


def token(text):
    return "".join(c for c in str(text).lower() if c.isalnum())


IDS = {token(name): n for n, name in NAMES.items()}
TABLES = {k: {token(v): n for n, v in enumerate(labels)} for k, labels in OPTIONS.items()}
for n, label in enumerate(TARGETS):
    aliases = {
        "Del": "Delay",
        "Rev": "Reverb",
        "Shp": "Shaper",
        "Chr": "Chorus",
        "Phs": "Phaser",
    }
    group_key, _, parameter = label.partition(" ")
    if group_key in aliases:
        for s in (
            parameter,
            {"F.Back": "feedback", "DryWet": "mix"}.get(parameter, parameter),
        ):
            TABLES["target"][token(aliases[group_key] + " " + s)] = n
    if parameter == "WTMix":
        TABLES["target"][token(group_key + "_wtmix")] = n
    if label.startswith("Cutoff "):
        TABLES["target"][token("filter " + parameter + " cutoff")] = n
    if label.startswith("Reso "):
        # Spelling aliases of the measured label only. Never replaces an existing token.
        for s in (
            "filter " + parameter + " reso",
            "filter " + parameter + " resonance",
            "resonance " + parameter,
        ):
            TABLES["target"].setdefault(token(s), n)
for n, label in enumerate(VOICES):
    # "1 Voices" / "6 Voice": singular and plural spell the same measured entry.
    for s in (f"{n + 1} voice", f"{n + 1} voices"):
        TABLES["voices"].setdefault(token(s), n)


def _f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def _whole(value):
    """An int, or a float that is exactly an integer (JSON 6.0). Never a bool or a string."""
    if type(value) is int:
        return value
    if type(value) is float and value.is_integer():
        return int(value)
    return None


def _code(v):
    """code999 of a normalized value, or None when it is not one of the codes.

    Accepted spellings of n/999: the full value (double or float32), and the
    six-significant-digit number Spire's controller serializes, as a double
    or as the float32 the processor stores. Neighbouring codes are 1e-3
    apart and every accepted form is within 1e-6, so the code is unique.
    """
    n = round(v * 999)
    if not 0 <= n <= 999:
        return None
    short = float(format(n / 999, ".6g"))
    if abs(v * 999 - n) < 0.0002 or v == short or v == _f32(short):
        return n
    return None


@lru_cache(maxsize=8)
def _profile(path, size, stamp, created):
    with Path(path).open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest() == FILE_SHA256


def file_profile(path):
    if not path:
        return False
    try:
        st = Path(path).stat()
        return _profile(str(path), st.st_size, st.st_mtime_ns, st.st_ctime_ns)
    except (ValueError, OSError):
        return False


def key_for(ref):
    return ref if type(ref) is int else IDS.get(token(ref)) if isinstance(ref, str) else None


def choices(ref):
    kind = KINDS.get(key_for(ref))
    if kind in OPTIONS:
        return dict(
            kind=kind,
            labels=list(OPTIONS[kind]),
            encoding="code999: array index / 999",
            **(dict(minimum=1, maximum=len(VOICES)) if kind == "voices" else {}),
        )
    if kind in ("octaves", "semitones", "wt_mix"):
        low, high = {"octaves": (-4, 4), "semitones": (-11, 11), "wt_mix": (0, 1000)}[kind]
        return dict(kind=kind, minimum=low, maximum=high)
    return dict(kind=kind or "unmapped", use="normalized")


def _hint(ref):
    """Short, usable spelling for an error. The label list stays behind options=."""
    info = choices(ref)
    kind = info["kind"]
    if kind in OPTIONS:
        text = f"label=<one of {len(OPTIONS[kind])} {kind} labels, see options={ref!r}> or code999=<int>"
        if kind == "voices":
            text = "voices=1..9, " + text
        return text
    if "minimum" in info:
        return f"{kind}={info['minimum']}..{info['maximum']} (whole number)"
    return "normalized=0..1 (no calibrated unit for this parameter)"


def _near(kind, value):
    import difflib

    hits = difflib.get_close_matches(token(value), list(TABLES[kind]), n=3, cutoff=0.6)
    names = list(dict.fromkeys(OPTIONS[kind][TABLES[kind][h]] for h in hits))
    return f" Closest: {names}." if names else ""


def convert_many(params):
    """Convert a whole batch and report every failing entry in one error.

    Entries are independent, so one bad spelling does not hide the next one.
    """
    out = []
    errors = []
    for i, q in enumerate(params):
        try:
            out.append(convert(q))
        except (ValueError, TypeError) as exc:
            ref = q.get("parameter_id") if isinstance(q, dict) else None
            errors.append(f"Parameter {i} ({ref}): {exc}")
    if errors:
        raise ValueError(" | ".join(errors))
    return out


def convert(param):
    # A null unit is an unused optional field, not a second unit.
    p = {k: v for k, v in dict(param).items() if not (k in UNITS and v is None)}
    units = UNITS.intersection(p)
    if not units:
        return p
    if len(units) != 1 or any(u in p for u in ("display", "normalized", "to", "steps", "delta", "factor")):
        raise ValueError("Choose one Spire unit or a native VST3 parameter operation")
    unit = next(iter(units))
    value = p.pop(unit)
    ref = p.get("parameter_id")
    key = key_for(ref)
    kind = KINDS.get(key)
    if unit == "label" and kind in OPTIONS and isinstance(value, str):
        n = TABLES[kind].get(token(value))
        if n is None:
            raise ValueError(
                f"No {kind} label {value!r}.{_near(kind, value)} Try options={ref!r} for the list."
            )
        v = n / 999
    elif _whole(value) is not None and unit == "code999" and kind in OPTIONS:
        v = _whole(value) / 999
    elif _whole(value) is not None and unit == kind and unit in ("voices", "octaves", "semitones", "wt_mix"):
        value = _whole(value)
        limits = choices(key)
        if value not in range(limits["minimum"], limits["maximum"] + 1):
            raise ValueError(f"{ref} expects {unit} in {limits['minimum']}..{limits['maximum']}")
        if unit == "voices":
            v = (value - 1) / 999
        elif unit == "octaves":
            v = 0.5 + value / 8
        elif unit == "semitones":
            v = 0.5 + value / 23
        else:
            v = value / 1000
    else:
        raise ValueError(
            f"{unit}={value!r} does not fit {ref!r}. Use {_hint(ref)}; normalized always works."
        )
    return dict(p, normalized=v, parameter_id=key)


def describe(key, v):
    q = dict(id=key, normalized=v)
    kind = KINDS.get(key)
    if not math.isfinite(v) or not (0 <= v <= 1):
        return q
    if kind in OPTIONS:
        n = _code(v)
        if n is not None:
            q["code999"] = n
            if n < len(OPTIONS[kind]):
                q["label"] = OPTIONS[kind][n]
                if kind == "voices":
                    q["voices"] = n + 1
    elif kind in ("octaves", "semitones"):
        x = (v - 0.5) * (8 if kind == "octaves" else 23)
        if abs(round(x) - x) < 0.0001:
            q[kind] = round(x)
    elif kind == "wt_mix":
        # Test with exact display-grid positions only. Preserve full precision.
        nearest = round(v * 1000)
        if abs(nearest - v * 1000) < 0.0002:
            q[kind] = nearest
    return q


def annotate_page(page):
    if not isinstance(page, dict):
        return page
    for entry in page.get("parameters", []):
        key = entry.get("parameter_id")
        if key not in NAMES or entry.get("title") != NAMES[key]:
            continue
        v = entry.get("normalized")
        if isinstance(v, (float, int)):
            data = describe(key, v)
            data.pop("id")
            data.pop("normalized")
            if data:
                entry["spire"] = data
    return page


def controller_state(control):
    """Only a recognized version with one complete bounded raw-deflate stream."""
    if not control or not control.endswith(b"\0"):
        return None
    try:
        reader = zlib.decompressobj(-15)
        data = reader.decompress(base64.b64decode(control[:-1], validate=True), 8 * 1024 * 1024)
        if not reader.eof or reader.unused_data or reader.unconsumed_tail:
            return None
        obj = json.loads(data)
        vals = obj["preset"]["params"]
        if (
            obj.get("version") != "1.5.16-5294"
            or not isinstance(vals, list)
            or len(vals) != 725
            or any(type(v) not in (int, float) or not math.isfinite(v) for v in vals)
        ):
            return None
        return obj
    except (ValueError, KeyError, TypeError, OverflowError, zlib.error, RecursionError):
        return None


def same_serialized_parameters(source, got):
    """Check every processor float against that preset's own Cont, no epsilon."""
    if not source.get(b"Cont") or source[b"Cont"] != got.get(b"Cont"):
        return None
    info = controller_state(source[b"Cont"])
    if not info:
        return None
    a, b = source.get(b"Comp"), got.get(b"Comp")
    if not isinstance(a, (bytes, bytearray)) or not isinstance(b, (bytes, bytearray)):
        return None
    if (
        len(a) != 2956
        or len(b) != 2956
        or a[:4] != struct.pack("<I", 725)
        or a[:4] != b[:4]
        or a[2904:] != b[2904:]
    ):
        return None
    expected = struct.unpack_from("<725f", a, 4)
    numbers = info["preset"]["params"]
    if not all(float(format(v, ".6g")) == n for v, n in zip(expected, numbers)):
        return None
    if b[4:2904] != struct.pack("<725f", *numbers):
        return None
    observed = struct.unpack_from("<725f", b, 4)
    ids = [i for i in range(725) if a[4 + i * 4 : 8 + i * 4] != b[4 + i * 4 : 8 + i * 4]]
    return dict(
        verified="exact_controller_serialization",
        version=info["version"],
        compared=725,
        controller_identical=True,
        processor_tail_identical=True,
        processor_identical=a == b,
        rounded_ids=ids,
        max_abs_delta=max(abs(x - y) for x, y in zip(expected, observed)),
    )


def inspect(state, comp, control=None):
    gui = controller_state(control)
    if gui:
        state["version"] = gui["version"]
    if control and not gui:
        return state
    if len(comp) != 2956 or struct.unpack_from("<I", comp)[0] != 725:
        return state
    values = struct.unpack_from("<725f", comp, 4)
    if not all(map(math.isfinite, values)):
        return state
    by_name = {name: describe(i, values[i]) for i, name in NAMES.items()}
    state.update(
        layout="Spire 1.5.16 / 725f, names calibrated on the installed panel. File identity alone cannot establish origin.",
        component_floats=list(values),
        verified_offsets=by_name,
    )
    state["oscillators"] = [
        {name.partition("_")[2]: by_name[name] for name in by_name if name.startswith(f"osc{i}_")}
        for i in range(1, 5)
    ]
    state["fx_parameters"] = {
        name: param
        for name, param in by_name.items()
        if name.startswith(("shp_", "phs_", "chr_", "del_", "rev_"))
    }
    links = {}
    target_index = {}

    def record(ident, t, **args):
        destination = by_name[t]
        if destination.get("code999") == 0:
            return
        links[ident] = dict(destination=destination, target_parameter=t, **args)
        if destination.get("label"):
            target_index.setdefault(destination["label"], []).append(ident)

    for prefix in (*series("env", 4), *series("lfo", 4)):
        for side in (1, 2):
            record(
                f"{prefix}.{side}",
                f"{prefix}_target{side}",
                source=prefix,
                amount=by_name[f"{prefix}_amt{side}"],
                velocity=by_name[f"{prefix}_vel{side}"],
                kind="direct",
            )
    for prefix in series("slot", 15):
        sources = [by_name[prefix + "_Src" + str(n)] for n in (1, 2)]
        for side in (1, 2, 3, 4):
            record(
                f"{prefix}.{side}",
                f"{prefix}_Trg{side}",
                source=sources,
                amount=by_name[f"{prefix}_Amt{side}"],
                kind="matrix",
            )
    state.update(modulations=links, modulators_by_target=target_index)
    return state


def canonical_target(label):
    n = TABLES["target"].get(token(label))
    return TARGETS[n] if n is not None else label
