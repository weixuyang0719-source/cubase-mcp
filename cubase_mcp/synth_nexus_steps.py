"""Optional Nexus native-editor directions from observed labels and edit intent.

No host, file, clipboard or UI calls. Positions are zero-based within a group.
Known chains use the same per-instance identity rules as the single-rack plan.
"""

from copy import deepcopy

from . import synth_nexus_graph as graph
from . import synth_nexus_plan as rack
from . import synth_nexus_wire as wire, synth_nexus_macro as macro


def handles(j):
    """Leave ordinary single-group jobs with a known start to the original planner."""
    if j.get("graph") is not None or j.get("fx") is not None or j.get("scope", "main") != "main":
        return True
    if j.get("before") is None and any(j.get(k) is not None for k in ("edits", "goal")):
        return True
    for key in ("before", "edits", "goal"):
        rows = j.get(key)
        if isinstance(rows, dict):
            return True
        if isinstance(rows, list) and any(
            isinstance(e, dict)
            and (
                e.get("op", "fx") != "fx"
                or e.get("action") in ("bypass", "unbypass")
                or {"group", "layer", "scope", "source_group", "bus"} & e.keys()
            )
            for e in rows
        ):
            return True
    return False


def _bus(value, kind="group"):
    if type(value) is int:
        return f"{kind}:{value}"
    name = graph.node(value)
    if name.isdigit():
        return kind + ":" + name
    return name


def _layer(value):
    return wire._layer(value)


def _scope(e, fallback):
    if "layer" in e:
        return _layer(e["layer"])
    kind = e.get("scope")
    value = e.get("group", e.get("bus", kind if kind is not None else fallback))
    if kind in ("group", "layer") and "group" in e:
        name = _bus(value, kind)
        return name if name.startswith(kind + ":") else graph.node(kind + ":" + name)
    return _bus(value)


def _local(e):
    return {k: v for k, v in e.items() if k not in ("group", "scope", "source_group", "layer", "bus")}


def _groups(rows, scope):
    """Accept a bank's flat FX observations, a single scope, or a mapping per bus."""
    groups = {}

    def add(data, key):
        if not isinstance(data, list):
            raise ValueError("Supply an ordered FX list for each group")
        if not data:
            groups[key] = []
        for item in data:
            bus = _scope(item, key) if isinstance(item, dict) else key
            groups.setdefault(bus, []).append(_local(item) if isinstance(item, dict) else item)

    if isinstance(rows, dict):
        for key, value in rows.items():
            if key in ("layers", "groups") and isinstance(value, dict):
                for label, group in value.items():
                    add(group, _scope(dict(scope=key[:-1], group=label), scope))
            else:
                add(value, _bus(key))
    elif rows is not None:
        add(rows, scope)
    return groups


def _warning(p, message):
    warnings = p.setdefault("warnings", [])
    if message not in warnings:
        warnings.append(message)


def _arp_source(e):
    found = []
    if "copy_from" in e:
        found.append(("copy", _layer(e["copy_from"])))
    for key in ("nap", "preset", "midi", "import", "source", "file", "path"):
        if key not in e:
            continue
        value = rack._name(e[key], key)
        if key == "midi" or value.lower().endswith((".mid", ".midi")):
            kind = "import_midi"
        elif key in ("nap", "preset") or value.lower().endswith(".nap"):
            kind = "preset"
        else:
            raise ValueError("Use a .nap pattern or a MIDI file")
        found.append((kind, value))
    if len(found) > 1:
        raise ValueError("Use separate ARP edits for multiple source patterns, in the intended order")
    return found[0] if found else ("set", None)


def _arp(p, nodes, e, i):
    label = _layer(e["layer"])
    operation, source = _arp_source(e)
    if e.get("action", "set") not in ("set", "copy", "load", "import", "preset", "nap", "import_midi"):
        raise ValueError("Use ARP set, copy_from, nap or MIDI import")
    ignore = {
        "op",
        "action",
        "layer",
        "copy_from",
        "nap",
        "midi",
        "preset",
        "file",
        "source",
        "path",
        "import",
    }
    values = {k: v for k, v in e.items() if k not in ignore}
    if "on" in values:
        if "enabled" in values and values["enabled"] is not values["on"]:
            raise ValueError("Conflicting on and enabled values")
        values["enabled"] = values.pop("on")
    if any(value is None for value in values.values()):
        raise ValueError("Use observed ARP values or omit unknown fields")
    if operation == "set" and (not values or e.get("action", "set") != "set"):
        raise ValueError("Supply ARP controls, copy_from, nap or midi")
    if "enabled" in values and type(values["enabled"]) is not bool:
        raise ValueError("Use true or false for the ARP switch")
    main = nodes.get("main", {}).get("arp", {}).get("enabled")
    if label != "main":
        if main is True:
            _warning(
                p, "Main ARP overrides layer patterns. Leave Main unchanged unless explicitly requested."
            )
        elif main is not False:
            _warning(
                p, "Check Main ARP first. If on it overrides layer patterns. Do not change it implicitly."
            )
        if values.get("enabled") is False:
            _warning(
                p, "Use the layer ARP switch, not Mute. With Main ARP off, the original MIDI still plays."
            )
    elif values.get("enabled") is True:
        _warning(
            p, "Main ARP takes precedence over all layers. Check their switches again after turning it off."
        )
    step = dict(op="arp", action=operation, edit_index=i, layer=label)
    if operation == "copy":
        step["copy_from"] = source
        task = (
            "ARP: right-click the source tab > Copy Arp, then target tab > Paste Arp. Check target controls."
        )
    elif operation == "preset":
        step["nap"] = source
        task = "ARP: open the target tab, Presets > User presets. Double-click the matching .nap if listed."
    elif operation == "import_midi":
        step["midi"] = source
        task = (
            "ARP: on the target tab, import MIDI or drop it on the pattern. Check Mode after import. "
            "5.4.14 can select Seq even for one voice. 5.5.24 uses ARP unless notes overlap, then Seq."
        )
        if "mode" in values and str(values["mode"]).casefold() != "seq":
            _warning(p, "Check the imported pattern first. Changing from Seq may lose simultaneous notes.")
    else:
        task = "ARP: choose the target tab."
    if values:
        step["set"] = values
        task += " Apply only the listed controls"
        task += " (rate is Speed)." if "rate" in values else "."
        if "steps" in values:
            task += (
                " Set length first when given. Use the pencil and eraser on the indicated one-based steps."
            )
        if "velocities" in values:
            task += " Set velocities under the notes in step order."
    if label == "main":
        # A copied or imported pattern is not proof of the resulting Main switch.
        if operation != "set":
            nodes.setdefault("main", {})["arp"] = {}
        if "enabled" in values:
            nodes.setdefault("main", {}).setdefault("arp", {})["enabled"] = values["enabled"]
    p["steps"].append(dict(step, task=task))


def _node(p, nodes, e, i):
    change = {}
    wire._node(change, e)
    label, values = next(iter(change.items()))
    if any(type(values[k]) is not bool for k in ("mute", "solo") if k in values):
        raise ValueError("Use booleans for the node M and S switches")
    nodes.setdefault(label, {}).update(values)
    task = "ROU: select the named block."
    if {"mute", "solo"} & values.keys():
        task += " Use that block's M or S only. Avoid Shift and leave ARP and host switches alone."
    if {"vol", "volume", "volume_db", "pan"} & values.keys():
        task += " Use the block Vol or Pan control and its displayed units."
    if values.keys() - {"mute", "solo", "vol", "volume", "volume_db", "pan"}:
        task += " Open its header and adjust only controls actually present."
    p["steps"].append(dict(op=e["op"], node=label, action="set", edit_index=i, set=values, task=task))


def _routing(p, nodes, workers, e, i):
    label = graph.node(e["from"])
    action = e.get("action", "set")
    if action not in ("set", "connect", "disconnect") or set(e) - {"op", "action", "from", "to"}:
        raise ValueError("Specify route from, to and set, connect or disconnect")
    want = graph.normalize({label: {"to": e["to"]}}, query=True)[label]["to"]
    if not want and action != "set":
        raise ValueError("Specify the branch to connect or disconnect")
    old = nodes.get(label, {}).get("to")
    step = {"op": "route", "edit_index": i, "action": action, "from": label, "to": want}
    prior = graph._incoming(nodes)
    known = old is not None
    if known or action == "set":
        wire._route(nodes, e)
        final = nodes[label]["to"]
        if final == old:
            return
        step["expected_to"] = final
    else:
        final = None
    task = "ROU: "
    if not known:
        p["status"] = "unknown_start"
        task += "Trace existing branches first. "
    if action == "connect":
        task += "Drag the lower jack to the missing targets, preserving all other branches."
    elif action == "disconnect":
        task += "Use the scissors only on the specified links. Preserve every other branch."
    else:
        task += "Connect missing targets from the lower jack where offered. Keep shared links and levels. Cut only obsolete links."
    if any(isinstance(x, dict) for x in want):
        task += " Preserve the annotated send values and use only controls offered by the destination."
    if known:
        old_names = {graph._target(edge) for edge in old}
        new_names = {graph._target(edge) for edge in final}
        removed = old_names - new_names
        step["connect"] = sorted(new_names - old_names)
        step["disconnect"] = sorted(removed)
    elif action == "disconnect":
        removed = {graph._target(edge) for edge in want}
    else:
        removed = set()
    losses = []
    for key in sorted(removed):
        if set(prior.get(key, [])) - {label}:
            continue
        if key.startswith("group:"):
            worker = workers.get(key)
            fx = [x.entry() for x in worker.chain] if worker else None
            losses.append(dict(group=key, fx=fx))
        if key.startswith("layer:"):
            _warning(p, "Cutting the last input can remove a layer and its modulation assignments.")
    if losses:
        step["at_risk"] = losses
        step["before_rewire"] = (
            "Store the affected FX settings and modulation first. The empty group may vanish."
        )
    if not known and action != "connect":
        task += " Before cutting a last link, preserve the generator, layer, modulation and any affected group FX."
    if label.startswith("osc:") and final == []:
        _warning(p, "Cutting the last oscillator output may delete the generator and associated modulation.")
    step["task"] = task
    p["steps"].append(step)


_FX_TASKS = {
    "add": "Use Add Effect in the target group, then position and set the module.",
    "move": "Drag the specific module within its group to the requested position.",
    "replace": "Use the module selector if offered. Otherwise add and check the replacement before removing the old module.",
    "delete": "Select the indicated module and use X in its parameter editor.",
    "set": "Select the module and set only the requested controls.",
}


def _task(row):
    task = _FX_TASKS[row["action"]]
    if "bypass" in row:
        task += " Use the module power switch only if needed. Leave group power unchanged."
    return "ROU: " + task


def _cross(p, workers, src, dst, edit, i):
    if edit["action"] != "move":
        raise ValueError("Use move to change the group of an existing effect")
    a, b = workers.get(src), workers.get(dst)
    if b and ("before" in edit or "after" in edit):
        rack.position(edit, [v.entry() for v in b.chain])
    step = dict(
        op="fx",
        edit_index=i,
        action="move",
        source_group=src,
        group=dst,
        **{k: v for k, v in edit.items() if k not in ("op", "action")},
    )
    if a:
        item = a.find(edit)
        step.update(ref=item.ref, type=item.type, instance=item.instance, from_index=a.chain.index(item))
        if "type" in edit and item.type.casefold() != rack._name(edit["type"]).casefold():
            raise ValueError("Use replace to change the effect type")
    if a and b:
        copied = deepcopy(item)
        copied.change(edit)
        q = dict(action="add", **copied.entry())
        if "new_ref" in edit:
            q["ref"] = edit["new_ref"]
        elif q["ref"] in b.issued:
            q.pop("ref")
        pos = q["index"] = edit.get("index", len(b.chain))
        b.edit(q)
        a.chain.remove(item)
        step.update(index=pos, new_ref=b.chain[pos].ref)
    else:
        p["status"] = "unknown_start"
        # Neither side can provide reliable indices after an unresolved transfer.
        if a:
            a.chain.remove(item)
        if b:
            workers.pop(dst)
    step["task"] = (
        "ROU: preserve the source settings and modulation. A cross-group drop may fail. "
        "If needed use Add Effect on the destination and match the module, controls and power. "
        "Check its position and modulation before removing the source, if still present."
    )
    p["steps"].append(step)


def _effect(p, workers, scope, e, i, explicit_scope):
    edit = _local(e)
    action = edit.get("action", "set")
    if action == "insert":
        action = "add"
    if action in ("bypass", "unbypass"):
        value = action == "bypass"
        if "bypass" in edit and edit["bypass"] is not value:
            raise ValueError("Conflicting bypass instructions")
        action = "set"
        edit["bypass"] = value
    if action not in _FX_TASKS:
        raise ValueError("Use FX add, move, replace, set, delete, bypass or unbypass")
    edit["action"] = action
    if not (edit.get("ref") or edit.get("type")):
        raise ValueError("Identify the affected FX instance or effect type")
    if action in ("add", "replace") and not edit.get("type"):
        raise ValueError("Supply the effect type to add or replace")
    if action == "replace" and not edit.get("ref"):
        raise ValueError("Identify the old effect by ref")
    if "instance" in edit and (type(edit["instance"]) is not int or edit["instance"] < 1):
        raise ValueError("Use a one-based instance number")
    if "index" in edit and (type(edit["index"]) is not int or edit["index"] < 0):
        raise ValueError("Use a zero-based FX index in the destination group")
    dst = _scope(e, scope)
    src = _bus(e["source_group"]) if "source_group" in e else dst
    destination = any(k in e for k in ("group", "scope", "layer", "bus"))
    if "source_group" in e and not destination and (action != "move" or not explicit_scope):
        dst = src
    if action == "move" and "source_group" not in e and destination:
        # A group on move names the target. Never infer a source from a coincidental destination ref.
        found = []
        for key, worker in workers.items():
            try:
                item = worker.find(edit)
                found.append(
                    dict(group=key, ref=item.ref, index=worker.chain.index(item), instance=item.instance)
                )
            except rack._Issue as exc:
                if exc.status == "ambiguous":
                    found.extend(dict(q, group=key) for q in exc.fields.get("choices", []))
        if len(found) > 1:
            raise rack._Issue("Choose the source_group and instance or ref", "ambiguous", choices=found)
        if found:
            src = found[0]["group"]
    if "bypass" in edit and type(edit["bypass"]) is not bool:
        raise ValueError("Use true or false for bypass")
    if src != dst:
        _cross(p, workers, src, dst, edit, i)
        return
    worker = workers.get(dst)
    if worker is None:
        p["status"] = "unknown_start"
        p["steps"].append(
            dict(
                edit,
                op="fx",
                edit_index=i,
                group=dst,
                task="Identify the live group and any duplicate by occurrence first. " + _task(edit),
            )
        )
        return
    q = worker.row(edit, action=True)
    start = None
    if action != "add":
        target = worker.find(q)
        start = worker.chain.index(target)
        q.update(ref=target.ref, instance=target.instance)
    worker.edit(q)
    if action == "delete":
        pos = start
    else:
        pos = q.get("index", len(worker.chain) - 1 if start is None else start)
        current = worker.chain[pos]
        if action == "replace":
            q["new_ref"] = current.ref
        else:
            q.update(ref=current.ref, type=current.type, instance=current.instance)
    if start is not None and start != pos:
        q["from_index"] = start
    step = dict(q, op="fx", edit_index=i, group=dst, index=pos, task=_task(q))
    if start is not None and start != pos and action != "move":
        step["task"] += " Move the module to the target index."
    p["steps"].append(step)


def _goal(p, workers, bus, items):
    worker = workers.get(bus)
    if worker is None:
        p["status"] = "unknown_start"
        p["steps"].append(
            dict(
                op="fx",
                action="goal",
                group=bus,
                goal=items,
                task="ROU: inspect this group. Match existing instances first, then arrange this order. Keep other buses unchanged.",
            )
        )
        return
    # Keep original occurrence identities after earlier moves in this same job.
    for n, item in enumerate(items):
        if isinstance(item, dict) and "instance" in item:
            match = worker.find(item)
            items[n] = dict(item, ref=match.ref)
            items[n].pop("instance")
    goal = rack.plan([x.entry() for x in worker.chain], goal=items, scope=bus)
    if goal["status"] != "ok":
        raise rack._Issue(
            goal["error"],
            goal["status"],
            group=bus,
            **{k: goal[k] for k in ("choices", "goal_index") if k in goal},
        )
    for step in goal["steps"]:
        p["steps"].append(dict(step, op="fx", group=bus, task=_task(step)))
    replacement = rack._Plan(bus)
    replacement.build(goal["expected"], [], None)
    workers[bus] = replacement


def _workers(j, nodes, scope, edits):
    labels = {key: spec["fx"] for key, spec in nodes.items() if "fx" in spec}
    if j.get("fx") is not None:
        if isinstance(j["fx"], list):
            # A full flattened rack may omit empty observed FX buses.
            for k in nodes:
                if k.startswith("group:") or k == "main":
                    labels.setdefault(k, [])
        labels.update(_groups(j["fx"], scope))
    labels.update(_groups(j.get("before"), scope))
    workers = {}
    reserved = {
        e[k].strip()
        for e in edits
        if isinstance(e, dict)
        for k in ("ref", "new_ref")
        if isinstance(e.get(k), str) and (k == "new_ref" or e.get("action") == "add")
    }
    for bus, items in labels.items():
        worker = rack._Plan(bus)
        worker.reserved.update(reserved)
        worker.build(items, [], None)
        workers[bus] = worker
    return workers


def _guard(p):
    """Stage a known transfer before routing can retire its only source."""
    danger = {}
    ordered = []
    for step in p["steps"]:
        if step["op"] == "variant":
            danger.clear()
        for group in step.get("at_risk", []):
            danger[group["group"]] = step
        if step["op"] == "fx":
            dst = step["group"]
            src = step.get("source_group", dst)
            if src in danger:
                earlier = danger[src]
                cut = ordered.index(earlier)
                intervening = ordered[cut + 1 :]
                can_stage = (
                    src != dst
                    and "new_ref" in step
                    and "from_index" in step
                    and dst not in danger
                    and all(
                        row["op"] == "arp"
                        or (
                            row["op"] == "fx"
                            and {row["group"], row.get("source_group")}.isdisjoint({src, dst})
                        )
                        for row in intervening
                    )
                )
                if can_stage:
                    step["before_edit_index"] = earlier["edit_index"]
                    step["task"] = (
                        "ROU: stage this effect at the destination before rewiring. "
                        "Use Add Effect and match controls, power and modulation if a cross-group copy fails. "
                        "Keep the original until rerouted."
                    )
                    earlier["before_rewire"] = (
                        "Check staged FX and any other source settings first. The empty group may vanish."
                    )
                    ordered.insert(cut, step)
                    continue
                step["source_may_be_gone"] = True
                if src != dst:
                    earlier["before_rewire"] = (
                        "Record source FX controls and modulation before rerouting. The empty group may vanish."
                    )
                    step["task"] = "Use recorded source settings if needed. " + step["task"]
                else:
                    _warning(p, f"{src} may no longer exist. Check the actual group before editing it.")
        ordered.append(step)
    p["steps"] = ordered
    return set(danger)


def plan(j):
    """Return the inner plan record consumed by the existing synth_desk wrapper."""
    p = dict(
        scope=j.get("scope", "main"),
        status="ok",
        verified=False,
        executed=False,
        steps=[],
        expected=None,
        refs={},
    )
    i = None
    try:
        scope = p["scope"] = _bus(p["scope"])
        edits = j.get("edits", [])
        if not isinstance(edits, list):
            raise ValueError("Supply a list of edits")
        fresh = edits and isinstance(edits[0], dict) and edits[0].get("op") == "variant"
        nodes = {} if fresh else graph.normalize(j.get("graph"))
        workers = {} if fresh else _workers(j, nodes, scope, edits)
        for i, e in enumerate(edits):
            if not isinstance(e, dict):
                raise ValueError("Use one object per edit")
            operation = e.get("op", "fx")
            if operation == "variant":
                name = rack._name(e.get("name"), "snapshot name")
                p["status"] = "unknown_start"
                p["steps"].append(
                    dict(
                        op="variant",
                        action="load_variant",
                        name=name,
                        edit_index=i,
                        task="Load this entire named preset as the starting copy first. Read its ROU and ARP labels anew.",
                    )
                )
                workers.clear()
                nodes.clear()
            elif operation == "route":
                _routing(p, nodes, workers, e, i)
            elif operation == "arp":
                _arp(p, nodes, e, i)
            elif operation in ("osc", "layer", "node"):
                _node(p, nodes, e, i)
            elif operation in macro.OPS:
                context = {"graph": nodes, "fx": j.get("fx") if not fresh else None}
                e = macro.resolve([e], [context], context)[0]
                p["steps"].extend(dict(z, edit_index=i) for z in macro.changes(nodes, e, planning=True))
            elif operation == "fx":
                _effect(p, workers, scope, e, i, "scope" in j)
            else:
                raise ValueError("Use variant, route, arp, node, osc, layer, bind, macro or fx")
        i = None
        goals = _groups(j.get("goal"), scope)
        for key, items in goals.items():
            _goal(p, workers, key, items)
        risk = _guard(p)
        touched = {
            step[key]
            for step in p["steps"]
            if step["op"] == "fx"
            for key in ("group", "source_group")
            if key in step
        }
        touched.update(goals)
        if not touched and not edits and j.get("before") is not None:
            touched.add(scope)
        chains = {
            key: [x.entry() for x in workers[key].chain] for key in sorted(touched - risk) if key in workers
        }
        if chains:
            p["expected_by_group"] = chains
            p["refs_by_group"] = {
                k: {x["ref"]: i for i, x in enumerate(chain)} for k, chain in chains.items()
            }
            if scope in chains:
                p["expected"] = chains[scope]
                p["refs"] = p["refs_by_group"][scope]
        if touched:
            p["index_base"] = 0
        return p
    except (KeyError, TypeError, AttributeError, ValueError) as exc:
        if i is not None:
            p["edit_index"] = i
        p.update(status=getattr(exc, "status", "needs_detail"), error=str(exc), **getattr(exc, "fields", {}))
        p["steps"] = []
        return p
