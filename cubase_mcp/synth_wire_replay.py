"""Reopen a previously produced offline Wire bundle without the original sound bank."""

from __future__ import annotations
import json
from pathlib import Path
import re


def _saved_node(node, root, *, grouped=False):
    # Do not forward fields from an on-disk job to the dispatcher. Only consume
    # local preset files, known music/routing fields and explicit render options.
    if not isinstance(node, dict):
        raise ValueError("Invalid replay node")
    kept = {
        k: node[k]
        for k in ("notes", "gesture", "transpose", "to", "gain_db", "pan", "layer_sends", "layer_gates")
        if k in node
    }
    for key, rkey, name in (
        ("source", "revision", "voice.vstpreset"),
        ("fx_source", "fx_revision", "fx.vstpreset"),
    ):
        if key not in node:
            continue
        p = Path(node[key])
        digest = node.get(rkey)
        parent = root
        if grouped and re.fullmatch(r"node-[0-9]+", p.parent.name):
            parent = root / p.parent.name
        dest = parent / name
        if (
            p.name != name
            or not re.fullmatch("[0-9a-f]{64}", str(digest))
            or not dest.resolve().is_relative_to(root)
        ):
            raise ValueError("Expected a Wire preset and revision in this bundle")
        kept.update({key: str(dest), rkey: digest})
    return kept


def _merge(node, params):
    if not isinstance(params, dict):
        raise ValueError("Use a node name and object to revise one voice or bus")
    merged = dict(node)
    if "rack_from" in params or "source" in params:
        merged.pop("source", None)
        merged.pop("revision", None)
        merged.pop("layer_gates", None)
    if "fx_source" in params:
        merged.pop("fx_source", None)
        merged.pop("fx_revision", None)
    merged.update(params)
    return merged


def recall(job):
    src = Path(job["replay"]).expanduser().resolve()
    if src.is_dir():
        src = src / "replay.json"
    if src.suffix.casefold() != ".json":
        raise ValueError("Give the Wire replay.json path or its output folder")
    raw = json.loads(src.read_bytes())
    saved = raw.get("jobs") if isinstance(raw, dict) else None
    if not isinstance(saved, dict) or saved.get("action") != "wire":
        raise ValueError("Use an exported Wire replay.json")
    root = src.parent
    base = {
        k: saved[k]
        for k in (
            "bpm",
            "ticks_per_quarter",
            "sample_rate",
            "frames",
            "seconds",
            "duration_ticks",
            "tail_seconds",
            "preview",
            "match",
            "match_loudness",
            "preview_lufs",
            "stems",
            "include_muted",
        )
        if k in saved
    }
    base.update(_saved_node(saved, root, grouped="voices" in saved))
    if any(k in job for k in ("seconds", "frames", "duration_ticks")):
        for key in ("seconds", "frames", "duration_ticks"):
            base.pop(key, None)
    if job.get("part") is not None or job.get("scope") == "editor_selection":
        base.pop("notes", None)
    amendments = {k: v for k, v in job.items() if k != "replay"}
    if "voices" in saved:
        # Same shorthand on a reopened single-voice return bundle.
        keys = ("layer_sends", "layer_gates")
        if (
            isinstance(saved["voices"], dict)
            and list(saved["voices"]) == ["voice"]
            and isinstance(saved["voices"]["voice"], dict)
            and "layer_sends" in saved["voices"]["voice"]
        ):
            from .synth_wire_layers import qualify_gestures

            keys += (
                "parameters",
                "transpose",
                "source",
                "rack_from",
                "gain_db",
                "pan",
                "rack_bank",
                "revision",
                "voice_edits",
                "to",
            )
            if "gesture" in amendments:
                capture = dict(
                    gesture=amendments["gesture"],
                    buses={**saved.get("buses", {}), **amendments.get("buses", {})},
                )
                qualify_gestures(capture)
                amendments.update(gesture=capture["gesture"])
        layer_args = {k: amendments.pop(k) for k in keys if k in amendments}
        if layer_args:
            if len(saved["voices"]) != 1:
                raise ValueError("Set layer_sends under the voice name")
            label = next(iter(saved["voices"]))
            patched = dict(amendments.get("voices", {}))
            patched[label] = dict(patched.get(label, {}), **layer_args)
            amendments["voices"] = patched
        for group in ("voices", "buses"):
            nodes = saved.get(group, {})
            if not isinstance(nodes, dict):
                raise ValueError("Invalid replay routing")
            dest = base[group] = {
                label: _saved_node(record, root, grouped=True) for label, record in nodes.items()
            }
            if "gesture" in amendments:
                for spec in dest.values():
                    spec.pop("gesture", None)
            patches = amendments.pop(group, {})
            if not isinstance(patches, dict):
                raise ValueError(f"Use {group} keyed by the original node names")
            for label, props in patches.items():
                if label in dest:
                    dest[label] = _merge(dest[label], props)
                else:
                    dest[label] = props
    return _merge(base, amendments)
