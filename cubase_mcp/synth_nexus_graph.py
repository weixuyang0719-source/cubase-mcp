"""Optional operator labels for a Nexus sound. No plug-in, file, or host operations.

Any named node may branch, merge, or carry an ordered rack. An unlabelled
field is unknown, not an empty list, a disabled control or a guessed route.
"""

from copy import deepcopy
import json
import re


class AmbiguousState(ValueError):
    """Keep conflicting names for the library maintainer, with a task-specific public reason."""

    def __init__(self, reason, labels, *, rejected_step=None):
        self.reason = reason
        self.labels = tuple(labels)
        self.rejected_step = rejected_step
        detail = f" Conflicting labels: {', '.join(self.labels)}"
        if rejected_step:
            detail += f" Rejected implicit {rejected_step}."
        super().__init__(reason + detail)


def _text(value):
    if not isinstance(value, str) or not value.strip():
        raise ValueError("Use a nonempty node or effect name")
    return value.strip()


def node(value):
    """Canonicalize common bus spellings, retaining the operator's numbering and names."""
    text = _text(value)
    if text.casefold() in ("main", "main fx"):
        return "main"
    if text.casefold() in ("out", "output"):
        return "out"
    match = re.fullmatch(r"(osc|layer|group|fx|macro)(?:(?:\s*:\s*|\s+)(.+)|\s*(\d+))", text, re.I)
    if match:
        return match[1].lower() + ":" + (match[2] or match[3]).strip()
    return text


def _kind(key, spec):
    return str(spec.get("kind") or key.partition(":")[0]).casefold()


def _target(edge):
    return edge["node"] if isinstance(edge, dict) else edge


def _edge(value):
    if isinstance(value, dict):
        name = node(value.get("node"))
        return dict(value, node=name) if len(value) > 1 else name
    return node(value)


def _arp(value):
    if type(value) is bool:
        return {"enabled": value}
    if isinstance(value, str):
        if value.strip().casefold() in ("on", "off"):
            return {"enabled": value.strip().casefold() == "on"}
        return {"pattern": _text(value)}
    if not isinstance(value, dict) or (
        "enabled" in value and value["enabled"] is not None and type(value["enabled"]) is not bool
    ):
        raise ValueError("Use arp=true, false, or a mapping with optional enabled, rate and pattern")
    return dict(value)


def _effect(value):
    if isinstance(value, str):
        return {"type": _text(value)}
    if not isinstance(value, dict) or not value:
        raise ValueError("Use a module name or a mapping of known instance labels")
    # Omission is meaningful. Never infer a repeated instance, power or parameter value.
    item = dict(value)
    for key in ("type", "ref"):
        if key in item:
            item[key] = _text(item[key])
    return item


def _list(value):
    return value if isinstance(value, list) else [value]


def normalize(graph, *, query=False):
    if graph is None:
        return {}
    if not isinstance(graph, dict):
        raise ValueError("Use graph={node: {to, arp, fx, ...}}")
    out = {}
    for name, raw in graph.items():
        label = node(name)
        if label in out:
            raise ValueError(f"Use one spelling for graph node {label!r}")
        if raw is None and not query:
            continue
        if isinstance(raw, (str, list)):
            raw = {"to": raw}
        if not isinstance(raw, dict):
            raise ValueError(f"Use an object of observed fields for {label}")
        spec = out[label] = {}
        for k, v in raw.items():
            if v is None:
                if query:
                    raise ValueError(f"Specify {label}.{k} or omit it from the query")
                continue
            if k == "to" or query and k == "only_to":
                edges = [_edge(e) for e in _list(v)]
                v = sorted(
                    edges, key=lambda t: (_target(t), json.dumps(t, sort_keys=True, ensure_ascii=False))
                )
            elif k == "arp" or query and k == "effective_arp":
                v = _arp(v)
                if query and "source" in v:
                    v["source"] = node(v["source"])
            elif k == "fx" or query and k == "has_fx":
                v = [_effect(z) for z in _list(v)]
            elif query and k in ("path", "from", "reaches"):
                v = [node(z) for z in _list(v)]
                if k in ("path", "reaches") and not v:
                    raise ValueError(f"Choose a destination in {label}.{k}")
            elif query and k in ("independent_arp", "parallel"):
                if type(v) is not bool:
                    raise ValueError(f"{label}.{k} is a boolean query")
            spec[k] = deepcopy(v)
    return out


def _incoming(graph):
    edges = {}
    for label, row in graph.items():
        for edge in row.get("to", []):
            edges.setdefault(_target(edge), set()).add(label)
    return {k: sorted(v) for k, v in edges.items()}


def _layer_arp(main, label, local):
    switch = main.get("enabled")
    if switch is True:
        return dict(effective_arp=dict(main, source="main"), independent_arp=False, main_override=True)
    if switch is False:
        return dict(
            effective_arp=dict(local, source=label),
            independent_arp=local.get("enabled"),
            main_override=False,
        )
    return dict(
        effective_arp=None,
        independent_arp=False if local.get("enabled") is False else None,
        main_override=None,
        reason="main_arp_switch_unlabelled",
    )


def summary(graph, incoming=None):
    if incoming is None:
        incoming = _incoming(graph)
    layers = {}
    splits = {}
    main = graph.get("main", {}).get("arp", {})
    for label in sorted(graph.keys() | incoming.keys()):
        row = graph.get(label, {})
        names = sorted({_target(e) for e in row.get("to", [])})
        if len(names) > 1:
            splits[label] = names
        if _kind(label, row) == "layer":
            layers[label] = _layer_arp(main, label, row.get("arp", {}))
    return dict(branches=splits, merges={k: v for k, v in incoming.items() if len(v) > 1}, layers=layers)


def describe(row):
    graph = row.get("graph")
    if not graph:
        return {"graph_status": "unlabelled"}
    return dict(
        graph=graph, graph_status="operator_labels", graph_verified=False, graph_summary=summary(graph)
    )


def _all(results):
    """Three-valued conjunction. A known contradiction takes precedence over missing labels."""
    state = True
    for x in results:
        if x is False:
            return False
        if x is None:
            state = None
    return state


def _matches(actual, want):
    if actual is None:
        return None
    if isinstance(want, dict):
        return isinstance(actual, dict) and _all(
            actual[k].casefold() == v.casefold()
            if k in ("type", "kind") and isinstance(actual.get(k), str) and isinstance(v, str)
            else _matches(actual.get(k), v)
            for k, v in want.items()
        )
    if isinstance(want, list):
        return (
            isinstance(actual, list)
            and len(actual) == len(want)
            and _all(_matches(a, b) for a, b in zip(actual, want, strict=True))
        )
    if isinstance(want, bool) != isinstance(actual, bool):
        return False
    return actual == want


def _contains(items, requested):
    """Distinct matches for repeated modules/parallel sends, even if a broad selector comes first."""
    if items is None:
        return None
    if not requested:
        return not items
    if len(requested) > len(items):
        return False
    tests = [[_matches(value, key) for value in items] for key in requested]

    def covers(allow_unknown):
        owners = {}

        def attach(i, visited):
            for j, state in enumerate(tests[i]):
                if j in visited or state is False or (state is None and not allow_unknown):
                    continue
                visited.add(j)
                if j not in owners or attach(owners[j], visited):
                    owners[j] = i
                    return True
            return False

        return all(attach(i, set()) for i in range(len(tests)))

    if covers(False):
        return True
    return None if covers(True) else False


def _reachable(graph, start, dest):
    todo = [start]
    seen = set()
    unknown = False
    while todo:
        label = todo.pop()
        if label in seen:
            continue
        seen.add(label)
        outgoing = graph.get(label, {}).get("to")
        if outgoing is None:
            unknown = True
            continue
        for edge in outgoing:
            name = _target(edge)
            if name == dest:
                return True
            todo.append(name)
    return None if unknown else False


def _check(graph, incoming, layers, label, k, want):
    spec = graph.get(label, {})
    edges = spec.get("to")
    if k in ("to", "only_to"):
        if k == "only_to" and edges is not None and len(want) != len(edges):
            return False

        def entry(v):
            return v if isinstance(v, dict) else {"node": v}

        return _contains([entry(v) for v in edges] if edges is not None else None, [entry(v) for v in want])
    if k == "from":
        # Missing inbound labels never prove that an unobserved sender is silent.
        return _all(_check(graph, incoming, layers, n, "to", [label]) for n in want) if want else None
    if k == "path":
        return _all(
            _check(graph, incoming, layers, a, "to", [b])
            for a, b in zip([label, *want[:-1]], want, strict=True)
        )
    if k == "reaches":
        return _all(_reachable(graph, label, n) for n in want)
    if k == "parallel":
        return None if edges is None else (len({_target(v) for v in edges}) > 1) == want
    if k == "has_fx":
        return _contains(spec.get("fx"), want)
    if k in ("effective_arp", "independent_arp"):
        return _matches(layers.get(label, {}).get(k), want)
    return _matches(spec, {k: want})


def _observations(row):
    """Older banks can establish an FX order on a named bus, not any signal or ARP route."""
    graph = dict(row.get("graph") or {})
    if row.get("layout_known"):
        chains = {}
        for fx in row.get("fx", []):
            name = node(fx["group"])
            chains.setdefault(name, []).append({k: v for k, v in fx.items() if k != "group"})
        if not row.get("fx"):
            chains["main"] = []
        for label, chain in chains.items():
            if "fx" not in graph.get(label, {}):
                graph[label] = dict(graph.get(label, {}), fx=chain)
    return graph


def check(row, query):
    graph = _observations(row)
    incoming = _incoming(graph)
    layer_map = summary(graph, incoming)["layers"]
    result = []
    for label, fields in query.items():
        if label not in graph and label not in incoming:
            result.append(None)
        for key, want in fields.items():
            result.append(_check(graph, incoming, layer_map, label, key, want))
    return _all(result)


def _deltas(before, after, path):
    if isinstance(before, dict) and isinstance(after, dict):
        for k in sorted(before.keys() | after.keys()):
            yield from _deltas(before.get(k), after.get(k), [*path, k])
    elif before != after or type(before) is not type(after):
        yield dict(
            path=path,
            before=before,
            after=after,
            status="unlabelled_before"
            if before is None
            else "unlabelled_after"
            if after is None
            else "changed_label",
        )


def compare(first, other):
    def observed(row):
        return {key: row.get(key) for key in ("graph", "fx", "scene", "routes")}

    result = dict(
        origin=first["name"],
        destination=other["name"],
        same_state=first["id"] == other["id"],
        label_changes=list(_deltas(observed(first), observed(other), [])),
    )
    a, b = (summary(r.get("graph") or {})["layers"] for r in (first, other))
    arp = [
        dict(layer=key, before=a.get(key), after=b.get(key))
        for key in sorted(a.keys() | b.keys())
        if a.get(key) != b.get(key)
    ]
    if arp:
        result["arp_effect_changes"] = arp
    return result


def steps(query):
    """Describe the requested work. No edits and no guessed control positions."""
    out = []
    if any(r.get("independent_arp") is True for r in query.values()):
        out.append(
            dict(
                node="main",
                task="Check Main ARP first. Independent layer arpeggiators require Main ARP off.",
            )
        )
    for label, spec in query.items():
        route = {
            k: v for k, v in spec.items() if k in ("to", "only_to", "from", "path", "reaches", "parallel")
        }
        arp = {k: v for k, v in spec.items() if k in ("arp", "effective_arp", "independent_arp")}
        fx = {k: v for k, v in spec.items() if k in ("fx", "has_fx")}
        other = {k: v for k, v in spec.items() if k not in route and k not in arp and k not in fx}
        if route:
            out.append(
                dict(node=label, task="Check and connect the indicated branches in Routing.", want=route)
            )
        if arp:
            out.append(dict(node=label, task="Compare the local ARP with the Main ARP override.", want=arp))
        if fx:
            out.append(
                dict(
                    node=label, task="Adjust the FX chain on this bus, preserving the other buses.", want=fx
                )
            )
        if other:
            out.append(dict(node=label, task="Set the requested controls on this instance.", want=other))
    out.append(dict(task="Capture a new editor_result take. Save it under a new bank name if useful."))
    return out


def _ask_editor(bank, j, origin):
    # Only suggest opening an isolated editor. Do not manufacture an apply command.
    if j.get("editor_session"):
        return {
            "next": {
                "action": "editor",
                "editor_session": j["editor_session"],
                "editor_take": j.get("editor_take", "final"),
            }
        }
    if j.get("source"):
        return {"next": {"action": "editor", "source": str(j["source"])}}
    if j.get("track") is not None:
        return {
            "next": {"action": "editor", **{k: j[k] for k in ("track", "plugin_id") if j.get(k) is not None}}
        }
    if origin is not None:
        return {"next": {"action": "editor", "source": str(bank.local_path(origin))}}
    # A missing query hit is not permission to choose a different starting sound.
    return {"needs_source": True}


def _summary(row):
    state = dict(
        name=row["name"],
        layout_known=row["layout_known"],
        graph_status="operator_labels" if row.get("graph") else "unlabelled",
    )
    if row.get("scene") is not None:
        state["scene"] = row["scene"]
    return state


def _comparison(bank, names, origin):
    if names is True:
        candidates = bank.variants
    elif isinstance(names, list) and names:
        candidates = [bank._named(_text(name)) for name in names]
    elif isinstance(names, str):
        candidates = [bank._named(_text(names))]
    else:
        raise ValueError("Use rack_compare=['before', 'after', ...] or rack_compare=true")
    if origin is None:
        origin = candidates[0]
    return origin, [compare(origin, other) for other in candidates if other["name"] != origin["name"]]


def report(bank, j, raw=None):
    """Shared read-only lookup for action=bank and inspect on a current sound."""
    result = dict(
        status="ok",
        route="nexus_bank_labels",
        scope="full_preset_variant",
        basis="operator labels",
        plugin_verified=False,
        executed=False,
        cubase_changed=False,
        bank=bank.manifest["name"],
    )
    origin = None
    if j.get("rack_from") is not None:
        origin = bank._named(_text(j["rack_from"]))
    elif raw is not None:
        current = bank.inspect(raw)
        if current.get("name"):
            origin = bank._named(current["name"])
        elif current.get("ambiguous"):
            result["origin_choices"] = current["names"]
        else:
            result["origin_status"] = "no_exact_snapshot"
    if j.get("rack_compare") is not None and j.get("rack_compare") is not False:
        baseline, result["comparisons"] = _comparison(bank, j["rack_compare"], origin)
        if origin is None and "rack_query" in j:
            # Comparing sounds does not select a source for a new edit or scope the query.
            result["comparison_base"] = baseline["name"]
        else:
            origin = baseline
    if origin is not None:
        result.update(
            origin=origin["name"],
            origin_labels={
                **_summary(origin),
                **describe(origin),
                **{k: origin[k] for k in ("routes", "fx") if k in origin},
            },
        )
    if "rack_query" not in j:
        if "comparisons" not in result:
            result["snapshots"] = [_summary(row) for row in bank.variants]
        return result
    query = normalize(j["rack_query"], query=True)
    if not query:
        raise ValueError("Use rack_query={node: {to, arp, fx, ...}} or omit it to list the snapshots")
    scene = j.get("scene", (origin or {}).get("scene"))
    if scene is not None:
        result["scene"] = scene
    hit, uncertain, cross = [], [], []
    ids = {}
    for row in bank.variants:
        status = check(row, query)
        if status is False:
            continue
        if scene is not None and scene != row.get("scene"):
            if status:
                cross.append(_summary(row))
            continue
        if status is None:
            uncertain.append(row["name"])
            continue
        key = (
            row["id"],
            json.dumps(
                [row.get(k) for k in ("graph", "routes", "scene", "fx")], sort_keys=True, ensure_ascii=False
            ),
        )
        if key in ids:
            ids[key].setdefault("aliases", []).append(row["name"])
            continue
        found = dict(_summary(row), selection={"op": "variant", "name": row["name"]})
        if origin is not None:
            delta = compare(origin, row)
            found.update({k: v for k, v in delta.items() if k not in ("origin", "destination")})
        if row.get("graph"):
            found["graph_summary"] = summary(row["graph"])
        if row.get("layout_known") and any(
            k in ("fx", "has_fx") and "fx" not in (row.get("graph") or {}).get(label, {})
            for label, keys in query.items()
            for k in keys
        ):
            found["fx_basis"] = "operator_rack_labels"
        ids[key] = found
        hit.append(found)
    result.update(
        matches=hit, scope_notice="Each name recalls the entire sound. Labels cannot rule out other changes."
    )
    if uncertain:
        result["unconfirmed"] = uncertain
    if cross:
        result["other_scenes"] = cross
    if hit:
        result["match_status"] = "matched" if len(hit) == 1 else "ambiguous"
        if len(hit) > 1:
            result["choices"] = [v["name"] for v in hit]
    else:
        result.update(
            match_status="unconfirmed" if uncertain else "no_match",
            **_ask_editor(bank, j, origin),
        )
        if "next" in result:
            result["editor_steps"] = steps(query)
    return result


def local_change(first, other):
    """Prevent implicit full-sound swaps through the legacy FX-only shortcut.

    A named variant is always available. A change mirrored by matching
    group-local FX labels does not in itself change the surrounding graph.
    """
    old, new = first.get("graph", {}), other.get("graph", {})
    if not old and not new:
        return True
    if first.get("routes") != other.get("routes") or old.keys() != new.keys():
        return False
    for label, start in old.items():
        end = new[label]
        if start == end:
            continue
        if {k: v for k, v in start.items() if k != "fx"} != {k: v for k, v in end.items() if k != "fx"}:
            return False
        a = [fx for fx in first["fx"] if node(fx["group"]) == label]
        b = [fx for fx in other["fx"] if node(fx["group"]) == label]
        if a == b or any(
            "fx" not in x or _matches(chain, x["fx"]) is not True for x, chain in ((start, a), (end, b))
        ):
            return False
    return True
