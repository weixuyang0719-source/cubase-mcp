"""Pure planning and verification for tracks_delete on every track kind (bridge op `remove_tracks_any`).

Kinds come from the native tree (`native_class_family`, else the generic class rva measured live on Cubase
15.0.6.139) and, for channel tracks (Group/FX/VCA/Input/Output share one class), from the mixer channel of the
same name. Nothing here talks to Cubase; the facade feeds it reads and the adapter does the write.

What counts as content (refused by the default content_policy='refuse_contents'):
  child tracks, MIDI parts, audio events/parts, insert plugins on the track's channel, a loaded instrument,
  markers on a Marker track, and automation points on the channel lanes the bridge can read (Volume, Pan and
  Mute on Audio/Instrument channels). Automation of Group/FX/VCA/Sampler channels, plugin-parameter and
  send-level automation cannot be read on this bridge and is reported as `not_readable`, not counted.
A Tempo/Signature track's own internal event list is not counted (the project's tempo map and signatures are
re-read after the delete and any change is reported).
"""

from __future__ import annotations

from collections import Counter, deque
from collections.abc import Iterable, Iterator
from typing import Any

FAMILY_KIND = {
    "native_midi_track_event": "midi",
    "native_instrument_track_event": "instrument",
    "native_audio_track_event_UI_subtype_unassessed": "audio",
    "native_folder_track": "folder",
}
# Generic class rva -> kind (live probe p2 on 15.0.6.139). "channel" is resolved through the mixer.
RVA_KIND = {
    "61e3fd8": "channel",
    "60a2bb0": "marker",
    "6059268": "chord",
    "61dd068": "tempo",
    "61db138": "signature",
    "6145b20": "sampler",
    "62cdcf8": "ruler",
}
MIXER_CHANNEL_KIND = {
    "GroupChannel": "group", "FxChannel": "fx", "VCAChannel": "vca",
    "OutputChannel": "output_bus", "InputChannel": "input_bus",
}
# Mixer channel kinds that belong to a deletable track of the given kind (used for the channel-list diff).
TRACK_CHANNEL_ROLE = {"audio": "AudioChannel", "instrument": "Synth", "sampler": "SamplerChannel",
                      "group": "GroupChannel", "fx": "FxChannel", "vca": "VCAChannel"}
CONTENT_KINDS = ("midi_part", "audio_event", "audio_part")
LABEL = {"midi": "MIDI track", "instrument": "Instrument track", "audio": "Audio track", "folder": "Folder track",
         "group": "Group channel", "fx": "FX channel", "vca": "VCA fader", "marker": "Marker track",
         "chord": "Chord track", "tempo": "Tempo track", "signature": "Signature track", "sampler": "Sampler track",
         "ruler": "Ruler track", "output_bus": "output bus", "input_bus": "input bus", "channel": "channel track",
         "container": "auto container folder", "other": "track"}


def _content_kind(node: dict) -> str | None:
    identity = node.get("typed_content_identity")
    kind = identity.get("kind") if isinstance(identity, dict) else None
    return kind if kind in CONTENT_KINDS else None


def track_nodes(tree: list[dict]) -> dict[str, dict]:
    return {n["event_ref"]: n for n in tree if isinstance(n, dict) and n.get("formal_track_compatible") is True
            and isinstance(n.get("event_ref"), str)}


def children(tree: list[dict], ref: str) -> list[dict]:
    return [n for n in tree if isinstance(n, dict) and n.get("parent_event_ref") == ref]


def _child_index(tree: list[dict]) -> dict[str, list[dict]]:
    """Index this read only. A later host read may reuse IDs with different parents."""
    by_parent: dict[str, list[dict]] = {}
    for row in tree:
        parent = row.get("parent_event_ref") if isinstance(row, dict) else None
        if isinstance(parent, str) and parent:
            by_parent.setdefault(parent, []).append(row)
    return by_parent


def _walk(by_parent: dict[str, list[dict]], roots: Iterable[str]) -> Iterator[dict]:
    """Breadth first, preserving native sibling order. Missing IDs are leaves, never roots."""
    pending = deque(dict.fromkeys(roots))
    seen = set(pending)
    while pending:
        for row in by_parent.get(pending.popleft(), ()):
            ref = row.get("event_ref")
            if isinstance(ref, str) and ref:
                if ref in seen:
                    continue
                seen.add(ref)
                if ref in by_parent:
                    pending.append(ref)
            yield row


def descendants(tree: list[dict], ref: str) -> list[dict]:
    return list(_walk(_child_index(tree), (ref,)))


def scope_refs(tree: list[dict], targets: list[str]) -> set[str]:
    """All requested IDs and their descendant tracks, walking overlapping selections once."""
    scope = set(targets)
    tracks = track_nodes(tree)
    for row in _walk(_child_index(tree), targets):
        ref = row.get("event_ref")
        if isinstance(ref, str) and ref in tracks:
            scope.add(ref)
    return scope


def classify(tree: list[dict], mixer_channels: list[dict]) -> dict[str, str]:
    """ref -> kind for every track node; channel tracks resolved by unique mixer name, containers detected."""
    tracks = track_nodes(tree)
    by_name: dict[str, list[str]] = {}
    for ch in mixer_channels:
        if isinstance(ch.get("name"), str) and ch.get("role") in MIXER_CHANNEL_KIND:
            by_name.setdefault(ch["name"], []).append(MIXER_CHANNEL_KIND[ch["role"]])
    kinds: dict[str, str] = {}
    for ref, n in tracks.items():
        kind = FAMILY_KIND.get(n.get("native_class_family") or "") or RVA_KIND.get(n.get("native_class_rva") or "", "other")
        if kind == "channel":
            roles = set(by_name.get(n.get("name") or "", []))
            kind = roles.pop() if len(roles) == 1 else "channel"
        kinds[ref] = kind
    by_parent = _child_index(tree)
    for ref, kind in kinds.items():
        if kind != "folder":
            continue
        kids = [c for c in by_parent.get(ref, ()) if isinstance(c.get("event_ref"), str) and c["event_ref"] in tracks]
        if kids and all(RVA_KIND.get(c.get("native_class_rva") or "") == "channel" for c in kids):
            kinds[ref] = "container"
    return kinds


def ancestors(tracks: dict[str, dict], ref: str) -> list[str]:
    out, seen = [], {ref}
    cur = tracks.get(ref, {}).get("parent_event_ref")
    while isinstance(cur, str) and cur in tracks and cur not in seen:
        seen.add(cur)
        out.append(cur)
        cur = tracks[cur].get("parent_event_ref")
    return out


def _target_ancestors(tracks: dict[str, dict], targets: list[str]) -> dict[str, str | None]:
    """Memoize nearest selected parents, even if deeper targets were requested first."""
    selected = set(targets)
    nearest: dict[str, str | None] = {}
    for ref in targets:
        path: dict[str, None] = {}
        cur = ref
        while isinstance(cur, str) and cur in tracks and cur not in nearest:
            if cur in path:
                raise ValueError(f"cyclic track hierarchy at {cur!r}")
            path[cur] = None
            cur = tracks[cur].get("parent_event_ref")
        parent = None
        if isinstance(cur, str) and cur in nearest:
            parent = cur if cur in selected else nearest[cur]
        for node in reversed(path):
            nearest[node] = parent
            if node in selected:
                parent = node
    return nearest


def plan(tree: list[dict], kinds: dict[str, str], targets: list[str], *, channel_of: dict[str, dict],
         inserts: dict[str, list[dict]], instruments: dict[str, dict], automation: dict[str, Any],
         markers: dict[str, int]) -> dict:
    """Refusals (no write), normalized targets and a per-target report of everything that goes with it.

    channel_of: track ref -> mixer channel row; inserts: channel id -> occupied slots; instruments: channel id
    -> loaded slot row; automation: channel id -> point count (int) or 'not_readable'; markers: track ref ->
    marker count."""
    tracks = track_nodes(tree)
    by_parent = _child_index(tree)
    refusals: list[str] = []
    for ref in targets:
        node, kind = tracks.get(ref), kinds.get(ref)
        name = (node or {}).get("name") or ref
        if node is None:
            refusals.append(f"{ref!r} is not a track in the current project")
        elif node.get("parent_event_ref") in (None, "0", "") or not node.get("event_path"):
            refusals.append(f"{name!r} is the project itself, not a track")
        elif kind in ("output_bus", "input_bus"):
            refusals.append(f"{name!r} is an {LABEL[kind]}; busses are managed in Studio > Audio Connections, not deleted as tracks")
        elif kind == "container":
            kids = [tracks[c["event_ref"]].get("name") for c in by_parent.get(ref, ())
                    if isinstance(c.get("event_ref"), str) and c["event_ref"] in tracks]
            refusals.append(f"{name!r} is Cubase's automatic folder for channel tracks ({', '.join(map(str, kids))}); "
                            "delete the channels inside it instead (Cubase removes the folder with its last channel)")
        elif kind == "channel":
            refusals.append(f"{name!r} is a channel track whose type (Group/FX/VCA/bus) could not be identified "
                            "uniquely from the mixer (duplicate or missing channel name); rename it first")
    # A target inside another target goes with it; delete it once.
    requested = [r for r in dict.fromkeys(targets) if r in tracks]
    try:
        nearest = _target_ancestors(tracks, requested)
    except ValueError as exc:
        refusals.append(str(exc))
        requested, nearest = [], {}
    normalized = [r for r in requested if nearest[r] is None]
    covered = {r: nearest[r] for r in requested if nearest[r] is not None}
    reports, contents = [], False
    folder_with_tracks = False
    for ref in normalized:
        node, kind = tracks[ref], kinds.get(ref, "other")
        desc = list(_walk(by_parent, (ref,)))
        desc_tracks = [d for d in desc if isinstance(d.get("event_ref"), str) and d["event_ref"] in tracks]
        own = [ref] + [d["event_ref"] for d in desc_tracks]
        counts = Counter(_content_kind(d) for d in desc)
        report: dict[str, Any] = {
            "track_id": ref, "name": node.get("name"), "kind": kind, "kind_label": LABEL.get(kind, "track"),
            "child_tracks": [{"track_id": d["event_ref"], "name": d.get("name"), "kind": kinds.get(d["event_ref"], "other"),
                              "parent_track_id": d.get("parent_event_ref")} for d in desc_tracks],
            "midi_parts": counts.get("midi_part", 0),
            "audio_events": counts.get("audio_event", 0) + counts.get("audio_part", 0),
        }
        plugins, instrument_names, automation_points, automation_unreadable = [], [], 0, []
        for r in own:
            ch = channel_of.get(r)
            if not ch:
                continue
            plugins += [{"track": tracks[r].get("name"), "slot": s.get("slot_index"), "name": s.get("name")}
                        for s in inserts.get(ch["id"], [])]
            inst = instruments.get(ch["id"])
            if inst:
                instrument_names.append({"track": tracks[r].get("name"), "name": inst.get("name") or inst.get("class_name")})
            a = automation.get(ch["id"])
            if isinstance(a, int):
                automation_points += a
            elif a == "not_readable":
                automation_unreadable.append(tracks[r].get("name"))
        marker_count = sum(markers.get(r, 0) for r in own)
        report.update(insert_plugins=plugins, instruments=instrument_names, automation_points=automation_points,
                      markers=marker_count)
        if automation_unreadable:
            report["automation_not_readable_on"] = automation_unreadable
        has_content = bool(desc_tracks or report["midi_parts"] or report["audio_events"] or plugins
                           or instrument_names or automation_points or marker_count)
        report["has_content"] = has_content
        contents = contents or has_content
        folder_with_tracks = folder_with_tracks or (kind == "folder" and bool(desc_tracks))
        reports.append(report)
    return {"refusals": refusals, "targets": normalized, "covered_by_ancestor": covered, "reports": reports,
            "has_content": contents, "folder_with_tracks": folder_with_tracks}


def policy_refusal(p: dict, content_policy: str) -> str | None:
    if content_policy == "refuse_contents" and p["has_content"]:
        what = [f"{r['name']!r} ({r['kind_label']}: " + ", ".join(
            x for x in (f"{len(r['child_tracks'])} child track(s)" if r["child_tracks"] else "",
                        f"{r['midi_parts']} MIDI part(s)" if r["midi_parts"] else "",
                        f"{r['audio_events']} audio event(s)" if r["audio_events"] else "",
                        f"{len(r['insert_plugins'])} insert plugin(s)" if r["insert_plugins"] else "",
                        "a loaded instrument" if r["instruments"] else "",
                        f"{r['automation_points']} automation point(s)" if r["automation_points"] else "",
                        f"{r['markers']} marker(s)" if r["markers"] else "") if x) + ")"
                for r in p["reports"] if r["has_content"]]
        return ("Nothing was deleted or selected: " + "; ".join(what) + " hold content. Pass content_policy="
                + ("'include_folder_contents'" if p["folder_with_tracks"] else "'include_contents'")
                + " to delete them with everything listed.")
    if content_policy == "include_contents" and p["folder_with_tracks"]:
        names = [r["name"] for r in p["reports"] if r["kind"] == "folder" and r["child_tracks"]]
        return (f"Nothing was deleted or selected: folder(s) {names} contain tracks. Pass "
                "content_policy='include_folder_contents' to delete the folder(s) with every track inside.")
    return None


def signature(tree: list[dict], kinds: dict[str, str]) -> list[tuple]:
    """Order-preserving structure of every track (ancestor names, name, kind, content counts); IDs excluded."""
    tracks = track_nodes(tree)
    by_parent = _child_index(tree)
    out = []
    for n in tree:
        ref = n.get("event_ref") if isinstance(n, dict) else None
        if not isinstance(ref, str) or ref not in tracks or not n.get("event_path"):
            continue
        chain = tuple(tracks[a].get("name") for a in reversed(ancestors(tracks, ref)) if tracks[a].get("event_path"))
        counts = Counter(_content_kind(c) for c in by_parent.get(ref, ()))
        out.append((chain, n.get("name"), kinds.get(ref, "other"), counts.get("midi_part", 0),
                    counts.get("audio_event", 0) + counts.get("audio_part", 0)))
    return out


def verify_removed(before: list[dict], after: list[dict], removed_refs: list[str],
                   vanishable: list[str] = ()) -> dict:
    """Independent re-read check: removed refs gone, every other track/part/event still there, same parent."""
    b, a = {n["event_ref"]: n for n in before if isinstance(n, dict) and n.get("event_ref")}, \
           {n["event_ref"]: n for n in after if isinstance(n, dict) and n.get("event_ref")}
    gone = set(removed_refs)
    still_present = sorted(r for r in gone if r in a)
    missing, changed = [], []
    vanished = [r for r in vanishable if r not in a]
    for ref, n in b.items():
        if ref in gone or ref in vanished:
            continue
        m = a.get(ref)
        if m is None:
            missing.append(n.get("name") or ref)
        elif (m.get("parent_event_ref"), m.get("name"), m.get("native_class_rva")) != \
                (n.get("parent_event_ref"), n.get("name"), n.get("native_class_rva")):
            changed.append(n.get("name") or ref)
    extra = sorted(r for r in a if r not in b)
    return {"verified": not (still_present or missing or changed or extra), "still_present": still_present,
            "survivors_missing": missing, "survivors_changed": changed, "unexpected_new": extra,
            "vanished_containers": vanished}


# The one native removal error whose cause is known and benign (blind r31, builds 17-24): Cubase's Remove Selected
# Tracks moves the track selection to the neighbouring track; when that is a Folder track (e.g. the '输入/输出' /
# Input/Output folder above the first track) the Folder forward row's selected flag changes, and the native strict
# survivor comparison (survivor_Folder_links_exact) fails although nothing else differs.
SELECTION_FOLLOW_ERROR = "removal_effect_unverified_reread_no_replay"


def selection_follow_only(native: dict, tree_after: list[dict]) -> bool:
    """True when the native removal proof failed ONLY on Folder links and Cubase selected a Folder track afterwards."""
    if not isinstance(native, dict) or native.get("error") != SELECTION_FOLLOW_ERROR:
        return False
    if not all(native.get(k) is True for k in ("Interpret_called", "structural_removal_verified", "survivor_tree_exact",
                                                "survivor_music_audio_mutes_exact", "one_new_history_top_state1")):
        return False
    if native.get("survivor_Folder_links_exact") is not False:
        return False
    folders = {n.get("event_ref") for n in tree_after
               if isinstance(n, dict) and n.get("native_class_family") == "native_folder_track"}
    selected = native.get("after_selected_track_refs")
    return isinstance(selected, list) and bool(selected) and all(r in folders for r in selected)


def channel_diff(before: list[dict], after: list[dict], expected_removed: list[tuple[str, str]]) -> dict:
    """Mixer channel multiset diff by (name, role); expected_removed are the removed tracks' channels."""
    key = lambda ch: (ch.get("name"), ch.get("role"))  # noqa: E731
    gone = Counter(map(key, before)) - Counter(map(key, after))
    new = Counter(map(key, after)) - Counter(map(key, before))
    want = Counter(expected_removed)
    return {"verified": gone == want and not new, "removed": sorted(gone.elements(), key=str),
            "expected": sorted(want.elements(), key=str), "unexpected_new": sorted(new.elements(), key=str)}


def send_destinations(mixer_frame: dict) -> dict[str, list[dict]]:
    """channel native id -> [{slot, destination, enabled}] from the raw mixer frame's send identity display."""
    out: dict[str, list[dict]] = {}
    for row in mixer_frame.get("channels") or []:
        if not isinstance(row, dict):
            continue
        sends = []
        for slot in ((row.get("sends") or {}).get("slots") or []):
            if not isinstance(slot, dict):
                continue
            i = slot.get("slot")
            dest = next((c.get("display") for c in slot.get("identity_candidates") or []
                         if isinstance(c, dict) and c.get("field") == f"send{i}_identity_outputBus" and c.get("available")), None)
            on = next((c.get("raw") for c in slot.get("controls") or []
                       if isinstance(c, dict) and c.get("field") == f"send{i}_enabled"), None)
            if isinstance(dest, str):
                sends.append({"slot": i, "destination": dest, "enabled": bool(on) if on in (0, 1) else None})
        out[str(row.get("track_id"))] = sends
    return out
