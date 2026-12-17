"""Nexus MOD routes and public macro knobs. Never edit proprietary state bytes.

Local connections use the installed instrument on an isolated copy. The
catalogue is for explicit whole sounds. Public knobs are continuous.
"""

from __future__ import annotations

import math
import re

from . import synth_nexus_graph as graph

OPS = ("bind", "mod", "unbind", "macro")
CURVES = ("linear", "soft", "hard", "ease", "square")


def _string(s):
    if not isinstance(s, str) or not s.strip():
        raise ValueError("Give a name or numbered control")
    return s.strip()


def _number(k):
    if type(k) is int:
        return k
    if isinstance(k, str):
        m = re.fullmatch(r"(?:(?:macro|m)\s*[:#]?\s*)?(\d+)", k.strip(), re.I)
        if m:
            return int(m[1])
    return None


def key(nodes, label):
    n = _number(label)
    if n is not None and n > 0:
        return f"macro:{n}"
    name = _string(label)
    found = [
        k
        for k, v in nodes.items()
        if k.startswith("macro:") and str(v.get("name", "")).casefold() == name.casefold()
    ]
    if len(found) == 1:
        return found[0]
    raise ValueError(
        f"Macro {label!r} is not uniquely labelled. Use M1, Macro 2, etc. or the name shown in this sound."
    )


def target(value):
    """A concrete instance on a bus, independent of its position in that rack."""
    if isinstance(value, dict):
        if set(value) - {"group", "ref", "param", "parameter"} or (
            "param" in value and "parameter" in value
        ):
            raise ValueError("Use a target with group, ref and parameter")
        bus = value["group"]
        if type(bus) is int:
            bus = f"group:{bus}"
        value = (
            f"{_string(bus)}.{_string(value['ref'])}.{_string(value.get('parameter', value.get('param')))}"
        )
    raw = _string(value)
    parts = [_string(x) for x in raw.split(".")]
    group = graph.node(parts[0])
    if group.startswith(("osc:", "layer:", "group:", "fx:")) or group == "main":
        parts[0] = group
    if len(parts) > 1:
        parts[-1] = {"vol": "volume", "drv": "drive"}.get(parts[-1].casefold(), parts[-1].casefold())
    return ".".join(parts)


def _named_link(tok, options):
    # Group and occurrence remain part of identity. Short names must be unique.
    if not isinstance(tok, str):
        return tok
    original = tok.casefold()
    found = []
    for name in options:
        folded = name.casefold()
        if original == folded:
            return name
        pieces = folded.split(".")
        if len(pieces) != 3 or not (pieces[0].startswith(("group:", "fx:")) or pieces[0] == "main"):
            continue
        ref = pieces[1]
        if original in {
            p + a + "." + pieces[2] for p in ("", pieces[0] + ".") for a in (ref, re.sub(r"#\d+$", "", ref))
        }:
            found.append(name)
    found = list(dict.fromkeys(found))
    if len(found) > 1:
        raise ValueError(f"Ambiguous modulation target {tok}. Name the group and instance: {found}")
    return found[0] if found else tok


def _target_name(tok, options, fx=()):
    """Expand an observed FX alias in the current rack, including first-time wiring."""
    if not isinstance(tok, str):
        return tok
    parts = tok.split(".")
    if len(parts) not in (2, 3) or (len(parts) == 2 and parts[0].startswith(("osc:", "layer:", "macro:"))):
        return _named_link(tok, options)
    entered = re.sub(r"\s*#\s*(\d+)$",r"#\1",parts[-2].casefold())

    def matches(full):
        return entered in (full.casefold(), re.sub(r"#\d+$", "", full.casefold()))

    found = []
    for row in fx or ():
        if not isinstance(row, dict) or not (row.get("group") and row.get("ref")):
            continue
        bus = graph.node(row["group"])
        if len(parts) == 3 and parts[0].casefold() != bus.casefold():
            continue
        ref = re.sub(r"\s*#\s*(\d+)$",r"#\1",row["ref"])
        if not re.search(r"#\d+$", ref) and ref == row.get("type"):
            ref += "#1"
        if matches(ref):
            found.append(f"{bus}.{ref}.{parts[-1]}")
    if len(found) > 1:
        raise ValueError(f"Ambiguous modulation target {tok}. Name the group and instance: {found}")
    if found:
        # Older operator-labelled libraries may use an exact shorter spelling.
        canonical = found[0]
        for opt in options:
            if opt.casefold() == canonical.casefold():
                return opt
        legacy = [k for k in options if k.casefold() == tok.casefold()]
        if len(legacy) == 1:
            return legacy[0]
        return canonical
    return _named_link(tok, options)


def resolve(edits, labels, anchor=None):
    """Allow e.g. Tube.drive only where the scene identifies a single instance."""
    candidates = sorted(
        {
            k
            for row in labels
            for src, node in (row.get("graph") or {}).items()
            if src.startswith("macro:")
            for k in node.get("bindings", {})
        }
    )
    fx = (anchor or {}).get("fx") or ()
    if not candidates and not fx:
        return edits

    def named(x):
        return _target_name(target(x), candidates, fx)

    def one(t):
        if isinstance(t, list):
            return [
                dict(k, target=named(k["target"])) if isinstance(k, dict) and "target" in k else named(k)
                for k in t
            ]
        return named(t)

    out = []
    for i, e in enumerate(edits):
        if not isinstance(e, dict) or e.get("op") not in OPS:
            out.append(e)
            continue
        e = dict(e)
        try:
            if "target" in e:
                e["target"] = one(e["target"])
            if "targets" in e:
                group = e["targets"]
                if isinstance(group, dict):
                    e["targets"] = {named(k): v for k, v in group.items()}
                    if len(e["targets"]) != len(group):
                        raise ValueError("Specify each target just once")
                else:
                    e["targets"] = one(group)
        except (KeyError, ValueError, TypeError) as err:
            raise ValueError(f"edit[{i}] {err}") from err
        out.append(e)
    return out


def _curve(v):
    name = " ".join(_string(v).lower().replace("_", " ").split())
    if name.startswith("inverse "):
        name = "inv " + name[8:]
    if name.removeprefix("inv ") not in CURVES:
        raise ValueError(
            "Use the Nexus curve name linear, soft, hard, ease or square, optionally prefixed with inv"
        )
    return name


_OPTIONS = {"amount", "depth", "polarity", "bipolar", "range", "curve", "shape", "enabled"}


def _settings(data):
    """Normalize per-target aliases before merging them over shared settings."""
    fields = {}
    for name, value in data.items():
        field = {"depth": "amount", "shape": "curve", "range": "polarity", "bipolar": "polarity"}.get(
            name, name
        )
        if field in fields:
            raise ValueError(f"Specify {field} once per target")
        if field == "polarity":
            if name == "bipolar":
                if type(value) is not bool:
                    raise ValueError("bipolar must be true or false")
                value = "bipolar" if value else "unipolar"
            else:
                p = _string(value).casefold().replace("-", "")
                value = {"uni": "unipolar", "bi": "bipolar", "单极": "unipolar", "双极": "bipolar"}.get(p, p)
                if value not in ("unipolar", "bipolar"):
                    raise ValueError(
                        "Use polarity=unipolar (half circle) or bipolar (ring). Depth uses signed amount."
                    )
        fields[field] = value
    return fields


def _span(settings):
    """Linear matrix offset, before the destination's base control, other rows or any clamping."""
    a = settings.get("amount")
    if (
        settings.get("curve") != "linear"
        or type(a) not in (int, float)
        or settings.get("polarity") not in ("unipolar", "bipolar")
        or settings.get("enabled") is not True
    ):
        return None
    return [-a, 0, a] if settings["polarity"] == "bipolar" else [0, a * 0.5, a]


def _task(task, params):
    if "polarity" in params:
        icon = "ring" if params["polarity"] == "bipolar" else "half circle"
        task += f" Set the switch immediately left of Amount to {icon} ({params['polarity']})."
    if "amount" in params:
        task += f" Set signed Amount to {params['amount']:+g} with the number or arrows."
    if "curve" in params:
        task += f" Set Shape to {params['curve']} using the curve icon left of the switch."
    if "enabled" in params:
        task += " Enable this row." if params["enabled"] else " Disable this row."
    return task + " Keep other targets."


def _rows(e):
    if "target" in e and "targets" in e:
        raise ValueError("Supply target or targets, not both")
    many = e.get("targets", e.get("target"))
    if isinstance(many, dict) and "targets" in e:
        if any(isinstance(v, dict) and "target" in v for v in many.values()):
            raise ValueError("Give the destination once, as a targets key")
        many = [
            dict(v, target=k) if isinstance(v, dict) else dict(target=k, amount=v) for k, v in many.items()
        ]
    if not isinstance(many, list):
        many = [{"target": many}]
    if not many:
        raise ValueError("Name at least one target to change")
    common = _settings({k: e[k] for k in _OPTIONS if k in e})
    for n, item in enumerate(many):
        if isinstance(item, str):
            item = {"target": item}
        if not isinstance(item, dict) or "target" not in item or set(item) - ({"target"} | _OPTIONS):
            raise ValueError(f"targets[{n}] needs target and optional amount, polarity, curve or enabled")
        fields = {**common, **_settings({k: v for k, v in item.items() if k != "target"})}
        dest = target(item["target"])
        if "amount" in fields and (
            type(fields["amount"]) not in (int, float) or not math.isfinite(fields["amount"])
        ):
            raise ValueError(f"{dest}: amount uses a signed Nexus matrix number")
        if "enabled" in fields and type(fields["enabled"]) is not bool:
            raise ValueError("enabled must be a boolean")
        if "curve" in fields:
            fields["curve"] = _curve(fields["curve"])
        yield dest, fields


def norm(x):
    if type(x) not in (float, int) or not 0 <= x <= 1:
        raise ValueError("Use a normalized macro position from 0 to 1. Matrix amount is separate.")
    return x


def changes(nodes, e, *, planning=False):
    """Describe only the links the model explicitly addressed. Never replace siblings."""
    if "source" in e and "macro" in e:
        raise ValueError("Specify source or macro once")
    source = key(nodes, e.get("source", e.get("macro")))
    current = nodes.setdefault(source, {})
    info = dict(source=source)
    if current.get("name"):
        info["label"] = current["name"]
    if e.get("op") == "macro" and not ({"target", "targets"} & e.keys()):
        if (
            set(e) - {"op", "macro", "source", "name", "action", "value", "normalized"}
            or e.get("action", "set") not in ("set", "rename")
            or not {"value", "normalized", "name"}.intersection(e)
        ):
            raise ValueError("Use macro with name or normalized, or bind with source and target")
        if "name" in e:
            current["name"] = _string(e["name"])
            yield dict(
                info,
                op="macro",
                action="rename",
                name=current["name"],
                task="Rename this macro in the footer. Its existing matrix rows follow it.",
            )
        if "value" in e or "normalized" in e:
            if "value" in e and "normalized" in e:
                raise ValueError("Give a single knob value")
            v = norm(e.get("normalized", e.get("value")))
            if not planning:
                raise ValueError("Use params for a macro position")
            yield dict(
                info,
                op="macro",
                action="set",
                normalized=v,
                task="Set the footer knob, not the matrix amount.",
            )
        return
    if set(e) - {
        "op",
        "source",
        "macro",
        "target",
        "targets",
        *_OPTIONS,
        "action",
        "delete",
    }:
        raise ValueError("Use bind with source, target(s), amount, polarity, curve and optional enabled")
    if "delete" in e and type(e["delete"]) is not bool:
        raise ValueError("delete must be boolean")
    action = e.get("action", "set")
    if action not in (
        "set",
        "bind",
        "connect",
        "remove",
        "unbind",
        "disconnect",
        "delete",
        "add",
        "update",
        "upsert",
    ):
        raise ValueError("Use bind to add or change a link or unbind to remove one")
    remove = e["op"] == "unbind" or e.get("delete") or action in ("remove", "unbind", "disconnect", "delete")
    if remove and (
        "delete" in e
        and not e["delete"]
        or "action" in e
        and action not in ("remove", "unbind", "disconnect", "delete")
    ):
        raise ValueError("Specify one binding action")
    labelled = "bindings" in current
    if remove and not labelled and not planning:
        raise ValueError("This macro's current targets are unlabelled. Inspect MOD in the editor.")
    links = current.setdefault("bindings", {})
    seen = set()
    for dest, params in _rows(e):
        matches = [k for k in links if k.casefold() == dest.casefold()]
        if len(matches) > 1 or dest.casefold() in seen:
            raise ValueError(f"{source} to {dest} is ambiguous. Use a distinct target or ref.")
        seen.add(dest.casefold())
        if matches:
            dest = matches[0]
        prev = links.get(dest)
        step = dict(info, op="bind", target=dest)
        if prev is not None:
            step["before"] = dict(prev)
        if remove:
            if params:
                raise ValueError(
                    "Use unbind with just the target(s) to remove. Use bind enabled=false to switch a link off."
                )
            links.pop(dest, None)
            yield dict(
                step,
                action="unbind",
                task="MOD: remove only the row matching this source and destination. Leave the other rows intact.",
            )
            continue
        if not params:
            raise ValueError(f"{dest}: set a signed amount, polarity, curve or enabled")
        if prev is None and labelled and "amount" not in params:
            raise ValueError(f"Provide amount for the new connection to {dest}")
        spec = dict(prev or {}, **params)
        if prev is None and "amount" in spec:
            spec.setdefault("curve", "linear")
            spec.setdefault("enabled", True)
            # Only use a recorded initial polarity. Do not invent it for old or third-party labels.
            if current.get("new_link_polarity") in ("unipolar", "bipolar"):
                spec.setdefault("polarity", current["new_link_polarity"])
        links[dest] = spec
        task = (
            "MOD: edit the existing row."
            if prev is not None
            else "Check MOD first. If absent, drag the footer macro handle to the named knob in ROU or the layer editor."
        )
        yield dict(
            step,
            action="bind",
            set=params,
            task=_task(task, params),
        )


def apply(nodes, e):
    return list(changes(nodes, e))



def _native_trace(rack,query):
    from .synth_nexus_controls import label,norm
    from .synth_nexus_matrix import _dest, _source, native_source

    out,issues={},{}
    nodes=rack.get("macros",{})
    matrix=rack["matrix"]
    destinations=[x["target"] for x in matrix]
    for q in [query]if isinstance(query,str)else query:
        try:
            reserved = native_source(q)
            matching = [k for k,v in nodes.items() if norm(v.get("name")) == norm(q)]
            if not reserved and len(matching)>1 and _number(q) is None:
                raise ValueError(f"Use the macro number for {q!r}: {matching}")
            src = reserved or (key(nodes,q) if _number(q) or matching else _source(norm(q)))
            if reserved or any(x["source"] == src for x in matrix) or src in nodes:
                rows=[x for x in matrix if x["source"]==src]
            else:
                term=_target_name(target(q),destinations,rack.get("fx"))
                token=label(_dest(term))
                if len(term.split("."))==2 and not any(label(x)==token for x in destinations):
                    main,_,tag=term.partition(".")
                    if norm(main).startswith(("layer:","osc:")):
                        tag={"pan":"panning","vol":"volume"}.get(norm(tag),tag)
                        token=label(main+"."+tag)
                    elif norm(main)=="arp" or re.fullmatch(r"lfo\d+",norm(main)):
                        token=label(main+" "+tag)
                rows=[x for x in matrix if label(x["target"])==token]
            links=[]
            for x in rows:
                item=dict(x)
                if x["source"]in nodes:item["label"]=nodes[x["source"]]["name"]
                if (span:=_span(item)) is not None:item["matrix_delta_at_0_50_100"]=span
                links.append(item)
            out[q]=links
        except (ValueError,KeyError,TypeError)as ex:
            out[q]=[]
            issues[q]=str(ex)
    return dict(basis="NEXUS modulation matrix",links=out,issues=issues)

def trace(rack, query):
    if query and rack.get("scope")=="nexus_internal" and "matrix" in rack:
        return _native_trace(rack,query)
    nodes = rack.get("graph") or {}
    macros = {k: v for k, v in nodes.items() if k.startswith("macro:")}
    if not query or not macros:
        return
    result = {}
    issues = {}
    for q in [query] if isinstance(query, str) else query:
        try:
            src = key(nodes, q)
        except ValueError:
            src = None
        try:
            match = _target_name(
                target(q), [k for m in macros.values() for k in m.get("bindings", {})], rack.get("fx")
            ).casefold()
        except ValueError as exc:
            # An ambiguous lookup cannot change the write receipt.
            issues[q] = str(exc)
            result[q] = []
            continue
        links = []
        for k, m in macros.items():
            for name, settings in m.get("bindings", {}).items():
                if k == src or name.casefold() == match:
                    link = dict(source=k, label=m.get("name"), target=name, **settings)
                    if (span := _span(settings)) is not None:
                        link["matrix_delta_at_0_50_100"] = span
                    links.append(link)
        result[q] = links
    return dict(basis="captured Nexus MOD labels", links=result, issues=issues)


def _deltas(before, after):
    """Make reversible native MOD instructions only for labelled rows on the same base."""
    for label, src in before.items():
        if not label.startswith("macro:"):
            continue
        a = src.get("bindings")
        b = after.get(label, {}).get("bindings")
        if not isinstance(a, dict) or not isinstance(b, dict):
            continue
        for dest in dict.fromkeys([*a, *b]):
            if dest not in b:
                yield dict(op="unbind", source=label, target=dest)
            elif a.get(dest) != b[dest]:
                old = a.get(dest, {"enabled": True, "curve": "linear"})
                change = {k: v for k, v in b[dest].items() if k not in old or old[k] != v}
                yield dict(op="bind", source=label, target=dest, **change)


def choices(bank, rack):
    """Manifest-only lookup. Preserve FX, routing, macro names and non-matrix labels.
    Only actual, unique combinations count, never a cross product of per-knob choices.
    """
    import json
    from copy import deepcopy
    from . import synth_nexus_wire as wire

    answer = dict(
        scope="Paired whole sounds with only MOD link labels changed. Use one combination of edits. For other depths or links use editor.",
        origin=rack.get("name"),
        edits={},
        combinations={},
    )
    if not (rack.get("name") and rack.get("scene") and rack.get("graph")):
        answer["reason"] = "Choose a matched sound with MOD labels."
        return answer
    anchor = bank._named(rack["name"])
    nodes = anchor["graph"]
    if not any(k.startswith("macro:") for k in nodes):
        answer["reason"] = "No observed MOD rows in this scene."
        return answer
    # Several payloads with identical destination labels, or conflicting labels
    # for the same payload, cannot be chosen by MOD intent alone.
    by_id = {}
    by_edits = {}
    for row in bank.variants:
        if row.get("scene") != anchor.get("scene"):
            continue
        fingerprint = json.dumps([row.get(k) for k in ("fx", "graph", "routes")], sort_keys=True)
        by_id.setdefault(row["id"], set()).add(fingerprint)
        if row["id"] == anchor["id"] or not row.get("graph"):
            continue
        if not all(wire._same(anchor.get(k), row.get(k)) for k in ("fx", "routes")):
            continue
        try:
            moves = list(_deltas(nodes, row["graph"]))
            if not moves:
                continue
            test = deepcopy(nodes)
            for move in moves:
                apply(test, move)
            if not wire._same(test, row["graph"]):
                continue
        except (AttributeError, ValueError, KeyError, TypeError):
            # Third-party manifests may have additional non-editable labels.
            continue
        key_ = json.dumps(moves, sort_keys=True)
        by_edits.setdefault(key_, {})[row["id"]] = (row, moves)
    aliases = {}
    for group in by_edits.values():
        if len(group) != 1:
            continue
        row, moves = next(iter(group.values()))
        if len(by_id[row["id"]]) != 1:
            continue
        handles = []
        for edit in moves:
            token = json.dumps(edit, sort_keys=True)
            ref = aliases.setdefault(token, str(1 + len(aliases)))
            answer["edits"][ref] = edit
            handles.append(ref)
        answer["combinations"][row["name"]] = handles
    return answer


def reference(raw):
    """Opt-in by a bank with one shared reference, never a discovery sweep."""
    if raw is None:
        return {}
    if not isinstance(raw, dict) or not raw:
        raise ValueError("Use macro_reference with labelled knob positions, e.g. M1=0.5")
    values = {}
    for k, v in raw.items():
        label = key({}, k)
        if label in values:
            raise ValueError(f"Duplicate macro reference {label}")
        values[label] = norm(v)
    return values


def _profile():
    from .synth_codec import NEXUS, sha
    from .synth_desk import _plugin

    try:
        p = _plugin(NEXUS)
        if p.is_dir():
            p = p / "Contents" / "x86_64-win" / "Nexus.vst3"
        return (
            p.stat().st_size == 27175440
            and sha(p.read_bytes()) == "f87977fadd3b6600f5cc09396c853e55378a0d9b4d74981ad10e6e85df7e0301"
        )
    except (OSError, ValueError):
        return False


def _controller(raw, values, cp=None):
    """Normalize a transient copy. Only the file's own registered VST3 is called."""
    from . import synth_panel as pan
    from .synth_codec import NEXUS

    # Resolve the published macro titles on the installed version.
    # This is a separate process with an in-memory copy, never a host write.
    titles = {k: k.replace(":", " ") for k in values}
    queries = [(nm, format(norm(values[k]), ".17g"), values[k]) for k, nm in titles.items()]
    if _profile() and set(titles.values()) <= {"macro 1", "macro 2", "macro 3", "macro 4"}:
        # Avoid a second isolated startup on the measured binary. Still check
        # every returned title and controller result before using the output.
        sends = [(35 + int(nm.split()[-1]), data, value) for nm, data, value in queries]
    else:
        table = pan._call(raw, cp)[0]
        sends = pan._resolve(NEXUS, queries, table)
    rows, events, out, proof = pan._call(raw, cp, sends, True)
    if not out or len(events) != len(sends) or proof.get("missed_parameter_flushes"):
        raise ValueError("The copy's controller did not return all macro positions. No host changes.")
    before, after = {}, {}
    by_id = {r["parameter_id"]: r for r in rows}
    for k, (slot, _, value), e in zip(values, sends, events, strict=True):
        if (
            slot != e.get("id")
            or e.get("status") != "submitted"
            or pan._label(by_id.get(slot, {}).get("title", "")) != pan._label(titles[k])
        ):
            raise ValueError(f"Could not address {k} on this version")
        before[k] = norm((e.get("before") or {}).get("normalized"))
        after[k] = norm((e.get("after") or {}).get("normalized"))
        if abs(after[k] - value) > 1e-6:
            raise ValueError(f"Controller did not set {k} on the transient copy")
    return out, before, after


def match(bank, raw, digest):
    """Return a base id only if restoring public macros reproduces the entire state."""
    from .synth_bank import content_id

    if digest in bank._macro_ids:
        return bank._macro_ids[digest]
    try:
        candidate, knobs, _ = _controller(raw, bank.macro_reference, bank._checkpoint)
        base = content_id(candidate)
        result = (
            (base, knobs)
            if any(v.get("macro_key", v["id"]) == base for v in bank.variants)
            else (None, None)
        )
    except (OSError, ValueError, KeyError):
        if bank._checkpoint:
            bank._checkpoint()
        return None, None
    bank._macro_ids[digest] = result
    return result


def _split(edits):
    structural = []
    knobs = []
    for n, e in enumerate(edits):
        if not (isinstance(e, dict) and e.get("op") == "macro" and ("normalized" in e or "value" in e)):
            structural.append(e)
            continue
        if (
            set(e) - {"op", "source", "macro", "name", "normalized", "value", "action"}
            or e.get("action", "set") != "set"
        ):
            raise ValueError(f"edit[{n}] use knob name or number and normalized, separate from bind")
        if ("source" in e) == ("macro" in e) or ("normalized" in e) == ("value" in e):
            raise ValueError(f"edit[{n}] give one macro and one normalized position")
        knobs.append((n, e.get("macro", e.get("source")), norm(e.get("normalized", e.get("value")))))
        if "name" in e:
            structural.append({k: v for k, v in e.items() if k not in ("value", "normalized")})
    return structural, knobs


def select(bank, raw, edits):
    """Carry hand-moved knobs through a supported route edit in one new sound."""
    structural, knobs = _split(edits)
    before = bank.inspect(raw)
    replace = any(isinstance(e, dict) and e.get("op") == "variant" for e in structural)
    if replace and knobs and any(i > knobs[0][0] for i, e in enumerate(edits) if e.get("op") == "variant"):
        raise ValueError("Select the whole variant before setting its macros")
    if structural:
        base, path, receipt = bank._select_full(raw, structural)
    else:
        base, path, receipt = (
            raw,
            None,
            dict(route="isolated_macro_positions", scope="requested macro knobs"),
        )
        if before.get("name"):
            receipt.update(origin=before["name"], destination=before["name"])
    state = bank.inspect(base) if structural else before
    if receipt.get("wire") and knobs:
        wire = receipt["wire"]
        wire.update(structural_edits=wire["edit_count"], position_edits=len(knobs), edit_count=len(edits))
    values = dict(state.get("macro_values", {}))
    if structural and not replace:
        values.update(before.get("macro_values", {}))
    changes = {}
    for i, label, value in knobs:
        try:
            k = key(state.get("graph") or {}, label)
        except ValueError:
            if not replace and before.get("name"):
                k = key(before.get("graph") or {}, label)
            else:
                raise ValueError(f"edit[{i}] use an unambiguous macro number or label") from None
        changes[k] = value
    values.update(changes)
    if not structural and before.get("graph"):
        receipt["graph"] = before["graph"]
    if not values:
        return base, path, receipt
    if any(op.get("op") == "macro" and "name" in op for op in structural) and changes:
        # A rename must not silently direct a value to a different knob.
        for i, label, _ in knobs:
            if replace or _number(label) is not None:
                continue
            try:
                old = key(before.get("graph") or {}, label)
            except ValueError:
                continue
            try:
                new = key(state.get("graph") or {}, label)
            except ValueError:
                continue
            if new != old:
                raise ValueError(f"edit[{i}] macro name moved in this batch. Use its number.")
    if not knobs and not replace and state.get("name") == before.get("name") and state.get("match"):
        return raw, None, receipt
    carry = {k: v for k, v in values.items() if state.get("macro_values", {}).get(k) != v}
    # Re-emit only the controls that differ. For an unlabelled preset, this is
    # still a direct request to its published knobs only.
    if carry:
        output, _, observed = _controller(base, carry, bank._checkpoint)
        values.update(observed)
        path = None
    else:
        output = base
    receipt["macro_values"] = values
    if changes:
        receipt["macro_set"] = changes
    kept = {
        k: v
        for k, v in values.items()
        if not replace and k not in changes and k in before.get("macro_values", {})
    }
    if kept:
        receipt["macro_preserved"] = kept
    if receipt.get("wire"):
        receipt["wire"].update(state_changed=output != raw, component_changed=content_changed(output, raw))
    return output, path, receipt


def content_changed(a, b):
    from .synth_bank import content_id

    return content_id(a).partition(":")[0] != content_id(b).partition(":")[0]


def named_controls(items):
    if not isinstance(items, dict):
        return False
    return any(
        isinstance(k, str)
        and k.casefold() in ("macro", "macros")
        and isinstance(v, dict)
        and any(_number(label) is None for label in v)
        for k, v in items.items()
    )


def public_controls(items, rack):
    """Translate only explicit macro groups. Never shadow other VST parameters."""
    if not named_controls(items):
        return items
    out = dict(items)
    for k, v in items.items():
        if isinstance(k, str) and k.casefold() in ("macro", "macros") and isinstance(v, dict):
            out[k] = {}
            for label, target_value in v.items():
                number = key(rack.get("graph", {}), label).split(":")[1]
                if number in out[k]:
                    raise ValueError(f"Duplicate knob value for Macro {number}")
                out[k][number] = target_value
    return out


def controls_only(edits):
    if not edits or any(not isinstance(e, dict) or e.get("op") != "macro" for e in edits):
        return None
    if any("name" in e for e in edits):return None
    structural, knobs = _split(edits)
    if structural or not knobs:
        return None
    return {"macro": {k: {"normalized": v} for _, k, v in knobs}}
