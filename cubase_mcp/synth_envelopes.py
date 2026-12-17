"""Envelope units measured on isolated VST3 instances. Never clamp a native input.

Serum display estimates are derived from the stored value, independent of
controller readback. Keep them out of the serialized-state comparison.
"""

import math
import re


SERUM_UNITS = {
    "version": "2.0.20",
    "plain": "Sustain and available Start/End take 0..1. A bare '14%' still means plain 0.14.",
    "ENV 1 Sustain": 'Use "-19 dB" or {"display":"-19 dB"}. The maximum is 0 dB. Plain 0.14 displays about -34.2 dB.',
    "ENV 2-4 Sustain": 'Use {"display":"14%"} for 14% on the panel. Plain 0.14 displays 2%.',
    "ENV 2-4 Start/End": "dB, same conversion as ENV 1 Sustain.",
    "times": "Attack, Hold, Decay and Release use plain 0..32. Use ms/s or a clock division.",
    "curves": "Curve1/2/3 use 0..100 percent.",
}


def _check(warnings, edit, target, plain, low, high, hint):
    if not math.isfinite(plain):
        raise ValueError(f"{target} needs a finite number")
    if not low <= plain <= high:
        warnings.append(dict(
            edit=edit, target=target, plain=plain, plain_range=[low, high],
            message=f"{target} plain {plain:g} is outside {low:g}..{high:g}. {hint} "
                    "The plug-in can change this value. No automatic correction.",
        ))
        return False
    return True


def _estimate(plain, db):
    if db:
        if plain <= 0.001:
            return "-∞ dB"
        value = 40 * math.log10(plain)
        label = f"{value:.0f}" if value <= -100 else f"{value:.1f}"
        return ("0.0" if label == "-0.0" else label) + " dB"
    return f"{math.floor(plain ** 2 * 100 + 0.5)}%" if plain else "--"


def _level(value, db, target):
    explicit = isinstance(value, dict)
    if explicit and value.keys() != {"display"}:
        raise ValueError(f'{target} takes a raw 0..1 number or {{"display": <panel value>}}')
    raw = value["display"] if explicit else value
    text = str(raw).strip().lower().replace("−", "-")
    if not explicit and text.endswith("%"):
        return float(text[:-1]) / 100, "plain_percent"
    if explicit or text.endswith("db"):
        unit = "db" if db else "%"
        try:
            body = text.removesuffix(unit).strip()
            if (db and body in ("-∞", "-inf")) or (not db and body == "--"):
                return 0.0, "display"
            number = float(body)
            if not math.isfinite(number) or (not db and number < 0):
                raise ValueError
            # The 2.0.20 dB text parser reads either sign as attenuation.
            plain = 10 ** (-abs(number) / 40) if db else math.sqrt(number / 100)
            if db and plain == 0:
                raise ValueError
            return plain, "display_attenuation" if db and number > 0 else "display"
        except (OverflowError, ValueError):
            example = '"-19 dB"' if db else '{"display":"14%"}'
            raise ValueError(f"{target} uses {'dB' if db else '0..100%'}. Try {example}.") from None
    return float(raw), "plain"


def serum(values, version, index, edit, notes, warnings):
    """Normalize keyed values after clock labels, before writing plainParams."""
    for key, value in values.items():
        if value is None:
            continue  # explicit removal restores the plugin's sparse default
        target = f"ENV {index + 1} {key}"
        level = key == "Sustain" or index > 0 and key in ("Start", "End")
        if version != "2.0.20" or not 0 <= index <= 3 or (not level and key in ("Start", "End")):
            if key in ("Sustain", "Start", "End") and (
                isinstance(value, dict) or str(value).strip().lower().endswith("db")
            ):
                raise ValueError(f"{target} display mapping unverified here. Use native plain values.")
            continue
        if level:
            db = index == 0 or key != "Sustain"
            plain, kind = _level(value, db, target)
            hint = SERUM_UNITS["ENV 1 Sustain" if db else "ENV 2-4 Sustain"]
            note = dict(edit=edit, target=target, requested=value, input=kind, plain=plain, plain_range=[0, 1],
                        display_unit="dB" if db else "%")
            if _check(warnings, edit, target, plain, 0, 1, hint):
                note["estimated_display"] = _estimate(plain, db)
            if kind == "plain_percent":
                note["hint"] = hint
            if kind == "display_attenuation":
                note["hint"] = "Serum interprets positive dB text as attenuation. The maximum is 0 dB."
            notes.append(note)
            values[key] = plain
        elif key in ("Attack", "Hold", "Decay", "Release"):
            _check(warnings, edit, target, float(value), 0, 32, SERUM_UNITS["times"])
        elif key in ("Curve1", "Curve2", "Curve3"):
            number = float(value.removesuffix("%") if isinstance(value, str) else value)
            _check(warnings, edit, target, number, 0, 100, SERUM_UNITS["curves"])


def serum_view(state):
    """Decorate only public observations. A missing default is an inference."""
    if state.get("version") != "2.0.20":
        return
    for index in range(4):
        module = state.get("modules", {}).get(f"Env{index}")
        if not module or "params" not in module:
            continue
        labels = {}
        for key in (("Sustain", "Start", "End") if index else ("Sustain",)):
            name = "kParam" + key
            raw = module["params"].get(name, 1 if key == "Sustain" else 0)
            if type(raw) in (float, int) and 0 <= raw <= 1:
                labels[key] = dict(plain=raw, display=_estimate(raw, index == 0 or key != "Sustain"),
                                   sparse_default=name not in module["params"])
        module["estimated_levels"] = labels


def vital(warnings, edit, key, value):
    """Vital 1.5.5 controls. Stored time is the fourth root of seconds."""
    if not re.fullmatch(r"env_[1-6]_\w+", key):
        return
    param = key.split("_", 2)[2]
    if param == "sustain":
        _check(warnings, edit, key, value, 0, 1, "Use 0.14 for 14%. Stored and controller values can differ.")
    elif param in ("attack_power", "decay_power", "release_power"):
        _check(warnings, edit, key, value, -20, 20, "Use a signed power.")
    elif param in ("attack", "decay", "release", "delay", "hold"):
        short = param in ("hold", "delay")
        limit = 4 ** 0.25 if short else 2.378420114517212
        _check(warnings, edit, key, value, 0, limit, f"Use ms/s up to {'4' if short else '32.0003'} s.")


def vital_differences(expected, page):
    """Compare only observed Vital 1.5.5 controller values to the requested state.

    A Sustain above one can survive processor reserialization verbatim while
    the controller is pinned at one. Never substitute the requested value.
    """
    controls = {row["parameter_id"]: row for row in page.get("parameters", ()) if "parameter_id" in row}
    for index, pid in enumerate((1695, 1723, 1730, 1758, 1786, 1793), start=1):
        key = f"env_{index}_sustain"
        want = expected.get("params", {}).get(key)
        row = controls.get(pid, {})
        got = row.get("normalized")
        if type(want) in (int, float) and type(got) in (int, float) and not math.isclose(
            want, got, rel_tol=1e-6, abs_tol=1e-7
        ):
            yield dict(path="/controller/" + key, parameter_id=pid, expected=want, actual=got,
                       display=row.get("display"))


def phase(warnings, edit, params, prefix):
    """Phase Plant 2.3.0, preset plugin 1046. Scope to the two tested envelope paths."""
    for key, raw in params.items():
        if not key.startswith(prefix):
            continue
        name = key[len(prefix):]
        try:
            value = float(raw)
        except (TypeError, ValueError):
            continue  # leave other native fields and formats to the serializer
        if name in ("attack", "decay", "release", "hold", "delay", "sustain"):
            maximum = 10 if name in ("attack", "decay", "release") else 1
            hint = "Use 0.14 for 14%." if name == "sustain" else "Use native time units."
            _check(warnings, edit, key, value, 0, maximum, hint)
        elif name in ("attack_curve", "decay_falloff", "release_falloff"):
            _check(warnings, edit, key, value, -1, 1, "Use a signed curve value.")
