"""Resolve Nexus route/ARP edits against paired complete snapshots.

Only the final, explicitly described intent is matched. Operator labels are
neither a decoder for proprietary state nor evidence of a successful reload.
"""

from copy import deepcopy

from . import synth_nexus_graph as graph, synth_nexus_macro as macro


def contains(edits):
    return any(
        isinstance(e, dict) and e.get("op") in ("route", "arp", "node", "osc", "layer", *macro.OPS)
        for e in edits
    )


def _same(a, b):
    """Exact structure and values. In particular, MIDI 1 is not the boolean True."""
    if isinstance(a, dict):
        return isinstance(b, dict) and a.keys() == b.keys() and all(_same(v, b[k]) for k, v in a.items())
    if isinstance(a, list):
        return (
            isinstance(b, list) and len(a) == len(b) and all(_same(x, y) for x, y in zip(a, b, strict=True))
        )
    return isinstance(a, bool) == isinstance(b, bool) and a == b


def _update(old, fields):
    result = dict(old)
    for k, v in fields.items():
        result[k] = _update(old[k], v) if isinstance(v, dict) and isinstance(old.get(k), dict) else v
    return result


def _layer(label):
    if type(label) is int:
        label = str(label)
    name = graph.node(label)
    return name if name == "main" or name.startswith("layer:") else graph.node("layer:" + name)


def _arp(nodes, e):
    label = _layer(e["layer"])
    fields = {k: v for k, v in e.items() if k not in ("op", "layer", "action", "copy_from")}
    if "on" in fields:
        if "enabled" in fields and not _same(fields["enabled"], fields["on"]):
            raise ValueError("Use either on or enabled, or give both the same value")
        fields["enabled"] = fields.pop("on")
    source = None
    if "copy_from" in e:
        name = _layer(e["copy_from"])
        source = nodes.get(name, {}).get("arp")
        if not source:
            raise ValueError(
                f"No labelled ARP at {name}. Choose a labelled source or use Copy Arp in Nexus."
            )
    if (
        e.get("action", "set") not in (("set", "copy") if source else ("set",))
        or (not fields and not source)
        or any(v is None for v in fields.values())
    ):
        raise ValueError("Set observed ARP fields such as enabled, mode, rate or steps, or use copy_from")
    spec = nodes.setdefault(label, {})
    if isinstance(fields.get("steps"), str):
        pattern = "".join(fields["steps"].split()).lower()
        if not pattern or set(pattern) - set(".x01-"):
            raise ValueError("Use 1-based active steps or an x/. pattern such as x..x")
        fields["steps"] = [i + 1 for i, c in enumerate(pattern) if c in "x1"]
        if "length" in fields and fields["length"] != len(pattern):
            raise ValueError("The step string and length describe different patterns")
        fields["length"] = len(pattern)
    value = _update(source or spec.get("arp", {}), fields)
    if isinstance(fields.get("mode"), str):
        known = {"up": "Up", "down": "Down", "seq": "Seq"}
        value["mode"] = known.get(fields["mode"].casefold(), fields["mode"])
    # Do not infer note content or switch off the main arpeggiator here.
    spec["arp"] = graph.normalize({label: {"arp": value}})[label]["arp"]


def _node(nodes, e):
    kind = e["op"]
    target = e.get("node") if kind == "node" else e.get(kind)
    if type(target) is int and kind in ("layer", "osc"):
        target = f"{kind}:{target}"
    name = graph.node(target)
    if kind in ("osc", "layer") and not name.startswith(kind + ":"):
        name = graph.node(kind + ":" + name)
    update = {k: v for k, v in e.items() if k not in ("op", kind, "action")}
    if e.get("action", "set") != "set" or not update or {"to", "arp", "fx"}.intersection(update):
        raise ValueError(
            "Set node labels such as mute, solo, pan or volume. Use route, arp and fx for connections and racks."
        )
    if any(v is None for v in update.values()):
        raise ValueError("Supply known node settings to match")
    nodes[name] = _update(nodes.get(name, {}), graph.normalize({name: update})[name])


def _target(edge):
    return edge["node"] if isinstance(edge, dict) else edge


def _as_map(edge):
    return edge if isinstance(edge, dict) else {"node": edge}


def _links(old, requested, action):
    """Preserve annotated gain and other send settings on surviving links."""
    rest = list(old)
    added = []
    for edge in requested:
        same_node = [i for i, item in enumerate(rest) if _target(item) == _target(edge)]
        matches = [i for i in same_node if _same(_update(_as_map(rest[i]), _as_map(edge)), _as_map(rest[i]))]
        if action == "connect":
            if matches:
                continue
            if same_node:
                raise ValueError(f"Use route set with explicit send details for {_target(edge)}")
            rest.append(edge)
        elif action == "disconnect":
            if not matches:
                if same_node:
                    raise ValueError(f"No labelled send to {_target(edge)} matches the supplied details")
                continue
            # A plain node disconnects the entire branch. A labelled edge narrows the set.
            for i in reversed(matches):
                rest.pop(i)
        elif not same_node:
            added.append(edge)
        else:
            choices = matches or same_node
            exact = [i for i in choices if _same(edge, rest[i])]
            if not exact and any(not _same(rest[i], rest[choices[0]]) for i in choices[1:]):
                raise ValueError(f"Specify the send details for repeated links to {_target(edge)}")
            keep = rest.pop((exact or choices)[0])
            added.append(_update(_as_map(keep), _as_map(edge)))
    return added if action == "set" else rest


def _route(nodes, e):
    label = graph.node(e["from"])
    action = e.get("action", "set")
    if set(e) - {"op", "from", "to", "action"} or action not in ("set", "connect", "disconnect"):
        raise ValueError("Use route from, to and action=set, connect or disconnect")
    requested = graph.normalize({label: {"to": e["to"]}}, query=True)[label]["to"]
    spec = nodes.setdefault(label, {})
    if action != "set" and ("to" not in spec or not requested):
        raise ValueError(f"Specify nonempty destinations and label the current {label}.to or use route set")
    edges = _links(spec.get("to", []), requested, action)
    spec["to"] = graph.normalize({label: {"to": edges}})[label]["to"]


def _fx(bank, chain, edit):
    if chain is None:
        raise ValueError("No known FX order for the current sound.")
    if type(edit.get("group")) is int:
        edit = dict(
            edit,
            group=str(edit["group"])
            if edit.get("scope") in ("group", "layer")
            else "group:" + str(edit["group"]),
        )
    # Resolve a repeated effect inside the requested bus before looking for a whole-bank ref.
    if (
        "source_group" not in edit
        and edit.get("action", "set") not in ("add", "insert", "move")
        and any(k in edit for k in ("group", "layer", "bus", "scope"))
    ):
        edit = dict(edit, source_group=bank._group(edit))
    return bank.mutate(chain, edit)


def _intent(bank, anchor, edits, start):
    nodes = deepcopy(anchor.get("graph") or {})
    chain = anchor["fx"]
    for i in range(start, len(edits)):
        try:
            e = edits[i]
            if e["op"] == "route":
                _route(nodes, e)
            elif e["op"] == "arp":
                _arp(nodes, e)
            elif e["op"] in ("node", "osc", "layer"):
                _node(nodes, e)
            elif e["op"] in macro.OPS:
                macro.apply(nodes, e)
            elif e["op"] == "fx":
                chain = _fx(bank, chain, e)
            else:
                raise ValueError(
                    "Use an optional initial variant followed by route, arp, node, bind, macro or fx edits"
                )
        except (KeyError, TypeError, AttributeError, ValueError) as exc:
            raise ValueError(f"edit[{i}] {exc}") from exc
    return nodes, chain


def _bus_fx(chain, bus):
    return [item for item in chain if graph.node(item["group"]) == bus]


def _removable(anchor, nodes, chain):
    """Only an observed group directly deprived of its last labelled input may disappear."""
    old = anchor["graph"]
    before, after = graph._incoming(old), graph._incoming(nodes)
    possible = {}
    for key in before.keys() - after.keys():
        if not key.startswith("group:") or key not in old or not _same(old[key], nodes[key]):
            continue
        fx = _bus_fx(anchor["fx"], key) if anchor["layout_known"] else None
        fx = fx or old[key].get("fx", fx)
        # Do not claim that a new or modified effect was applied to an absent group.
        if chain is not None and _bus_fx(chain, key) and not _same(_bus_fx(chain, key), fx):
            continue
        possible[key] = dict(group=key, lost_inputs=before[key], fx=fx)
    return possible


def _matches_node(key, spec, expected, original_fx, final_fx):
    # Some banks also annotate an ordered FX list on individual graph nodes.
    # A mirrored change is valid only when backed by both top-level chains.
    if original_fx is None or "fx" not in expected or "fx" not in spec:
        return _same(spec, expected)
    before, after = _bus_fx(original_fx, key), _bus_fx(final_fx, key)
    if _same(before, after):
        return _same(spec, expected)
    return (
        _same(spec, dict(expected, fx=spec["fx"]))
        and graph._matches(before, expected["fx"]) is True
        and graph._matches(after, spec["fx"]) is True
    )


def _match(row, anchor, nodes, chain, possible):
    if row.get("scene") != anchor["scene"] or row.get("routes") != anchor.get("routes"):
        return None
    target = row.get("graph") or {}
    lost = nodes.keys() - target.keys()
    if not lost <= possible.keys():
        return None
    extras = target.keys() - nodes.keys()
    if extras:
        # A new, explicitly targeted FX group can reappear. Only accept a
        # labelled pass-through to Main, never unrequested wiring or controls.
        new_inputs = graph._incoming(nodes)
        old_inputs = graph._incoming(anchor["graph"])
        for key in extras:
            if not key.startswith("group:") or not _same(target[key], {"to": ["main"]}):
                return None
            if not set(new_inputs.get(key, [])) - set(old_inputs.get(key, [])):
                return None
    wanted_fx = chain
    if lost and chain is not None:
        wanted_fx = [item for item in chain if graph.node(item["group"]) not in lost]
    if not _same(row["fx"], wanted_fx):
        return None
    if not all(
        _matches_node(key, spec, nodes[key], anchor["fx"], chain)
        for key, spec in target.items()
        if key not in extras
    ):
        return None
    return [possible[k] for k in sorted(lost)]


def _destination(rack, anchor, nodes, chain):
    if _same(nodes, anchor["graph"]) and _same(chain, anchor["fx"]):
        return anchor, []
    possible = _removable(anchor, nodes, chain)
    choices = {}
    for row in rack.variants:
        if row["id"] == anchor["id"]:
            continue  # Different labels on the very same payload cannot implement an edit.
        lost = _match(row, anchor, nodes, chain, possible)
        if lost is None:
            continue
        prior = choices.setdefault(row["id"], (row, lost))
        if not _same(prior[1], lost):
            raise ValueError(f"Conflicting labels on the same snapshot: {prior[0]['name']}, {row['name']}")
    if not choices:
        raise ValueError(
            f"No paired snapshot in scene {anchor['scene']!r} from {anchor['name']!r} "
            "preserves the other labels."
        )
    if len(choices) > 1:
        raise graph.AmbiguousState(
            "Several complete sounds match. The requested local change is ambiguous.",
            [row["name"] for row, _ in choices.values()],
        )
    dest, lost = next(iter(choices.values()))
    for alias in rack.variants:
        if alias is dest or alias["id"] != dest["id"] or alias.get("scene") != dest["scene"]:
            continue
        if any(not _same(alias.get(k), dest.get(k)) for k in ("fx", "graph", "routes")):
            raise ValueError(f"Conflicting labels on the same snapshot: {dest['name']}, {alias['name']}")
    return dest, lost


def select(rack, raw, edits):
    """Return the same (bytes, path, receipt) triple as Rack.select."""
    from . import synth_bank as bank

    if not contains(edits):
        return rack.select(raw, edits)
    before = rack.inspect(raw)
    explicit = isinstance(edits[0], dict) and edits[0].get("op") == "variant"
    if explicit:
        try:
            if set(edits[0]) != {"op", "name"}:
                raise ValueError("Choose the initial whole sound with op=variant, name=<snapshot>")
            anchor = rack._named(bank.string(edits[0]["name"]))
        except (ValueError, TypeError) as exc:
            raise ValueError(f"edit[0] {exc}") from exc
    elif before.get("name"):
        anchor = rack._named(before["name"])
    else:
        if before.get("ambiguous"):
            raise graph.AmbiguousState("Conflicting labels for the current variant.", before["names"])
        raise ValueError("The current variant is unknown.")
    if not anchor.get("scene") or not anchor.get("graph"):
        raise ValueError("No labelled routing scene for this sound.")
    if any(e.get("op") in macro.OPS for e in edits if isinstance(e, dict)):
        edits = macro.resolve(
            edits, [v for v in rack.variants if v.get("scene") == anchor.get("scene")], anchor
        )
    nodes, chain = _intent(bank, anchor, edits, int(explicit))
    dest, lost = _destination(rack, anchor, nodes, chain)
    data, path, receipt = rack.select(raw, [{"op": "variant", "name": dest["name"]}])
    current = bank.content_id(raw) if explicit else anchor["id"]
    receipt.update(
        origin=before.get("name"),
        named_variant=explicit,
        wire=dict(
            anchor=anchor["name"],
            edit_count=len(edits),
            removed_groups=lost,
            added_groups=sorted(
                k for k in dest["graph"].keys() - anchor["graph"].keys() if k.startswith("group:")
            ),
            state_changed=current != dest["id"],
            component_changed=current.partition(":")[0] != dest["id"].partition(":")[0],
            basis="paired operator labels",
            plugin_verified=False,
        ),
    )
    return data, path, receipt
