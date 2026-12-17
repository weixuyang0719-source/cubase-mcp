"""Send already-gated NEXUS layers to independent returns without replacing the native dry mix.

The instrument exposes stereo audio. Each selected send is another rendering of
the same state, with the other layer-volume macros at zero. These are not new
private cables. No file or automation is ever submitted to Cubase here.
"""

from __future__ import annotations

import re

from . import synth_nexus, synth_panel
from . import synth_wire_motion as motion


def _layer(s):
    m = re.fullmatch(r"(?:layer[\s:_-]*)?([1-9]\d*)", str(s).strip(), re.IGNORECASE)
    if not m:
        raise ValueError(f"Give a layer number such as 1 or layer:2, got {s!r}")
    return m[1]


def _slot(s):
    m = re.fullmatch(r"(?:macro|m)[\s:_-]*([1-9]\d*)", str(s).strip(), re.IGNORECASE)
    if not m:
        raise ValueError(
            f"Use the volume macro for each layer, e.g. layer_gates={{'1':'M1','2':'M2'}}. Got {s!r}"
        )
    return "macro " + m[1]


def mapping(anchor, manual=None):
    """Only infer from named, saved volume connections. Do not guess from slot numbers."""
    if manual is not None:
        if not isinstance(manual, dict) or not manual:
            raise ValueError("Give all layer-volume gates, e.g. layer_gates={'1':'M1','2':'M2'}")
        result = {_layer(k): _slot(v) for k, v in manual.items()}
        if len(result) != len(manual) or len(set(result.values())) != len(result):
            raise ValueError("Use a distinct layer and volume macro per gate")
        # A partial override must not leave a known volume gate open. Complete
        # the other layers from the labelled patch when that is unambiguous.
        known = _known(anchor)
        if known:
            result = {**known, **result}
            if len(set(result.values())) != len(result):
                raise ValueError("A volume macro also gates another layer. Specify both layer_gates.")
        return result
    result = _known(anchor)
    if result:
        return result
    raise ValueError(
        "No complete layer-volume mapping. Supply layer_gates for all layers whose level is silent at zero."
    )


def _known(anchor):
    graph = anchor.get("graph", {})
    result = {}
    for name, node in graph.items():
        if not name.startswith("layer:"):
            continue
        dest = name + ".volume"
        sources = [
            (k, value["bindings"][dest])
            for k, value in graph.items()
            if dest in value.get("bindings", {}) and value["bindings"][dest].get("enabled", True)
        ]
        if node.get("volume") != 0 or len(sources) != 1:
            break
        key, entry = sources[0]
        if (
            not key.startswith("macro:")
            or entry.get("polarity") != "unipolar"
            or not entry.get("amount", 0) > 0
        ):
            break
        result[_layer(name)] = _slot(key)
    else:
        if result and len(set(result.values())) == len(result):
            return result
    return {}


def _paths(dest):
    if isinstance(dest, str):
        return {dest: [0, 1]}
    if not isinstance(dest, dict) or not dest:
        raise ValueError("Give gesture.to as a target or target-to-range map")
    return dest


def single(job, source_keys):
    """Short form. Existing fx are on the final output. Global bus gestures still work."""
    if "voices" in job:
        raise ValueError("Put layer_sends inside each named voice")
    root = dict(job)
    voice = {k: root.pop(k) for k in (*source_keys, "gain_db", "pan", "to") if k in root and k != "notes"}
    root["voices"] = {"voice": voice}
    qualify_gestures(root)
    return root


def qualify_gestures(root):
    buses = root.get("buses", {})
    if "gesture" in root:

        def adapt(g):
            if not isinstance(g, dict) or "to" not in g:
                raise ValueError("Set the points and destination of each gesture")
            to = {}
            for key, limits in _paths(g["to"]).items():
                if not isinstance(key, str):
                    raise TypeError("Give a named gesture target")
                key = key.strip()
                head, sep, tail = key.partition(".")
                if sep and head.casefold() in ("nexus", "voice"):
                    key = "voice." + tail
                elif not sep or (head not in buses and head not in ("fx", "out")):
                    key = "voice." + key
                if key in to:
                    raise ValueError(f"Duplicate gesture target {key}")
                to[key] = limits
            return dict(g, to=to)

        items = root["gesture"]
        root["gesture"] = [adapt(g) for g in (items if isinstance(items, list) else [items])]


# Same ASCII keyText normalization as the Wire VST3 parameter lookup.
_KEY = str.maketrans("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz", " \t_-.")


def _title_lookup(raw, cp):
    # Titles need no extra VST visit. Numeric targets in imported/replayed motion
    # use the actual controller titles, never a hard-coded ParamID offset.
    titles = None

    def title(control):
        nonlocal titles
        if type(control) is int:
            if titles is None:
                titles = {q["parameter_id"]: q["title"] for q in synth_panel._call(raw, cp)[0]}
            if control not in titles:
                raise ValueError(f"Unknown NEXUS parameter {control}")
            control = titles[control]
        return synth_nexus._title(str(control)).translate(_KEY)

    return title


def _gestures(parent, labels, muted, title):
    items = parent.get("gesture", [])
    result = []
    for g in items if isinstance(items, list) else [items]:
        keep = {}
        for key, limits in _paths(g["to"]).items():
            head, sep, _ = key.strip().partition(".")
            if sep and head.casefold() in ("fx", "heap", "snap heap"):
                continue
            _, control = motion._path(key, None, True, labels)
            if title(control) not in muted:
                keep[key] = limits
        if keep:
            result.append(dict(g, to=keep))
    return result


def expand(graph, plans, anchors, cp, *, node, stereo):
    """One immutable source observation per parent. All taps are sources, so no added bus cycles."""
    specs, voices, incoming, order = graph
    generated = []
    for name in list(order):
        parent = specs[name]
        if "layer_sends" not in parent:
            continue
        try:
            sends = parent["layer_sends"]
            if not isinstance(sends, dict) or not sends:
                raise ValueError("Use layer_sends={'1':{'echo':-8},'2':'room'}")
            manual = parent.get("layer_gates")
            gates = mapping(anchors[name], manual)
            voice, labels, src, params = plans[name][:4]
            title = _title_lookup(voice[0], cp)
            normalized = {}
            for req, dest in sends.items():
                layer = _layer(req)
                if layer in normalized:
                    raise ValueError(f"Layer {layer} listed twice. Combine its sends in one map.")
                if layer not in gates:
                    raise ValueError(f"Layer {layer} has no known gate. Available: {list(gates)}")
                normalized[layer] = dest
                child = f"{name}_L{layer}"
                if child in specs:
                    raise ValueError(f"Voice name {child} already used. Choose another parent name.")
                muted = set(gates.values()) - {gates[layer]}
                inherited = {k: parent[k] for k in ("notes", "transpose", "gain_db", "pan") if k in parent}
                tap = node(child, dict(inherited, to=dest), True)
                for bus, gain in tap["to"].items():
                    if bus not in incoming:
                        raise ValueError(f"Missing bus {bus}. Available: {list(incoming)}")
                    stereo(tap, gain)
                    incoming[bus].append((child, gain))
                masked = {k.translate(_KEY) for k in muted}
                motions = _gestures(parent, labels, masked, title)
                if motions:
                    tap["gesture"] = motions
                tap["_tap"] = {
                    "source": name,
                    "layer": int(layer),
                    "gate": gates[layer],
                    "zeroed": sorted(muted),
                    "basis": (
                        "bank labels" if manual is None
                        else "supplied and bank labels" if len(gates) > len(manual)
                        else "supplied"
                    ),
                }
                inputs = [p for p in params if title(p[0]) not in masked]
                inputs.extend((k, "0", 0.0) for k in sorted(muted))
                specs[child] = tap
                voices.add(child)
                plans[child] = (voice, labels, src, inputs, None, None, None)
                generated.append(child)
            # Rebuild the sends from the captured parent on replay. The source digest
            # and actual saved macros are enough; no dependence on the original bank.
            parent["layer_gates"] = gates
            parent["layer_sends"] = normalized
        except (ValueError, KeyError, TypeError, AttributeError, OverflowError) as exc:
            raise ValueError(f"layer_sends on {name}: {exc}") from exc
    order[:0] = generated
