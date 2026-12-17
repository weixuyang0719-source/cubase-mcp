"""Serum 2 preset editing. FX slot addresses are bus*100 + zero-based position."""

import math, re
from pathlib import Path
from .synth_wave import read
from .synth_codec import compact, sha
from .synth_ids import IDS
from . import synth_proxy
from . import synth_clock, synth_osc, synth_branch, synth_tone, synth_sample, synth_envelopes

EFFECTS = (
    "Distortion",
    "Flanger",
    "Phaser",
    "Chorus",
    "Delay",
    "Comp",
    "Reverb",
    "EQ",
    "Filter",
    "HyperD",
    "Bode",
    "Conv",
    "Utils",
    "Split",
    "Split3",
    "SplitMS",
)
SOURCES = {
    0: "off",
    1: "mod wheel",
    16: "velocity",
    17: "note",
    18: "aftertouch",
    19: "poly aftertouch",
    20: "noise",
    21: "random 1",
    22: "random 2",
    23: "alternate 1",
    24: "alternate 2",
    33: "pitch bend",
    38: "fixed",
    **{i + 2: "env " + str(i + 1) for i in range(4)},
    **{i + 6: "lfo " + str(i + 1) for i in range(10)},
    **{i + 25: "macro " + str(i + 1) for i in range(8)},
}


def token(v):
    return re.sub(r"[\s_\-]", "", str(v)).casefold()


def source(v):
    if type(v) is int:
        return v
    for i, s in SOURCES.items():
        if token(v) == token(s):
            return i
    raise ValueError("Unknown modulation source. Use ENV 2, LFO 1, Macro 1 or a native source ID")


def params(x):
    v = x.get("plainParams")
    return v if isinstance(v, dict) else {}


def number(x):
    v = float(x)
    if not math.isfinite(v):
        raise ValueError("finite parameter required")
    return v


def setparams(x, values, typ):
    d = dict(params(x))
    for key, v in values.items():
        key = synth_proxy.parameter_name(typ, key)
        k = key if key.startswith("kParam") else "kParam" + key[0].upper() + key[1:]
        if isinstance(v, str):
            if v.endswith("ms"):
                if not (
                    typ == "Env" and k in ["kParamAttack", "kParamHold", "kParamDecay", "kParamRelease"]
                ):
                    raise ValueError("No confirmed ms mapping here. Use native plain units.")
                v = number(v[:-2]) / 1000
            elif v.endswith("%"):
                v = number(v[:-1]) / (
                    100
                    if (
                        (typ == "Env" and k in ("kParamSustain", "kParamEnd", "kParamStart"))
                        or (typ == "WTOsc" and k in ("kParamWarp", "kParamWarp2"))
                    )
                    else 1
                )
        if v is None:
            d.pop(k, None)
        else:
            d[k] = v if isinstance(v, str) else number(v)
    x["plainParams"] = d or "default"


def module(o, name):
    alias = token(name)
    if alias in ("noise", "sub"):
        i = 3 if alias == "noise" else 4
        typ = alias.title() + "Osc"
        return typ, i, o[f"Oscillator{i}"][typ + str(i)]
    match = re.fullmatch(r"(sample|granular|spectral|multisample)([abc123])", alias)
    if match:
        idx = "abc".index(match[2]) if match[2].isalpha() else int(match[2]) - 1
        typ = next(q for q in synth_tone.TYPES.values() if q.lower() == match[1]) + "Osc"
        return typ, idx, o[f"Oscillator{idx}"][typ + str(idx)]
    m = re.fullmatch(r"(env|lfo|macro|osc|wt|filter|route|rack)(\d+|[abc])", token(name))
    if m and m.group(2) != "0":
        k, s = m.groups()
        i = ord(s) - 97 if s.isalpha() else int(s) - 1
        t = {
            "env": "Env",
            "lfo": "LFO",
            "macro": "Macro",
            "osc": "Oscillator",
            "wt": "WTOsc",
            "filter": "VoiceFilter",
            "route": "RoutingSlot",
            "rack": "FXRack",
        }[k]
        if i < 0:
            raise ValueError("Invalid module address")
        if t == "WTOsc":
            parent = o["Oscillator" + str(i)]
            key = next(q for q in parent if q.startswith("WTOsc"))
            return t, i, parent[key]
        return t, i, o[t + str(i)]
    if name in o and isinstance(o[name], dict):
        return name.rstrip("0123456789"), int(name[len(name.rstrip("0123456789")) :] or 0), o[name]
    raise ValueError("Use ENV 1, LFO 1, Macro 1, WT A, Osc A, Filter 1, Route 1 or exact module key")


def effect(x):
    return next(k for k in x if k.startswith("FX"))


def bus(v):
    if type(v) is int and 0 <= v <= 2:
        return v
    return {"main": 0, "bus1": 1, "bus2": 2}[token(v)]


def position(items, index):
    if not 0 <= index <= len(items):
        raise ValueError(f"Insert at 0..{len(items)}")
    return index


def rows(o):
    for b in range(3):
        for i, x in enumerate(o[f"FXRack{b}"]["FX"]):
            yield b * 100 + i, x


def describe(x):
    k = effect(x)
    v = params(x[k])
    return dict(type=k[2:], bypass=v.get("kParamEnable", 1) == 0, params=v)


def wtinfo(d):
    x = d.get("embeddedWTData")
    return dict(
        source=d.get("relativePathToWT"),
        name=d.get("tableDisplayName"),
        embedded=x is not None,
        frames=len(x) // 2048 if x is not None else d.get("numFrames", 0) // 2048,
        data_hash=sha(compact(x)) if x is not None else None,
    )


def splits(o):
    out = []
    for b in range(3):
        items = o["FXRack" + str(b)]["FX"]
        for i, x in enumerate(items):
            fx = effect(x)
            if not fx.startswith("FXSplit"):
                continue
            raw = params(x[fx])
            cursor = i + 1
            branches = []
            for k in range(1, 4 if fx == "FXSplit3" else 3):
                n = int(raw.get("kParamModuleCount" + str(k), 0))
                branches.append(
                    ["fx:" + str(b * 100 + ix) for ix in range(cursor, min(len(items), cursor + n))]
                )
                cursor += n
            out.append(
                dict(
                    split="fx:" + str(b * 100 + i),
                    type=fx,
                    slots_by_count=branches,
                    counts_fit=cursor <= len(items),
                )
            )
    return out


def review(o):
    mods = {}
    targets = {}
    sources = {}
    synth = {}
    deps = []
    for k, v in o.items():
        if not isinstance(v, dict):
            continue
        if k.startswith("ModSlot") and v.get("source"):
            t = v.get("destModuleTypeString")
            i = v.get("destModuleID")
            n = v.get("destModuleParamName")
            j = int(k[7:]) + 1
            target = f"{t}:{i}.{n}"
            mods[str(j)] = dict(
                target=target,
                destination={
                    k: v[k]
                    for k in (
                        "destModuleID",
                        "destModuleTypeString",
                        "destModuleParamID",
                        "destModuleParamName",
                    )
                    if k in v
                },
                source=[SOURCES.get(q, q) for q in v["source"]],
                params=params(v),
            )
            targets.setdefault(target, []).append(j)
        elif k.startswith("Oscillator"):
            data = {"params": params(v)}
            for sk, sv in v.items():
                if isinstance(sv, dict) and sk != "plainParams":
                    data[sk] = dict(params=params(sv))
                    if not sk.startswith("WTOsc") and (asset := synth_sample.descriptor(sv)):
                        data[sk]["asset"] = asset
                    if sk.startswith("WTOsc"):
                        data[sk].update(wtinfo(sv))
                        if o.get("productVersion") == "2.0.20" and k in (
                            "Oscillator0",
                            "Oscillator1",
                            "Oscillator2",
                        ):
                            data[sk].update(synth_osc.describe(sv, int(k[-1]), params(sv)))
                            data["voices"] = int(params(v).get("kParamUnison", 1))
                    for q, r in sv.items():
                        if isinstance(r, str) and r and ("path" in q.lower() or "filename" in q.lower()):
                            deps.append([k, sk, q, r])
            sources[k] = data
        elif k.startswith(
            ("Env", "VoiceFilter", "RoutingSlot", "Global", "Macro", "FXRack", "VoicePanel")
        ) or re.fullmatch("LFO[0-9]+", k):
            synth[k] = {
                "params": params(v),
                **{j: v[j] for j in ("name", "curveData", "displayName") if j in v},
            }

    def files(y, prefix):
        if isinstance(y, dict):
            for k, val in y.items():
                if k in ("embeddedWTData", "curveData"):
                    continue
                if isinstance(val, str) and val and ("path" in k.lower() or "filename" in k.lower()):
                    yield [*prefix, k, val]
                elif isinstance(val, (dict, list)):
                    yield from files(val, [*prefix, k])
        elif isinstance(y, list):
            for i, val in enumerate(y):
                if isinstance(val, dict):
                    yield from files(val, [*prefix, i])

    deps = list(files(o, []))
    # Serum stores default values sparsely. Expose native plain values and the separately verified unit.
    for key, mod in synth.items():
        if key.startswith("Env") or re.fullmatch("LFO[0-9]+", key):
            mod.update(
                synth_clock.time_labels(
                    "Env" if key.startswith("Env") else "LFO",
                    mod["params"],
                    key,
                    o.get("productVersion") == "2.0.20",
                )
            )
    return dict(
        **(synth_tone.active_features(sources, mods, synth) if o.get("productVersion") == "2.0.20" else {}),
        version=o.get("productVersion"),
        modules=synth,
        split_groups=splits(o),
        fx_automation=synth_proxy.review(o),
        oscillators=sources,
        dependencies=deps,
        modulations=mods,
        modulators_by_target=targets,
        fx=[dict(ref="fx:" + str(i), bus=i // 100, index=i % 100, **describe(x)) for i, x in rows(o)],
    )


def edit(o, edits, *, protected=()):
    proxies = synth_proxy.Assignments(o, protected)
    old_splits = splits(o)
    raw_layout = False
    handles = {"fx:" + str(i): x for i, x in rows(o)}
    # A reference belongs to the effect, not to the position it occupies
    # after a move. Existing refs take priority. Publish the first new
    # occupant's numeric alias as well, without rebinding it on deletion.
    aliases = {k: k for k in handles}
    notes = []
    range_warnings = []
    changes = []
    # Names written by hand anywhere in the batch. A generated name never takes one of them.
    named = {
        q["ref"]
        for q in edits
        if isinstance(q, dict)
        and q.get("op") == "fx"
        and q.get("action") == "add"
        and isinstance(q.get("ref"), str)
        and q["ref"]
    }
    touched = set()  # racks an fx edit addressed
    reordered = set()  # racks whose slot order changed
    seen = {}  # filled by dest() when a positional ref is not the effect's current address

    def fresh_ref(j):
        ref = "new:" + str(j)
        n = 1
        while ref in handles or ref in aliases or ref in named:
            n += 1
            ref = f"new:{j}_{n}"
        return ref

    # Names refer to the order at the start of this job, not to whichever
    # effect happens to occupy a position after a move. Explicit handles win.
    # A bare type can never pick the wrong one of two instances.
    by_type = {}
    remembered = {}
    for ref, x in handles.items():
        by_type.setdefault(token(effect(x)[2:]), []).append(ref)

    def by_name(ref):
        if not isinstance(ref, str):
            return None
        word = token(ref)
        if word.startswith("fx/"):
            word = word[3:]
        matches = by_type.get(word)
        if matches:
            if len(matches) != 1:
                raise ValueError(f"Several {ref} effects. Use one of {matches} or a name like {ref} #2.")
            return matches[0]
        named = re.fullmatch(r"(.+?)(?:#(\d+)|\[(\d+)\])", word)
        if named:
            matches = by_type.get(named[1], [])
            n = int(named[2] or named[3])
            if 1 <= n <= len(matches):
                return matches[n - 1]
        return None

    def key_for(ref):
        if ref in handles:
            return ref
        key = aliases.get(ref)
        if ref not in aliases:
            key = by_name(ref)
            if key is not None:
                remembered[ref] = key
        if key not in handles:
            raise ValueError(f"Unknown or removed FX {ref!r}. Available refs: {list(handles)}")
        return key

    def locate(ref):
        x = handles[key_for(ref)]
        return next((i, x) for i, y in rows(o) if x is y)

    def dest(name):
        if "." not in name:
            raise ValueError(
                f"Write the target as 'Module.param', e.g. 'Filter 1.cutoff' or 'fx:0.mix', not {name!r}"
            )
        who, field = name.rsplit(".", 1)
        seen.clear()
        if who in handles or who in aliases or by_name(who) is not None:
            i, x = locate(who)
            typ = effect(x)
            if re.fullmatch(r"fx:\d+", who) and who != f"fx:{i}":
                # 'fx:N' may be a pre-batch address or the alias of an added effect.
                # Say which effect it is and where that effect sits now.
                seen.update(ref=f"fx:{i}", type=typ[2:], handle=key_for(who))
        else:
            typ, i, x = module(o, who)
        fld = {"pos": "TablePos", "cutoff": "Freq", "mix": "Wet"}.get(field.lower(), field)
        fld = synth_proxy.parameter_name(typ, fld)
        match = [
            q
            for q in IDS
            if q.startswith(typ + ":") and token(q.split(":")[1][6:]) == token(fld.removeprefix("kParam"))
        ]
        if len(match) != 1:
            raise ValueError(
                "Unknown destination, supply native dest keys or one of "
                + str([q for q in IDS if q.startswith(typ + ":")])
            )
        return dict(
            destModuleID=i,
            destModuleTypeString=typ,
            destModuleParamID=IDS[match[0]],
            destModuleParamName=match[0].split(":")[1],
        )

    for j, e in enumerate(edits):
        try:
            op = e["op"]
            values = dict(e.get("params", {}))
            if op in ("source", "sample", "filter", "route") and o.get("productVersion") != "2.0.20":
                raise ValueError(
                    "Named source, filter and route controls tested on 2.0.20. Use set with native params."
                )
            if op in ("source", "sample"):
                notes.append(dict(edit=j, **synth_sample.bind(o, e, setparams)))
            elif op == "route":
                target, values = synth_tone.route(e)
                t, i, x = module(o, target)
                setparams(x, values, t)
            elif op in ("set", "filter"):
                target = e.get("target", "Filter 1") if op == "filter" else e["target"]
                t, i, x = module(o, target)
                if op == "filter" and t != "VoiceFilter":
                    raise ValueError("Use Filter 1 or Filter 2")
                if o.get("productVersion") == "2.0.20":
                    # Typed fields go to the module that stores them, whichever of
                    # 'Osc A' / 'WT A' / 'Noise' the caller addressed. One call, one receipt.
                    e, owners = synth_osc.reroute(o, t, i, e)
                    for rt, ri, rx, part, rkey in owners:
                        rv = {}
                        if rt == "Oscillator":
                            synth_tone.oscillator(part, ri, rv)
                        synth_osc.typed(rt, ri, rx, part, rv, o.get("productVersion"))
                        setparams(rx, rv, rt)
                        notes.append(dict(edit=j, routed={rkey: sorted(part)}))
                ignored = synth_osc.unused(t, e, o.get("productVersion"))
                if ignored:
                    # Report, do not refuse: the rest of the edit is still applied.
                    notes.append(dict(edit=j, ignored=ignored, reason="no_such_field_for_" + t))
                if t == "VoiceFilter" and o.get("productVersion") == "2.0.20":
                    synth_tone.filter_values(params(x), e, values)
                if t == "Oscillator" and o.get("productVersion") == "2.0.20":
                    synth_tone.oscillator(e, i, values)
                if "name" in e:
                    if t != "Macro":
                        raise ValueError("Use name for macros only")
                    x["name"] = e["name"]
                synth_osc.typed(t, i, x, e, values, o.get("productVersion"))
                values, clock = synth_clock.prepare(t, params(x), values, e)
                if t == "Env":
                    synth_envelopes.serum(values, o.get("productVersion"), i, j, notes, range_warnings)
                if clock:
                    notes.append(dict(edit=j, **clock))
                if t == "LFO":
                    if "points" in e:
                        pts = e["points"]
                        if any(len(a) not in (2, 3) or any(not 0 <= number(v) <= 1 for v in a) for a in pts):
                            raise ValueError("Use [phase,level,optional curve] in 0..1")
                        if (
                            len(pts) < 2
                            or pts[0][0] != 0
                            or pts[-1][0] != 1
                            or any(a[0] > b[0] for a, b in zip(pts, pts[1:]))
                        ):
                            raise ValueError("LFO points must span 0 to 1 in time order")
                        x["curveData"] = dict(
                            numPoints=len(pts),
                            xVals=[number(a[0]) for a in pts] + [1.0],
                            yVals=[number(a[1]) for a in pts] + [1.0],
                            curveVals=[number(a[2]) if len(a) > 2 else 0.5 for a in pts] + [0.5],
                        )
                setparams(x, values, t)
            elif op == "wave":
                t, i, x = module(o, e.get("target", "wt a"))
                if t != "WTOsc":
                    raise ValueError("target must be WT A, B or C")
                parent = o[f"Oscillator{i}"]
                if params(parent).get("kParamType") in synth_tone.TYPES and params(parent).get("kParamType"):
                    notes.append(dict(edit=j, retired=synth_sample.drop_assets(parent, i, "WT")))
                    setparams(parent, {"Type": None}, "Oscillator")
                data, info = read(e["path"], e.get("frame_samples", 2048), e.get("channel", "mix"))
                for k in [
                    "relativePathToWT",
                    "sampleRate",
                    "numFrames",
                    "numChannels",
                    "storedPhasePos",
                    "embeddedWTData",
                    "tableDisplayName",
                    "interpolateAfterLoad",
                ]:
                    x.pop(k, None)
                if e.get("embed", True):
                    x.update(
                        embeddedWTData=data,
                        tableDisplayName=e.get("name", Path(e["path"]).stem),
                        interpolateAfterLoad=0,
                    )
                else:
                    if not e.get("root"):
                        raise ValueError("Use root=<Serum Tables folder> for linked WAVs or use embed=true")
                    if info["frame_samples"] != 2048 or info["channels"] != 1:
                        raise ValueError("Use embed=true for converted audio")
                    x.update(
                        relativePathToWT=Path(e["path"])
                        .resolve()
                        .relative_to(Path(e["root"]).resolve())
                        .as_posix(),
                        numChannels=1,
                        numFrames=len(data),
                        sampleRate=info["source_rate"],
                    )
                synth_osc.typed(t, i, x, e, values, o.get("productVersion"))
                setparams(x, values, t)
                notes.append(info)
            elif op in ("automate", "expose"):
                proxies.change(e, dest, j, seen)
            elif op == "mod":
                seen.clear()
                slot = e.get("slot")
                if slot is None:
                    if e.get("delete"):
                        raise ValueError("Choose a slot to delete")
                    slot = next(
                        k + 1
                        for k in sorted(int(n[7:]) for n in o if re.fullmatch(r"ModSlot\d+", n))
                        if not o["ModSlot" + str(k)].get("source")
                    )
                key = "ModSlot" + str(int(slot) - 1)
                q = o[key]
                if e.get("delete"):
                    o[key] = {"plainParams": "default"}
                else:
                    if "target" in e:
                        dest_data = dest(e["target"]) if isinstance(e["target"], str) else e["target"]
                        if set(dest_data) != {
                            "destModuleID",
                            "destModuleTypeString",
                            "destModuleParamID",
                            "destModuleParamName",
                        }:
                            raise ValueError("Use a named target or full native destination")
                        q.update(dest_data)
                    if "destModuleParamName" not in q:
                        raise ValueError("Supply target for a new link")
                    a, b = q.get("source", [0, 0])
                    q["source"] = [source(e.get("source", a)), source(e.get("aux", b))]
                    if not q["source"][0]:
                        raise ValueError("Supply a nonzero modulation source")
                    for k in ["amount", "bipolar", "bypass", "out"]:
                        if k in e:
                            values[k] = e[k]
                    setparams(q, values, "ModSlot")
                note = dict(edit=j, slot=slot)
                if seen and not e.get("delete") and isinstance(e.get("target"), str):
                    note["resolved"] = dict(seen)
                notes.append(note)
            elif op == "fx":
                action = e.get("action", "set")
                ref = e.get("ref")
                prev = dict(rows(o))
                if action != "add":
                    ref = key_for(ref)
                    old, x = locate(ref)
                    b, ix = divmod(old, 100)
                    touched.add(b)
                else:
                    b, ix = 0, None
                previous = None if action == "add" else x
                if action == "set" and any(
                    k in e for k in ("branch", "split", "bus", "index", "before", "after")
                ):
                    raise ValueError("Use action='move' for routing or position changes")
                if action == "delete" and any(k in e for k in ("split", "branch")):
                    raise ValueError("Identify the effect to delete by ref")
                explicit_counts = any(
                    k.removeprefix("kParam").lower().startswith("modulecount") for k in values
                )
                use_flat = e.get("layout") == "flat" or explicit_counts
                if use_flat and ("branch" in e or "split" in e or "before" in e or "after" in e):
                    raise ValueError("Choose branch placement or a raw count layout")
                if e.get("layout") == "flat":
                    raw_layout = True
                if action in ["move", "delete", "replace"] and use_flat:
                    o[f"FXRack{b}"]["FX"].pop(ix)
                if action in ["add", "replace"]:
                    alias = {
                        "compressor": "comp",
                        "hyperdimension": "hyperd",
                        "convolution": "conv",
                        "utility": "utils",
                        "utilities": "utils",
                        "split2": "split",
                        "ms": "splitms",
                    }
                    label = token(e["type"].removeprefix("FX"))
                    typ = next((t for t in EFFECTS if token(t) == alias.get(label, label)), None)
                    if not typ:
                        raise ValueError(f"Choose a Serum effect: {EFFECTS}")
                    x = {"type": EFFECTS.index(typ), "FX" + typ: {"plainParams": "default"}}
                    if action == "add" and (ref in handles or aliases.get(ref) is not None):
                        raise ValueError("Use a distinct ref for every new FX")
                    ref = ref or fresh_ref(j)
                    handles[ref] = x
                if action in ["add", "move", "delete", "replace"] and not use_flat:
                    placement = dict(e)
                    for field in ("split", "before", "after"):
                        if e.get(field) is not None:
                            placement[field] = key_for(e[field])
                    synth_branch.rearrange(
                        o, handles, placement, previous, None if action == "delete" else x, bus
                    )
                if action in ["add", "replace", "move"] and use_flat:
                    nb = bus(e.get("bus", b))
                    items = o[f"FXRack{nb}"]["FX"]
                    at = e.get("index", ix if ix is not None and nb == b else len(items))
                    items.insert(position(items, at), x)
                elif action == "delete":
                    del handles[ref]
                    for alias, name in list(aliases.items()):
                        if name == ref:
                            aliases[alias] = None
                elif action not in ["set", "add", "replace", "move"]:
                    raise ValueError("fx action add/move/replace/delete/set")
                if action != "delete":
                    if "bypass" in e:
                        values["Enable"] = not synth_tone.flag(e["bypass"])
                    if "mix" in e:
                        values["Wet"] = e["mix"]
                    setparams(x[effect(x)], values, effect(x))
                if action != "set":
                    after = {id(q): i for i, q in rows(o)}
                    if action == "add":
                        aliases.setdefault("fx:" + str(after[id(x)]), ref)
                    moved = {i: after.get(id(q)) for i, q in prev.items() if after.get(id(q)) != i}
                    for n in range(3):
                        was = [id(q) for i, q in prev.items() if i // 100 == n]
                        if was != [id(q) for q in o[f"FXRack{n}"]["FX"]]:
                            reordered.add(n)
                    for key, q in list(o.items()):
                        if not key.startswith("ModSlot") or not q.get("destModuleTypeString", "").startswith(
                            "FX"
                        ):
                            continue
                        idx = q.get("destModuleID")
                        if idx not in moved:
                            continue
                        if effect(prev[idx]) != q["destModuleTypeString"]:
                            raise ValueError("Existing FX target mismatch " + key)
                        if moved[idx] is None:
                            o[key] = {"plainParams": "default"}
                            notes.append({"removed_destination": key})
                        else:
                            q["destModuleID"] = moved[idx]
                    proxies.move(moved, j)
                    changes.append(
                        dict(edit=j, ref=ref, address_changes={str(k): v for k, v in moved.items()})
                    )
                if "expose" in e:
                    fields = e["expose"]
                    if isinstance(fields, str):
                        fields = [fields]
                    if action == "delete" or not isinstance(fields, (list, dict)):
                        raise ValueError(
                            "expose takes a parameter, a list of names, or a name/slot map on an existing effect"
                        )
                    for name in fields:
                        op = {"target": ref + "." + name}
                        if isinstance(fields, dict) and fields[name] is not None:
                            op["slot"] = fields[name]
                        proxies.change(op, dest, j, seen)
            else:
                raise ValueError("Use set, wave, fx, expose, source, filter, route or mod")
        except Exception as err:
            raise ValueError(f"edit[{j}] {e.get('op')}: {err or type(err).__name__}") from err
    groups = splits(o)
    # A rack no fx edit addressed is passed through as found, whatever its split layout.
    touched |= reordered
    if not raw_layout and any(not g["counts_fit"] for g in groups if int(g["split"][3:]) // 100 in touched):
        raise ValueError(
            "Split counts exceed the rack. Provide all child effects together or place them with split and branch."
        )
    if groups and not raw_layout and changes:
        for i in sorted(reordered):
            synth_branch.hierarchy(o[f"FXRack{i}"]["FX"])
    return dict(
        layout="flat" if raw_layout else "branch_runs",
        split_groups_before=old_splits,
        split_groups_after=splits(o),
        handles={
            **{ref: "fx:" + str(locate(key)[0]) for ref, key in remembered.items() if key in handles},
            **{ref: "fx:" + str(locate(ref)[0]) for ref in handles},
        },
        numeric_aliases={
            alias: name for alias, name in aliases.items() if name in handles and alias not in handles
        },
        changes=changes,
        notes=notes,
        **({"range_warnings": range_warnings} if range_warnings else {}),
        fx_automation_changes=proxies.events,
        external_automation="check_host_assignments" if changes or proxies.events else "unchanged_topology",
    )
