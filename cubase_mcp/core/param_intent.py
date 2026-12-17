"""d55 B: typed intent setter for plug-in parameters (plugin_parameters_set).

The plug-in's text->value (getParamValueByString) is never trusted: Vital read "1.4 s" as 1.4e-12 s and "1/1" as 1/64,
SDK-default parsers read the leading number as the normalized value ("0.5 dB" -> 0.5). A request is resolved BEFORE any
write from the plug-in's own value->text (formatter): stepped parameters by their step labels, continuous ones by
sampling, bracketing and bisecting a monotonic segment of one unit dimension. The plug-in's parse is only a candidate,
used when its forward text confirms it. After the write the read-back display must equal the request as a quantity
(1400 ms == 1.4 s) within the display's own resolution (its last shown digit), or equal the label; otherwise the
previous value is put back and that parameter is refused with the two bracketing values it can show.

Pure logic here (parsing, matching, the search over a `sample(values) -> [(normalized, text)]` callable); the session
calls live in facade.plugin_parameters_set."""
from __future__ import annotations

import difflib
import math
import re
from dataclasses import dataclass, field, replace
from typing import Callable

_MINUS = str.maketrans({"−": "-", "–": "-", "‒": "-", "—": "-", "﹣": "-", "－": "-"})
_NUM = re.compile(r"(?P<n>[-+]?\s*(?:\d+(?:[.,]\d+)?|[.,]\d+)(?:[eE][-+]?\d+)?)")
_INF = re.compile(r"^\s*(?P<s>[-+]?)\s*(?:inf(?:inity)?|oo|∞)\s*(?P<u>.*)$", re.IGNORECASE)
# unit token -> (dimension, scale to the dimension's base unit)
UNITS = {
    "μs": ("time", 1e-6), "µs": ("time", 1e-6), "us": ("time", 1e-6),
    "ms": ("time", 1e-3), "msec": ("time", 1e-3), "msecs": ("time", 1e-3),
    "s": ("time", 1.0), "sec": ("time", 1.0), "secs": ("time", 1.0), "second": ("time", 1.0), "seconds": ("time", 1.0),
    "min": ("time", 60.0), "mins": ("time", 60.0), "minute": ("time", 60.0), "minutes": ("time", 60.0),
    "hz": ("freq", 1.0), "khz": ("freq", 1e3), "mhz": ("freq", 1e6), "k": ("freq", 1e3),
    # d58py (g14 kHs Reverb Dampen '24.0 dB/s'): compound rate / slope units are their own dimensions
    "db/s": ("level_rate", 1.0), "db/oct": ("slope", 1.0),
    "db": ("level", 1.0), "dbfs": ("level", 1.0), "%": ("pct", 1.0), "percent": ("pct", 1.0),
    "st": ("pitch", 1.0), "semi": ("pitch", 1.0), "semis": ("pitch", 1.0), "semitone": ("pitch", 1.0),
    "semitones": ("pitch", 1.0), "ct": ("pitch", 0.01), "cent": ("pitch", 0.01), "cents": ("pitch", 0.01),
    "bpm": ("tempo", 1.0), "x": ("ratio", 1.0), "×": ("ratio", 1.0), ":1": ("ratio", 1.0),
}
RATIO_SCALE = {"time": "s", "freq": "Hz", "pct": "%", "ratio": "X"}  # factor -> base unit
_UNIT_RE = re.compile(r"^\s*(?P<u>µs|us|ms|msecs?|secs?|seconds?|s|mins?|minutes?|khz|mhz|hz|db/s|db/oct|dbfs|db|%|percent|"
                      r"semitones?|semis?|st|cents?|ct|bpm|x|×|:1|k)(?![a-z])", re.IGNORECASE)
_FRACTION = re.compile(r"^\s*(\d+)\s*/\s*(\d+)\s*(.*?)\s*$")
_RATIO = re.compile(r"^(?P<n>.*?\d)\s*:\s*1\s*$")   # '4.06:1' (compressor ratios)


@dataclass(frozen=True)
class Qty:
    value: float          # in the dimension's base unit
    dim: str | None       # None: a bare number
    unit: str | None      # the unit token as written (lower case)
    res: float            # half of this is the display's own resolution (its last shown digit), base unit


def quantity(text: str | None) -> Qty | None:
    """One scalar with an optional unit ('1.40 secs', '-0.5 dB', '940', '1.2 kHz', '-inf dB'); None for a label,
    a note value, or a text with more than one number (multi-number texts are literal labels)."""
    t = str(text or "").translate(_MINUS).strip()
    if not t or _FRACTION.match(t):
        return None
    m = _INF.match(t)
    if m:
        # 'Ooh 1' and 'Infinite 2' are options, not two spellings of infinity.
        suffix = m.group("u").strip()
        unit = _UNIT_RE.fullmatch(suffix)
        if suffix and not unit:
            return None
        dim = UNITS[unit.group("u").casefold()][0] if unit else None
        return Qty(-math.inf if m.group("s") == "-" else math.inf, dim, unit.group("u").casefold() if unit else None, 0.0)
    r = _RATIO.match(t)
    if r:   # d55 d9: '4.00:1' is the number 4 in the ratio unit
        q = quantity(r.group("n"))
        return Qty(q.value, "ratio", ":1", q.res) if q is not None and q.dim is None else None
    nums = list(_NUM.finditer(t))
    if len(nums) != 1 or nums[0].start() != 0:
        return None
    raw = nums[0].group("n").replace(" ", "").replace(",", ".")
    try:
        value = float(raw)
    except ValueError:
        return None
    rest = t[nums[0].end():]
    unit = _UNIT_RE.match(rest)
    tail = rest[unit.end():] if unit else rest
    if tail.strip():
        return None   # 'Hz' plus more words: a label
    mant, _, exp = raw.lower().partition("e")
    decimals = len(mant.partition(".")[2])
    step = 10.0 ** (-decimals + (int(exp) if exp else 0))
    if unit:
        u = unit.group("u").casefold()
        dim, scale = UNITS[u]
        return Qty(value * scale, dim, u, step * scale)
    return Qty(value, None, None, step)


def with_units(text: str | None, units: str | None) -> str | None:
    """d55 d9 (Padshop): a formatter that prints a bare number ('1800') while the VST3 units string names the unit
    ('ms') - the text in that unit. Labels and texts with their own unit stay as they are."""
    u = (units or "").strip()
    if not isinstance(text, str) or u.casefold() not in UNITS:
        return text
    q = quantity(text)
    return f"{text.strip()} {u}" if q is not None and q.unit is None and not math.isinf(q.value) else text


def comparable(a: Qty, b: Qty) -> bool:
    return a.dim is None or b.dim is None or a.dim == b.dim


def same_quantity(shown: Qty, target: float) -> bool:
    """The shown text equals the target within the text's own resolution (half its last digit)."""
    if math.isinf(shown.value) or math.isinf(target):
        return shown.value == target
    return abs(shown.value - target) <= shown.res / 2 + 1e-12 * max(1.0, abs(target))


# ---------------------------------------------------------------------------------------------------------- labels
_SQUASH = re.compile(r"[\s_]+|-(?!\s*(?:[.,]?\d|∞|inf(?:inity)?\b))", re.IGNORECASE)
_ALIASES = {"true": "on", "enabled": "on", "enable": "on", "yes": "on", "active": "on",
            "false": "off", "disabled": "off", "disable": "off", "no": "off", "inactive": "off"}
_NOTE = re.compile(r"^(\d+)/(\d+)(t|d|\.|triplet|trip|dotted)?$")


def label_key(text: str) -> str:
    key = _SQUASH.sub("", str(text or "").casefold().translate(_MINUS))
    key = re.sub(r"(?<=[\dtd.])notes?$", "", key)   # d55 d9: '1 / 8 D note' == '1 / 8 D'
    m = _NOTE.match(key)
    if m:   # note-value spellings: 1/8T == 1/8 T == 1/8 triplet; 1/8D == 1/8. == 1/8 dotted
        suffix = {"t": "t", "triplet": "t", "trip": "t", "d": "d", ".": "d", "dotted": "d"}.get(m.group(3) or "", "")
        return f"{int(m.group(1))}/{int(m.group(2))}{suffix}"
    return key


def alias_key(text: str) -> str:
    key = label_key(text)
    return _ALIASES.get(key, key)


def match_label(labels: list[str], text: str) -> tuple[list[int], str]:
    """Indexes of the labels equal to `text`: exact, then case/spacing-insensitive (incl. note spellings), then the
    deterministic aliases (on/off/true/false/yes/no). (indexes, how)."""
    exact = [i for i, lab in enumerate(labels) if lab.strip() == text.strip()]
    if exact:
        return exact, "exact"
    key = label_key(text)
    hits = [i for i, lab in enumerate(labels) if label_key(lab) == key]
    if hits:
        return hits, "insensitive"
    key = alias_key(text)
    hits = [i for i, lab in enumerate(labels) if alias_key(lab) == key]
    return hits, ("alias" if hits else "none")


def suggestions(labels: list[str], text: str, n: int = 3) -> list[str]:
    keys = {label_key(lab): lab for lab in labels}
    return [keys[k] for k in difflib.get_close_matches(label_key(text), list(keys), n=n, cutoff=0.5)]


# ---------------------------------------------------------------------------------------------------------- intents
@dataclass
class Intent:
    mode: str                     # normalized | display | delta | steps | factor | to
    value: object = None          # float | str | int
    match: str = "exact"          # exact | nearest
    max_error: Qty | None = None
    requested: str = ""           # what the caller asked, for the reply
    strict: bool = False          # the caller passed match='exact': out-of-range is refused, not put on the end
    factor_spelling: str | None = None  # prefix / suffix in display; None for an explicit factor


_STEP_WORDS = {"one": 1, "a": 1, "an": 1, "two": 2, "three": 3, "four": 4, "five": 5}
_STEPS = re.compile(r"^(?:(?P<dir>up|down|next|previous|prev)(?:\s+(?P<n>\d+|one|a|an|two|three|four|five))?"
                    r"(?:\s+steps?)?|(?P<sign>[+-])\s*(?P<k>\d+)\s+steps?)$")
_FACTOR_NUMBER = r"(?:\d+(?:[.,]\d+)?|[.,]\d+)"
_FACTOR = re.compile(rf"^(?:x|×|\*|times)\s*(?P<f>{_FACTOR_NUMBER})$|^(?P<g>{_FACTOR_NUMBER})\s*(?:x|×)$")
_TO = {"max": "max", "maximum": "max", "min": "min", "minimum": "min", "default": "default", "reset": "default"}


def parse_shorthand(text: str) -> Intent:
    """Free text in `display` -> an intent: '+3 dB' (delta: a '+' sign), 'x2' (factor), 'up one step' / '-2 steps'
    (steps), 'max' / 'min' / 'default' (to); anything else is a display quantity or label. A '-' value ('-3 dB')
    stays absolute: a negative delta is given as delta='-3 dB'."""
    t = " ".join(str(text).split())
    low = t.casefold()
    if low in _TO:
        return Intent("to", _TO[low], requested=t)
    m = _STEPS.match(low)
    if m:
        if m.group("dir"):
            n = m.group("n") or "1"
            n = int(n) if n.isdigit() else _STEP_WORDS[n]
            return Intent("steps", n if m.group("dir") in ("up", "next") else -n, requested=t)
        return Intent("steps", int(m.group("k")) * (1 if m.group("sign") == "+" else -1), requested=t)
    m = _FACTOR.match(low)
    if m:
        return Intent("factor", float((m.group("f") or m.group("g")).replace(",", ".")), requested=t,
                      factor_spelling="prefix" if m.group("f") else "suffix")
    if t.startswith("+") and quantity(t) is not None:
        return Intent("delta", t, requested=t)
    return Intent("display", t, requested=t)


def bind_shorthand(intent: Intent, row: dict, labels: list[str] | None = None) -> Intent:
    """Resolve ambiguous display text using this parameter's existing read. Never reinterpret factor=.

    '0.65 X' on a multiplier means the literal display. On a time/frequency/% control '2x' still
    means double. An option actually named 'X2' also wins over the prefix shorthand.
    """
    if not intent.factor_spelling:
        return intent
    options = labels or row.get("step_labels") or row.get("range") or ()
    key = label_key(intent.requested)
    literal = any(isinstance(s, str) and label_key(s) == key for s in options)
    if not literal and intent.factor_spelling == "suffix":
        units = (row.get("units") or "").strip().casefold()
        current = quantity(with_units(row.get("display"), units))
        if current and current.dim:
            literal = current.dim == "ratio"
        elif units in UNITS:
            literal = UNITS[units][0] == "ratio"
        else:
            # Off / unavailable at the current position. Inspect the same read's range or labels.
            literal = any((q := quantity(s)) is not None and q.dim == "ratio" for s in options)
    if literal:
        return replace(intent, mode="display", value=intent.requested, factor_spelling=None)
    return replace(intent, factor_spelling=None)


# ---------------------------------------------------------------------------------------------------------- plans
@dataclass
class Plan:
    normalized: float
    expect: tuple                 # ("label", text) | ("qty", target, dim) | ("normalized", value)
    via: str
    nearest_ok: bool = False      # the caller opted in, or the parameter is quantised and the request lies between steps
    display: str | None = None    # the text the formatter showed for `normalized` (forward confirmation)
    note: str | None = None


@dataclass
class Refusal:
    reason: str
    alternatives: list = field(default_factory=list)   # [{"display", "normalized"}] (bracketing / suggestions)
    accepted_forms: str = ("normalized (0..1), display as shown (number with its unit, or an option name), "
                           "delta ('+3 dB'), steps (+-n), factor=2 (for s/ms/Hz/%/X/:1), to ('min'|'max'|'default'); "
                           "match='nearest' with max_error to accept the closest value")


Sampler = Callable[[list[float]], list[tuple[float, str]]]


def _alt(rows: list[tuple[float, str]]) -> list[dict]:
    out, seen = [], set()
    for v, d in rows:
        if d not in seen:
            seen.add(d)
            out.append({"display": d, "normalized": round(float(v), 7)})
    return out


_PAN_LR_RE = re.compile(r"^\s*([LlRr])\s*(\d+(?:[.,]\d+)?)\s*%?\s*$")
_PAN_NUM_LR_RE = re.compile(r"^\s*(\d+(?:[.,]\d+)?)\s*%?\s*([LlRr])\s*$")
_PAN_CENTER_RE = re.compile(r"^\s*(?:C|Center|Centre|<C>)\s*$", re.I)


def _pan_quantity(text: str | None) -> Qty | None:
    """Parse bipolar pan labels ('L100', 'R50', '50L', 'C', 'Center') -> signed Qty(-100..+100, dim='pan')."""
    if not isinstance(text, str) or not text.strip():
        return None
    s = text.strip()
    if _PAN_CENTER_RE.fullmatch(s):
        return Qty(0.0, "pan", "pan", 1.0)
    m = _PAN_LR_RE.fullmatch(s)
    if m:
        side, raw = m.group(1).upper(), m.group(2).replace(",", ".")
        val = float(raw)
        dec = len(raw.split(".")[1]) if "." in raw else 0
        return Qty(-val if side == "L" else val, "pan", "pan", 10.0 ** -dec)
    m = _PAN_NUM_LR_RE.fullmatch(s)
    if m:
        raw, side = m.group(1).replace(",", "."), m.group(2).upper()
        val = float(raw)
        dec = len(raw.split(".")[1]) if "." in raw else 0
        return Qty(-val if side == "L" else val, "pan", "pan", 10.0 ** -dec)
    return None


def _is_pan_scale(texts: list[str] | tuple[str, ...]) -> bool:
    """True only when a parameter's scale shows BOTH left ('L<n>') and right ('R<n>') pan values."""
    has_l = has_r = False
    for t in texts:
        q = _pan_quantity(t)
        if q is not None:
            if q.value < 0:
                has_l = True
            elif q.value > 0:
                has_r = True
            if has_l and has_r:
                return True
    return False


def target_of(intent: Intent, current_text: str | None, units: str | None) -> tuple[float, str | None] | Refusal | None:
    """(target value in base unit, dim) for quantity intents; None for labels; a Refusal when it cannot be computed."""
    if intent.mode not in ("display", "delta", "factor"):
        return None
    if intent.factor_spelling:
        intent = bind_shorthand(intent, {"display": current_text, "units": units})
    if intent.mode == "display":
        q = quantity(str(intent.value))
        return None if q is None else (q.value, q.dim) if q.dim else (q.value, None)
    cur = quantity(with_units(current_text, units))
    if cur is None:
        cur = _pan_quantity(current_text)
    if cur is None:
        return Refusal(f"the current value {current_text!r} is not a number with a unit, so a relative "
                       f"{intent.mode} cannot be computed from it")
    if intent.mode == "delta":
        d = quantity(str(intent.value))
        if d is None and cur.dim == "pan":
            d = _pan_quantity(str(intent.value))
        if d is None or (cur.dim != "pan" and not comparable(d, cur)) or (cur.dim == "pan" and d.dim not in (None, "pan")):
            return Refusal(f"delta {intent.value!r} is not in the parameter's unit ({current_text!r})")
        # A bare offset is in the current display unit, just like a bare target.
        scale = UNITS[cur.unit][1] if d.dim is None and cur.unit in UNITS else 1.0
        return cur.value + d.value * scale, cur.dim
    if intent.mode == "factor":
        if cur.dim not in RATIO_SCALE:
            return Refusal(f"factor is only defined for ratio-scale units (s, ms, Hz, %, X, :1); this parameter shows "
                           f"{current_text!r}")
        return cur.value * float(intent.value), cur.dim
    return None


def probe_intent(intent: Intent, target: tuple | None) -> Intent:
    """The current-only formatter probe takes an absolute leading ASCII number in a known unit.
    Keep the original request and verify against the unrounded target, including its dimension."""
    if target is not None and math.isfinite(target[0]) and target[1] in RATIO_SCALE:
        if intent.mode == "factor" or (intent.mode == "display" and target[1] == "ratio"):
            return replace(intent, mode="display", value=f"{target[0]:.15g} {RATIO_SCALE[target[1]]}")
    return intent


def _bare_unit(rows: list[tuple[float, Qty]], value: float, units: str | None, current: str | None = None) -> float | Refusal:
    """A bare number is in the unit the parameter shows now (d55 g11: 250 on a parameter showing 'ms' = 250 ms). When
    the unit changes across the range (ms <-> s), each reading is tried and the one inside the range is taken; when
    both are, the unit shown now wins. No unit shown anywhere: the VST3 units string, else the number as it is."""
    shown = [q.unit for _, q in rows if q.unit]
    cur = quantity(current)
    cur_unit = cur.unit if cur is not None and cur.unit in UNITS else None
    u = (units or "").strip().casefold()
    if not shown:
        return value * UNITS[u][1] if u in UNITS else value
    units_ = list(dict.fromkeys(([cur_unit] if cur_unit in shown else []) + shown + ([u] if u in UNITS else [])))
    if len(set(shown)) == 1 and (cur_unit is None or cur_unit in shown):
        return value * UNITS[shown[0]][1]
    base = [q.value for _, q in rows if q.unit and not math.isinf(q.value)]
    lo, hi = (min(base), max(base)) if base else (-math.inf, math.inf)
    fits = [x for x in units_ if lo - 1e-9 <= value * UNITS[x][1] <= hi + 1e-9]
    if fits:
        return value * UNITS[fits[0]][1]   # the current unit first when it fits
    if cur_unit:
        return value * UNITS[cur_unit][1]  # outside either way: read as shown now (then the range end applies)
    return Refusal(f"the bare number {value:g} fits no unit this parameter shows ({sorted(set(shown))}); give a unit")


def _end_note(below: bool, text: str) -> str:
    return f"{'minimum' if below else 'maximum'} {text.strip()}: the request is outside the range"


def resolve_steps(intent: Intent, count: int, current: float | None, labels: list[str] | None,
                  units: str | None = None) -> Plan | Refusal:
    """An index offset needs the current index and count, even if no text is available."""
    if count < 1 or type(current) not in (int, float) or not 0 <= current <= 1:
        return Refusal("the current step is unavailable")
    start = math.floor(current * count + .5)
    wanted = start + int(intent.value)
    idx = min(count, max(0, wanted))
    limited = idx != wanted
    if limited and intent.strict:
        return Refusal(f"{intent.value:+d} step(s) from step {start} is outside the parameter (0 .. {count})",
                       _alt([(0., labels[0]), (1., labels[-1])]) if labels else [])
    text = with_units(labels[idx], units) if labels else None
    q = quantity(text)
    expected = (("qty", q.value, q.dim) if q is not None else ("label", text) if text
                else ("normalized", idx / count))
    return Plan(idx / count, expected, "steps", nearest_ok=limited, display=text,
                note=_end_note(idx == 0, text or f"step {idx}") if limited else None)


def resolve_stepped(intent: Intent, labels: list[str], current: float, target: tuple | None,
                    current_text: str | None = None, units: str | None = None) -> Plan | Refusal:
    sc = len(labels) - 1
    if intent.mode == "steps":
        return resolve_steps(intent, sc, current, labels, units)
    if target is None:   # a label / note value
        if _is_pan_scale(labels):
            pq = _pan_quantity(str(intent.value))
            if pq is not None:
                target = (pq.value, "pan")
    if target is None:   # a label / note value
        hits, how = match_label(labels, str(intent.value))
        keys = {label_key(labels[i]) for i in hits}
        if hits and len(keys) == 1:
            return Plan(hits[0] / sc, ("label", labels[hits[0]]), f"step_label_{how}", display=labels[hits[0]])
        if hits:
            return Refusal(f"{intent.value!r} matches several options", _alt([(i / sc, labels[i]) for i in hits]))
        sug = suggestions(labels, str(intent.value))
        if alias_key(str(intent.value)) in ("on", "off"):
            sug = []   # d55 owner: 'Off' on a list of other words (Trigger/Sync): refused with the labels themselves
        return Refusal(f"{intent.value!r} is not one of the options" + (f" (did you mean {sug}?)" if sug else
                       f" ({', '.join(repr(x) for x in labels[:16])}{' ...' if len(labels) > 16 else ''})"),
                       _alt([(labels.index(s) / sc, s) for s in sug] or [(i / sc, lab) for i, lab in enumerate(labels[:40])]))
    want, dim = target
    pan_scale = _is_pan_scale(labels) and dim in (None, "pan")
    if pan_scale:
        dim = "pan"
        pts = [(i / sc, lab, _pan_quantity(lab)) for i, lab in enumerate(labels)]
    else:
        pts = [(i / sc, lab, quantity(with_units(lab, units))) for i, lab in enumerate(labels)]
    pts = [(v, lab, q) for v, lab, q in pts if q is not None and (dim is None or q.dim in (None, dim))]
    if not pts:
        return Refusal(f"none of the options is a number comparable with {intent.requested!r}",
                       _alt([(i / sc, lab) for i, lab in enumerate(labels[:40])]))
    if dim is None:
        conv = _bare_unit([(v, q) for v, _, q in pts], want, None, current_text)
        if isinstance(conv, Refusal):
            return conv
        want = conv
    exact = [(v, lab, q) for v, lab, q in pts if same_quantity(q, want)]
    if exact:
        # A coarse label like '1x' must not hide the actual next option '1.5x'.
        v, lab, _ = min(exact, key=lambda pt: abs(pt[2].value - want))
        return Plan(v, ("qty", want, dim), "step_quantity", display=lab)
    lo = max(((q.value, v, lab) for v, lab, q in pts if q.value < want), default=None)
    hi = min(((q.value, v, lab) for v, lab, q in pts if q.value > want), default=None)
    if lo and hi:   # quantised and between two adjacent displayable values: nearest, said so
        best = min((lo, hi), key=lambda x: abs(x[0] - want))
        return Plan(best[1], ("qty", want, dim), "step_quantity", nearest_ok=True, display=best[2],
                    note="the parameter is quantised; the request lies between two steps")
    edge = lo or hi
    if edge and not intent.strict:   # d55 owner: out of range lands on the nearest end, said so
        return Plan(edge[1], ("qty", want, dim), "step_quantity", nearest_ok=True, display=edge[2],
                    note=_end_note(hi is not None, edge[2]))
    inner = sorted(pts, key=lambda x: abs(x[2].value - want))[:2]
    return Refusal(f"{intent.requested!r} is outside the parameter's range ({pts[0][1]!r} .. {pts[-1][1]!r})",
                   _alt([(v, lab) for v, lab, _ in inner]))


SAMPLES = 64
REFINE_PASSES = 4
REFINE_POINTS = 16


def _segments(rows: list[tuple[float, Qty]]) -> list[list[tuple[float, Qty]]]:
    """Monotonic runs of one unit dimension (a dimension change, a non-number or a direction change ends a run)."""
    segs: list[list] = []
    cur: list = []
    direction = 0
    for v, q in rows:
        if q is None or (cur and not comparable(cur[-1][1], q)):
            if len(cur) > 1:
                segs.append(cur)
            cur, direction = ([(v, q)] if q is not None else []), 0
            continue
        if cur:
            d = (q.value > cur[-1][1].value) - (q.value < cur[-1][1].value)
            if d and direction and d != direction:
                segs.append(cur)
                cur, direction = [cur[-1]], 0
            direction = direction or d
        cur.append((v, q))
    if len(cur) > 1:
        segs.append(cur)
    return segs


def resolve_continuous(intent: Intent, sample: Sampler, target: tuple | None, units: str | None,
                       parse_candidate: tuple[float, str] | None, current_text: str | None = None) -> Plan | Refusal:
    """Continuous parameter: the plug-in's parse only when its forward text confirms it; else sample, bracket within a
    monotonic segment of one dimension, bisect, forward-format."""
    raw_sample = sample
    sample = lambda vals: [(v, with_units(d, units)) for v, d in raw_sample(vals)]   # noqa: E731 - d55 d9 units
    grid = sample([i / SAMPLES for i in range(SAMPLES + 1)])
    if len(grid) < 3 or len({d.strip() for _, d in grid}) == 1:   # no texts, or one text for every value
        return Refusal("formatter_current_only")   # legacy formatter: the caller decides on the probe
    grid_texts = [d for _, d in grid]
    pan_scale = _is_pan_scale(grid_texts)
    if target is None and pan_scale:
        pq = _pan_quantity(str(intent.value))
        if pq is not None:
            target = (pq.value, "pan")
    if target is None:   # a label on a continuous parameter: the runs of texts the plug-in shows
        texts = grid_texts
        hits, how = match_label(texts, str(intent.value))
        if hits and len({label_key(texts[i]) for i in hits}) == 1:
            run = [grid[i][0] for i in hits]
            mid = (min(run) + max(run)) / 2
            if 0 in hits or len(texts) - 1 in hits:   # d55 owner: 'Off' shown at the minimum = the minimum (or max end)
                mid = 0.0 if 0 in hits else 1.0
            return Plan(mid, ("label", texts[hits[0]]), f"formatter_label_{how}", display=texts[hits[0]])
        names = list(dict.fromkeys(texts))
        sug = suggestions(names, str(intent.value))
        return Refusal(f"{intent.value!r} is not a value this parameter shows" + (f" (did you mean {sug}?)" if sug else ""),
                       _alt([(v, d) for v, d in grid if d in sug] or [grid[0], grid[-1]]))
    want, dim = target
    use_pan = pan_scale and dim in (None, "pan")
    if use_pan:
        dim = "pan"
        parse_qty = _pan_quantity
    else:
        parse_qty = quantity
    rows = [(v, parse_qty(d)) for v, d in grid]
    rows = [(v, q if q is not None and (dim is None or q.dim in (None, dim)) else None) for v, q in rows]
    if dim is None:
        conv = _bare_unit([(v, q) for v, q in rows if q is not None], want, units, current_text)
        if isinstance(conv, Refusal):
            return conv
        want = conv
    if parse_candidate is not None:
        v, shown = parse_candidate
        shown = with_units(shown, units)
        q = parse_qty(shown)
        if q is not None and comparable(q, Qty(want, dim, None, 0)) and same_quantity(q, want):
            return Plan(v, ("qty", want, dim), "plugin_parser_confirmed", display=shown)
    text = {v: d for v, d in grid}
    best_lo = best_hi = None
    for seg in _segments(rows):
        vals = [q.value for _, q in seg]
        if not min(vals) <= want <= max(vals):
            continue
        for (v1, q1), (v2, q2) in zip(seg, seg[1:]):
            if min(q1.value, q2.value) <= want <= max(q1.value, q2.value) or same_quantity(q1, want) \
                    or same_quantity(q2, want):
                if same_quantity(q1, want):
                    return Plan(v1, ("qty", want, dim), "formatter_search", display=text.get(v1))
                if same_quantity(q2, want):
                    return Plan(v2, ("qty", want, dim), "formatter_search", display=text.get(v2))
                lo, hi = (v1, q1, text.get(v1)), (v2, q2, text.get(v2))
                for _ in range(REFINE_PASSES):
                    if hi[0] - lo[0] < 1e-7:
                        break
                    # the linear estimate first: a value inside the shown band, not at its edge
                    span = hi[1].value - lo[1].value
                    est = lo[0] + (hi[0] - lo[0]) * ((want - lo[1].value) / span if span and math.isfinite(span) else 0.5)
                    est = min(hi[0], max(lo[0], est))
                    pts = [est] + [lo[0] + (hi[0] - lo[0]) * i / REFINE_POINTS for i in range(1, REFINE_POINTS)]
                    got = [(v, d, parse_qty(d)) for v, d in sample(pts)]
                    if got and got[0][2] is not None and comparable(got[0][2], lo[1]) and same_quantity(got[0][2], want):
                        return Plan(got[0][0], ("qty", want, dim), "formatter_search", display=got[0][1])
                    got = sorted(got[1:], key=lambda x: x[0])
                    chain = [lo] + [(v, q, d) for v, d, q in got if q is not None and comparable(q, lo[1])] + [hi]
                    for a, b in zip(chain, chain[1:]):
                        if same_quantity(a[1], want):
                            return Plan(a[0], ("qty", want, dim), "formatter_search", display=a[2])
                        if min(a[1].value, b[1].value) <= want <= max(a[1].value, b[1].value):
                            lo, hi = a, b
                            break
                if same_quantity(hi[1], want):
                    return Plan(hi[0], ("qty", want, dim), "formatter_search", display=hi[2])
                best_lo, best_hi = lo, hi
                break
        if best_lo:
            break
    if best_lo:
        best = min((best_lo, best_hi), key=lambda x: abs(x[1].value - want))
        adjacent = best_hi[0] - best_lo[0] < 1e-6 or best_lo[2] == best_hi[2]
        if intent.match == "nearest" or adjacent:
            return Plan(best[0], ("qty", want, dim), "formatter_search", nearest_ok=True, display=best[2],
                        note=None if intent.match == "nearest" else "no displayable value lies between the two closest")
        return Refusal(f"{intent.requested!r} lies between two values the plug-in shows, neither equal",
                       _alt([(best_lo[0], best_lo[2]), (best_hi[0], best_hi[2])]))
    allq = [(v, q, text.get(v)) for v, q in rows if q is not None and comparable(q, Qty(want, dim, None, 0))]
    if allq:
        lo_q, hi_q = min(x[1].value for x in allq), max(x[1].value for x in allq)
        outside = want < lo_q or want > hi_q
        if intent.match == "nearest" or (outside and not intent.strict):
            v, q, d = min(allq, key=lambda x: abs(x[1].value - want))
            # d55 owner: out of range lands on the nearest end with the limit named (match='exact' refuses)
            return Plan(v, ("qty", want, dim), "formatter_search", nearest_ok=True, display=d,
                        note=_end_note(want < lo_q, d) if outside else None)
        near = sorted(allq, key=lambda x: abs(x[1].value - want))[:2]
        return Refusal(f"{intent.requested!r} is outside what this parameter shows ({grid[0][1]!r} .. {grid[-1][1]!r})",
                       _alt([(v, d) for v, _, d in sorted(near)]))
    return Refusal(f"{intent.requested!r} is not in a unit this parameter shows ({grid[0][1]!r} .. {grid[-1][1]!r})",
                   _alt([grid[0], grid[-1]]))


def verify(plan: Plan, after_text: str | None, after_normalized: float | None, intent: Intent) -> dict:
    """{status: exact|nearest|refused, error?}: the read-back against the request (never the plan's own text)."""
    kind = plan.expect[0]
    if kind == "normalized":
        ok = isinstance(after_normalized, (int, float)) and abs(after_normalized - plan.expect[1]) <= 1e-6
        return {"status": ("nearest" if plan.nearest_ok else "exact") if ok else "refused"}
    if not isinstance(after_text, str):
        return {"status": "refused", "why": "no display read back"}
    if kind == "label":
        if label_key(after_text) != label_key(plan.expect[1]):
            return {"status": "refused"}
        return {"status": "nearest" if plan.nearest_ok else "exact"}
    want, dim = plan.expect[1], plan.expect[2]
    q = _pan_quantity(after_text) if dim == "pan" else quantity(after_text)
    if q is None or (dim and q.dim and q.dim != dim):
        return {"status": "refused", "why": f"read back {after_text!r}"}
    if same_quantity(q, want):
        return {"status": "nearest" if plan.via == "steps" and plan.nearest_ok else "exact"}
    err = abs(q.value - want)
    if plan.nearest_ok and plan.via != "steps":
        if intent.max_error is not None and err > intent.max_error.value + 1e-12:
            return {"status": "refused", "why": f"nearest value {after_text!r} is off by more than max_error"}
        return {"status": "nearest", "error": _fmt_err(err, dim, q.unit)}
    return {"status": "refused", "why": f"read back {after_text!r}"}


def _fmt_err(err: float, dim: str | None, unit: str | None) -> str:
    if unit and unit in UNITS:
        return f"{err / UNITS[unit][1]:.6g} {unit}"
    return f"{err:.6g}"
