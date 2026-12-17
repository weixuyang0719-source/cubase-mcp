"""Self-contained impulse responses and Filter Table waves for Wire builds."""

from __future__ import annotations

import copy
from pathlib import Path
from . import synth_phase as phase, synth_ppwave
from .synth_codec import sha


def has_assets(obj):
    if isinstance(obj, dict):
        if obj.get("$type") in ("sample_reference", "wavetable_reference", "resource_reference"):
            return True
        return any(has_assets(v) for v in obj.values())
    return isinstance(obj, list) and any(has_assets(v) for v in obj)


def extract(lanes, edits):
    """Give anonymous inserts local handles only if they carry an asset."""
    import uuid

    requests = []

    def take(fx):
        if not isinstance(fx, dict):
            return
        keys = set(fx) & {"impulse", "filter_table"}
        if not keys:
            return
        if len(keys) != 1:
            raise ValueError("Choose an impulse for Convolver or a filter_table for Filter Table")
        key = keys.pop()
        cfg = fx.pop(key)
        if not isinstance(cfg, dict):
            cfg = dict(path=cfg)
        if not isinstance(cfg.get("path"), str) or not cfg["path"]:
            raise ValueError(f"{key} takes a local WAV path")
        if not fx.get("ref"):
            if fx.get("action", "add") != "add":
                raise ValueError("Use an effect ref when changing an existing asset")
            fx["ref"] = "asset_" + uuid.uuid4().hex
        requests.append((str(fx["ref"]), key, cfg))

    lanes, edits = copy.deepcopy((lanes, edits))
    for row in lanes.values() if isinstance(lanes, dict) else lanes or []:
        chain = row.get("fx", []) if isinstance(row, dict) else row
        for fx in chain if isinstance(chain, (list, tuple)) else [chain]:
            take(fx)
    for edit in [edits] if isinstance(edits, dict) else edits or []:
        if isinstance(edit, dict) and edit.get("op") == "fx":
            take(edit)
    return lanes, edits, requests


def bind(obj, handles, requests):
    assets = {}
    assigned = set()
    for ref, kind, cfg in requests:
        ident = str(handles.get(ref, ref))
        if ident in assigned:
            raise ValueError(f"Use a single source for effect {ref}")
        assigned.add(ident)
        path = Path(cfg["path"])
        scope, _, local = ident.rpartition("/")
        m = phase.model(phase.inst(phase.container(obj["model"], scope), local)[2])
        name = cfg.get("name") or path.stem
        if not isinstance(name, str):
            raise ValueError("Use a text name")
        if kind == "impulse":
            if m.get("$type") != "convolver":
                raise ValueError(f"Use impulse with Convolver. Check {ref}")
            b = path.read_bytes()
            if b[:4] not in (b"RIFF", b"RF64") or b[8:12] != b"WAVE":
                raise ValueError("Use a WAV impulse response")
            filename = "ir-" + sha(b)[:24] + ".wav"
            field = "sample"
        else:
            if m.get("$type") != "filter_table":
                raise ValueError(f"Use filter_table with Filter Table. Check {ref}")
            data, _ = synth_ppwave.read(path, cfg.get("frame_samples", 2048), cfg.get("channel", "mix"))
            b, _ = synth_ppwave.flac(synth_ppwave.expand(data, cfg.get("interpolation", "linear")))
            b = bytes(b)
            filename = "filter-" + sha(b)[:24] + ".flac"
            field = "wavetable"
        m[field + "_name"] = name
        m[field]["data"] = {
            "$type": field + "_reference",
            "path": ["user", filename],
            "edited": "true",
            "resource": {"$type": "resource_reference", "path": filename},
        }
        assets[filename] = b
    return assets


def describe(obj):
    def visit(model, scope):
        for _, _, effect in phase.effects(model):
            ref = phase.join(scope, effect["instance_id"])
            v = phase.model(effect)
            for field in ("wavetable", "sample"):
                cell = v.get(field)
                if not isinstance(cell, dict):
                    continue
                data = cell.get("data", {})
                yield dict(
                    ref=ref,
                    kind=field,
                    name=v.get(field + "_name"),
                    source=data.get("path"),
                    resource=(data.get("resource") or {}).get("path"),
                    assigned=bool(data),
                )
            inner = phase.inside(effect)
            if inner and "lanes" in inner:
                yield from visit(inner, ref)

    return list(visit(obj["model"], ""))
