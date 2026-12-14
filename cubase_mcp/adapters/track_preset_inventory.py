"""Read the effect of one native track-preset load. No setters or track-name selection."""
from dataclasses import dataclass
import re

from ..core.instruments import read_instrument_slots
from ..core.mailbox import BridgeError
from ..core.mixer import read_mixer_state
from ..core.plugins import read_insert_slots
from ..core.routing import read_routing
from .track_ops import resolve_track_mixer_channel_id

_ROLES = {"instrument": "Synth", "audio": "AudioChannel", "group": "GroupChannel",
          "fx": "FxChannel", "sampler": "SamplerChannel"}


@dataclass
class Inventory:
    tracks: dict
    channels: dict
    mixer: dict

    def delta(self, earlier):
        lost = (earlier.tracks.keys() - self.tracks.keys()) | (earlier.channels.keys() - self.channels.keys())
        return {"track_ids": [i for i in self.tracks if i not in earlier.tracks],
                "channel_ids": [i for i in self.channels if i not in earlier.channels],
                "missing_prior_ids": sorted(lost)}


def snapshot(studio, session, project):
    rows = studio._overview_track_rows(session, project, True)
    links = rows.get("overview_mixer_links") or {}
    if not isinstance(rows.get("tree"), list) or rows.get("tree_truncated") or rows.get("tree_complete") is False:
        raise BridgeError("Track list incomplete. Unable to establish the track-preset inventory.")
    tracks = {}
    for node in rows["tree"]:
        if not node.get("formal_track_compatible"):
            continue
        ref = node.get("event_ref")
        key = f"{project.id}.{ref}"
        if not ref or key in tracks:
            raise BridgeError("Missing or ambiguous project track identity.")
        tracks[key] = dict(id=key, ref=ref, kind=node.get("native_class_family"), name=node.get("name"),
                           channel_id=f"{project.id}.{links[ref]}" if links.get(ref) else None)
    mixer = read_mixer_state(session, project)
    if not mixer["complete"]:
        raise BridgeError("Mixer list incomplete. Unable to establish the track-preset inventory.")
    return Inventory(tracks, {row["id"]: row for row in mixer["channels"]}, mixer)


def _text(name):
    return (name or "").strip().casefold()


def _label(name, target):
    # Match the complete destination label, including a possible localized bus prefix.
    name, target = _text(name), _text(target)
    prefix, sep, suffix = name.partition(" - ")
    return bool(target and (name == target or (sep and suffix == target and prefix in
                {"编组", "组", "效果", "输出", "group", "groups", "fx", "fx channels", "outputs"})))


def _association_rank(expected, channel):
    if channel["role"] != _ROLES.get(expected["kind"]):
        return 0
    name, observed = _text(expected.get("name")), _text(channel.get("name"))
    if name and observed == name:
        return 3
    if name and re.fullmatch(re.escape(name) + r"\s+\(\d+\)", observed):
        return 2
    cid = expected.get("instrument_class_id")
    actual = (channel.get("instrument") or {}).get("class_id")
    # Match a renamed instrument only by a unique class and insert signature.
    if (cid and _text(cid) == _text(actual) and channel.get("inserts_complete") and
            [(x["slot"], _text(x.get("name"))) for x in expected.get("inserts", [])] ==
            [(x["slot"], _text(x.get("name"))) for x in channel["inserts"]]):
        return 1
    return 0


def _associate(expected, observed):
    # One-to-one within the new IDs. Never consume an ambiguous same-class pair in list order.
    linked = {}
    used = set()
    for rank in (3, 2, 1):
        edges = [(e["index"], c["id"]) for e in expected if e["index"] not in linked for c in observed
                 if c["id"] not in used and _association_rank(e, c) == rank]
        for index, cid in edges:
            if sum(a == index or b == cid for a, b in edges) == 1:
                linked[index] = next(c for c in observed if c["id"] == cid)
                used.add(cid)
    return linked


def compare(preview, channels, all_channels, tracks, previous_targets=(), native_bindings=None):
    """Return structural evidence separately from opaque DSP data and global bus identity."""
    issues, observed_targets = [], {}
    expected = preview.get("tracks", [])
    if not expected:
        return ["preset_structure_unavailable"], {}
    linked = _associate(expected, channels)
    unlinked = [e for e in expected if e["kind"] not in _ROLES]
    parts = [t for t in tracks if "folder" not in (t["kind"] or "").casefold()]
    if len(parts) != len(expected):
        issues.append("track_count_mismatch")
    if len(channels) != len(expected) - len(unlinked):
        issues.append("channel_count_mismatch")
    for exp in expected:
        i = exp["index"]
        row = linked.get(i)
        if not row:
            issues.append(f"{i}:channel_unverified")
            continue
        row["preset_index"] = i
        if not row.get("track_id"):
            issues.append(f"{i}:track_link_unverified")
        if exp.get("instrument") or exp.get("instrument_class_id"):
            actual = row.get("instrument") or {}
            cid = exp.get("instrument_class_id")
            matches = (_text(actual.get("class_id")) == _text(cid) if cid and actual.get("class_id")
                       else bool(exp.get("instrument")) and _text(actual.get("name")) == _text(exp["instrument"]))
            if actual.get("state") != "loaded" or not matches:
                issues.append(f"{i}:instrument_mismatch")
        slots = {s["slot"]: _text(s.get("name")) for s in row["inserts"]}
        wanted = {s["slot"]: _text(s.get("name")) for s in exp.get("inserts", [])}
        if not row["inserts_complete"] or slots != wanted or not all(slots.values()):
            issues.append(f"{i}:insert_chain_unverified")
        dest = exp.get("output")
        if not dest:
            continue
        current = row.get("output") or {}
        target = dest.get("track_index")
        target_row = linked.get(target)
        name = current.get("name")
        if dest["scope"] == "external":
            if not _label(name, dest.get("name")):
                issues.append(f"{i}:external_output_mismatch")
            elif sum(1 for c in all_channels if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                     and (_label(name, c["name"]) or _text(c["name"]) == _text(dest.get("name")))) > 1:
                issues.append(f"{i}:external_output_ambiguous")
            continue
        if not target_row or not _label(name, target_row["name"]):
            issues.append(f"{i}:internal_output_unverified")
            continue
        matches = [c for c in all_channels if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                   and _label(name, c["name"])]
        # Destination IDs are source-scoped. Compare the native outputBus value across sources
        # in this project only. Never equate that value to a mixer serial or preset-file UID.
        token = re.search(r"/outputBus/([1-9][0-9]*)$", current.get("id") or "")
        if not token:
            issues.append(f"{i}:destination_id_missing")
            continue
        key = token[1]
        if key in previous_targets or key in observed_targets and observed_targets[key] != target_row["id"]:
            issues.append(f"{i}:destination_reused_by_another_group")
            continue
        if key not in observed_targets and target_row["id"] in observed_targets.values():
            issues.append(f"{i}:split_group_destination")
            continue
        observed_targets[key] = target_row["id"]
        if (native_bindings or {}).get(key) == target_row["id"]:
            row["output_binding"] = dict(channel_id=target_row["id"], native_destination=key,
                                         basis="complete_source_and_group_menus" if len(matches) > 1
                                         else "unique_new_bus_and_native_destination")
        elif len(matches) == 1 and matches[0]["id"] == target_row["id"]:
            row["output_binding"] = dict(channel_id=target_row["id"], basis="unique_mixer_label_and_route_readback")
        else:
            row["output_binding"] = dict(channel_id=None, basis="duplicate_bus_label", native_destination=key)
            issues.append(f"{i}:ambiguous_bus_identity")
    return issues, observed_targets


def describe(session, project, inv, delta, preview, checkpoint, previous_targets=()):
    tracks = [dict(inv.tracks[i]) for i in delta["track_ids"] if i in inv.tracks]
    ids = delta["channel_ids"]
    channels = [dict(inv.channels[i]) for i in ids if i in inv.channels]
    issues = []
    if len(channels) != len(ids) or len(tracks) != len(delta["track_ids"]):
        issues.append("observed_ids_no_longer_present")
    for t in tracks:
        ref = t.pop("ref")
        if not t["channel_id"] and (t["kind"] or "").startswith(("native_instrument", "native_audio")):
            t["channel_id"] = resolve_track_mixer_channel_id(session, project, ref)
    for c in channels:
        if checkpoint:
            checkpoint()
        cid = c["id"]
        bound = [t for t in tracks if t["channel_id"] == cid]
        if len(bound) == 1:
            c.update(track_id=bound[0]["id"], track_binding="native")
        elif c["role"] in ("GroupChannel", "FxChannel"):
            # Some Cubase builds expose only an audio-family tree node for a group.
            candidates = [t for t in tracks if not t["channel_id"] and _text(t["name"]) == _text(c["name"])
                          and "folder" not in (t["kind"] or "")]
            if (len(candidates) == 1 and c["name"] and
                    sum(_text(x["name"]) == _text(c["name"]) for x in channels) == 1):
                c.update(track_id=candidates[0]["id"], track_binding="unique_new_bus_label")
        c.update(inserts=[], inserts_complete=False, output=None)
        try:
            slots = read_insert_slots(session, project, cid, initial_mixer=inv.mixer)
            cells = slots["channels"][0]["slots"]
            c["inserts"] = [dict(slot=s["slot_index"] + 1, **s) for s in cells if s["state"] != "empty"]
            c["inserts_complete"] = slots["complete"] and all(s["state"] != "unknown" for s in cells)
        except BridgeError as exc:
            c["insert_error"] = str(exc)
        if c["role"] == "Synth":
            try:
                c["instrument"] = read_instrument_slots(session, project, cid)["slots"][0]
            except BridgeError as exc:
                c["instrument_error"] = str(exc)
        try:
            route = read_routing(session, project, cid, "output")
            c.update(output=route["current"], route_id=route["route_id"])
        except BridgeError as exc:
            c["route_error"] = str(exc)
    findings, targets = compare(preview, channels, inv.channels.values(), tracks, previous_targets)
    return dict(tracks=tracks, channels=channels, issues=issues + findings, internal_destinations=targets,
                verification_scope="Visible tracks, primary instruments, insert positions and output routing. "
                                   "Opaque plug-in state and audible output are not verified.")
