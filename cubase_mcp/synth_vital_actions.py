"""Vital's fixed rack, clocks, and matrix addresses.

Slot numbers always retain their original meaning. A relationship update
changes only named controls. A new link allocated in a vacant slot should
not inherit an orphaned bypass, polarity or amount from a deleted route.
"""

import math
import re
from . import synth_vital_motion as motion
from .synth_vital_tables import oscillator

DELAY_MODES = ("Mono", "Stereo", "Ping Pong", "Mid Ping Pong")
CLOCKED = ("delay", "delay_aux", "chorus", "flanger", "phaser")
PROPS = ("amount", "power", "bipolar", "bypass", "stereo")


def token(name):
    return re.sub(r"[\s_-]+", "_", str(name).casefold().strip())


def step(name):
    name = token(name).removeprefix("fx:").lstrip("_")
    return {"filter": "filter_fx", "fx_filter": "filter_fx", "equalizer": "eq"}.get(name, name)


def select(name, options):
    if not isinstance(name, str):
        return name
    for i, value in enumerate(options):
        if token(name) == token(value):
            return i
    raise ValueError("Choose from " + ", ".join(options))


def percent(v):
    if isinstance(v, str) and v.strip().endswith("%"):
        return float(v.strip()[:-1]) / 100
    return v


def source(name):
    raw = str(name).strip()
    m = re.fullmatch(r"(env(?:elope)?|lfo|macro(?:_control)?|random)_?(\d+)", token(raw))
    if not m:
        # Preserve native names including extensions unknown to this version.
        return raw
    head = {"envelope": "env", "macro": "macro_control"}.get(m[1], m[1])
    return f"{head}_{int(m[2])}"


def target(name, s):
    if name in s:
        return name
    key = token(name)
    if key in s:
        return key
    if "." not in key:
        return source(key) if source(key) in s else name
    head, tail = key.rsplit(".", 1)
    if re.fullmatch(r"(osc(?:illator)?|wt)_?[abc123]", head):
        head = f"osc_{oscillator(head)}"
        if tail in ("pos", "wt_pos", "position", "frame", "waveframe", "wavetable_position"):
            tail = "wave_frame"
    elif re.fullmatch(r"(?:env(?:elope)?|lfo|random|filter)_?\d+", head):
        head = re.sub(r"(?<![_\d])(\d+)$", r"_\1", head).replace("envelope_", "env_")
    elif m := re.fullmatch(r"mod(?:ulation)?[_:]?(\d+)", head):
        head = f"modulation_{int(m[1])}"
        if tail == "depth":
            tail = "amount"
    else:
        head = step(head)
    if tail in ("mix", "dry_wet", "wet"):
        if head + "_dry_wet" in s:
            tail = "dry_wet"
        elif head + "_mix" in s:
            tail = "mix"
    return head + "_" + tail


def _incoming(links):
    """Additional modulators may still address an empty slot's amount."""
    result = set()
    for q in links:
        m = re.fullmatch(r"modulation_(\d+)_.+", q.get("destination", ""))
        if q.get("source") and m:
            result.add(int(m[1]))
    return result


def _route(s, e, index, write, protected):
    links = s["modulations"]
    i = e.get("slot")
    deleting = bool(e.get("delete")) or e.get("action") in ("remove", "delete", "unassign")
    action = e.get("action", "add" if i is None else "set")
    if action not in ("add", "assign", "set", "update", "remove", "delete", "unassign", "upsert"):
        raise ValueError("Use add, update, set, upsert or remove on a modulation route")
    src = source(e["source"]) if e.get("source") else None
    dest = target(e["target"], s) if e.get("target") else None
    if i is None and (deleting or action in ("set", "update", "upsert")):
        if not (src and dest):
            raise ValueError("Choose slot or supply the source and target of the link")
        matches = [n for n, r in enumerate(links, 1) if (r["source"], r["destination"]) == (src, dest)]
        if len(matches) > 1:
            raise ValueError(f"Several matching links. Supply slot from {matches}")
        if matches:
            i = matches[0]
        elif action == "update" or deleting:
            raise ValueError("No matching modulation. Use add or a slot number")
    skipped = []
    if i is None:
        avoid = set(protected) | _incoming(links)
        for n, q in enumerate(links, 1):
            if not q["source"]:
                if n in avoid:
                    skipped.append(n)
                    continue
                i = n
                break
        if i is None:
            raise ValueError("All Vital matrix slots are linked or addressed. Specify slot to reassign one.")
    if type(i) is not int or not 1 <= i <= len(links):
        raise ValueError(f"Use a 1-based modulation slot in 1..{len(links)}")
    q = links[i - 1]
    prev = (q.get("source"), q.get("destination"))
    tag = f"modulation_{i}_"
    if deleting:
        q.update(source="", destination="")
    else:
        src, dest = src or prev[0], dest or prev[1]
        if not src or dest not in s or not isinstance(s[dest], (int, float)):
            raise ValueError(
                f"Expected source and scalar target, e.g. ENV 2 → WT A.Pos. Received {src!r} → {dest!r}"
            )
        q.update(source=src, destination=dest)
    notes = dict(
        edit=index,
        slot=i,
        source=q["source"],
        target=q["destination"],
        action="removed" if deleting else "added" if not prev[0] else "updated",
    )
    if prev[0] and prev != (q["source"], q["destination"]):
        notes["previous"] = dict(source=prev[0], target=prev[1])
    if skipped:
        notes["skipped_addressed_slots"] = skipped
    p = {}
    if not prev[0] and not deleting and not e.get("preserve_slot_settings"):
        for field in PROPS:
            k = tag + field
            if k in s and s[k]:
                p[k] = 0
                notes.setdefault("reset_dormant", []).append(field)
    for k, v in e.get("params", {}).items():
        p[tag + k if k in PROPS else k] = v
    if "depth" in e and "amount" not in e:
        p[tag + "amount"] = e["depth"]
    for key in PROPS:
        if key in e:
            p[tag + key] = e[key]
    for k, v in p.items():
        write(s, k, percent(v) if k == tag + "amount" else v)
    return notes


def routes(s, e, index, write, protected):
    if "targets" not in e:
        return [_route(s, e, index, write, protected)]
    rows = e["targets"]
    if not isinstance(rows, list) or not rows:
        raise ValueError("targets takes [target, ...] or [{target, amount, ...}, ...]")
    common = {k: v for k, v in e.items() if k not in ("targets", "slot", "target")}
    if "slot" in e or "target" in e:
        raise ValueError("Put each target and its optional slot in targets")
    out = []
    for i, row in enumerate(rows):
        try:
            item = dict(common)
            if isinstance(row, str):
                item["target"] = row
            else:
                item.update(row)
            out.append(_route(s, item, index, write, protected))
        except (TypeError, ValueError, KeyError) as exc:
            raise ValueError(f"targets[{i}]: {exc}") from exc
    return out


def reorder(current, requested):
    """Reorder the named effects within their positions. Preserve all others."""
    if not isinstance(requested, (tuple, list)) or not requested:
        raise ValueError("Supply a nonempty effect order, e.g. ['Reverb','Delay']")
    names = [step(k) for k in requested]
    named = set(names)
    if len(named) != len(names) or not named.issubset(current):
        raise ValueError("Use each Vital slot at most once. Available: " + ", ".join(current))
    seq = iter(names)
    return [next(seq) if k in named else k for k in current]


def _rate(s, tag):
    sync = s.get(tag + "sync")
    if sync == 0 and tag + "frequency" in s:
        hz = 2 ** s[tag + "frequency"]
        if math.isfinite(hz) and hz > 0:
            return {"hz": hz, "period_ms": 1000 / hz}
    value = motion.opt(s.get(tag + "tempo"), motion.DIVISIONS)
    if sync in (1, 2, 3) and value:
        return value + {1: "", 2: "D", 3: "T"}[sync]
    return None


def clock_info(s):
    info = {k: _rate(s, k + "_") for k in CLOCKED if k + "_sync" in s}
    info["delay_style"] = motion.opt(s.get("delay_style"), DELAY_MODES)
    # Missing settings are not requests for None. Some .vital files omit
    # default values that the plug-in supplies on the next save.
    return {k: v for k, v in info.items() if v is not None}


def settings(s, ref, params, e):
    out = {}
    for k, v in params.items():
        raw = k if k.startswith(ref + "_") and k in s else target(ref + "." + k, s)
        out[raw] = v
    if "mix" in e:
        out[target(ref + ".Mix", s)] = e["mix"]
    for key in (ref + "_dry_wet", ref + "_mix", "delay_feedback" if ref == "delay" else None):
        if key is not None and key in out:
            out[key] = percent(out[key])
    if ref == "delay" and ("style" in e or "delay_style" in out):
        out["delay_style"] = select(e["style"] if "style" in e else out["delay_style"], DELAY_MODES)
    if "rate" in e:
        motion.timing(out, ref + "_", e["rate"])
    if "aux_rate" in e:
        if ref != "delay":
            raise ValueError("aux_rate selects Delay's second clock")
        motion.timing(out, "delay_aux_", e["aux_rate"])
    return out


def effect(s, e, index, params, effects, chain, encode):
    """Vital's rack has fixed slots. Replace exchanges positions and switches
    power. It never tries to turn a Delay parameter into a Reverb parameter.
    """
    action = e.get("action", "set")
    ref = step(e.get("ref", e.get("type", "")))
    if ref not in effects:
        raise ValueError("Choose an existing Vital slot: " + ", ".join(effects))
    p = dict(params)
    note = dict(edit=index, ref=ref)
    if action == "replace":
        name = step(e.get("type", ""))
        if name not in effects:
            raise ValueError("For replace supply ref=old effect, type=new effect")
        if name != ref:
            order = chain(s["effect_chain_order"])
            i, k = order.index(ref), order.index(name)
            order[i], order[k] = name, ref
            s["effect_chain_order"] = float(encode(order))
            note.update(
                action="replace_fixed_slot",
                old_ref=ref,
                ref=name,
                order=order,
                new_previously_on=bool(s.get(name + "_on")),
                controls_stay_with_effect=True,
            )
            s[ref + "_on"] = 0.0
            ref = name
        p["on"] = True
    elif action in ("add", "enable", "unbypass", "remove", "disable", "delete", "bypass"):
        p["on"] = action in ("add", "enable", "unbypass")
        note.update(action="switch_fixed_slot", controls_stay_with_effect=True)
    elif action not in ("move", "set"):
        raise ValueError("Use set, move, bypass, enable, add, replace or remove on a fixed Vital slot")
    if action == "move" or any(k in e for k in ("before", "after", "index")):
        order = chain(s["effect_chain_order"])
        order.remove(ref)
        i = e.get("index")
        if "before" in e or "after" in e:
            if i is not None or ("before" in e and "after" in e):
                raise ValueError("Choose a single insertion point")
            dest = step(e.get("before", e.get("after")))
            if dest not in order:
                raise ValueError(f"Choose a different Vital slot as a neighbour of {ref}")
            i = order.index(dest) + int("after" in e)
        if type(i) is not int or not 0 <= i < len(effects):
            raise ValueError("Choose before/after or a zero-based position in Vital's fixed rack")
        order.insert(i, ref)
        s["effect_chain_order"] = float(encode(order))
        note.update(order=order)
    values = settings(s, ref, p, e)
    if "bypass" in e:
        if type(e["bypass"]) is not bool:
            raise ValueError("Use boolean bypass")
        values[ref + "_on"] = not e["bypass"]
    if ref + "_on" in values:
        note.update(enabled=bool(values[ref + "_on"]))
    return values, note if len(note) > 2 else None
