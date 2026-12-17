"""Read NEXUS's actual controls on the same isolated instance as an edit."""

from . import synth_nexus_fx as fx
from . import synth_nexus_graph as graph
from . import synth_nexus_matrix as matrix
from . import synth_nexus_routing as routing
from . import synth_nexus_voice as voice
from .synth_nexus_controls import name, present, titled

FIELDS = {
    "graph",
    "routes",
    "graph_summary",
    "fx",
    "fx_params",
    "arp",
    "arp_presets",
    "arp_choices",
    "macros",
    "macro_values",
    "matrix",
    "voices",
    "oscillators",
    "layers",
    "nodes",
    "fx_groups",
    "matrix_sources",
    "matrix_targets",
    "matrix_curves",
}


def requested(job):
    return {
        k if k.startswith("matrix_targets.") else k.split(".", 1)[0]
        for k in job.get("fields", ())
        if k.split(".", 1)[0] in FIELDS
    }


def wants(job):
    if requested(job) or job.get("trace"):
        return True
    if job.get("action", "inspect") != "inspect":
        return False
    return (
        "fields" not in job
        and not any(
            k in job for k in ("display_query", "rack_query", "rack_compare", "parameters", "references")
        )
        and job.get("options") != "panel"
    )


def _nodes(c):
    c.page("routing")
    out = {}
    for key, card in c.cards().items():
        item = out[key] = {"kind": key.partition(":")[0]}
        for row in c.under(card):
            tag = name(row)
            if row.get("kind") == 50025 and titled(tag)[0] is not None:
                item["name"] = titled(tag)[1]
            if tag in ("pan", "vol", "mute", "solo", "bypass") and ("toggle" in row or "range" in row):
                item[{"vol": "volume"}.get(tag, tag)] = present(row)
        if key == "main":
            item.update(to=["out"])
        if key.startswith("group:"):
            item.update(to=["main"])
    return out


def _voice(c, key):
    routing._slot(c, key)
    row = {}
    if key.startswith("osc:"):
        row["type"] = name(routing._type(c)).removesuffix(" *mode")
        for r in c.rows:
            if name(r).endswith(" *wave") and ".oscFrame." in r.get("aid", ""):
                row["wave"] = name(r).removesuffix(" *wave")
        if button := routing._sound(c):
            c.invoke(button)
            row["sample"] = routing._selected_sample(c)
            routing._close_samples(c)
    else:
        mute = c.one("mute", include=".layFrame.", optional=True)
        if mute is not None and "toggle" in mute:
            row["mute"] = present(mute)
    row["params"] = voice.voice_snapshot(c, key)
    return row


def _matrix(c, fields, report, nodes):
    values = matrix.macro_rows(c)
    report["macro_values"] = {k: v["normalized"] for k, v in values.items()}
    if fields == {"macro_values"}:
        return
    links = matrix.inventory(c)
    for key, v in values.items():
        rows = [x for x in links if x["source"] == key]
        item = dict(kind="macro", **v)
        item["bindings"] = {
            x["target"]: {k: t for k, t in x.items() if k not in ("target", "source")} for x in rows
        }
        if len(item["bindings"]) != len(rows):
            item["rows"] = rows  # duplicates remain explicit; never collapse distinct assignments.
            item.pop("bindings")
        nodes[key] = item
    report["matrix"] = links
    report["macros"] = {k: nodes[k] for k in values}


def observe(c, fields, *, trace=None, brief=False):
    wanted = set(fields)
    default = not wanted and not trace
    if default:
        wanted.update(("nodes", "fx", "arp", "macros", "matrix"))
    if trace:
        wanted.update(("fx", "matrix", "macros"))
    report = {"scope": "nexus_internal", "basis": "plugin_controls_on_copy", "plugin_version": c.view.version}
    full = "graph" in wanted
    needs_graph = full or bool({"routes", "graph_summary"} & wanted)
    needs_nodes = needs_graph or bool(
        {"fx", "fx_params", "nodes", "arp", "fx_groups", "voices", "oscillators", "layers"} & wanted
    )
    nodes = _nodes(c) if needs_nodes else {}
    if "fx_groups" in wanted:
        report["fx_groups"] = {k: v for k, v in nodes.items() if k == "main" or k.startswith("group:")}
    if full or {"fx", "fx_params"} & wanted:
        records = []
        for key in nodes:
            if key == "main" or key.startswith("group:"):
                records.extend(
                    fx.refs(c, key, "fx_params" in wanted or ("fx" in wanted and not brief and not default))
                )
        report.update(fx=records, layout_known=True)
    if "arp" in wanted or "graph_summary" in wanted or full:
        for k, v in nodes.items():
            if k == "main" or k.startswith("layer:"):
                v["arp"] = voice.arp_info(c, k)
        report["arp"] = {k: v["arp"] for k, v in nodes.items() if "arp" in v}
    if "arp_choices" in wanted:
        report["arp_choices"] = voice.arp_choices(c)
    if "arp_presets" in wanted:
        report["arp_presets"] = voice.preset_names(c)
    if needs_graph:
        links = routing.read_connections(c)
        for k, dst in links.items():
            nodes[k]["to"] = dst
        report["routes"] = links
    if needs_graph or "arp" in wanted:
        report["graph_summary"] = graph.summary(nodes)
        if not needs_graph:
            report["graph_summary"].pop("branches")
            report["graph_summary"].pop("merges")
    if {"voices", "oscillators", "layers"} & wanted:
        for k, v in nodes.items():
            if k.startswith(("osc:", "layer:")):
                key = "layers" if k.startswith("layer:") else "oscillators"
                if "voices" in wanted or key in wanted:
                    info = {**v, **_voice(c, k)}
                    if key in wanted:
                        report.setdefault(key, {})[k] = info
                    if "voices" in wanted:
                        report.setdefault("voices", {})[k] = info
    if full or trace or {"matrix", "macro_values", "macros"} & wanted:
        _matrix(c, wanted, report, nodes)
    if any(s.startswith("matrix_") for s in wanted):
        report.update(matrix.catalogue(c, wanted))
    if full:
        report.update(graph=nodes, graph_status="native_controls")
    if "nodes" in wanted:
        report["nodes"] = {k: v for k, v in nodes.items() if not k.startswith("macro:")}
    return report
