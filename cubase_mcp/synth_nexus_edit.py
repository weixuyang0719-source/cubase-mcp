"""NEXUS internal edits. One private instance per job. No scene substitution.

The only way to replace a complete sound is an explicit first variant or a
direct load. All other edits address the input the user actually chose.
"""

from . import synth_nexus_controls as ctl
from . import synth_nexus_fx as fx
from . import synth_nexus_macro as macro
from . import synth_nexus_matrix as matrix
from . import synth_nexus_routing as route
from . import synth_nexus_session as session
from . import synth_nexus_view as view
from . import synth_nexus_voice as voice
from .synth_codec import split

ROUTE = "native_nexus_controls"
HANDLERS = {
    "route": route.route,
    "osc": route.node,
    "layer": route.node,
    "node": route.node,
    "fx": fx.fx,
    "fx_group": fx.rack_power,
    "arp": voice.arp,
    **{op: matrix.matrix for op in macro.OPS},
}


def local(edits):
    return bool(edits) and not (
        len(edits) == 1 and isinstance(edits[0], dict) and edits[0].get("op") == "variant"
    )


def _step(e):
    op = e.get("op", "fx")
    if op not in HANDLERS:
        raise ValueError("Use " + ", ".join(HANDLERS) + ". A whole variant can only come first.")
    e = {"op": op, **e}
    if op == "route":
        src, action, target = route._route_parts(e)
        e = dict(e, action=action, to=target)
        e["from"] = src
    elif op == "arp":
        owner, source, preset, params = voice._arp_input(e)
        e = dict(op=op, layer=owner, **params)
        if source:
            e["copy_from"] = source
        if preset:
            e["preset"] = preset
    elif op in ("osc", "layer", "node"):
        if e.get("action", "set") not in ("set", "add", "delete"):
            raise ValueError("Use set, add or delete for a generator or layer")
        if e.get("action") != "add":
            e[op] = route._node_key(e)
        elif op == "osc":
            e["layer"] = ctl.node_id(e.get("layer"), "layer")
        elif op != "layer":
            raise ValueError("Add an osc or layer")
    elif op == "fx":
        action = e.get("action", "set")
        if action not in (
            "add",
            "insert",
            "set",
            "bypass",
            "unbypass",
            "delete",
            "remove",
            "replace",
            "copy",
            "move",
            "reorder",
        ):
            raise ValueError("Use add, copy, set, replace, delete, move, bypass or unbypass")
        if action in ("add", "insert", "replace"):
            ctl.words(e.get("type"))
        if action not in ("add", "insert") and not ({"type", "ref", "index", "from_index"} & e.keys()):
            raise ValueError("Choose an FX ref, instance type or zero-based position")
        if "instance" in e and ctl.whole(e["instance"], "instance") == 0:
            raise ValueError("FX instance numbers start at 1")
        for i in ("index", "to_index", "from_index"):
            if i in e:
                ctl.whole(e[i], i)
    elif op in macro.OPS:
        if ("source" in e) == ("macro" in e):
            raise ValueError("Specify a single modulation source")
        if op != "macro" or {"target", "targets"} & e.keys():
            named = set()
            for target, _ in macro._rows(e):
                if ctl.label(target) in named:
                    raise ValueError(f"Specify {target} once")
                named.add(ctl.label(target))
        else:
            if "normalized" in e and "value" in e:
                raise ValueError("Set the position once")
            if "normalized" in e or "value" in e:
                macro.norm(e.get("normalized", e.get("value")))
            elif "name" not in e:
                raise ValueError("Give the label or normalized position")
    return e


def prepare(edits):
    if not isinstance(edits, list) or not edits:
        raise ValueError("Supply edits as a nonempty list")
    out = []
    for i, e in enumerate(edits):
        try:
            if not isinstance(e, dict):
                raise TypeError("Use an operation object")
            if i == 0 and e.get("op") == "variant":
                ctl.only(e, {"op", "name"})
                ctl.words(e.get("name"))
                out.append(dict(e))
            else:
                out.append(_step(e))
        except (TypeError, ValueError, KeyError, IndexError) as ex:
            raise ValueError(f"edit[{i}] {ex}") from ex
    return out


def _projection(rack, steps):
    """Use only an exact input's existing labels for an offline preview.
    Unlabelled combinations resolve on the instance. Never select an output
    variant from a partial or projected graph.
    """
    from copy import deepcopy

    from . import synth_nexus_wire as wire

    nodes = deepcopy(rack["graph"])
    changes = []
    for e in steps:
        if e["op"] in macro.OPS:
            if "source" in e and matrix.native_source(e["source"]) and ({"target", "targets"} & e.keys()):
                # A macro called LFO1 is not the native LFO1.
                return None
            near = dict(rack, graph=nodes)
            item = macro.resolve([e], [near], near)[0]
            for row in macro.changes(nodes, item, planning=True):
                row.pop("task", None)
                changes.append(row)
        elif e["op"] == "route" and "new_group" not in e["to"]:
            src = e["from"]
            before = nodes[src]["to"]
            wire._route(nodes, dict(e, action="set") if src.startswith("layer:") else e)
            changes.append({"op": "route", "source": src, "before": before, "to": nodes[src]["to"]})
        elif e["op"] == "arp" and "preset" not in e:
            wire._arp(nodes, e)
            changes.append(e)
        else:
            return None
    return {"basis": "planned_from_input_labels", "graph": nodes, "fx": rack.get("fx")}, changes


def plan(edits, raw=None, job=None):
    steps = prepare(edits)
    out = {
        "status": "ok",
        "route": ROUTE,
        "executed": False,
        "cubase_changed": False,
        "file_written": False,
        "plan": {
            "steps": steps,
            "scope": "Preview only. Names, ports and ranges resolve on the private NEXUS instance at edit or apply.",
        },
    }
    if job is None or raw is None:
        return out
    from . import synth_bank, synth_trace
    from .synth_codec import NEXUS

    alias = job.get("rack_bank") or synth_bank.builtin(raw)
    if not alias:
        return out
    bank = synth_bank.Rack(alias)
    digest = synth_bank.content_id(raw)
    if not any(r["id"] == digest for r in bank.variants):
        return out
    out["rack_bank"] = alias
    before = bank.inspect(raw)
    if not before.get("graph"):
        return out
    trace = job.get("trace")
    detailed = job.get("detail") == "full" or bool(view.requested(job))
    if detailed:
        out["rack"] = before
    try:
        preview = _projection(before, steps)
    except (ValueError, KeyError, IndexError, TypeError):
        preview = None
    if preview:
        projected, changes = preview
        out["edit"] = {"changes": changes, "basis": "planned_from_input_labels"}
        if detailed:
            out["rack_after"] = projected
        if trace:
            synth_trace.report(out, NEXUS, {}, {}, trace, projected, phase="planned")
    elif trace:
        out["trace_info"] = {"phase": "planned", "basis": "resolve_on_instance"}
    return out


def inspect(raw, job, cp=None):
    fields = view.requested(job)
    with session.open_view(raw, cp) as v:
        return view.observe(
            ctl.Controls(v), fields, trace=job.get("trace"), brief=job.get("detail") in ("brief", "summary")
        )


def labels(raw, cp=None):
    with session.open_view(raw, cp) as v:
        names = ctl.Controls(v).macro_names()
        return {"graph": {k: {"name": v} for k, v in names.items()}}


def same(x, y):
    a = split(x)[1]
    b = split(y)[1]
    return (a[b"Comp"], a.get(b"Cont", b"")) == (b[b"Comp"], b.get(b"Cont", b""))


def _fx_controls(c, records, after):
    """Actual parameter names and menu targets at final addresses, grouped once.

    A subsequent move may change the group and the instance number. Apply the
    native move receipts to the addressed set, never to the recorded settings.
    No extra menu is needed when the caller already requested that group.
    """
    touched = {}
    for change in records:
        if change.get("op") != "fx":
            continue
        action, old, new = change["action"], change["before"], change["after"]
        if old and action in ("delete", "replace", "move"):
            touched.pop(matrix._bus_key(old), None)
        if new and action in ("add", "replace", "copy", "move"):
            touched[matrix._bus_key(new)] = new
    groups = sorted({item["group"] for item in touched.values()})
    result = []
    for group in groups:
        already = [r for r in (after or {}).get("fx", ()) if r["group"] == group and "params" in r]
        if not already:
            c.page("routing")
            already = fx.refs(c, group, params=True)
        slots = [r for r in already if matrix._bus_key(r) in touched]
        if not slots:
            continue
        choices = (after or {}).get("matrix_targets", {}).get(group)
        missing = None
        if choices is None:
            try:
                choices = matrix.catalogue(c, {"matrix_targets." + group})["matrix_targets"][group]
            except ValueError as exc:
                # Some groups have no enabled modulation menu. Never toggle a
                # bypass or insert a dummy assignment to supply suggestions.
                missing = str(exc)
                if c.items:
                    c.reopen()
        for slot in slots:
            key = matrix._bus_key(slot)
            entry = {
                "group": group,
                "ref": slot["ref"],
                "index": slot["index"],
                "bypass": slot["bypass"],
                "parameters": [p["name"] for p in slot["params"]],
            }
            if choices is not None:
                entry["targets"] = [t for t in choices if ctl.label(t.rsplit(".", 1)[0]) == ctl.label(key)]
            else:
                entry["targets_unavailable"] = missing
            result.append(entry)
    return result


def run(raw, edits, bank=None, job=None, report=None, cp=None, *, anchor=None, layer_sends=False):
    steps = prepare(edits)
    job = job or {}
    captured = report if report is not None else {}
    captured.update(route=ROUTE)
    start = raw
    records = []
    offset = 0
    if steps[0]["op"] == "variant":
        if bank is None:
            raise ValueError("Supply the bank for the explicitly named variant")
        raw, _ = bank.preset(steps[0]["name"])
        records.append(dict(**steps[0], scope="whole_sound", changed=not same(raw, start)))
        offset = 1
    fields = view.requested(job)
    trace = job.get("trace")
    with session.open_view(raw, cp) as v:
        c = ctl.Controls(v)
        if trace:
            captured["rack"] = view.observe(c, (), trace=trace, brief=True)
        for idx, e in enumerate(steps[offset:], offset):
            try:
                item = HANDLERS[e["op"]](c, e)
            except (ValueError, TypeError, KeyError, IndexError, OverflowError) as ex:
                captured.update(
                    failed_edit=idx,
                    private_copy_discarded=True,
                    executed=False,
                    file_written=False,
                    cubase_changed=False,
                )
                if records:
                    captured["discarded_edits"] = records
                raise ValueError(f"edit[{idx}] {e['op']}: {ex}") from ex
            records.append(item)
        local_change = any(r.get("changed") is not False for r in records[offset:])
        if local_change and c.start_page and c.active_page() != c.start_page:
            # Return to the original section. This editor is private, including
            # menu selections. No request goes to the host's actual window.
            c.page(c.start_page)
        data = v.save() if local_change else raw
        after = None
        if fields or trace:
            after = view.observe(c, fields, trace=trace, brief=job.get("detail") in ("brief", "summary"))
        if anchor is not None:
            if layer_sends:
                anchor.update(view.observe(c, {"graph", "macro_values"}, brief=True))
            else:
                anchor["graph"] = {k: {"name": n} for k, n in c.macro_names().items()}
            anchor["private_view_used"] = True
        stats = {
            "route": ROUTE,
            "plugin_version": v.version,
            "scope": "nexus_internal",
            "changes": records,
            "changed": not same(data, start),
        }
        if report is not None and job.get("detail") not in ("brief", "summary"):
            try:
                handles = _fx_controls(c, records, after)
            except ValueError as exc:
                stats["fx_controls_unavailable"] = str(exc)
            else:
                if handles:
                    stats["fx_controls"] = handles
    if after:
        captured["rack_after"] = after
    if stats["changed"] is False:
        data = start
    return data, stats
