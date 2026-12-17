"""NEXUS internal effect racks. One-based instance numbers come from the
plugin's inspector. Zero-based positions belong to ONE current rack only.
"""

import re

from . import synth_nexus_routing as route
from .synth_nexus_controls import (
    center,
    choose,
    flag,
    label,
    name,
    node_id,
    norm,
    only,
    present,
    read_value,
    titled,
    whole,
    words,
)


def _module(c, group):
    return [x for x in c.under(c.card(group)) if x.get("kind") == 50002]


def _title(c, group):
    if group == "main":
        return "Main FX"
    hdr = choose(
        (
            name(x)
            for x in c.under(c.card(group))
            if x.get("kind") == 50025 and titled(name(x))[0] == int(group.split(":")[1])
        ),
        group + " title",
    )
    index, title = titled(hdr)
    if norm(title) == "fxgrp":
        return "fxgrp" + str(index)
    return title


def _headers(c):
    return [r for r in c.labels["effect"] if ".inspector." in r.get("aid", "")]


def selected(c, group):
    target = label(_title(c, group))
    header = choose(
        (x for x in c.rows if name(x).endswith(" name") and ".inspector frame." in x.get("aid", "")),
        "rack name",
        optional=True,
    )
    return not (not header or label(name(header)[:-5]) != target)


def select(c, group):
    c.page("routing")
    c.card(group)
    if not selected(c, group) or getattr(c, "fx_target", None) != group:
        c.invoke(c.one("edit", parent=c.card(group)))
        if not selected(c, group):
            raise ValueError(f"NEXUS did not select {group}. The private patch was not submitted.")
    c.fx_target = group
    return inspect_rows(c, group)


def inspect_rows(c, group):
    if not selected(c, group):
        raise ValueError(f"Expected {group} in the NEXUS inspector")
    fx = _module(c, group)
    headers = _headers(c)
    if len(fx) != len(headers):
        raise ValueError(f"Incomplete NEXUS {group} inspector")
    result = []
    for i, (head, row) in enumerate(zip(headers, fx)):
        tags = [re.fullmatch(r"(.+?)\s*<dim>#(\d+)</dim>", name(q)) for q in c.under(head)]
        meta = choose((q for q in tags if q), group + " module title")
        if label(name(row)) != label(meta[1]):
            raise ValueError(f"{group} card and inspector disagree at slot {i}")
        result.append(
            {
                "group": group,
                "index": i,
                "type": name(row),
                "instance": int(meta[2]),
                "ref": f"{name(row)} #{meta[2]}",
                "bypass": not present(row),
            }
        )
    return result


def _address(c, group, index):
    rows = inspect_rows(c, group)
    if not 0 <= index < len(rows):
        raise ValueError(f"No FX slot {index} in {group} ({len(rows)} modules)")
    return _headers(c)[index]


def controls(c, group, index):
    scope = _address(c, group, index)
    return [
        r
        for r in c.under(scope)
        if name(r)
        and name(r) != "enable"
        and ("range" in r or "toggle" in r or (r.get("kind") == 50003 and r.get("invoke")))
    ]


def _control_name(row):
    return name(row).rsplit(" ", 1)[-1] if row.get("kind") == 50003 else name(row)


def refs(c, group, params=False):
    items = select(c, group)
    if params:
        for slot in items:
            rows = controls(c, group, slot["index"])
            slot["params"] = [
                {
                    "name": _control_name(r),
                    **({"value": name(r).rsplit(" ", 1)[0]} if r.get("kind") == 50003 else read_value(r)),
                }
                for r in rows
            ]
    return items


def _scope(c, value):
    if isinstance(value, str) and norm(value).startswith("layer"):
        key = node_id(value, "layer")
        dest = route.read_connections(c, [key])[key]
        c.page("routing")
        return choose(dest, key + " FX group")
    return node_id(value, "group")


def _scope_value(e):
    if "layer" in e:
        return node_id(e["layer"], "layer")
    v = e.get("group", e.get("bus", e.get("scope")))
    if "group" in e and e.get("scope") == "layer":
        return node_id(v, "layer")
    return v


def ref_token(raw):
    match = re.fullmatch(r"(.+?)\s*#\s*(\d+)", words(raw))
    if match:
        return match[1].strip(), int(match[2])
    return words(raw), None


def locate(c, group, ref=None, instance=None, index=None):
    c.page("routing")
    if ref is not None:
        ref, serial = ref_token(ref)
        if serial is not None and instance is not None and serial != instance:
            raise ValueError("ref and instance disagree")
        instance = serial if serial is not None else instance
    if index is not None:
        whole(index)
    if instance is not None and (type(instance) is not int or instance < 1):
        raise ValueError("NEXUS instance numbers start at 1")
    if group is None and index is not None and ref is None:
        group = "main"
    if group is None:
        racks = route.groups(c)
        group = choose(
            (k for k, arr in racks.items() if any(label(n) == label(ref) for n in arr)),
            f"FX {ref!r}. Specify group to disambiguate",
        )
    items = select(c, group)
    possible = [
        p
        for p in items
        if (ref is None or label(p["type"]) == label(ref))
        and (index is None or p["index"] == index)
        and (instance is None or p["instance"] == instance)
    ]
    if len(possible) != 1:
        raise ValueError(
            f"Specify a unique {group} FX by ref, instance or index. Available: {[r['ref'] for r in items]}"
        )
    return possible[0]


def _relocate_index(c, group, pick, e, items, default):
    anchors = [k for k in ("before", "after") if k in e]
    if len(anchors) > 1 or (anchors and pick is not None):
        raise ValueError("Supply one destination position: index, before or after")
    if anchors:
        action = anchors[0]
        typ, serial = ref_token(e[action])
        i = choose(
            (
                i
                for i, x in enumerate(items)
                if label(x["type"]) == label(typ) and (serial is None or serial == x["instance"])
            ),
            f"{group} neighbour {e[action]}",
        )
        return i + int(action == "after")
    if pick is None:
        return default
    if whole(pick, "destination index") > len(items):
        raise ValueError(f"{group} insert positions are 0 through {len(items)}")
    return pick


def _handle(c, group, index):
    chip = _module(c, group)[index]
    x, y = center(chip)
    # JUCE reports a handle as a child of the card, with the effect name
    # in its automation path and the identical vertical extent as the row.
    return choose(
        (
            r
            for r in c.under(c.card(group))
            if not name(r)
            and r.get("aid", "").startswith("." + name(chip) + ".")
            and r["y"] <= y < r["y"] + r["h"]
            and x < r["x"] < chip["x"] + chip["w"]
        ),
        f"{group} {name(chip)} move handle",
    )


def _drag(c, src, idx, dst, to):
    start = _handle(c, src, idx)
    targets = _module(c, dst)
    if targets:
        row = _handle(c, dst, min(to, len(targets) - 1))
        # Same rack: position the module above/below its neighbour. Across
        # groups the handle means "before" and the gap after the last appends.
        mode = (1 if to > idx else -1) if src == dst else (2 if to >= len(targets) else 0)
    else:
        row, mode = c.card(dst), 3
    c.move_fx(start, row, mode)


def _move(c, item, group, to):
    src, index = item["group"], item["index"]
    if src == group and index == to:
        return item
    before = route.groups(c)
    expected = {k: list(v) for k, v in before.items()}
    expected[group].insert(to, expected[src].pop(index))
    source = select(c, src)
    if source[index]["ref"] != item["ref"]:
        raise ValueError("NEXUS changed the source effect before the move")
    source.pop(index)
    other = before[group]
    same_type = before[src].count(item["type"]) > 1
    # The inspector exposes per-type instance IDs. Routing cards alone
    # cannot distinguish identical siblings. Only revisit ambiguous racks.
    target = (
        source
        if src == group
        else (select(c, group) if item["type"] in other or len(other) != len(set(other)) else None)
    )
    _drag(c, src, index, group, to)
    if route.groups(c) != expected:
        raise ValueError(f"NEXUS did not place {item['ref']} at {group}[{to}]. Private draft discarded.")
    if src != group and same_type and [r["ref"] for r in select(c, src)] != [r["ref"] for r in source]:
        raise ValueError("NEXUS moved a different source instance")
    final = select(c, group)
    if target is not None:
        retained = [r["ref"] for r in final[:to] + final[to + 1 :]]
        if retained != [r["ref"] for r in target]:
            raise ValueError("Effect instance numbers no longer identify the intended order")
    if src == group and final[to]["ref"] != item["ref"]:
        raise ValueError("NEXUS did not move the addressed instance")
    return final[to]


def _delete(c, item):
    group, index = item["group"], item["index"]
    before = select(c, group)
    if before[index]["ref"] != item["ref"]:
        raise ValueError("NEXUS changed the addressed effect before removal")
    rest = before[:index] + before[index + 1 :]
    expected = [r["type"] for r in rest]
    c.invoke(c.one("remove effect", parent=_address(c, group, index)))
    if route.groups(c).get(group) != expected:
        raise ValueError(f"The plugin did not remove {item['ref']} from {group}")
    if item["type"] in expected and [r["ref"] for r in select(c, group)] != [r["ref"] for r in rest]:
        raise ValueError("NEXUS removed a different effect instance")
    return expected


def _append(c, group, typ):
    before = select(c, group)
    c.invoke(c.one("Add Effect", include=".inspector frame."))

    def matching():
        return [r for r in c.rows_in("effects") if label(name(r)) == label(typ)]

    if not matching():
        c.search("effects", typ)
    choice = choose(matching(), f"effect {typ!r}")
    chosen = name(choice)
    c.invoke(choice)
    if c.one("effects", kind=50008, optional=True):
        raise ValueError("NEXUS did not add the module")
    current = inspect_rows(c, group)
    if (
        [r["ref"] for r in current[:-1]] != [r["ref"] for r in before]
        or len(current) != len(before) + 1
        or current[-1]["type"] != chosen
    ):
        raise ValueError("NEXUS did not append the requested effect to " + group)
    return current[-1]


def _knob(c, slot, tag):
    rows = controls(c, slot["group"], slot["index"])
    key = label(tag)
    matches = [r for r in rows if label(_control_name(r)) == key]
    if not matches:
        key = {
            "drv": "drive",
            "dcy": "decay",
            "mod": "modulation",
            "fbk": "feedback",
            "spd": "speed",
            "cut": "cutoff",
            "resonance": "res",
        }.get(key, key)
        matches = [r for r in rows if label(_control_name(r)) == key]
    if len(matches) != 1:
        raise ValueError(
            f"{slot['ref']} needs a unique parameter for {tag}. Available: {[_control_name(r) for r in rows]}"
        )
    return matches[0]


def _bypass(c, item, bypass):
    key, i = item["group"], item["index"]

    def cell():
        return _module(c, key)[i]

    c.switch(cell, not flag(bypass))


def _set(c, item, e):
    before, after = {}, {}
    bypass = e.get("bypass")
    if "bypass" in e:
        flag(bypass)
    params = e.get("params", {})
    quiet = item["bypass"] and bool(params)
    if bypass is False or quiet:
        _bypass(c, item, False)
    if not isinstance(params, dict):
        raise TypeError("FX params is a mapping of native control names to values")
    for tag, value in params.items():

        def resolve(tag=tag):
            return _knob(c, item, words(tag))

        row = resolve()
        if row["kind"] == 50003:
            before[tag] = name(row).rsplit(" ", 1)[0]
            if norm(before[tag]) != norm(words(value)):
                c.invoke(row)
                c.menu(value)
            after[tag] = name(resolve()).rsplit(" ", 1)[0]
            if norm(after[tag]) != norm(value):
                raise ValueError(f"{tag} did not change")
        else:
            before[tag] = present(row)
            after[tag] = c.range(resolve, value) if "range" in row else c.switch(resolve, value)
    if bypass is True or (quiet and bypass is None):
        _bypass(c, item, True)
    return before, after, inspect_rows(c, item["group"])[item["index"]]


def _copy_controls(c, old, dst, pos):
    """NEXUS numbers a module within its FX group. Have it allocate a fresh
    slot itself even when the two groups both contain (type, #1). Copy the
    native switches first because e.g. Sync changes what Time represents.
    """
    original = refs(c, old["group"], True)[old["index"]]
    if original["ref"] != old["ref"]:
        raise ValueError("Source FX identity changed during copy")
    source = original["params"]
    if len({label(x["name"]) for x in source}) != len(source):
        raise ValueError(f"{original['ref']} has ambiguous control names. Keeping the source intact.")
    slot = _append(c, dst, old["type"])
    slot = _move(c, slot, dst, pos)
    order = sorted(
        source, key=lambda p: 0 if type(p["value"]) is bool else 1 if isinstance(p["value"], str) else 2
    )
    params = {p["name"]: p["value"] for p in order}
    _, _, slot = _set(c, slot, {"params": params, "bypass": old["bypass"]})
    observed = refs(c, dst, True)[pos]

    def comparable(row):
        return {p["name"]: (p["value"], p.get("display")) for p in row["params"]}

    if comparable(original) != comparable(observed) or original["bypass"] != observed["bypass"]:
        raise ValueError(f"NEXUS did not reproduce all controls of {old['ref']} in {dst}. Source retained.")
    return slot


def rack_power(c, e):
    only(e, {"op", "group", "action", "bypass"})
    group = node_id(e.get("group", "main"), "group")
    action = e.get("action", "set")
    if action not in ("bypass", "unbypass", "set"):
        raise ValueError("Set FX group bypass on or off")
    value = flag(e.get("bypass", None if action == "set" else action == "bypass"))
    if action != "set" and value != (action == "bypass"):
        raise ValueError("Conflicting group bypass settings")
    c.page("routing")

    def power():
        return c.one("bypass", parent=c.card(group))

    prior = present(power())
    now = c.switch(power, value)
    return {"op": "fx_group", "group": group, "before": prior, "bypass": now, "changed": now != prior}


def access(c, group, opened):
    # Controls on bypassed racks are read-only. This applies only to the
    # private instance. Failure discards the entire draft, never a partial save.
    c.page("routing")

    def button():
        return c.one("bypass", parent=c.card(group), optional=True)

    if button() and present(button()):
        c.switch(button, False)
        opened.append(group)


def restore_racks(c, opened):
    for group in reversed(opened):
        rack_power(c, {"group": group, "bypass": True})


def fx(c, e):
    opened = []
    result = _edit(c, e, opened)
    restore_racks(c, opened)
    return result


def _edit(c, e, opened):
    e = dict(e)
    action = e.get("action", "set")
    aliases = {"insert": "add", "reorder": "move", "unbypass": "set", "bypass": "set", "remove": "delete"}
    if action in ("bypass", "unbypass"):
        if e.get("bypass", action == "bypass") is not (action == "bypass"):
            raise ValueError("Bypass action and value disagree")
        e["bypass"] = action == "bypass"
    action = aliases.get(action, action)
    if action not in {"set", "add", "replace", "delete", "move", "copy"}:
        raise ValueError("Use fx add, copy, replace, delete, move, set or bypass")
    only(
        e,
        {
            "op",
            "action",
            "ref",
            "type",
            "instance",
            "index",
            "source_group",
            "group",
            "scope",
            "layer",
            "bus",
            "before",
            "after",
            "params",
            "bypass",
            "follow_modulation",
            "from_group",
            "to_group",
            "from_index",
            "to_index",
        },
    )
    if (
        ("group" in e and "bus" in e)
        or ("source_group" in e and "from_group" in e)
        or ("layer" in e and ("group" in e or "bus" in e))
    ):
        raise ValueError("Name each rack once")
    if action == "delete" and set(e) & {"before", "after", "params", "bypass", "to_index", "to_group"}:
        raise ValueError("Delete the addressed instance without extra edits")
    if "follow_modulation" in e and action != "move":
        raise ValueError("follow_modulation applies to a move")
    pending = []
    previous_links = []
    cloned = False
    carry = flag(e.get("follow_modulation", True))
    if "type" in e:
        words(e["type"])
    c.page("routing")
    dst_spec = _scope_value(e)
    if "to_group" in e:
        if dst_spec is not None and "source_group" not in e and "from_group" not in e:
            e["source_group"] = dst_spec
        elif dst_spec is not None:
            raise ValueError("Give one destination group")
        dst_spec = e["to_group"]
    src_spec = e.get("source_group", e.get("from_group"))
    to = e.get("to_index")
    anchor = "before" in e or "after" in e
    idx = e.get("from_index")
    if "index" in e:
        if action == "add" or (action in ("move", "copy") and ("ref" in e or idx is not None) and to is None):
            if to is not None:
                raise ValueError("Set the destination index once")
            to = e["index"]
        elif idx is None:
            idx = e["index"]
        else:
            raise ValueError("Specify the source index once")
    if action == "add":
        if "instance" in e or idx is not None or "ref" in e:
            raise ValueError("Add by type and optional destination. NEXUS assigns the instance.")
        if src_spec is not None and dst_spec is not None:
            raise ValueError("Add has one destination group")
        group = _scope(c, dst_spec if dst_spec is not None else src_spec if src_spec is not None else "main")
        access(c, group, opened)
        siblings = select(c, group)
        pos = _relocate_index(c, group, to, e, siblings, len(siblings))
        old = None
        item = _append(c, group, words(e.get("type")))
        item = _move(c, item, group, pos)
    else:
        src = _scope(c, src_spec) if src_spec is not None else None
        dst = _scope(c, dst_spec) if dst_spec is not None else None
        if src is None and (
            action not in ("move", "copy") or e.get("action") == "reorder" or idx is not None
        ):
            src = dst
        ref = e.get("ref", e.get("type") if action != "replace" else None)
        if ref is None and idx is None:
            raise ValueError("Choose an effect by ref or index (zero-based)")
        old = locate(c, src, ref, e.get("instance"), idx)
        if action != "replace" and "type" in e and label(old["type"]) != label(e["type"]):
            raise ValueError("Use action=replace to change effect type")
        group = dst if dst is not None else old["group"]
        access(c, old["group"], opened)
        if group != old["group"]:
            access(c, group, opened)
        if action in ("delete", "replace"):
            from . import synth_nexus_matrix as matrix

            previous_links = matrix.links_to(c, old)
        if action == "delete":
            if group != old["group"]:
                raise ValueError("Delete in the source group")
            result = {
                "op": "fx",
                "action": action,
                "before": old,
                "after": None,
                "chain": _delete(c, old),
                "changed": True,
            }
            if previous_links:
                result["retained_bindings"] = matrix.links_to(c, old)
            return result
        if action == "set" and not (e.get("params") or "bypass" in e or anchor or to is not None):
            raise ValueError("Set params, bypass or a destination position")
        if action == "set" and group != old["group"]:
            raise ValueError("Use move for a different group")
        same = old["group"] == group
        siblings = select(c, group)
        if action == "move" and same and to is None and not anchor and dst_spec is None:
            raise ValueError("Move to a group, position or named neighbour")
        if same and action != "copy":
            siblings.pop(old["index"])
        default = old["index"] if same and action != "copy" else len(siblings)
        pos = _relocate_index(c, group, to, e, siblings, default)
        if action == "replace":
            typ = words(e.get("type"))
            _delete(c, old)
            item = _append(c, group, typ)
        else:
            item = old
        if action == "move" and not same:
            from . import synth_nexus_matrix as matrix

            pending = matrix.links_to(c, old)
            c.page("routing")
        collision = action == "move" and not same and any(x["ref"] == old["ref"] for x in siblings)
        if action == "copy" or collision:
            item = _copy_controls(c, old, group, pos)
            cloned = True
            if collision:
                _delete(c, old)
                select(c, group)
        else:
            item = _move(c, item, group, pos)
    prior, now, final = _set(c, item, e)
    result = {
        "op": "fx",
        "action": action,
        "before": old,
        "after": final,
        "changed": old != final or prior != now or action == "replace",
    }
    if now:
        result.update(params_before=prior, params=now)
    if cloned:
        result["transfer"] = "native_controls_new_instance"
    if previous_links:
        result["retained_bindings"] = matrix.links_to(c, old)
    if action in ("add", "move", "replace", "copy"):
        c.page("routing")
        result["chain"] = route.groups(c)[group]
    if pending:
        result["modulation"] = matrix.follow_move(c, pending, final, carry)
    return result
