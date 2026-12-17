"""NEXUS modulation matrix references and named, per-link edits."""

import re
from contextlib import contextmanager

from . import synth_nexus_fx as fx
from . import synth_nexus_macro as macro
from .synth_nexus_controls import (
    choose,
    flag,
    label,
    name,
    node_id,
    norm,
    only,
    present,
    words,
)


def native_source(raw):
    """Unqualified IDs from the MOD source menu keep their identity even
    when a macro is renamed to the same text. No source index is inferred.
    """
    token = norm(raw)
    numbered = re.fullmatch(r"(lfo|cc|au)\s*:?\s*(\d+)", token)
    if numbered:
        return numbered[1] + numbered[2]
    if token in ("mod wheel", "aftertouch", "pitch bend") or re.fullmatch(r"f(?:m|\d+):.+", token):
        return token
    return None


def source_id(c, raw, *, macro_only=False):
    names = c.macro_names()
    if macro._number(raw) is not None:
        result = macro.key({}, raw)
        if result not in names:
            raise ValueError(f"Available macros: {names}")
        return result
    label_in = norm(words(raw))
    if not macro_only and (native := native_source(label_in)):
        return native
    hits = [k for k, v in names.items() if norm(v) == label_in]
    if hits:
        return choose(hits, "macro name")
    if macro_only:
        raise ValueError(f"No macro named {raw!r}. Available macros: {names}")
    return label_in


def _source(text):
    data = norm(text)
    token = re.match(r"m(\d+):", data)
    return f"macro:{token[1]}" if token else data


def _dest(raw):
    """Parse names *returned* by NEXUS. No ordinal guessing from screen order."""
    head, sep, body = norm(raw).partition(" > ")
    if not sep:
        if head.startswith("flt-mod "):
            return "filter.mod " + head[8:]
        if head.startswith("amp-mod "):
            return "amp.mod " + head[8:]
        return head
    prefix = head.split(":", 1)[0]
    if re.fullmatch(r"osc[0-9]+", prefix):
        return "osc:" + prefix[3:] + "." + body
    if re.fullmatch(r"l[0-9]+", prefix):
        return "layer:" + prefix[1:] + "." + body
    if prefix != "main" and not re.fullmatch(r"fx[0-9]+", prefix):
        return norm(raw)
    group = "main" if prefix == "main" else "group:" + prefix[2:]
    if re.fullmatch(r"lfo\d+ (speed|depth)", body):
        return group + "." + body
    m = re.fullmatch(r"(.+?)(\d+) (.+)", body)
    if not m:
        return group + "." + body
    return group + "." + m[1] + "#" + m[2] + "." + m[3]


def _parameter(raw):
    return {"pan": "panning", "vol": "volume", "drv": "drive", "feedback": "fbk"}.get(norm(raw), norm(raw))


def _target(c, s):
    if " > " in s:
        return _dest(s)
    parts = s.split(".")
    if len(parts) == 1:
        return _dest(s)
    head, rest = norm(parts[0]), norm(parts[-1])
    if head.startswith(("layer:", "osc:")):
        return node_id(head) + "." + _parameter(" ".join(parts[1:]))
    if head in ("amp", "filter"):
        return head + "." + " ".join(norm(w) for w in parts[1:])
    if head in ("front", "arp / tg"):
        return _dest(" ".join(parts[1:]))
    if head == "main" or head.startswith(("group:", "fx:")):
        if len(parts) == 2:
            return node_id(head, "group") + "." + rest
        if len(parts) == 3 and re.fullmatch(r"lfo\d+", norm(parts[1])):
            return node_id(head, "group") + "." + norm(parts[1]) + " " + rest
    if head == "arp" and len(parts) == 2:
        return "arp " + rest
    if re.fullmatch(r"lfo\d+", head) and len(parts) == 2:
        return head + " " + rest
    if len(parts) not in (2, 3):
        raise ValueError("Use osc:1.volume or group:2.Tube#1.drive")
    grp = node_id(head, "group") if len(parts) == 3 else None
    ref = parts[-2]
    kind, serial = fx.ref_token(ref)
    if serial is None or not grp:
        slot = fx.locate(c, grp, ref=ref)
        kind, serial, grp = slot["type"], slot["instance"], slot["group"]
    key = {
        "reverb": {"modulation": "mod", "damping": "damp"},
        "filter": {"cutoff": "cut", "resonance": "res"},
    }.get(label(kind), {}).get(rest, {"drv": "drive", "feedback": "fbk", "panning": "pan"}.get(rest, rest))
    return f"{grp}.{norm(kind)}#{serial}.{key}"


def _entries(c):
    if c.active_page() != "modulation":
        raise ValueError("Open the NEXUS modulation matrix")
    table = {}
    for row in c.rows:
        m = re.fullmatch(r"entry(\d+)", name(row))
        if m and ".entries.mod matrix." in row.get("aid", ""):
            n = int(m[1])
            if n in table:
                raise ValueError("Ambiguous NEXUS matrix slot")
            table[n] = row
    if not table:
        raise ValueError("No accessible modulation matrix entries")
    return table


def _field(c, n, k):
    entry = _entries(c)[n]
    if k in ("src", "dst", "shaper"):
        return choose((r for r in c.under(entry) if name(r).endswith(" " + k)), f"entry {n} {k}")
    return c.one(k, parent=entry)


def _entry(c, n):
    src = name(_field(c, n, "src")).removesuffix(" src")
    dst = name(_field(c, n, "dst")).removesuffix(" dst")
    if src == "---" and dst == "---":
        return None
    return {
        "row": n,
        "source": _source(src),
        "target": _dest(dst),
        "amount": present(_field(c, n, "depth")),
        "polarity": "bipolar" if present(_field(c, n, "bipolar")) else "unipolar",
        "curve": name(_field(c, n, "shaper")).removesuffix(" shaper"),
        "enabled": present(_field(c, n, "enabled")),
    }


def inventory(c):
    c.page("modulation")
    return [q for n in _entries(c) if (q := _entry(c, n)) is not None]


def _branch(c, key):
    if key.startswith("osc:"):
        c.menu("oscillators")
        c.menu("osc" + key[4:])
    elif key.startswith("layer:"):
        c.menu("layers")
        c.menu(key, by=lambda r: norm(name(r)).partition(":")[0] == "l" + key[6:])
    elif key.startswith("group:"):
        c.menu("fx")
        c.menu(key, by=lambda r: norm(name(r)).partition(":")[0] == "fx" + key[6:])
    elif key == "main":
        c.menu("main")
    elif key in ("arp", "arp / tg"):
        c.menu("arp / tg")
    else:
        c.menu("front")


def _menu_destination(c, target):
    _branch(c, "arp" if target.startswith("arp ") else target.split(".", 1)[0])
    c.menu(target, by=lambda r: label(_dest(name(r))) == label(target))


@contextmanager
def _expose(c, target):
    # The destination menu omits individually bypassed effects. Temporarily
    # enable only the addressed instance on this draft. Existing rows can
    # always be adjusted directly and do not use this path.
    parts = target.split(".")
    slot = None
    opened = []
    if len(parts) == 3 and (parts[0].startswith("group:") or parts[0] == "main") and "#" in parts[1]:
        group, ref, _ = parts
        slot = fx.locate(c, group, ref=ref)
        if slot["bypass"]:
            fx.access(c, group, opened)
            fx._bypass(c, slot, False)
        c.page("modulation")
    yield
    if slot and slot["bypass"]:
        fx.select(c, slot["group"])
        fx._bypass(c, slot, True)
        fx.restore_racks(c, opened)
        c.page("modulation")


def _bind(c, source, target, fields, remove):
    c.page("modulation")
    indices = _entries(c)
    current = {n: _entry(c, n) for n in indices}
    matches = [
        n
        for n, entry in current.items()
        if entry and entry["source"] == source and label(entry["target"]) == label(target)
    ]
    if len(matches) > 1:
        raise ValueError(f"Repeated routing for {source} and {target}: {matches}")
    n = matches[0] if matches else None
    before = current.get(n)
    if remove:
        if fields:
            raise ValueError("Unbind by target. Use enabled=false to keep a link disabled.")
        if before is not None:
            c.invoke(_field(c, n, "reset"))
            if _entry(c, n):
                raise ValueError(f"NEXUS kept matrix entry {n}")
        return {"source": source, "target": target, "changed": bool(before), "removed": before}
    if n is None:
        n = next((i for i in indices if current[i] is None), None)
        if n is None:
            raise ValueError("No empty modulation slot in this preset")
        with _expose(c, target):
            c.invoke(_field(c, n, "src"))
            c.menu(source, by=lambda r: _source(name(r)) == source)
            c.invoke(_field(c, n, "dst"))
            _menu_destination(c, target)
    # Only touch requested controls. An omitted depth keeps NEXUS' own value.
    if fields.get("enabled") is True:
        c.switch(lambda: _field(c, n, "enabled"), True)
    if "amount" in fields:
        c.range(lambda: _field(c, n, "depth"), fields["amount"])
    if "polarity" in fields:
        c.switch(lambda: _field(c, n, "bipolar"), fields["polarity"] == "bipolar")
    if "curve" in fields and norm(name(_field(c, n, "shaper"))) != fields["curve"] + " shaper":
        c.invoke(_field(c, n, "shaper"))
        c.menu(fields["curve"])
    if fields.get("enabled") is False:
        c.switch(lambda: _field(c, n, "enabled"), False)
    after = _entry(c, n)
    if not after or after["source"] != source or label(after["target"]) != label(target):
        raise ValueError(f"Matrix slot {n} did not bind {source} to {target}")
    for k in fields:
        if k != "amount" and after[k] != fields[k]:
            raise ValueError(f"Matrix slot {n} changed to a different {k}")
    out = dict(**after, changed=before != after, created=before is None)
    if before:
        out["before"] = {k: before[k] for k in fields}
    if "amount" in fields and fields["amount"] != after["amount"]:
        out["requested_amount"] = fields["amount"]
    return out


def knob(c, k):
    return choose(
        (
            r
            for r in c.labels["macro" + k.split(":")[-1]]
            if "range" in r and ".macros.footer." in r.get("aid", "")
        ),
        k,
    )


def macro_rows(c):
    return {k: {"name": v, "normalized": present(knob(c, k))} for k, v in c.macro_names().items()}


def matrix(c, edit):
    if ("source" in edit) == ("macro" in edit):
        raise ValueError("Name the source once")
    knob_edit = edit["op"] == "macro" and not ({"target", "targets"} & edit.keys())
    source = source_id(c, edit.get("source", edit.get("macro")), macro_only=knob_edit or "macro" in edit)
    if knob_edit:
        only(edit, {"op", "macro", "source", "value", "normalized", "action", "name"})
        action = edit.get("action", "set")
        if action not in ("rename", "set") or (action == "rename" and "name" not in edit):
            raise ValueError("Use set for a macro position or rename with name")
        values = {"value", "normalized"} & edit.keys()
        if len(values) > 1 or (not values and "name" not in edit) or source not in c.macro_names():
            raise ValueError("Use a macro name or number and a new label or normalized position")
        old = present(knob(c, source))
        result = {"op": "macro", "source": source, "before": old, "changed": False}
        if "name" in edit:
            raw = edit["name"]
            words(raw)
            if not raw.isprintable():
                raise ValueError("Use a printable macro label")
            previous = c.macro_names()[source]
            value = raw.strip()
            if previous != value:
                field = c.one("macro" + source.partition(":")[2] + " label", include=".macros.footer.")
                c.view._issue(f"label {c.index(field)} " + value.encode("utf8").hex())
                c.refresh()
                actual = c.macro_names().get(source)
                if actual != value:
                    raise ValueError(
                        f"NEXUS kept {actual!r} for {source} instead of {value!r}. Private copy discarded."
                    )
                result["changed"] = True
            result.update(name_before=previous, name=value)
        if values:
            requested = macro.norm(edit.get("value", edit.get("normalized")))
            c.range(lambda: knob(c, source), requested)
            result["requested"] = requested
        result["normalized"] = present(knob(c, source))
        result["changed"] |= old != result["normalized"]
        return result
    only(edit, {"op", "source", "macro", "action", "target", "targets", "delete", *macro._OPTIONS})
    drops = {"remove", "delete", "disconnect", "unbind"}
    action = edit.get("action", "set")
    if action not in {"set", "bind", "connect", "add", "update", "upsert", *drops}:
        raise ValueError("Unknown modulation action")
    remove = edit["op"] == "unbind" or flag(edit.get("delete", False)) or action in drops
    if remove and (edit.get("delete") is False or ("action" in edit and action not in drops)):
        raise ValueError("Conflicting bind and unbind actions")
    rows = []
    seen = set()
    for goal, fields in macro._rows(edit):
        full = _target(c, goal)
        if label(full) in seen:
            raise ValueError(f"Duplicate modulation target {goal}")
        seen.add(label(full))
        rows.append(_bind(c, source, full, fields, remove))
    return {
        "op": "unbind" if remove else "bind",
        "source": source,
        "changed": any(x["changed"] for x in rows),
        "links": rows,
    }


def _bus_key(slot):
    return f"{slot['group']}.{norm(slot['type'])}#{slot['instance']}"


def links_to(c, slot):
    """Only bindings to the addressed instance. No slot arithmetic or relabelling."""
    dest = label(_bus_key(slot))
    return [x for x in inventory(c) if label(x["target"].rsplit(".", 1)[0]) == dest]


def follow_move(c, original, slot, carry):
    """NEXUS 5.4.14 keeps the old FX-group address on cross-rack moves.
    Move the destination within that same row, preserving its other controls.
    """
    c.page("modulation")
    changes = []
    for row in original:
        n = row["row"]
        goal = _bus_key(slot) + "." + row["target"].rsplit(".", 1)[1]
        current = _entry(c, n)
        expected = dict(row, target=goal)
        if carry and current == row:
            with _expose(c, goal):
                c.invoke(_field(c, n, "dst"))
                _menu_destination(c, goal)
            current = _entry(c, n)
        if carry and current != expected:
            raise ValueError(f"NEXUS could not follow {goal} on modulation row {n}. No sound submitted.")
        changes.append(
            {
                "row": n,
                "source": row["source"],
                "before": row["target"],
                "target": current["target"] if current else None,
                "follows": current == expected,
            }
        )
    return changes


def catalogue(c, fields):
    """Resolve menus only when requested. Never move a parameter for discovery."""
    out = {}

    def options(kind, key=None):
        c.page("modulation")
        row = next((n for n in _entries(c) if _field(c, n, kind).get("enabled")), None)
        if row is None:
            raise ValueError(f"No enabled matrix {kind} menu in this patch")
        c.invoke(_field(c, row, kind))
        if key:
            _branch(c, key)
        if not c.items:
            raise ValueError(f"No NEXUS menu for {key or kind}")
        choices = [name(r) for r in c.items if r.get("enabled") and name(r) not in ("---", "")]
        c.reopen()
        return choices

    if "matrix_sources" in fields:
        out["matrix_sources"] = [_source(tag) for tag in options("src")]
    if "matrix_curves" in fields:
        out["matrix_curves"] = options("shaper")
    selected = sorted({field.partition(".")[2] for field in fields if field.startswith("matrix_targets.")})
    if "matrix_targets" in fields:
        c.page("routing")
        selected = ["front", *(k for k in c.cards() if k != "main"), "main", "arp"]
    if selected:
        targets = {}
        for key in selected:
            key = norm(key)
            if key not in ("front", "main", "arp", "arp / tg"):
                key = node_id(key)
            if key.startswith("fx:"):
                key = node_id(key, "group")
            if key not in targets:
                targets[key] = [_dest(token) for token in options("dst", key)]
        out["matrix_targets"] = targets
    return out
