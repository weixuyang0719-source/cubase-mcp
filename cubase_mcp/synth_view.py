"""Optional small views of a full observation. Never used for writing or comparison."""

from .synth_codec import PP, SERUM, SPIRE, VITAL


def _project(rows, keys):
    return [{k: v for k, v in row.items() if k in keys} if isinstance(row, dict) else row for row in rows]


def _present(key, row):
    if not isinstance(row, dict):
        return True
    if key.startswith(("Env", "LFO", "Macro", "FXRack")):
        return bool(row.get("params") or row.get("curveData") or row.get("name") or row.get("displayName"))
    return bool(row.get("params") or any(val is not None for k, val in row.items() if k != "params"))


def brief(state, cid):
    """Hide bulk data and empty slots, retaining live FX/route addresses."""
    view = dict(state)
    if cid == SERUM:
        for name in ("oscillators", "modulators_by_target"):
            view.pop(name, None)
        if "modules" in state:
            view["modules"] = {k: v for k, v in state["modules"].items() if _present(k, v)}
        if "voices" in state:
            view["voices"] = {k: v for k, v in state["voices"].items() if v.get("on") is not False}
            view["source_routes"] = {
                k: v
                for k, v in state.get("source_routes", {}).items()
                if k in view["voices"] or k not in state["voices"]
            }
        if "filters" in state:
            view["filters"] = {k: v for k, v in state["filters"].items() if v.get("on") is not False}
        if "modulations" in state:
            view["modulations"] = {
                k: {a: b for a, b in v.items() if a != "destination" or "target" not in v}
                for k, v in state["modulations"].items()
            }
    elif cid == PP:
        view.pop("containers", None)
        view.pop("modulators_by_target", None)
        for key in ("generators", "modulators", "fx"):
            rows = state.get(key)
            if isinstance(rows, list):
                view[key] = _project(
                    rows,
                    (
                        "ref",
                        "type",
                        "kind",
                        "label",
                        "name",
                        "enabled",
                        "active",
                        "bypass",
                        "id",
                        "lane",
                        "group",
                        "container",
                        "index",
                        "position",
                        "output",
                        "destination",
                    ),
                )
    elif cid == SPIRE:
        view.pop("verified_offsets", None)
        view.pop("component_floats", None)
    elif cid == VITAL:
        for key in ("params", "lfos", "fx", "fx_timing", "modulators_by_target"):
            view.pop(key, None)
    return {k: v for k, v in view.items() if v is not None and v != [] and v != {}}


def _graph_delta(a, b):
    if not isinstance(a, dict) or not isinstance(b, dict):
        return b
    return {
        key: _graph_delta(a.get(key), b.get(key))
        for key in dict.fromkeys([*a, *b])
        if key not in a or key not in b or a[key] != b[key]
    }


def _by_group(chain):
    groups = {}
    for row in chain or ():
        bus = row["group"]
        groups.setdefault(bus, []).append({k: v for k, v in row.items() if k != "group"})
    return groups


def rack_view(r, job):
    """Summarize differences only in compact mode. Preserve outcomes and exceptions."""
    edit = r.get("edit") or {}
    if not isinstance(edit, dict):
        return
    before = r.get("rack") or {}
    after = r.get("rack_after") or {}
    if not (before or after or edit.get("wire")):
        return
    action = job.get("action", "edit" if job.get("edits") else "inspect")
    wire = edit.get("wire") or {}
    removed = wire.get("removed_groups") or []
    if removed:
        # Includes the expected group loss in a plan. It is not proof of a live edit.
        r["routing_notice"] = {
            "scope": "selected_snapshot" if action != "plan" else "plan",
            "removed": [
                dict(group=g["group"], fx=[z.get("ref", z["type"]) for z in g["fx"]]) for g in removed
            ],
            "reason": "Last input routed elsewhere. Return to the previous snapshot to recall these effects.",
        }
    brief = job.get("detail") in ("brief", "summary")
    compact = brief or (
        job.get("fields") == []
        and job.get("detail") != "full"
        and action in ("edit", "apply", "plan", "restore", "editor")
    )
    fields = job.get("fields")
    keys = {"matrix_sources","matrix_targets","matrix_curves","oscillators","voices","layers","nodes","arp_presets","matrix","fx_groups","macros", "macro_values", "macro_choices", "fx", "graph", "graph_summary", "routes", "arp"}
    chosen = keys.intersection(k.split(".",1)[0] for k in (fields or []))
    if "fx_params" in (fields or []):chosen.add("fx")
    if chosen and job.get("detail") != "full":
        # Filter the large observation only. Decisions above still see full labels and state.
        for label in ("rack", "rack_after"):
            src = r.get(label)
            if not isinstance(src, dict):
                continue
            subset = {k: v for k, v in src.items() if k not in keys or k in chosen}
            if "macros" in chosen and "macros" not in src:
                values = src.get("macro_values", {})
                subset["macros"] = {
                    k: dict(v, **({"normalized": values[k]} if k in values else {}))
                    for k, v in src.get("graph", {}).items()
                    if k.startswith("macro:")
                }
            if "arp" in chosen and "arp" not in src:
                subset["arp"] = {k: v["arp"] for k, v in src.get("graph", {}).items() if "arp" in v}
            if src.get("scope")=="nexus_internal" and "arp" in chosen and src.get("graph_summary"):
                subset["graph_summary"]=src["graph_summary"]
            r[label] = subset
        compact = True
    if not compact:
        return
    if "available_racks" in r and "available_racks" not in (fields or []):
        r["rack_count"] = len(r.pop("available_racks"))
    if edit.get("destination"):
        changes = {}
        if wire and not edit.get("named_variant") and edit.get("origin") != edit.get("destination"):
            r["snapshot_note"] = (
                "Names identify complete paired snapshots within one scene. Only changed labels are listed. Unlabelled settings are not decoded."
            )
        if "graph" in before and "graph" in edit:
            delta = _graph_delta(before["graph"], edit["graph"])
            if delta:
                changes["nodes"] = delta
        if before.get("layout_known") and edit.get("layout_known"):
            old, new = map(_by_group, (before.get("fx"), edit.get("fx")))
            changed = {
                k: dict(before=old.get(k, []), after=new.get(k, []))
                for k in dict.fromkeys([*old, *new])
                if old.get(k, []) != new.get(k, [])
            }
            if changed:
                changes["fx"] = changed
        r["edit"] = {k: v for k, v in edit.items() if k not in ("fx", "graph", "graph_summary")}
        if changes:
            r["edit"]["label_changes"] = changes
        if wire:
            w = dict(wire)
            if not removed:
                w.pop("removed_groups", None)
            if not w.get("added_groups"):
                w.pop("added_groups", None)
            r["edit"]["wire"] = w
    for key in ("rack", "rack_after"):
        data = r.get(key)
        if not isinstance(data, dict):
            continue
        if chosen or action in ("inspect", "params", "capabilities", "compare"):
            data = dict(data)
            # The original active pattern is already present in graph; keep effective ownership.
            context = data.get("graph_summary")
            if context and data.get("graph"):
                data["graph_summary"] = dict(
                    context,
                    layers={
                        label: dict(
                            independent_arp=layer.get("independent_arp"),
                            main_override=layer.get("main_override"),
                            source=(layer.get("effective_arp") or {}).get("source"),
                        )
                        for label, layer in context.get("layers", {}).items()
                    },
                )
            r[key] = data
        elif data.get("match") and (edit.get("destination") or r.get("next") or action == "editor"):
            r[key] = {
                k: v for k, v in data.items() if k not in ("fx", "graph", "graph_summary", "routes", "basis")
            }
    if r.get("reload", {}).get("same_state") is True and not r["reload"].get("sdk", {}).get(
        "missed_parameter_flushes"
    ):
        r["reload"] = {
            k: v for k, v in r["reload"].items() if k not in ("sdk", "summary", "state", "differences")
        }


def select(state, fields):
    """Preserve top-level keys, allow modules.Env0, also fx.0 or params containing dots."""
    out = {}
    for field in fields:
        if not isinstance(field, str):
            raise ValueError("Use field names or dotted paths, for example modules.Env0")
        if field in state:
            out[field] = state[field]
            continue
        path, token = field, []
        cur = state
        while True:
            if isinstance(cur, dict) and path in cur:
                cur = cur[path]
                token.append(path)
                break
            name, sep, path = path.partition(".")
            if isinstance(cur, list) and name.isdecimal() and int(name) < len(cur):
                cur = cur[int(name)]
            elif isinstance(cur, dict) and name in cur:
                cur = cur[name]
            else:
                token = []
                break
            token.append(name)
            if not sep:
                break
        obj = out
        for i, name in enumerate(token):
            if name in obj and not isinstance(obj[name], dict):
                break
            if i == len(token) - 1:
                from copy import deepcopy

                obj[name] = deepcopy(cur)
            elif name in obj and obj[name] is state.get(name):
                break
            else:
                obj = obj.setdefault(name, {})
    return out
