"""Explicit insert use of a Wire FX preset. Never loads a different instrument."""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

from . import synth_heap, synth_paths, synth_wire, synth_wire_sdk as sdk
from .core.batch_scope import fresh_reads
from .core.host import active_project
from .synth_codec import sha


@dataclass(frozen=True)
class _Bound:
    record: dict


def _asset(j, cp):
    spec = j["wire"]
    if isinstance(spec, dict):
        unknown = set(spec) - {
            "lanes",
            "fx",
            "fx_source",
            "fx_revision",
            "parallel",
            "macros",
            "edits",
            "detail",
            "output",
            "reload_check",
        }
        if unknown:
            raise ValueError(f"Use FX settings inside wire. Unexpected keys: {sorted(unknown)}")
        made = synth_wire.create(None, dict(spec, action="wire"), cp)
        return dict(
            made["fx"],
            automation_slots=made["rack"].get("automation_slots", []),
            macro_slots=made["rack"].get("macros", []),
            routing=made["routing"],
        )
    if not isinstance(spec, str) or not spec.strip():
        raise ValueError("wire takes a Snap Heap .vstpreset path or one FX configuration object")
    file = Path(spec).resolve()
    if file.suffix.casefold() != ".vstpreset":
        raise ValueError("Use the fx.path .vstpreset that wire returned")
    data = file.read_bytes()
    obj = sdk.decode_fx(data)
    synth_heap.validate(obj["model"])
    return dict(
        path=str(file),
        sha256=sha(data),
        automation_slots=synth_heap.automation(obj),
        macro_slots=[dict(slot=i, name=m["name"]) for i, m in enumerate(obj["model"]["macros"], 1)],
    )


def prepare(job, tracks, cp):
    # One asset and revision for the whole operation, including @selected.
    # A token object cannot be supplied by an MCP caller.
    shared = None
    inputs = []
    for i in range(len(tracks)):
        j = dict(job)
        for key in ("plugin_id", "fx_plugin_id", "slot_index"):
            items = j.get(key)
            if isinstance(items, list):
                if len(items) != len(tracks):
                    raise ValueError(f"{key} must correspond to the resolved tracks in order")
                j[key] = items[i]
        spec = job["wire"]
        out = spec.get("output") if isinstance(spec, dict) else None
        if isinstance(out, str) and "{i}" in out:
            j["wire"] = dict(spec, output=out.replace("{i}", str(i)))
            asset = _Bound(_asset(j, cp))
        else:
            if shared is None:
                shared = _Bound(_asset(j, cp))
            asset = shared
        inputs.append(dict(j, wire=asset))
    return inputs


def inspect(job):
    if set(job) - {"action", "wire", "fx_revision", "detail"} or not isinstance(job["wire"], str):
        raise ValueError("Use inspect with an existing wire .vstpreset path")
    data = Path(job["wire"]).read_bytes()
    digest = sha(data)
    if job.get("fx_revision") is not None and digest != job["fx_revision"]:
        raise ValueError("Effect preset revision changed")
    obj = sdk.decode_fx(data)
    synth_heap.validate(obj["model"])
    meta = synth_heap._summary(obj["model"], dict(handles={}, automation_changes=[]))
    meta["basis"] = "Snap Heap file"
    rack = synth_wire.rack_info(obj, meta, False, job.get("detail") == "full")
    result = dict(status="ok", class_id=sdk.HEAP, fx_revision=digest, rack=rack)
    if job.get("detail") == "full":
        result["state"] = obj["model"]
    return result


def _binding(studio, t, j):
    with fresh_reads():
        x = studio.plugins_read_slots(channel=t, kind="both")
    host = x.get("project_id")
    ins = x.get("instruments") or {}
    fx = x.get("inserts") or {}
    if (
        not host
        or not t.startswith(host + ".")
        or ins.get("project_id") != host
        or fx.get("project_id") != host
        or len(ins.get("slots") or []) != 1
        or len(fx.get("channels") or []) != 1
    ):
        raise ValueError("Need a current instrument track with its insert channel")
    voice = ins["slots"][0]
    ch = fx["channels"][0]
    channel = ch.get("channel_id")
    if (
        not channel
        or voice.get("channel_id") != channel
        or not voice.get("plugin_id")
        or voice.get("state") != "loaded"
    ):
        raise ValueError("No unambiguous instrument and mixer binding for this track")
    if j.get("plugin_id") is not None and j["plugin_id"] != voice["plugin_id"]:
        raise ValueError("The instrument binding changed")
    pos = j.get("slot_index")
    existing = j.get("fx_plugin_id")
    if pos is not None and type(pos) != int:
        raise ValueError("Use a zero-based insert slot_index")
    if existing is not None:
        slots = [s for s in ch["slots"] if s.get("plugin_id") == existing and s.get("state") == "occupied"]
        if not existing or len(slots) != 1 or pos is not None and slots[0].get("slot_index") != pos:
            raise ValueError("The requested effect instance is no longer in the expected slot")
        pos = slots[0]["slot_index"]
    elif pos is None:
        empty = [
            s["slot_index"]
            for s in ch["slots"]
            if s.get("state") == "empty" and not s.get("plugin_id") and type(s.get("slot_index")) is int
        ]
        if not empty:
            raise ValueError("No available insert slot on the target channel")
        pos = min(empty)
    else:
        slots = [s for s in ch["slots"] if s.get("slot_index") == pos]
        if len(slots) != 1 or slots[0].get("state") != "empty" or slots[0].get("plugin_id"):
            raise ValueError(
                "Slot is occupied or unavailable. Omit slot_index for a free slot, or use fx_plugin_id for an existing Snap Heap."
            )
    return (
        dict(
            project_id=host,
            track=t,
            channel_id=channel,
            plugin_id=voice["plugin_id"],
            class_id=voice.get("class_id"),
        ),
        pos,
        existing,
    )


def _load(studio, identity, index, r, cp):
    from .adapters.plugin_ops import _scoped_load
    from .core.plugins import _parameter_address, _parameter_page

    with fresh_reads(), studio.mailbox.session() as session:
        project = active_project(session)
        if project.id != identity["project_id"]:
            raise ValueError("Active project changed before insert load")
        if not project.supports("empty_insert_load_v1"):
            raise ValueError(
                "This bridge cannot atomically reserve an empty insert with editor suppression. Use an existing Snap Heap fx_plugin_id or the updated bridge. FX file is ready."
            )
        channel = identity["channel_id"]
        voice = identity["plugin_id"]
        native, area, slot, node, ctrl = _parameter_address(project, voice)
        if area != "Instrument" or not voice.startswith(channel + ".instrument."):
            raise ValueError("Instrument and insert channel do not match")
        _, current = _parameter_page(session, project, native, slot, 0, 1, section="Instrument")
        if current["node_identity_token"] != node or current["controller_identity_token"] != ctrl:
            raise ValueError("Instrument changed before insert load")
        if cp:
            cp()
        r["attempted"] = True
        loaded = _scoped_load(
            session,
            project,
            channel,
            "effect",
            sdk.HEAP,
            slot_index=index,
            checkpoint=cp,
            require_empty=True,
        )
        if loaded.get("outcome") == "not_submitted" and not loaded.get("receipt_id"):
            r["attempted"] = False
        if not _settled(loaded) or loaded.get("replaced"):
            return loaded
        after = loaded.get("after") or {}
        r["insert_load"] = dict(
            status=loaded["status"],
            slot_index=index,
            request_id=loaded.get("request_id"),
            receipt_released=True,
        )
        if (
            after.get("class_id", "").upper() != sdk.HEAP
            or not after.get("instance")
            or after.get("empty") is not False
            or not loaded.get("host_auto_open_suppressed")
        ):
            loaded.update(
                status="incomplete", error="Insert identity unavailable after load. No preset was sent."
            )
            return loaded
        _, ctx = _parameter_page(session, project, native, index, 0, 1, section="Inserts")
        if ctx["node_identity_token"] != after["instance"]:
            loaded.update(status="incomplete", error="New insert changed before preset application.")
            return loaded
        loaded["plugin_id"] = (
            f"{channel}.insert.{index}.{ctx['node_identity_token']}.{ctx['controller_identity_token']}"
        )
        return loaded


def _settled(q):
    from .synth_patch import _unsettled

    return q.get("status") == "applied" and q.get("receipt_released") is True and not _unsettled(q)


def _submit(studio, identity, asset, index, pid, cp):
    from .adapters.plugin_ops import apply_slot_preset

    archive = synth_paths.folder("LOCALAPPDATA") / "Cubase MCP" / "preset-archives"
    with fresh_reads(), studio.mailbox.session() as session:
        project = active_project(session)
        if project.id != identity["project_id"]:
            raise ValueError("The active project changed. No insert preset was submitted.")
        return apply_slot_preset(
            session,
            project,
            identity["channel_id"],
            "Inserts",
            index,
            asset["path"],
            archive,
            cp,
            expected_insert=(pid, sdk.HEAP, asset["sha256"]),
        )


def _incomplete(reply, detail):
    reason = reply.get("error") or detail
    q = dict(reply)
    if not q.get("receipt_released") and (q.get("receipt_id") or q.get("plugin_loaded")):
        q["receipt_pending"] = True
    if q.get("outcome") == "unknown" or (
        not q.get("outcome")
        and q.get("request_id")
        and not q.get("receipt_released")
        and not q.get("receipt_id")
    ):
        q["result_unknown"] = True
    return dict(status="incomplete", error=reason, native=q, automatic_retry_allowed=False, retryable=False)


def attach(studio, j, r, t, cp):
    """The normal slot loader chooses an empty slot. Any partial writes remain visible."""
    extra = set(j) - {
        "track",
        "action",
        "wire",
        "slot_index",
        "fx_plugin_id",
        "plugin_id",
        "detail",
        "fx_revision",
    }
    if extra:
        raise ValueError(
            f"Wire attaches an effect only. Unexpected inputs {sorted(extra)}. Restore voice with a separate job."
        )
    token = j["wire"]
    asset = token.record if isinstance(token, _Bound) else _asset(j, cp)
    if j.get("fx_revision") is not None and j["fx_revision"] != asset["sha256"]:
        raise ValueError("The supplied effect preset changed. No insert load was submitted.")
    identity, index, pid = _binding(studio, t, j)
    if isinstance(token, _Bound) and sha(Path(asset["path"]).read_bytes()) != asset["sha256"]:
        raise ValueError("The shared FX preset changed. No load submitted for this track.")
    channel = identity["channel_id"]
    r.update(
        route="snap_heap_insert",
        scope="Insert only. Instrument preset untouched.",
        instance=identity,
        fx=asset,
    )
    r["automation"] = dict(
        host_points_edited=False,
        existing_bindings_compared=False,
        scope="Preset slot targets only. Existing host automation may address different controls."
        if pid
        else "New insert. Preset exposes its own targets.",
    )
    if pid is None:
        loaded = _load(studio, identity, index, r, cp)
        r["insert_load"] = {
            k: loaded[k]
            for k in (
                "status",
                "channel_id",
                "slot_index",
                "plugin_id",
                "request_id",
                "receipt_released",
                "host_auto_open_suppressed",
                "replaced",
                "error",
            )
            if k in loaded
        }
        pid = loaded.get("plugin_id")
        if (
            not _settled(loaded)
            or loaded.get("replaced")
            or not pid
            or loaded.get("receipt_released") is not True
            or loaded.get("result_unknown")
            or loaded.get("channel_id") != channel
            or loaded.get("class_id") != sdk.HEAP
            or type(loaded.get("slot_index")) is not int
            or (index is not None and loaded.get("slot_index") != index)
        ):
            return _incomplete(
                loaded,
                "Unexpected insert load. No preset submitted. Inspect the channel before another write.",
            )
        index = loaded["slot_index"]
    r.update(fx_plugin_id=pid, slot_index=index)
    if cp:
        cp()
    r["attempted"] = True
    reply = _submit(studio, identity, asset, index, pid, cp)
    if not _settled(reply) or reply.get("file_sha256") != asset["sha256"]:
        return _incomplete(
            reply, "Insert preset not confirmed. Inspect the current slot before continuing."
        )
    result = dict(
        status="applied",
        file_sha256=asset["sha256"],
        verification=reply.get("verification"),
        request_id=reply.get("request_id"),
        outcome=reply.get("outcome"),
        actual_component_sha256=(reply.get("final") or {}).get("component_sha256"),
    )
    if j.get("detail") == "full":
        result["native"] = reply
    return result
