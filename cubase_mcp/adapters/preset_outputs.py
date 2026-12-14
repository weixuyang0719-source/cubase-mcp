"""Resolve a saved internal bus by native menus; no global search or assignments to older tracks."""
from ..core.routing import read_routing, set_routing_destination
from .track_preset_inventory import _label, _text, compare


def _ids(menu, name):
    if menu.get("menu") != "complete":
        return None
    choices = [x for x in menu["choices"] if _label(x["name"], name)]
    tokens = {x["destination_id"].rsplit("/", 1)[-1] for x in choices}
    if len(tokens) != len(choices) or "0" in tokens or not all(t.isdecimal() for t in tokens):
        return None
    return tokens


def identify(source, target_menu, target, count):
    # In Cubase the output menu of a group omits itself. Never infer a destination
    # from enumeration order or the serial of a mixer strip.
    choices = _ids(source, target["name"])
    if not choices or len(choices) != count:
        return None
    if count == 1:
        return next(iter(choices))
    other = _ids(target_menu or {}, target["name"])
    if other is None or len(other) != count - 1 or not other < choices:
        return None
    return next(iter(choices - other))


def internal_outputs(session, project, inv, row, preview, checkpoint, previous=(), *, create=False):
    """Only fill missing internal edges after a guarded creation with a complete inventory.
    Inspect can disambiguate duplicate names but never writes routing.
    """
    if not row.get("issues") or any(not i.endswith((":internal_output_unverified", ":ambiguous_bus_identity"))
                                   for i in row["issues"]):
        return
    linked = {c["preset_index"]: c for c in row["channels"] if "preset_index" in c}
    specs = {e["index"]: e for e in preview["tracks"]}
    owners = {}
    targets = {}
    plan = []
    bound = {}
    for i, src in linked.items():
        dest = specs[i].get("output") or {}
        if dest.get("scope") != "internal":
            continue
        idx = dest.get("track_index")
        group = linked.get(idx)
        if (not group or group["role"] not in ("GroupChannel", "FxChannel") or
                not group.get("name") or group["id"] == src["id"] or not src.get("output")):
            return
        namesakes = [c for c in inv.channels.values() if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                     and _text(c["name"]) == _text(group["name"])]
        n = len(namesakes)
        if any(c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
               and _text(c["name"]) != _text(group["name"])
               and (_label(c["name"], group["name"]) or _label(group["name"], c["name"]))
               for c in inv.channels.values()):
            return
        if n == 1 and _label(src["output"]["name"], group["name"]):
            continue
        if not create and not _label(src["output"]["name"], group["name"]):
            return
        if n > 1 and idx not in owners:
            owners[idx] = read_routing(session, project, group["id"], "output",
                                       prepare_choices=create, checkpoint=checkpoint)
            if owners[idx]["current"] != group.get("output"):
                row["routing_note"] = "Group routing changed while resolving its destination."
                return
        menu = read_routing(session, project, src["id"], "output", prepare_choices=create, checkpoint=checkpoint)
        if menu["current"] != src["output"]:
            row["routing_note"] = "Source changed before preset routing. No route assigned."
            return
        token = identify(menu, owners.get(idx), group, n)
        if (not token or token in previous or targets.setdefault(idx, token) != token or
                bound.setdefault(token, group["id"]) != group["id"]):
            row["routing_note"] = "No unique new bus in complete source and group menus."
            return
        target_id = f"{menu['route_id']}/outputBus/{token}"
        if src["output"]["id"] == target_id:
            continue
        # D91 live: Cubase connects every layer to the physical output of the
        # group on import. Never overwrite an unrelated group, send or changed source.
        current = src["output"]
        fallback_channels = [c for c in inv.channels.values() if
                             c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                             and _text(current["name"]) == _text(c["name"])]
        same_name = [x for x in menu["choices"] if _text(current["name"]) == _text(x["name"])]
        fallback = (len(fallback_channels) == 1 and fallback_channels[0]["role"] == "OutputChannel"
                    and len(same_name) == 1 and same_name[0]["destination_id"] == current["id"]
                    and not same_name[0].get("groups"))
        if not create or not (fallback or current["id"].endswith("/outputBus/0")):
            return
        picks = [x for x in menu["choices"] if x["destination_id"] == target_id]
        if len(picks) != 1 or src["id"] not in row["channel_ids"] or group["id"] not in row["channel_ids"]:
            return
        plan.append((src, group, menu, picks[0]))
    if not bound:
        return
    if plan:
        moves = row["restored_internal_outputs"] = []
        for src, group, menu, choice in plan:
            prior = src["output"]
            result = set_routing_destination(session, project, menu["route_id"], prior["id"],
                                             choice["id"], checkpoint=checkpoint)
            moves.append(dict(source=src["id"], group=group["id"], **result))
            if (result["status"] not in ("applied", "no_change") or
                    (result.get("current") or {}).get("id") != choice["destination_id"]):
                row["routing_note"] = "Routing stopped. Check individual receipts before further editing."
                if result["status"] == "unknown":
                    row["outcome"] = "unknown"
                return
            src["output"] = result["current"]
    row["issues"], row["internal_destinations"] = compare(preview, row["channels"], inv.channels.values(),
                                                           row["tracks"], previous, bound)
