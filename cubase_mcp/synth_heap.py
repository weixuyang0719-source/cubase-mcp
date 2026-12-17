"""Native Snap Heap state edits. No plug-in, editor, transport or disk writes.

build() stages an independent phase_read(...)[2] value. Define complete FX chains
only on the buses you name, then apply ordinary synth_phase edits in order, then
set or connect the requested macros. Omitted buses, links and controls survive.
Use edits for incremental FX operations on an existing chain. References in the
receipt are local to this batch; numeric instance paths survive serialization.
"""

from __future__ import annotations

from copy import deepcopy
from math import isfinite, log10

from . import synth_phase as pp
from . import synth_ppslot as slots
from . import synth_snapins

# Standalone Snap Heap, NOT Phase Plant. Captured SDK 24 plug-in 1053 TSV.
_SLOT_IDS = {("24", "1053"): (*range(4532, 4568), *range(4608, 4636))}
_BUS_KEYS = {"gain", "gain_db", "enabled", "bypass", "mute", "solo", "pan", "mix", "post"}


def _num(v, label):
    try:
        result = float(v)
        if type(v) is not bool and isfinite(result):
            return result
    except (ValueError, TypeError, OverflowError):
        pass
    raise ValueError(f"{label} needs a finite number")


def _flag(v, label):
    if type(v) is not bool:
        raise ValueError(f"{label} needs a boolean")
    return v


def _index(v, length, what):
    if isinstance(v, str) and v.isdecimal():
        v = int(v)
    if type(v) is not int or not 1 <= v <= length:
        raise ValueError(f"{what} uses a number from 1 to {length}")
    return v


def _gain(props):
    if "gain_db" in props:
        if "gain" in props:
            raise ValueError("Use linear gain or gain_db")
        try:
            props["gain"] = _num(10 ** (_num(props.pop("gain_db"), "gain_db") / 20), "gain")
        except OverflowError:
            raise ValueError("gain_db cannot be represented as a finite gain") from None


def _lane_props(lane):
    props = dict(lane.get("params", {}))
    for k in _BUS_KEYS:
        if k in lane:
            if k in props:
                raise ValueError(f"Specify {k} once")
            props[k] = lane[k]
    if "bypass" in props:
        if "enabled" in props:
            raise ValueError("Specify bypass or enabled")
        props["enabled"] = not _flag(props.pop("bypass"), "bypass")
    _gain(props)
    return props


def _parallel(m, parallel):
    if parallel is None:
        return
    n = len(m["lanes"]) - 1
    if isinstance(parallel, dict):
        flags = {_index(i, n, "boundary"): _flag(v, "parallel") for i, v in parallel.items()}
    else:
        seq = [parallel] if type(parallel) is int else parallel
        if not isinstance(seq, (list, tuple)):
            raise ValueError("parallel=[1] joins buses 1 and 2; [] resets all boundaries")
        edges = {_index(i, n, "boundary") for i in seq}
        flags = {i: i in edges for i in range(1, n + 1)}
    pp.assign(m, {f"routing_{i}": v for i, v in flags.items()})


def _lane_edits(m, lanes):
    if lanes is None:
        return
    if not isinstance(lanes, (list, tuple, dict)):
        raise ValueError("lanes takes a bus list or a mapping keyed by 1-based bus number")
    seen = set()
    for k, row in lanes.items() if isinstance(lanes, dict) else enumerate(lanes, 1):
        if row is None:
            continue
        bus = _index(k, len(m["lanes"]), "bus")
        if bus in seen:
            raise ValueError(f"Bus {bus} specified twice")
        seen.add(bus)
        spec = row if isinstance(row, dict) else {"fx": row}
        unknown = set(spec) - _BUS_KEYS - {"params", "fx"}
        if unknown:
            raise ValueError(f"Bus {bus}: unknown keys {unknown!r}; put snap-ins under fx")
        props = _lane_props(spec)
        if props:
            yield dict(op="lane", lane=bus, params=props)
        if "fx" not in spec:
            continue
        chain = spec["fx"]
        if isinstance(chain, (str, dict)):
            chain = [chain]
        if not isinstance(chain, (list, tuple)):
            raise ValueError(f"Bus {bus}: fx is the complete chain, or [] to clear")
        for existing in reversed(pp.rack(m, bus)):
            yield dict(op="fx", action="delete", ref=existing["instance_id"])
        for index, obj in enumerate(chain):
            fx = {"type": obj} if isinstance(obj, str) else obj
            if not isinstance(fx, dict) or not ({"type", "clone_ref", "copy_file"} & fx.keys()):
                raise ValueError(f"Bus {bus} fx[{index}]: supply a type or copy source")
            bad = set(fx) - {
                "type",
                "ref",
                "params",
                "bypass",
                "mix",
                "init",
                "expose",
                "group",
                "clone_ref",
                "source_container",
                "clone_children",
                "copy_file",
                "copy_ref",
            }
            if bad:
                raise ValueError(f"Bus {bus} fx[{index}]: move {bad!r} into params or use edits")
            yield dict({"init": "native"}, **fx, op="fx", action="add", lane=bus)


def _fields(path):
    keys = (
        path.split(".")
        if isinstance(path, str)
        else list(map(str, path))
        if isinstance(path, (list, tuple))
        else []
    )
    if any(
        k.casefold()
        in (
            "license_lock",
            "license",
            "type_id",
            "$type",
            "instance_id",
            "parent_group",
            "parent_group_modulator",
        )
        for k in keys
    ):
        raise ValueError("Use a sound control, not a protected or structural field")
    return keys


def _normalize(e, ids):
    if not isinstance(e, dict):
        raise ValueError("Each edit must be an object")
    e = dict(e)
    kind = e.get("op")
    if kind in ("generator", "wave", "layer", "voice"):
        raise ValueError("Snap Heap has FX buses and modulators but no synthesizer voice")
    if kind in ("bus", "lane"):
        if "bus" in e and "lane" in e and e["bus"] != e["lane"]:
            raise ValueError("Specify one bus number")
        e.update(op="lane", lane=e.get("lane", e.get("bus")), params=_lane_props(e))
    elif kind == "master":
        props = dict(e.get("params", {}))
        _gain(props)
        e["params"] = props
    elif kind == "fx":
        if e.get("action") in ("bypass", "unbypass"):
            e.update(action="set", bypass=e["action"] == "bypass")
        if "gain_db" in e.get("params", {}):
            props = dict(e["params"])
            _gain(props)
            e["params"] = props
    elif kind in ("expose", "automate") and e.get("parameter_id") is not None:
        pid = e.pop("parameter_id")
        if pid not in ids:
            raise ValueError("Unknown standalone Snap Heap automation ID; specify the slot instead")
        index = ids.index(pid) + 1
        if "slot" in e and e["slot"] != index:
            raise ValueError("slot and parameter_id identify different slots")
        e["slot"] = index
    if kind == "mod":
        for field in ("source", "target"):
            _fields(e.get(field))
    for path in e.get("params", {}):
        _fields(path)
    return e


def _macro_specs(m, macros):
    if macros is None:
        return
    cells = m["macros"]
    if isinstance(macros, (list, tuple)):
        items = enumerate(macros, 1)
    elif isinstance(macros, dict):
        items = macros.items()
    else:
        raise ValueError("macros takes a name/slot mapping or a positional list")
    used = set()
    for link in pp.active(m):
        for part in ("source", "target"):
            end = link[part]
            keys = pp.route_keys(end)
            if end.get("module", "local") == "local" and keys[:1] == ["macros"] and len(keys) > 1:
                used.add(int(keys[1]))
    for entry in m.get("automation", {}).get("slots", []):
        addr = entry.get("target_path", {}).get("data", {})
        keys = addr.get("parameter", {}).get("entries", [])
        if not addr.get("module_path") and keys[:1] == ["macros"] and len(keys) > 1:
            used.add(int(keys[1]))
    planned, taken = [], set()
    for key, spec in items:
        if spec is None:
            continue
        spec = dict(spec) if isinstance(spec, dict) else {"value": spec}
        unknown = set(spec) - {"index", "slot", "value", "name", "range_mode", "to"}
        if unknown:
            raise ValueError(f"Macro {key}: unknown keys {unknown!r}")
        explicit = []
        if type(key) is int or str(key).isdecimal() or str(key).startswith("macro:"):
            explicit.append(_index(str(key).removeprefix("macro:"), len(cells), "macro") - 1)
        elif isinstance(key, str) and key:
            spec.setdefault("name", key)
        else:
            raise ValueError("Use a macro name or slot number")
        if "slot" in spec:
            explicit.append(_index(spec["slot"], len(cells), "macro") - 1)
        if "index" in spec:
            i = spec["index"]
            if type(i) is not int or not 0 <= i < len(cells):
                raise ValueError("Use a zero-based macro index")
            explicit.append(i)
        if len(set(explicit)) > 1:
            raise ValueError(f"Conflicting macro slots for {key}")
        if not explicit:
            explicit = [i for i, c in enumerate(cells) if c["name"] == key]
            if len(explicit) > 1:
                raise ValueError(f"Multiple macros named {key!r}; specify slot")
        idx = explicit[0] if explicit else None
        if idx is not None:
            if idx in taken:
                raise ValueError(f"Macro slot {idx + 1} specified twice")
            taken.add(idx)
        planned.append((idx, spec))
    for i, spec in planned:
        if i is None:
            i = next(
                (
                    j
                    for j, c in enumerate(cells)
                    if j not in taken
                    and j not in used
                    and c["name"] in ("", f"Macro {j + 1}")
                    and c["range_mode"] == "unipolar"
                    and float(c["value"]) == 0
                ),
                None,
            )
            if i is None:
                raise ValueError("Name an existing macro or specify a slot to reuse")
            taken.add(i)
        yield i, spec


def _target(m, raw, aliases):
    if not isinstance(raw, str) or "." not in raw:
        raise ValueError("Use an FX or bus control such as 'echo.mix' or 'bus:1.pan'")
    _fields(raw)
    name, suffix = raw.split(".", 1)
    if name.startswith(("bus:", "lane:")):
        b = _index(name.split(":", 1)[1], len(m["lanes"]), "bus")
        raw, name = f"lanes.{b - 1}.{suffix}", "lanes"
    if name in m:
        if name in ("globals", "automation") or "snapins" in raw.split("."):
            raise ValueError("Choose a bus, master, macro or modulator control, or fx:ref.parameter")
        return ".".join(slots._leaf(m, raw, m["$type"]))
    ref = pp.resolve_ref(name, aliases)
    if "/" in ref:
        raise ValueError("For a nested host target its proxy macro, or use a mod edit inside its container")
    if not ref.isdecimal():
        matches = [
            fx["instance_id"]
            for _, _, fx in pp.effects(m)
            if synth_snapins.key(synth_snapins.choices().get(fx["type_id"], fx["type_id"]))
            == synth_snapins.key(ref)
        ]
        if len(matches) != 1:
            raise ValueError(f"Expected a unique FX {name!r}, found {len(matches)}. Use an explicit ref.")
        ref = matches[0]
    obj = pp.model(pp.inst(m, ref)[2])
    return "fx:" + ref + "." + ".".join(slots._leaf(obj, suffix, obj["$type"]))


def _links(destinations):
    if isinstance(destinations, dict):
        for target, options in destinations.items():
            yield target, dict(options) if isinstance(options, dict) else {"amount": options}
    elif isinstance(destinations, (list, tuple)):
        for item in destinations:
            if not isinstance(item, dict) or "target" not in item:
                raise ValueError("Each macro target needs a target and an amount")
            cfg = dict(item)
            target = cfg.pop("target")
            yield target, cfg
    else:
        raise ValueError("Use to={'echo.mix': 0.5} or a list of targets")


def _macro_edits(m, macros, aliases):
    for idx, spec in _macro_specs(m, macros):
        if "value" in spec:
            _num(spec["value"], "macro value")
        props = {k: spec[k] for k in ("name", "value", "range_mode") if k in spec}
        if props:
            yield dict(op="macro", index=idx, **props)
        seen = set()
        for raw, cfg in _links(spec.get("to", {})):
            target = _target(m, raw, aliases)
            if target in seen:
                raise ValueError(f"Control {target} was specified twice for macro {idx + 1}")
            seen.add(target)
            if "depth" in cfg:
                if "amount" in cfg:
                    raise ValueError("Use depth or amount")
                cfg["amount"] = cfg.pop("depth")
            if set(cfg) - {"amount", "curve", "enabled"}:
                raise ValueError(f"Use amount, curve and enabled on {target}")
            for k in ("amount", "curve"):
                if k in cfg:
                    _num(cfg[k], k)
            if "enabled" in cfg:
                _flag(cfg["enabled"], "enabled")
            source = f"macro:{idx + 1}"
            src = pp.modulation_id(m, source, True, {}, "")
            found = [
                i
                for i, row in enumerate(pp.active(m))
                if pp.route_keys(row["source"]) == pp.route_keys(src)
                and row["source"].get("module", "local") == "local"
                and pp.route_name(row["target"]) == target
            ]
            if len(found) > 1:
                raise ValueError(f"Multiple {source} -> {target} routes {found}. Use op=mod with index")
            if found:
                yield dict(op="mod", action="set", index=found[0], **cfg)
            else:
                if "amount" not in cfg:
                    raise ValueError(f"Provide an amount for new {source} -> {target}")
                yield dict(op="mod", action="add", source=source, target=target, **cfg)


def _show(x):
    if x in ("true", "false"):
        return x == "true"
    try:
        result = float(x)
        return result if isfinite(result) else str(x)
    except (TypeError, ValueError, OverflowError):
        return x


def _summary(m, result):
    fx_names = synth_snapins.choices()
    lanes = []
    for bus, row in enumerate(m["lanes"], 1):
        info = {k: _show(row[k]) for k in sorted(_BUS_KEYS) if k in row}
        if isinstance(info.get("gain"), (float, int)) and info["gain"] > 0:
            info["gain_db"] = round(20 * log10(info["gain"]), 8)
        info.update(bus=bus, fx=[])
        for index, v in enumerate(pp.rack(m, bus)):
            q = pp.model(v)
            desc = dict(
                ref=v["instance_id"],
                type=fx_names.get(v["type_id"], v["type_id"]),
                index=index,
                bypass=q.get("defaults", {}).get("enabled") == "false",
            )
            for field in ("mix", "gain"):
                if field in q:
                    desc[field] = _show(q[field])
            if pp.group(v) != "0":
                desc["group"] = pp.group(v)
            info["fx"].append(desc)
        lanes.append(info)
    macros = [
        dict(slot=i + 1, name=v["name"], value=_show(v["value"]), range_mode=v["range_mode"], links=[])
        for i, v in enumerate(m["macros"])
    ]
    links = []
    for i, r in enumerate(pp.active(m)):
        source = pp.route_name(r["source"])
        keys = pp.route_keys(r["source"])
        if (
            r["source"].get("module", "local") == "local"
            and len(keys) == 3
            and keys[0] == "macros"
            and keys[2] == "modulation_source"
            and keys[1].isdecimal()
            and int(keys[1]) < len(macros)
        ):
            idx = int(keys[1])
            source = f"macro:{idx + 1}"
            macros[idx]["links"].append(i)
        links.append(
            dict(
                index=i,
                source=source,
                target=pp.route_name(r["target"]),
                **{k: _show(r[k]) for k in ("amount", "curve", "enabled")},
            )
        )
    parallel = [i for i in range(1, len(lanes)) if m.get(f"routing_{i}") == "true"]
    return dict(
        result,
        basis="staged_native_state",
        parallel=parallel,
        lanes=lanes,
        macros=macros,
        modulations=links,
        master={k: _show(v) for k, v in m["master"].items() if k != "$type"},
    )


def automation(obj):
    version = obj.get("version", {})
    native = _SLOT_IDS.get((str(version.get("sdk")), str(version.get("plugin"))), ())
    rows = slots.review(obj["model"])
    for row in rows:
        index = row["slot"] - 1
        row["parameter_id"] = native[index] if 0 <= index < len(native) else None
    return rows


def _known(props, reference, path):
    """Check types already known from this version, never invent knob ranges."""
    if not isinstance(props, dict) or not isinstance(reference, dict):
        return
    for key, value in props.items():
        if key in ("$type", "name", "sample_name", "wavetable_name", "label", "instance_id"):
            continue
        base = reference.get(key)
        if isinstance(base, dict):
            _known(value, base, f"{path}.{key}")
        elif base in ("true", "false"):
            if value not in ("true", "false"):
                raise ValueError(f"{path}.{key} needs a boolean")
        elif isinstance(base, (str, int, float)):
            try:
                number = float(base)
            except (TypeError, ValueError, OverflowError):
                continue
            if isfinite(number):
                _num(value, f"{path}.{key}")


def validate(m):
    # Empty rack values supply actual scalar types for the bus and master.
    base = initial()["model"]
    _known(m.get("master", {}), base["master"], "master")
    for i, bus in enumerate(m["lanes"], 1):
        _known(bus, base["lanes"][0], f"bus:{i}")
    templates = synth_snapins.choices()
    for i, _, v in pp.effects(m):
        name = templates.get(v["type_id"])
        if not name:
            continue
        nested = synth_snapins.nested(name)
        native = pp.model(nested) if nested else synth_snapins.template(name)[2]
        _known(pp.model(v), native, f"bus:{i}/{name}:{v['instance_id']}")
        inner = pp.inside(v)
        if inner and inner.get("$type") == "micropass":
            validate(inner)


def initial():
    """Independent factory model. No preset author or external file references."""
    obj = deepcopy(synth_snapins.nested("Snap Heap")["state"]["main"])
    obj["meta"] = {}
    return obj


def build(state=None, lanes=None, parallel=None, macros=None, edits=None, *, protected=()):
    """Return (new_state, summary) for phase_write(head, files, new_state).

    lanes can be a positional list or {bus: spec}. A list of effects, or a
    supplied 'fx', defines that bus's entire chain. A bus with only controls
    leaves its chain untouched. parallel=[1,2] joins buses 1, 2, 3; [] makes
    all boundaries serial. A dict updates only the given boundaries.
    Named macros reuse their existing slots, then unused default slots.
    Provide an explicit 1-based slot to repurpose one. 'to' upserts only
    the specified links. Use edits for explicit removal and incremental edits.
    """
    obj = initial() if state is None else deepcopy(state)
    if not isinstance(obj, dict) or obj.get("model", {}).get("$type") != "micropass":
        raise ValueError("Use a standalone Snap Heap state from phase_read(...)[2]")
    m = obj["model"]
    version = obj.get("version", {})
    ids = _SLOT_IDS.get((str(version.get("sdk")), str(version.get("plugin"))), ())
    if protected and not ids:
        raise ValueError("Reserved host slots need the standalone parameter table for this version")
    reserved = [slots.IDS[i] for i, pid in enumerate(ids) if pid in protected]
    _parallel(m, parallel)
    ops = list(_lane_edits(m, lanes))
    first = len(ops)
    if edits is not None:
        if not isinstance(edits, (tuple, list, dict)):
            raise ValueError("edits takes an object or list")
        ops.extend([edits] if isinstance(edits, dict) else edits)
    for i, op in enumerate(ops):
        try:
            ops[i] = _normalize(op, ids)
        except (TypeError, ValueError, KeyError, IndexError) as exc:
            raise ValueError(f"edit[{i}]: {exc}") from exc
    result = pp.edit(obj, ops, protected=reserved)
    result["edits_start"] = first
    for event in result["automation_changes"]:
        if "parameter_id" in event:
            slot = event.get("slot")
            event["parameter_id"] = ids[slot - 1] if slot and slot <= len(ids) else None
    macro_ops = list(_macro_edits(obj["model"], macros, result["handles"]))
    if macro_ops:
        info = pp.edit(obj, macro_ops)
        result["macro_changes"] = info["changes"]
    validate(obj["model"])
    return obj, _summary(obj["model"], result)
