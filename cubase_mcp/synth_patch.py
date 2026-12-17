"""One batch surface. Offline edits never open the mailbox. Host loads are explicit."""

import math
import struct
import zipfile
from copy import deepcopy
from pathlib import Path
from uuid import uuid4

from .synth_codec import ZstdError

from . import (
    synth_init,
    synth_catalog,
    synth_desk,
    synth_owner,
    synth_binding,
    synth_ppslot,
    synth_bank,
    synth_nexus,
    synth_nexus_graph,
    synth_nexus_edit as nexus_edit,
    synth_formats,
    synth_phase,
    synth_serum,
    synth_sample,
    synth_tone,
    synth_snap,
    synth_snapins,
    synth_trace,
    synth_clock,
    synth_envelopes,
    synth_osc,
    synth_spire,
    synth_verify,
    synth_vital,
    synth_vital_pcm,
    synth_vital_lanes,
    synth_wave,
)
from . import synth_gestures
from .synth_codec import (
    FAMILIES,
    NEXUS,
    PP,
    SERUM,
    SPIRE,
    VITAL,
    decode,
    fresh,
    sha,
    split,
)

ENGINES = {SERUM: synth_serum, VITAL: synth_vital, PP: synth_phase}
CAPS = {
    SERUM: dict(
        files=[".vstpreset", ".SerumPreset"],
        preset=[
            "wave",
            "ENV",
            "LFO",
            "macro",
            "mod",
            "rack fx",
            "expose (Automate) internal FX controls to Cubase",
            "routing",
            "split branches",
            "warp",
            "source",
            "filter",
            "route",
            "map creates an SFZ from zones",
            "unison",
        ],
        effects=list(synth_serum.EFFECTS),
        addressing="Ref stays stable during a job. Index is local to a chain, 0 based. split by ref, branch 1 based. options='WT A' to see warp choices.",
        units=["ENV & LFO divisions (1/8T, 1/8D), ms/s, LFO Hz, real panel labels on 2.0.20",
               '2.0.20 Sustain plain 0..1. ENV 1 "-19 dB", ENV 2–4 {"display":"14%"}. See options=env_levels.'],
        ui=["unmapped matrix destinations", "unmapped FX controller labels"],
        automate="op=expose target=echo.mix, or expose=['mix','feedback'] on an fx edit. Inspect fx_automation for parameter_id. Host automation stays on its ID across changes.",
    ),
    PP: dict(
        files=[".vstpreset", "VST state .zip"],
        preset=[
            "generator",
            "wave with generator array index, or layer with wave path",
            "modulator",
            "mod",
            "lane",
            "layer",
            "group",
            "fx",
            "container",
            "macro",
            "clone_ref",
            "copy_file",
        ],
        addressing="FX: container/instance, e.g. ref='7/1'. Lane 1 based, slot index 0 based.",
        snapins=list(synth_snapins.choices().values()),
        automate="Assign a dynamic automation slot by target, e.g. op=expose target=fx:2.mix, mod:1.attack, gen:4.frame, fx:6/1.mix. Expose while adding with expose=['mix']. Inspect fields=['automation_slots'] for IDs, actual labels, base and slot values.",
        ui=["legacy .phaseplant binary"],
    ),
    VITAL: dict(
        files=[".vital", ".vstpreset"],
        preset=["wave", "osc", "sample", "env", "lfo", "mod", "macro", "fixed FX parameters", "fx_order"],
        addressing="One-based oscillator, LFO, envelope and macro. Vital 1.5.5 frame 0..256. wave accepts path(s), frames (1-based), positions, or from_osc=A. mod defaults to add, action=update locates a unique source + target. fx_order accepts a subset. options=clock for tested labels.",
        ui=[],
    ),
    NEXUS: dict(
        preset=[".vstpreset", "NEXUS 5 user .fxp as input for offline design", "explicit rack_bank variants"],
        wire="External chains use wire with rack_from, fx or parallel lanes, macros, gestures and preview='ab'. voices + buses for shared sends. options='fx' lists effects. Internal changes can use a private plug-in view.",
        bank="Use bank for sound lookup, variant for an explicitly requested whole sound. Local edits keep the input patch.",
        internal="One isolated instance for osc, layer, route, fx, fx_group, arp, bind, mod, unbind and macro. Read actual fields graph, fx, arp, macros, matrix and voices.",
        panel="params with options=panel reads public knobs. parameters can group display values under delay, reverb, flt-mod, amp, macro and au.",
        ui=[
            "Internal controls need the installed plug-in. editor is for a manual session only."
        ],
        planning="action=plan, before=[...], goal=[...] or edits=[...]. Optional, never a claim of execution.",
        examples=["delay mix", "delay feedback", "reverb mix"],
    ),
    SPIRE: dict(
        preset=[],
        mapped=["label", "voices", "octaves", "semitones", "wt_mix", "code999"],
        ui=["Unmapped labels not supplied by VST3"],
        examples=["osc1_wave", "osc1_type", "osc1_wtmix", "env2_target1"],
    ),
}
for _cap in CAPS.values():
    _cap["isolated"] = (
        "editor opens a copy, editor_result saves a take, audition renders MIDI, reload_check reopens a copy. Only apply/restore or params changes the track."
    )

SPIRE_NAMES = synth_spire.NAMES


def serum_options(name):
    label = synth_serum.token(name)
    if label in ("envlevels", "sustain"):
        return dict(synth_envelopes.SERUM_UNITS)
    if label in ("filters", "filter"):
        return list(synth_tone.FILTER_NAMES.values())
    if label in ("voices", "oscillator", "sourcecontrols"):
        return dict(
            types=list(synth_tone.TYPES.values()) + ["Noise", "Sub"],
            loop=list(synth_tone.LOOPS.values()),
            shapes=list(synth_tone.SHAPES.values()),
            route=list(synth_tone.BUSES.values()),
        )
    if label in ("fxautomation", "expose", "automate"):
        return synth_serum.synth_proxy.options()
    if label in ("fx", "effects"):
        return list(synth_serum.EFFECTS)
    if label in ("env", "lfo"):
        return list(synth_clock.ENV if label == "env" else synth_clock.LFO)
    if label in ("mod", "targets"):
        return sorted(synth_serum.IDS)
    if label in ("source", "sources"):
        return dict(synth_serum.SOURCES)
    if label not in ("wta", "wtb", "wtc"):
        raise ValueError(
            "Use options=WT A / WT B / WT C / env / env_levels / lfo / fx / filters / voices / sources / targets"
        )
    return {"version": "2.0.20", "warp": [v for _, v in synth_osc.catalog("abc".index(label[-1]))]}


def convert_param(cid, q):
    if not synth_spire.UNITS.intersection(q):
        return q
    if cid != SPIRE:
        raise ValueError("This parameter unit is specific to Spire")
    return synth_spire.convert(q)


def published(studio, pid, j, profile):
    result = studio.plugin_parameters_read(
        pid,
        query=j.get("query", ""),
        offset=j.get("offset", 0),
        limit=j.get("limit", 40),
        include_hidden=j.get("include_hidden", False),
    )
    if profile.get("installed_file_match"):
        synth_spire.annotate_page(result)
    return result


def parameters(items, cid, profile):
    from .facade import AgentPluginParamInput

    validated = []
    errors = []
    for i, q in enumerate(items):
        if not isinstance(q, dict):
            errors.append(f"Parameter {i}: supply a parameter_id and value")
            continue
        if (
            cid == SPIRE
            and not profile.get("installed_file_match")
            and any(q.get(k) is not None for k in synth_spire.UNITS - {"code999"})
        ):
            errors.append(
                f"Parameter {i}: installed Spire differs from the calibrated build. Use normalized."
            )
            continue
        try:
            validated.append(AgentPluginParamInput.model_validate(convert_param(cid, q)))
        except (ValueError, TypeError) as exc:
            errors.append(f"Parameter {i} ({q.get('parameter_id')}): {exc}")
    if errors:
        raise ValueError(" | ".join(errors))
    return validated


def preset_differences(cid, expected, actual):
    # Empty default-valued keys can disappear when reserialized by Serum 2.0.20.
    # Explicitly report such omissions rather than inventing a displayed value.
    defaults = []
    changes = []
    for delta in diff(expected, actual, subset=True):
        path = delta["path"]
        keys = path.split("/")[1:]
        if (
            cid == SERUM
            and expected.get("version") == "2.0.20"
            and delta.get("missing_in") == "actual"
            and len(keys) == 4
            and keys[2] == "params"
        ):
            k, key, _, prop = keys
            rows = expected[k]
            lookup = int(key) if isinstance(rows, list) else key
            value = rows[lookup]["params"][prop]
            if (
                (
                    k == "modules"
                    and (key.startswith("Env") or key.startswith("LFO"))
                    and prop.startswith("kParam")
                    and actual.get("version") == "2.0.20"
                    and prop[6:] in synth_clock.defaults(key)
                    and math.isclose(value, synth_clock.defaults(key)[prop[6:]], abs_tol=1e-12)
                )
                or (
                    k == "fx"
                    and prop == "kParamEnable"
                    and value == 1
                    and actual["fx"][lookup].get("bypass") is False
                )
                or (
                    k == "fx"
                    and rows[lookup]["type"] in ("Split", "SplitMS", "Split3")
                    and prop in ("kParamModuleCount1", "kParamModuleCount2", "kParamModuleCount3")
                    and value == 0
                )
                or (
                    k == "oscillators"
                    and key == "Oscillator4"
                    and prop == "kParamVolume"
                    and type(value) is float
                    and value == 0.5625
                    and actual.get("version") == "2.0.20"
                )
                or (k == "modulations" and prop == "kParamBipolar" and value == 0)
                or (key == "LFO0" and prop == "kParamBeatSync" and value == 1)
                or (key == "RoutingSlot0" and prop == "kParamRoutingDest" and value == "kRoutingDestFilter")
            ):
                defaults.append(delta)
                continue
        changes.append(delta)
    for k in ("modulations", "modulators_by_target"):
        for i in set(actual.get(k, {})) - set(expected.get(k, {})):
            changes.append(dict(path="/" + k + "/" + str(i), unexpected=True))
    if cid == SERUM and changes:
        # Keep all underlying changes, hide mechanically derived displays of
        # the same readback. Never use equality of the displays as evidence.
        changed = {item["path"] for item in changes}

        def is_duplicate(path):
            row = path.split("/")
            if len(row) < 4 or row[1] != "oscillators":
                return False
            parent = "/".join(row[:4])
            if len(row) == 4 and row[-1] == "voices":
                return "/".join(row[:3]) + "/params/kParamUnison" in changed
            if len(row) == 5 and row[-1] in ("frame", "position"):
                return parent + "/params/kParamTablePos" in changed
            if len(row) != 6 or row[4] not in ("warp", "warp2"):
                return False
            param = {"amount": "Warp", "mode": "WarpMenu", "key": "WarpMenu"}.get(row[5])
            return bool(param and parent + "/params/kParam" + param + row[4][4:] in changed)

        changes = [item for item in changes if not is_duplicate(item["path"])]
    return changes, defaults


def review(cid, obj, raw):
    if cid in ENGINES:
        return ENGINES[cid].review(obj)
    info = dict(obj)
    if cid == SPIRE:
        chunks = split(raw)[1]
        return synth_spire.inspect(info, chunks[b"Comp"], chunks.get(b"Cont"))
    return info


def diff(want, got, path="", subset=False):
    if isinstance(want, dict) and isinstance(got, dict):
        for k in sorted(set(want) if subset else set(want) | set(got)):
            if k not in want or k not in got:
                yield {
                    "path": path + "/" + k,
                    "missing_in": "expected" if k not in want else "actual",
                }
            else:
                yield from diff(want[k], got[k], path + "/" + k, subset)
    elif isinstance(want, list) and isinstance(got, list):
        if len(want) != len(got):
            yield dict(path=path + "/length", expected=len(want), actual=len(got))
        for i, (a, b) in enumerate(zip(want, got)):
            yield from diff(a, b, path + "/" + str(i), subset)
    elif (
        type(want) in (int, float)
        and type(got) in (int, float)
        and math.isclose(want, got, rel_tol=1e-6, abs_tol=1e-7)
    ):
        return
    elif want != got:
        yield dict(path=path, expected=want, actual=got)


def project_targets(studio, track):
    from .adapters.track_ops import _selection_ids
    from .facade import active_project, checked, track_rows_wire

    with studio.mailbox.session() as session:
        project = active_project(session)
        rows = checked(session, track_rows_wire(project, "tracks"))
        if isinstance(track, list):
            if not track:
                raise ValueError("Choose tracks or @selected")
            return list(
                dict.fromkeys(
                    studio._resolve_track_id(
                        project, rows, t, allowed_families=("native_instrument_track_event",)
                    )
                    for t in track
                )
            )
        if track == "@selected":
            ids = _selection_ids(project, rows.get("selected_track_refs"))
            if not ids or rows.get("selected_set_complete") is not True:
                raise ValueError("Missing or incomplete Cubase track selection")
            return ids
        return [
            studio._resolve_track_id(
                project,
                rows,
                track,
                allowed_families=("native_instrument_track_event",),
            )
        ]


def binding(studio, tid, prior=None):
    return synth_snap.local_binding(studio, tid, prior)


def snapshot(studio, t, cp):
    r = studio.instrument_preset_load(t, action="save_snapshot", name="Synth " + uuid4().hex, checkpoint=cp)
    if r.get("status") != "saved":
        raise ValueError(r.get("error") or "Snapshot unavailable: " + str(r.get("status")))
    return dict(
        path=r["snapshot"]["path"],
        sound_id=r.get("sound_id"),
        component_sha256=r["snapshot"].get("component_sha256"),
        **r.get("plugin_state", {}),
    )


def automated_change(edits):
    return any(
        e["op"] in ("fx_order", "mod", "layer", "source", "sample", "route", "wave", "expose", "automate")
        or "expose" in e
        or (e["op"] == "set" and any(k in e.get("params", {}) for k in ("Type", "kParamType")))
        or (e["op"] in ("fx", "generator", "modulator") and e.get("action", "set") != "set")
        for e in edits
    )


def draft(studio, raw, edits, bank=None, cp=None, *, anchor=None, layer_sends=False):
    """Compute a candidate through the ordinary serializers. No file or Cubase write."""
    cid, obj, emit = decode(raw)
    if not isinstance(edits, list) or not all(isinstance(e, dict) for e in edits):
        raise ValueError("edits must be a list of operations")
    edits, origin = synth_gestures.expand(cid, edits)
    if not edits:
        return raw, {}
    if cid == NEXUS and nexus_edit.local(edits):
        return nexus_edit.run(raw, edits, bank=bank, cp=cp,anchor=anchor,layer_sends=layer_sends)
    if bank is not None:
        try:
            data, _, rec = bank.select(raw, edits)
        except synth_nexus_graph.AmbiguousState as exc:
            # The same draft may be nested under a voice name in a batch error.
            raise ValueError(exc.reason) from exc
        return data, rec
    if cid not in ENGINES:
        raise ValueError("No direct serializer for this instrument state.")
    resolved = _resolve_edits(studio, cid, edits)
    receipt = ENGINES[cid].edit(obj, resolved)
    if origin:
        receipt["input_steps"] = origin
    data = emit(obj)
    result, rebuilt, _ = decode(data)
    if result != cid or any(diff(ENGINES[cid].review(obj), review(cid, rebuilt, data))):
        raise ValueError("Could not serialize the edit to the requested state")
    return data, receipt


def _resolve_edits(studio, cid, edits):
    resolved = []
    for index, e in enumerate(edits):
        try:
            copy_wave = (
                cid == VITAL
                and e.get("op") == "wave"
                and "from_osc" in e
                and "path" not in e
                and "query" not in e
            )
            resolved.append(e if copy_wave else synth_catalog.resolve(studio, e))
        except (ValueError, TypeError, KeyError, OSError) as exc:
            raise ValueError(f"Edit {index} wave: {exc}") from exc
    return resolved


def _reason(exc):
    if isinstance(exc, synth_nexus_graph.AmbiguousState):
        return exc.reason
    return str(exc)


def _handoff(j, r, t, cid, why):
    # A named native editor is a useful next action. It is never opened implicitly.
    nxt = {"action": "editor"}
    if t:
        nxt.update(track=t, plugin_id=r["instance"]["plugin_id"])
    if j.get("editor_session"):
        nxt.update(editor_session=j["editor_session"], editor_take=j.get("editor_take", "final"))
    elif r.get("source_kind") == "plugin_init":
        nxt.update(plugin=FAMILIES[cid], source="init")
    elif j.get("source"):
        nxt["source"] = j["source"]
    if cid == NEXUS:
        nxt.update({k: j[k] for k in ("before", "goal", "scope", "graph", "fx") if k in j})
        rack = r.get("rack") or {}
        edits = j.get("edits") or []
        if edits and edits[0].get("op") == "variant" and j.get("rack_bank"):
            # A recipe that begins with a named sound must open *that* sound.
            # Keep the live binding if present. Never replace the live sound here.
            try:
                library = synth_bank.Rack(j["rack_bank"])
                name = synth_bank.string(edits[0].get("name"))
                data, path = library.preset(name)
                nxt.pop("editor_session", None)
                nxt.pop("editor_take", None)
                nxt.update(source=str(path), revision=sha(data))
                rack = library.inspect(data)
                edits = edits[1:]
            except (OSError, ValueError, KeyError, TypeError):
                rack = {}
        if edits:
            nxt["edits"] = edits
        if rack.get("graph"):
            nxt.setdefault("graph", rack["graph"])
        if rack.get("layout_known"):
            nxt.setdefault("fx", rack.get("fx", []))
        if "edits" in nxt or "goal" in nxt:
            r.update(plan=synth_desk.plan(nxt)["plan"])
        if j.get("rack_bank") and rack.get("match") and rack.get("name"):
            # Resolve the same labelled source again. Do not turn a request to
            # add one connection into an invitation to substitute a whole sound.
            for label in ("graph", "fx"):
                if label not in j:
                    nxt.pop(label, None)
            nxt["rack_bank"] = j["rack_bank"]
            if r.get("revision") and not j.get("editor_session"):
                nxt.setdefault("revision", r["revision"])
    return dict(
        status="incomplete", route="editor", error=why, next=nxt, executed=False, cubase_changed=False
    )


def _check_rack_source(j, act):
    """A library source plus local edits must not implicitly replace a live sound."""
    if act == "apply" and j.get("source") and j.get("edits"):
        raise ValueError(
            "For a local edit, specify the current track and edits without a separate source preset."
        )


def _rack_input(j, r, t, act):
    """Named sounds can be opened without asking Cubase for an unrelated track."""
    named = j.get("rack_from")
    file_target = bool(j.get("editor_session") or j.get("editor_take") or j.get("source"))
    if named and act == "params" and t:
        raise ValueError(
            "A named sound and a live control cannot both be the target of params. No parameters submitted."
        )
    if named and file_target and act != "inspect":
        raise ValueError("Choose rack_from or a source/editor take, not both.")
    if named and not j.get("rack_bank"):
        j = dict(j, rack_bank=synth_bank.named_bank(named))
        r["rack_bank"] = j["rack_bank"]
    if file_target or (t and (not named or act in ("inspect", "capabilities"))):
        return j, None
    if synth_init.requested(j, t, act):
        return dict(j, source="init"), None
    variants = j.get("variants")
    if act == "audition" and not j.get("rack_from") and isinstance(variants, list) and variants:
        head = variants[0]
        if isinstance(head, str):
            return dict(j, source=head), None
        if isinstance(head, dict):
            if head.get("source"):
                if synth_init.token(head["source"]):
                    return dict(j, source="init", plugin=head.get("plugin") or j.get("plugin")), None
                return dict(j, source=head["source"]), None
            if head.get("plugin") and not (head.get("editor_session") or head.get("rack_from")):
                return dict(j, source="init", plugin=head["plugin"]), None
            if head.get("editor_session"):
                return dict(j, **{k: head[k] for k in ("editor_session", "editor_take") if k in head}), None
            if head.get("rack_from"):
                chosen = j.get("rack_bank") or head.get("rack_bank") or synth_bank.named_bank(head["rack_from"])
                j = dict(j, rack_from=head["rack_from"], rack_bank=chosen)
                r["rack_bank"] = chosen
    if not j.get("rack_bank"):
        return j, None
    if act not in (
        "audition",
        "plan",
        "editor",
        "compare",
        "export",
        "edit",
        "params",
        "reload_check",
        "inspect",
        "capabilities",
        "apply",
        "restore",
    ):
        if name := j.get("rack_from"):
            raise ValueError(f"rack_from={name!r} does not select a source for {act}.")
        return j, None
    name = j.get("rack_from")

    def variant(edits):
        if (
            isinstance(edits, list)
            and edits
            and isinstance(edits[0], dict)
            and edits[0].get("op") == "variant"
        ):
            return edits[0].get("name")

    if not name:
        name = variant(j.get("edits"))
    if not name and act == "audition" and isinstance(j.get("variants"), list) and j["variants"]:
        first = j["variants"][0]
        name = variant(first.get("edits") if isinstance(first, dict) else first)
    if not name:
        return j, None
    bank = synth_bank.Rack(j["rack_bank"])
    data, path = bank.preset(synth_bank.string(name))
    r["rack_source"] = name
    return dict(j, source=str(path)), data


def command(studio, j, r, t, cp):
    act = j.get("action", "edit" if j.get("edits") else "inspect")
    editor_origin = editor_bytes = None
    if "wire" in j:
        if act=="inspect" and not t:
            from . import synth_wire_apply
            return synth_wire_apply.inspect(j)
        if act != "apply" or not t:
            raise ValueError("Use action=apply with track and wire to attach Snap Heap. action=wire builds new files.")
        from . import synth_wire_apply
        return synth_wire_apply.attach(studio, j, r, t, cp)
    if act == "wire":
        from . import synth_wire
        return synth_wire.create(studio,j,cp)
    if act == "arp":
        if t or j.get("editor_session") or j.get("editor_take"):
            raise ValueError(
                "arp works on layer files. Use edit or apply to change a sound, or editor for the native ARP."
            )
        if j.get("native") or str(j.get("source", "")).lower().endswith(".nap"):
            from .synth_nexus_nap import arp
        else:
            from .synth_nexus_midi import arp
        return arp(j, cp)
    if act == "bank":
        if t:
            raise ValueError("Specify sources or editor sessions to create a file bank without a track.")
        if j.get("rack_from") and not j.get("rack_bank") and "output" not in j:
            j = dict(j, rack_bank=synth_bank.named_bank(j["rack_from"]))
        return synth_bank.build(j, fresh, cp)
    if act == "editor_result":
        return synth_desk.result(j, r, cp)
    j, named_sound = _rack_input(j, r, t, act)
    init = synth_init.token(j.get("source"))
    if init:
        initial_class = synth_init.family(j.get("plugin"))
        if j.get("parameters") and not j.get("edits") and (act == "edit" or "action" not in j):
            act = "params"
        if act in ("export", "edit") and not j.get("output"):
            j = dict(j, output=synth_init.output())
    if act == "plan" and not (j.get("source") or j.get("editor_session") or t):
        if str(j.get("plugin","")).casefold() in ("nexus","nexus 5","nexus5") and j.get("edits") and not any(k in j for k in ("before","goal","graph","fx")):
            return nexus_edit.plan(j["edits"])
        return synth_desk.plan(j)
    if "editor_session" in j or "editor_take" in j:
        if act not in (
            "inspect",
            "compare",
            "edit",
            "apply",
            "restore",
            "export",
            "editor",
            "audition",
            "reload_check",
            "plan",
            "params",
        ):
            raise ValueError(
                "Use editor_result, inspect, params, audition, editor, edit, apply, restore, compare or export with a take."
            )
        j, editor_origin, editor_bytes = synth_desk.resolve(j, t, r)
    if act in ("apply", "restore") and not (j.get("source") or j.get("edits")):
        raise ValueError("Provide a source or edits, no patch was submitted")
    if "trace" in j and not (
        isinstance(j["trace"], str)
        or isinstance(j["trace"], list)
        and all(isinstance(x, str) for x in j["trace"])
    ):
        raise ValueError("trace takes a destination name or a list of destination names")
    if "fields" in j and (
        not isinstance(j["fields"], list) or not all(isinstance(k, str) for k in j["fields"])
    ):
        raise ValueError("fields must be a list of state keys")
    if act == "guide":
        from .synth_guide import guide

        return guide(j.get("plugin"))
    if act == "map":
        return synth_sample.make_map(j)
    if j.get("rack_bank") and act not in (
        "inspect",
        "edit",
        "apply",
        "restore",
        "compare",
        "params",
        "plan",
        "audition",
        "editor",
        "reload_check",
        "capabilities",
        "export",
    ):
        raise ValueError(
            "Use a Nexus rack with inspect, bank, editor, compare, edit, apply, params, audition, export, reload_check or restore"
        )
    if j.get("rack_bank"):
        _check_rack_source(j, act)
    if act == "search":
        return synth_catalog.search(studio, j)
    if act == "preview":
        if not j.get("source") and j.get("query"):
            j = dict(j, source=synth_catalog.resolve(studio, dict(j, op="wave"))["path"])
        if Path(j["output"]).suffix.lower() != ".wav":
            raise ValueError("Preview needs a new .wav file")
        return synth_wave.preview(
            j["source"],
            j["output"],
            j.get("hz", 220),
            j.get("seconds", 2),
            frame=j.get("frame_samples", 2048),
            channel=j.get("channel", "mix"),
        )
    if act not in (
        "capabilities",
        "inspect",
        "edit",
        "apply",
        "restore",
        "snapshot",
        "params",
        "compare",
        "export",
        "editor",
        "audition",
        "reload_check",
        "plan",
    ):
        raise ValueError("Unknown synth_patch action")
    if act == "capabilities" and not t and not j.get("source"):
        key = synth_init.family(j["plugin"]) if j.get("plugin") else None
        plugins = {
            FAMILIES[k]: dict(class_id=k, **v) for k, v in CAPS.items() if not key or key == k
        }
        if not plugins:
            raise ValueError("Specify plugin as class ID or one of " + ", ".join(FAMILIES.values()))
        if key and FAMILIES[SERUM] in plugins and "options" in j:
            r["options"] = serum_options(j["options"])
        return dict(
            status="ok",
            plugins=plugins,
            scope="Supported operations only. No installed plug-in or helper was probed.",
            requirements={
                "init": "An isolated installed VST3 startup state. Use plugin with source='init' or omit source and track. action=init saves it.",
                "editor_reload_audition_file_params": "PatchDesk.exe and the matching installed VST3",
                "nexus_graph": "NexusGraph.exe and NEXUS 5",
                "wire_processing": "Wire.exe and the participating VST3 modules",
                "setup": "extensions/synth-host/README.md",
            },
        )
    if act == "params" and t and (j.get("source") or j.get("query_only") or j.get("convert")):
        raise ValueError(
            "For a file or conversion use params with source and no track. For live parameters use track only."
        )
    if (act in ("apply", "restore", "snapshot") or (act == "params" and not j.get("source"))) and not t:
        raise ValueError("Specify track or @selected")
    if act == "restore" and (not j.get("source") or j.get("edits")):
        raise ValueError("Restore takes a saved source only")
    if act not in ("params", "audition") and j.get("parameters"):
        raise ValueError("Use params for a VST3 parameter batch")
    if act not in ("apply", "edit", "editor", "plan", "audition") and j.get("edits"):
        raise ValueError("Choose edit or apply for patch edits")
    memory = None
    if t:
        b = binding(studio, t)
        profile = {}
        r["registered_version"] = synth_snap.registry_version(b["class_id"], profile)
        if profile:
            r["profile"] = profile
            if "options" in j:
                r["options"] = synth_spire.choices(j["options"])
        r.update(instance=b)
        pid = b["plugin_id"]

        def capture(submitted=None):
            return synth_vital_pcm.capture(
                snapshot(studio, t, cp), b, r.get("registered_version"), submitted
            )

        if j.get("plugin_id", pid) != pid:
            raise ValueError("Instrument instance changed")
        r["capabilities"] = dict(direct="published_parameters", **CAPS.get(b["class_id"], {}))
        if act == "capabilities":
            if b["class_id"] == VITAL and "options" in j:
                r["options"] = synth_vital.motion.choices()
            if b["class_id"] == SERUM and "options" in j:
                r["options"] = serum_options(j["options"])
            return dict(status="ok", published=published(studio, pid, j, profile))
        if (
            b["class_id"] == NEXUS
            and act == "apply"
            and not j.get("source")
            and not j.get("output")
            and not any(k in j for k in ("revision", "target_revision", "trace"))
        ):
            from . import synth_nexus_macro as macro

            if knobs := macro.controls_only(j.get("edits")):
                # A direct knob move should not replace the entire instrument.
                act = "params"
                j = dict(j, parameters=knobs)
                r["route"] = "published_macro_parameters"
        if act == "params":
            panel = b["class_id"] == NEXUS and synth_nexus.requested(j)
            fast = panel and not any(j.get(k) for k in ("query", "offset", "limit", "include_hidden"))
            nexus_bank = None
            if j.get("rack_bank"):
                if b["class_id"] != NEXUS:
                    raise ValueError("rack_bank needs a Nexus instance")
                nexus_bank = synth_bank.Rack(j["rack_bank"])
                if not j.get("parameters"):
                    memory, r["observation"] = synth_snap.observe(studio, t, cp)
                    if binding(studio, t, b) != b:
                        raise ValueError("Instrument changed while observing it")
                    r["rack"] = nexus_bank.inspect(memory)
            observed_page = None
            if j.get("parameters"):
                inputs = j["parameters"]
                if panel:
                    from . import synth_nexus_macro as macro

                    if macro.named_controls(inputs):
                        r["before"] = capture()
                        labels = nexus_edit.labels(Path(r["before"]["path"]).read_bytes(),cp)
                        inputs = macro.public_controls(inputs, labels)
                    inputs = synth_nexus.prepare(studio, pid, inputs)
                items = parameters(inputs, b["class_id"], profile)
                if "before" not in r:
                    r["before"] = capture()
                if binding(studio, t, b) != b:
                    raise ValueError("Instrument changed before parameter edit")
                r["attempted"] = True
                res = studio.plugin_parameters_set(pid, items, checkpoint=cp)
                r["native"] = res
                if _unsettled(res) or res.get("status") not in (
                    "applied",
                    "no_change",
                    "incomplete",
                ):
                    return dict(
                        status="incomplete",
                        error=res.get("error", "Check native result"),
                    )
                if res.get("status") == "incomplete":
                    r["error"] = res.get("error") or "See native changes and actual values. No replay."
                    r["automatic_retry_allowed"] = False
                if binding(studio, t, b) != b:
                    raise ValueError("Instrument changed after write. No replay.")
                r["after"] = capture()
                prev = Path(r["before"]["path"]).read_bytes()
                post = Path(r["after"]["path"]).read_bytes()
                cid, ch = split(post)
                if cid != b["class_id"]:
                    raise ValueError("Post-write instrument changed")
                r["component_changed"] = split(prev)[1][b"Comp"] != ch[b"Comp"]
                r["audible_change"] = "not_tested"
                entries = res.get("parameters") or res.get("changes") or []
                if cid == SPIRE:
                    state = review(cid, {}, post)
                    v = state.get("verified_offsets", {})
                    changed = {entry.get("parameter_id") for entry in entries}
                    changed.update(
                        synth_spire.key_for(q.get("parameter_id")) for q in j.get("parameters", ())
                    )
                    r["independent_values"] = {k: item for k, item in v.items() if item["id"] in changed}
                    if not profile.get("installed_file_match"):
                        r.pop("independent_values", None)
                        v = {}
                    if profile.get("installed_file_match"):
                        synth_trace.report(r, cid, {}, state, j.get("trace"), phase="observed")
                    evidence = []
                    raw_values = (
                        state.get("component_floats") if profile.get("installed_file_match") else None
                    )
                    for entry in entries:
                        key = entry.get("parameter_id")
                        name = SPIRE_NAMES.get(key)
                        target = entry.get("after_normalized")
                        if target is None and entry.get("confirmed") is not False:
                            target = entry.get("normalized")
                        if (
                            not raw_values
                            or type(key) is not int
                            or not 0 <= key < len(raw_values)
                            or target is None
                        ):
                            continue
                        got = raw_values[key]
                        match = abs(target - got) <= 1e-6
                        evidence.append(
                            dict(
                                parameter_id=key,
                                receipt_normalized=target,
                                component_normalized=got,
                                match=match,
                            )
                        )
                        if not match:
                            r.setdefault("unconfirmed", []).append(name or key)
                    if evidence:
                        r["component_values"] = evidence
                if cid == NEXUS:
                    synth_nexus.context(r, entries)
                if nexus_bank:
                    synth_nexus.bank_result(nexus_bank, prev, post, r)
                live_only = False
                if fast:
                    observed_page = synth_nexus.panel(studio, pid, display=True)
                    live_only = synth_nexus.observed(r, observed_page)
                    if j.get("options") != "panel":
                        observed_page = synth_nexus.scoped(observed_page, items)
            if observed_page is None:
                observed_page = (
                    synth_nexus.panel(studio, pid, display=True)
                    if fast
                    else published(studio, pid, j, profile)
                )
            if j.get("parameters") and cid == NEXUS:
                # The preset component may have changed even when an unrelated
                # controller bounced back. Compare only actually observed rows.
                synth_nexus.disagreements(r, entries, observed_page)
            if (
                j.get("parameters")
                and not r.get("unconfirmed")
                and not live_only
                and not r["component_changed"]
                and res.get("status") == "applied"
            ):
                if synth_nexus.confirmed_values(entries, observed_page):
                    r["state_note"] = (
                        "Controller values confirmed on the instance. No component byte change."
                    )
                else:
                    r.setdefault("unconfirmed", []).append(
                        "Native receipt is missing a confirmed value or disagrees with the current parameter."
                    )
            return dict(
                status="incomplete" if r.get("unconfirmed") else r.get("native", {}).get("status", "ok"),
                published=observed_page,
            )
        if (
            not j.get("source")
            and (
                act in ("inspect", "compare", "export", "audition", "reload_check", "plan")
                or (act == "edit" and j.get("output"))
            )
            and hasattr(studio, "mailbox")
        ):
            memory, r["observation"] = synth_snap.observe(studio, t, cp)
            if binding(studio, t, b) != b:
                raise ValueError("Instrument changed while observing it")
        elif not j.get("source") or act in ("apply", "restore", "snapshot", "editor"):
            r["before"] = capture()
            if editor_origin and act in ("apply", "restore"):
                synth_desk.verify_target(editor_origin, r["before"])
        if act == "snapshot":
            return dict(status="saved")
    if init:
        memory = synth_init.capture(initial_class, cp, r)
    source = None if init else Path(j.get("source") or r.get("before", {}).get("path") or "").resolve()
    if memory is None and not source.is_file():
        if j.get("source"):
            raise ValueError(
                f"Preset file not found at source={str(j['source'])!r}. Use a file path in source or an exact library entry name in rack_from."
            )
        raise ValueError("Use plugin='Serum 2' with source='init' for a fresh instance, source=<preset path>, rack_from=<Nexus sound> or track.")
    raw = named_sound if named_sound is not None else source.read_bytes() if memory is None else memory
    if editor_bytes and sha(raw) != editor_bytes:
        raise ValueError("Saved take changed during preparation. Inspect the copy again.")
    source_fxp = raw.startswith(b"CcnK") and raw[16:20]==b"NEXU"
    if source_fxp:
        if t or act not in ("inspect","plan","edit","audition","params","capabilities"):
            raise ValueError("Use inspect or edit on the NEXUS .fxp file to make a .vstpreset copy first")
        from .synth_wire_sdk import sound_file
        r["source_file_sha256"]=sha(raw)
        raw,_=sound_file(raw)
    original_observation = raw
    cid, x, emit = decode(raw)
    r.update(
        source="init" if init else str(source) if memory is None else None,
        revision=sha(raw),
        plugin=FAMILIES[cid],
        class_id=cid,
        capabilities=CAPS[cid],
    )
    if cid == PP:
        r["raw_revision"] = r["revision"]
        r["revision"] = synth_formats.phase_revision(raw)
    if source_fxp:r["revision"]=r["source_file_sha256"]
    if j.get("revision", r["revision"]) not in (sha(raw), r["revision"]):
        raise ValueError("Source revision changed. Inspect again for current handles.")
    if t and b["class_id"] != cid:
        raise ValueError("Instrument class mismatch")
    nexus_local = bool(cid == NEXUS and act in ("plan","apply","edit") and isinstance(j.get("edits"),list) and nexus_edit.local(j.get("edits")))
    if cid==NEXUS:
        _check_rack_source(j,act)
        if nexus_local and act=="plan":
            return nexus_edit.plan(j["edits"],raw,j)
    nexus_view = cid==NEXUS and act=="inspect" and nexus_edit.view.wants(j)
    portable = False
    if cid == VITAL:
        if "options" in j:
            r["options"] = synth_vital.motion.choices()
        if act in (
            "edit",
            "apply",
            "restore",
            "export",
            "audition",
            "editor",
            "reload_check",
            "params",
        ) and not j.get("as_stored"):
            prepared = synth_vital_pcm.prepare(
                x, raw, source if memory is None else None, b if t else None, r.get("registered_version")
            )
            if prepared:
                sample, note = prepared
                r["sample_reload"] = note
                if x["settings"]["sample"] != sample:
                    x["settings"]["sample"] = sample
                    raw = emit(x)
                    portable = True
    if (
        cid == NEXUS
        and not (nexus_local or nexus_view)
        and not j.get("rack_bank")
        and act in ("inspect", "edit", "plan", "apply", "params", "editor", "audition")
    ):
        alias = synth_bank.builtin(raw)
        if alias:
            _check_rack_source(j, act)
            j = dict(j, rack_bank=alias)
            r["rack_bank"] = alias
        elif act == "inspect":
            r["rack_hint"] = (
                "Use inspect with fields=['graph','fx','arp','matrix'] to read the plug-in on a copy."
            )
    if nexus_local and act == "edit" and not any(k in j for k in ("trace","fields","reload","reload_check")):
        from . import synth_nexus_macro as macro

        if knobs := macro.controls_only(j["edits"]):
            r["route"]="published_macro_parameters"
            from .synth_panel import operate

            return operate(raw, dict(j, parameters=knobs), cp)
    if act == "params":
        from .synth_panel import operate

        return operate(raw, j, cp)
    if (
        act == "inspect"
        and not t
        and (j.get("display_query") is not None or j.get("options") == "panel" and cid == NEXUS)
    ):
        from .synth_panel import operate

        r["instance_display"] = operate(raw, j, cp)["published"]
    if act == "editor":
        if cid == NEXUS and j.get("rack_bank"):
            library = synth_bank.Rack(j["rack_bank"])
            edits = j.get("edits") or []
            if edits and edits[0].get("op") == "variant":
                raw, _ = library.preset(synth_bank.string(edits[0].get("name")))
                j = dict(j, edits=edits[1:])
                r["editor_input_sha256"] = sha(raw)
            rack = r["rack"] = library.inspect(raw)
            j = dict(j)
            if rack.get("graph"):
                j.setdefault("graph", rack["graph"])
            if rack.get("layout_known"):
                j.setdefault("fx", rack.get("fx", []))
        return synth_desk.begin(j, raw, r, cp, parent=editor_origin)
    if act == "audition":
        from .synth_audition import audition

        return audition(raw, j, cp, studio=studio)
    if act == "reload_check":
        return synth_desk.check(raw, j, cp)
    state = review(cid, x, raw)
    bank = None
    if cid == SERUM and j.get("audit_files"):
        r["resources"] = synth_sample.audit(x, j.get("asset_roots") or {})
    if j.get("rack_bank"):
        if cid != NEXUS:
            raise ValueError(
                "Rack banks label opaque Nexus snapshots. Use direct fx edits on Serum, Phase Plant or Vital."
            )
        bank = synth_bank.Rack(j["rack_bank"], cp)
        if not (nexus_local or nexus_view) or any(k in j for k in ("rack_query","rack_compare")) or "macro_choices" in j.get("fields",[]):
            r["rack"] = bank.inspect(raw)
        if act == "inspect" and "macro_choices" in j.get("fields", []):
            from . import synth_nexus_macro as macro

            r["macro_choices"] = macro.choices(bank, r["rack"])
        if act == "inspect" and (
            any(k in j for k in ("rack_query", "rack_compare"))
            or (j.get("rack_from") and not r.get("rack_source"))
        ):
            r["rack_report"] = bank.report(dict(j, track=t, plugin_id=pid) if t else j, raw)
        # Catalogue browsing remains available on an explicit bank query.
        if act == "inspect" and "available_racks" in j.get("fields", []):
            r["available_racks"] = [row["name"] for row in bank.variants]
        elif act == "inspect":
            r["rack_count"] = len(bank.variants)
    if nexus_view:
        r.update(route=nexus_edit.ROUTE,rack=nexus_edit.inspect(raw,j,cp))
    if cid == SPIRE:
        if t and not j.get("source") and not profile.get("installed_file_match"):
            state = dict(x, layout="Unrecognized Spire build. Use native normalized parameters.")
        elif "options" in j:
            r["options"] = synth_spire.choices(j["options"])
    if cid == SERUM and "options" in j:
        r["options"] = serum_options(j["options"])
    r.update(version=state.get("version"))
    if act == "export":
        if not j.get("output"):
            raise ValueError("Supply a new output file for the preset")
        template = Path(j["template"]).read_bytes() if j.get("template") else None
        dest = Path(j["output"])
        data = synth_formats.convert(raw, dest.suffix, template=template, name=j.get("name"))
        oc, ox, _ = decode(data)
        output_state = review(oc, ox, data)
        if oc != cid:
            raise ValueError("Converted preset identity changed")
        transitions, ignored = preset_differences(cid, state, output_state)
        if transitions:
            return dict(
                status="incomplete",
                error="Preset conversion changed represented fields",
                readback_differences=transitions,
            )
        if cp:
            cp()
        return dict(
            status="saved",
            output=fresh(dest, data),
            file_roundtrip=True,
            output_revision=synth_formats.phase_revision(data) if cid == PP else sha(data),
            file_sha256=sha(data),
            sparse_defaults=ignored,
            plugin_verified=False,
            format="phase_vst_state_zip"
            if cid == PP and dest.suffix.lower() == ".zip"
            else dest.suffix.lower(),
            state=output_state,
        )
    if j.get("references"):
        r["matching_snapshots"] = synth_formats.matching(raw, j["references"])
    synth_trace.report(
        r,
        cid,
        x,
        state,
        None if nexus_local else j.get("trace"),
        phase="before" if act in ("edit", "apply", "restore") else "current",
    )
    if act in ("inspect", "capabilities"):
        if t and not j.get("source") and cid == SERUM and "fx_automation" in j.get("fields", []):
            r["fx_controls"] = synth_serum.synth_proxy.published(studio, pid, state.get("fx_automation"))
        if t and not j.get("source") and cid == PP and "automation_slots" in j.get("fields", []):
            r["automation_controls"] = synth_ppslot.published(studio, pid, state.get("automation_slots", []))
        if t and "display_query" in j:
            r["instance_display"] = studio.plugin_parameters_read(
                pid,
                query=j["display_query"],
                offset=j.get("offset", 0),
                limit=j.get("limit", 40),
                display=True,
            )
        if act == "capabilities" and j.get("detail") != "full" and "fields" not in j:
            return dict(status="ok", available_fields=list(state))
        return dict(status="ok", state=state)
    if act == "compare":
        other_file = j.get("other") or j.get("against")
        if not other_file:
            raise ValueError("compare needs against=<second preset file> or other=<second preset file>")
        if (
            j.get("other")
            and j.get("against")
            and Path(j["other"]).resolve() != Path(j["against"]).resolve()
        ):
            raise ValueError("other and against name different files. Choose one for comparison.")
        if synth_init.token(other_file):
            data = raw if init else synth_init.capture(cid, cp)
        else:
            data = Path(other_file).read_bytes()
        other, y, _ = decode(data)
        if cid != other:
            raise ValueError("Different instrument types")
        return dict(
            status="ok",
            differences=list(diff(state, review(cid, y, data))),
            other_sha256=sha(data),
            byte_identical=data == raw,
        )
    edits = j.get("edits", [])
    if not isinstance(edits, list) or not all(isinstance(e, dict) for e in edits):
        raise ValueError("edits must be a list of operations")

    if act == "plan":
        if cid == NEXUS and (not bank or not edits):
            return synth_desk.plan(j)
        if not edits:
            raise ValueError("To preview a patch, include edits. Use inspect to see the current sound.")
        try:
            data, info = draft(studio, raw, edits, bank)
        except ValueError as ex:
            if cid not in ENGINES:
                return _handoff(j, r, t, cid, _reason(ex))
            raise
        _, obj, _ = decode(data)
        view = review(cid, obj, data)
        synth_trace.report(r, cid, obj, view, j.get("trace"), info, phase="planned")
        warnings = info.get("range_warnings")
        return dict(
            status="incomplete" if warnings else "ok",
            **({"error": warnings[0]["message"]} if warnings else {}),
            route="patch_plan",
            executed=False,
            cubase_changed=False,
            state=view,
            edit=info,
            differences=list(diff(state, view)),
            differences_role="planned changes only (expected=before, actual=planned), not readback failures",
            file_written=False,
            scope="In-memory patch only. Live automation and actual plugin readback require apply.",
        )
    edits, steps = synth_gestures.expand(cid, edits)
    if steps:
        j = dict(j, edits=edits)
        r["input_steps"] = steps

    def get_inventory(view):
        earlier = r.get("lanes_before", {}).get("curves", {})
        raw = {int(k) for k, v in earlier.items() if v.get("source") == "native_owner_frame"}
        return synth_verify.inventory(
            studio,
            pid,
            cp,
            exposed_ids=set(synth_owner.controls(view)) if cid in (SERUM, PP) else None,
            raw_ids=raw,
            public_ids={int(k) for k in earlier} - raw,
        )

    checked_slots = {}
    topology = act in ("apply", "restore") and (
        not edits or bool(j.get("source")) or nexus_local or bank is not None or automated_change(edits)
    )
    if act in ("apply", "restore"):
        original = Path(r["before"]["path"]).read_bytes() if j.get("source") else original_observation
        if j.get("target_revision") is not None:
            revision = synth_formats.phase_revision(original) if cid == PP else sha(original)
            if j["target_revision"] not in (revision, sha(original)):
                raise ValueError("The live sound changed since target_revision. No preset submitted.")
        base = synth_snap.expected(original, r["before"])
        if base["class_id"] != cid:
            raise ValueError("Backing snapshot is from another instrument")
        if topology:
            prior = review(cid, decode(original)[1], original) if j.get("source") else deepcopy(state)
    if edits and (bank is not None or nexus_local):
        if nexus_local:
            data,selection=nexus_edit.run(raw,edits,bank=bank,job=j,report=r,cp=cp)
            dest=None
            synth_trace.report(r,cid,x,state,j.get("trace"),phase="before")
        else:
            try:
                data, dest, selection = bank.select(raw, edits)
            except ValueError as exc:
                return _handoff(j, r, t, cid, _reason(exc))
        r["edit"] = selection
        if act == "edit" or j.get("output"):
            if not j.get("output"):
                dest = synth_desk._home() / "presets" / (uuid4().hex + ".vstpreset")
            else:
                dest = Path(j["output"])
            if dest.suffix.lower() != ".vstpreset":
                raise ValueError("Save the edited sound to a fresh .vstpreset file")
            if cp:cp()
            r.update(output=fresh(dest, data), output_revision=sha(data), file_sha256=sha(data))
        if act!="edit" and data == raw:
            if "rack" in r:r.setdefault("rack_after",r["rack"])
            return dict(status="no_change", state=state)
        if dest is None:
            dest = Path(r["before"]["path"]).with_name("Load " + uuid4().hex + ".vstpreset")
            r["load_ready"] = fresh(dest, data)
        cc, y, _ = decode(data)
        if cc != cid:
            raise ValueError("Rack class changed")
        expected = review(cid, y, data)
        if act == "edit" and not nexus_local:
            r["rack_after"] = bank.inspect(data)
    elif edits:
        if cid not in ENGINES:
            return _handoff(
                j,
                r,
                t,
                cid,
                "The requested modules are not exposed by this instrument through the current direct path.",
            )
        resolved = _resolve_edits(studio, cid, edits)
        kw = {}
        if cid == VITAL and topology and any(e["op"] == "mod" and e.get("slot") is None for e in edits):
            # Move the same inventory read earlier, never add a second scan.
            r["lanes_before"] = get_inventory(prior)
            kw["protected"] = synth_vital_lanes.protected(prior, r["lanes_before"])
        if (
            topology
            and cid == SERUM
            and (
                state.get("fx_automation")
                or any(e.get("op") in ("automate", "expose") or "expose" in e for e in edits)
            )
        ):
            # A dormant but written slot is not auto-allocated to a different
            # knob. Explicit slot assignments remain available.
            r["lanes_before"] = get_inventory(prior)
            x, r["edit"], checked_slots = synth_owner.prepare_serum(
                studio, pid, cp, r["lanes_before"], prior, x, resolved, ENGINES[cid].edit
            )
            if checked_slots:
                r["slot_observations"] = list(checked_slots.values())
        else:
            if (
                topology
                and cid == PP
                and any(e.get("op") in ("expose", "automate") or "expose" in e for e in resolved)
            ):
                r["lanes_before"] = get_inventory(prior)
                kw["protected"] = {
                    row["parameter_id"]
                    for row in r["lanes_before"].get("automated_parameters") or []
                    if row.get("point_count") != 0
                }
            r["edit"] = ENGINES[cid].edit(x, resolved, **kw)
        data = emit(x)
        expected = ENGINES[cid].review(x)
        if cid == SERUM and act == "apply" and not j.get("source"):
            synth_owner.static_advice(studio, pid, cp, state, expected, r)
        if cid == SERUM and j.get("audit_files"):
            r["resources_planned"] = synth_sample.audit(x, j.get("asset_roots") or {})
        if "output" in j:
            dest = Path(j["output"])
        elif t and "before" in r:
            dest = Path(r["before"]["path"]).with_name("Patch " + uuid4().hex + source.suffix)
        else:
            raise ValueError("Choose a new output file, preserving the source")
        source_ext = source.suffix.lower() if memory is None else ".vstpreset"
        converted_init = init and dest.suffix.lower() != source_ext
        if converted_init:
            data = synth_formats.convert(data, dest.suffix, name=j.get("name"))
            source_ext = dest.suffix.lower()
        if dest.suffix.lower() != source_ext or source_ext not in (
            ".vstpreset",
            ".vital",
            ".serumpreset",
            ".phaseplant",
            ".zip",
        ):
            raise ValueError("Use the same preset extension for edit. Choose export for format conversion.")
        cid2, y, _ = decode(data)
        if cid2 != cid:
            raise ValueError("Preset changed instrument identity")
        actual = review(cid, y, data)
        if converted_init:
            changes, ignored = preset_differences(cid, expected, actual)
            if changes:
                return dict(status="incomplete", error="Preset conversion changed represented fields",
                            readback_differences=changes)
            if ignored:
                r["sparse_defaults"] = ignored
            expected = actual
        elif list(diff(expected, actual)):
            raise ValueError("Preset failed serialized state comparison")
        if cp:
            cp()
        r.update(
            output=fresh(dest, data),
            output_revision=synth_formats.phase_revision(data) if cid == PP else sha(data),
            file_sha256=sha(data),
            file_roundtrip=True,
        )
    else:
        dest = source
        data = raw
        if portable and act in ("apply", "restore"):
            dest = Path(r["before"]["path"]).with_name("Load " + uuid4().hex + ".vstpreset")
            r["load_ready"] = fresh(dest, raw)
        expected = state
    if act == "edit":
        if not edits:
            raise ValueError("No edits provided")
        synth_trace.report(r, cid, y, expected, j.get("trace"), r.get("edit"), phase="serialized")
        if j.get("reload") or j.get("reload_check"):
            opts = {k: j[k] for k in ("fields", "trace", "display_query", "template") if k in j}
            if cid == VITAL and any(
                warning["target"].endswith("_sustain") for warning in r["edit"].get("range_warnings", ())
            ):
                opts.setdefault("display_query", "Sustain")
            # The file has been written even if an optional comparison is unavailable.
            try:
                proof = synth_desk.check(data, opts, cp)
                r["reload"] = proof
                return dict(
                    status="saved", state=expected, plugin_verified=proof.get("settings_match") is True
                )
            except (OSError, ValueError) as exc:
                r["reload"] = dict(status="unverified", error=str(exc))
        return dict(status="saved", state=expected, plugin_verified=False)
    if dest.suffix.lower() not in (".vstpreset", ".vital"):
        if not (
            (cid == SERUM and dest.suffix.lower() == ".serumpreset") or (cid == PP and data[:2] == b"PK")
        ):
            raise ValueError(
                "Use a VST3 snapshot, a supported Serum 2 native file, .vital or Phase Plant state ZIP"
            )
        converted = synth_formats.convert(data, ".vstpreset", template=original)
        cc, xx, _ = decode(converted)
        if cc != cid:
            raise ValueError("Unexpected instrument after conversion")
        differences, ignored = preset_differences(cid, expected, review(cc, xx, converted))
        if differences:
            return dict(
                status="incomplete",
                error="Conversion changed represented fields",
                readback_differences=differences,
            )
        dest = Path(r["before"]["path"]).with_name("Load " + uuid4().hex + ".vstpreset")
        r["converted"] = dict(
            path=fresh(dest, converted),
            sha256=sha(converted),
            route="instrument_state",
            sparse_defaults=ignored,
        )
        data = converted
    if topology and "lanes_before" not in r:
        r["lanes_before"] = get_inventory(prior)
    if topology and cid == SERUM and act == "restore" and j.get("source") and not edits:
        checked_slots = synth_binding.check_restore_slots(studio, pid, cp, prior, expected, r)
    if cp:
        cp()
    if binding(studio, t, b) != b or dest.read_bytes() != data:
        raise ValueError("Target or file has changed. Nothing loaded.")
    if cp:
        cp()
    r["attempted"] = True
    guarded = getattr(studio, "_instrument_preset_file_load", None)
    submit = guarded or studio.instrument_preset_load
    res = submit(
        t,
        preset_path=str(dest.resolve()),
        foreground="refuse",
        checkpoint=cp,
        **({"expected_state": base} if guarded else {}),
    )
    r["native"] = res
    if pending := _unsettled(res):
        note = "Load receipt has not settled. No post-load capture or replay."
        if topology:
            r.update(
                automation_check="review_needed", automation_report={"reasons": [pending]}, review_hint=note
            )
        return dict(
            status="incomplete",
            error=res.get("error") or note,
            automatic_retry_allowed=False,
            retryable=False,
        )
    changed_after_load = (
        res.get("status") == "incomplete"
        and res.get("outcome") == "changed_after_load"
        and res.get("instrument_left_changed") is True
        and bool(res.get("receipt_released"))
        and res.get("receipt_pending") is False
    )
    if changed_after_load:
        # The instrument has changed and the bridge no longer owns the
        # receipt. Capture the actual component once for diagnostics, never
        # replay the edit. R may already have restored individual controls.
        r.update(
            patch_status="changed_after_load",
            error=res.get("error") or "Instrument changed after loading. Inspect readback.",
            automatic_retry_allowed=False,
        )
    elif res.get("status") not in ("applied", "loaded", "no_change"):
        return dict(
            status="incomplete",
            error=res.get("error", "Check native receipt. No replay."),
        )
    if binding(studio, t, b) != b:
        raise ValueError("Instance changed after load. No replay.")
    r["after"] = capture(data)
    current = Path(r["after"]["path"]).read_bytes()
    cid3, z, _ = decode(current)
    if cid3 != cid:
        raise ValueError("Observed a different instrument")
    actual = review(cid, z, current)
    if cid == SERUM and j.get("audit_files"):
        r["resources_after"] = synth_sample.audit(z, j.get("asset_roots") or {})
    if nexus_local and "rack_after" in r:
        if nexus_edit.same(current,data):
            r["rack_after"]["host_component_matched"]=True
        else:
            r["draft_rack"]=r.pop("rack_after")
            r["rack_after"]=nexus_edit.inspect(current,j,cp)
    synth_trace.report(r, cid, z, actual, j.get("trace"), r.get("edit"), phase="observed")
    r["actual_revision"] = synth_formats.phase_revision(current) if cid == PP else sha(current)
    if bank is not None and not nexus_local:
        r["rack_after"] = bank.inspect(current)
    if j.get("references"):
        r["matching_snapshots_after"] = synth_formats.matching(current, j["references"])
    if "display_query" in j:
        r["instance_display"] = studio.plugin_parameters_read(
            pid,
            query=j["display_query"],
            offset=j.get("offset", 0),
            limit=j.get("limit", 40),
            display=True,
        )
    if (
        cid == SERUM
        and actual.get("fx_automation")
        and (topology or "fx_automation" in j.get("fields", []) or r.get("automation_priority"))
    ):
        r["fx_controls"] = synth_serum.synth_proxy.published(studio, pid, actual["fx_automation"])
    if (
        cid == PP
        and actual.get("automation_slots")
        and (topology or "automation_slots" in j.get("fields", []))
    ):
        r["automation_controls"] = synth_ppslot.published(studio, pid, actual["automation_slots"])
    if cid == SERUM:
        synth_owner.static_result(r.get("automation_priority"), expected, actual, r.get("fx_controls", []))
    if topology:
        post = get_inventory(actual)
        pre = r["lanes_before"]
        r.update(lanes_after=post, lane_diff=list(diff(pre, post)))
        r["automation_check"], r["automation_report"] = synth_verify.assess(
            cid,
            prior,
            actual,
            pre,
            post,
            edits,
            r.get("edit") or {},
            loaded_source=bool(j.get("source")),
        )
        if cid == SERUM:
            synth_owner.reconcile(studio, pid, cp, r, prior, actual, checked_slots)
        if cid == PP:
            bad = [
                q["parameter_id"]
                for q in r.get("automation_controls", [])
                if q.get("host_status") != "observed" or not q.get("resolved")
            ]
            if bad:
                r["automation_check"] = "review_needed"
                r["automation_report"]["host_titles_unconfirmed"] = bad
                r["automation_report"]["reasons"].append("phase_slot_title_unconfirmed")
    differences, r["sparse_defaults"] = preset_differences(cid, expected, actual)
    if cid == NEXUS and not nexus_edit.same(current, data):
        differences.append(
            dict(path="/rack_bank" if bank and not nexus_local else "/component_state", reason="full_state_mismatch")
        )
    if (
        cid == VITAL
        and r.get("registered_version") == "1.5.5"
        and expected.get("version") == actual.get("version") == "1.5.5"
    ):
        explained = synth_vital_lanes.explain(differences)
        if explained:
            r["component_rounding"] = explained
        if "instance_display" in r:
            differences.extend(synth_envelopes.vital_differences(expected, r["instance_display"]))
        proof = synth_vital_pcm.prove(decode(data)[1]["settings"].get("sample"), z["settings"].get("sample"))
        if proof:
            proof["raw_differences"] = [
                v for v in differences if v["path"].startswith("/sample/pcm_sha256/")
            ]
            r["sample_serialization"] = proof
            differences = [v for v in differences if not v["path"].startswith("/sample/pcm_sha256/")]
    if cid == SPIRE and profile.get("installed_file_match"):
        source_chunks = split(data)[1]
        got_chunks = split(current)[1]
        if source_chunks.get(b"Cont") and source_chunks.get(b"Cont") != got_chunks.get(b"Cont"):
            differences.append(dict(path="/controller", reason="controller_bytes_differ"))
        else:
            evidence = synth_spire.same_serialized_parameters(source_chunks, got_chunks)
            if evidence:
                r["serialization"] = evidence
                # The entire controller, processor header, every serialized
                # parameter and the remaining bytes were proved above.
                # Preserve the strict audit separately from the match result.
                evidence["raw_differences"] = differences
                differences = []
    if cid == SERUM and (state.get("split_groups") or expected.get("split_groups")) and topology and edits:
        # A pre-existing unfamiliar split on another bus is independent
        # of the edit. Still report it, without claiming its shape was verified.
        untouched = [
            g
            for g in actual.get("split_groups", [])
            if not g["counts_fit"]
            and g in prior.get("split_groups", [])
            and synth_owner.same_rack(prior, actual, g["split"])
        ]
        same = expected.get("split_groups") == actual.get("split_groups") and not any(
            not g["counts_fit"] and g not in untouched for g in actual.get("split_groups", [])
        )
        r["split_review"] = dict(
            layout=r["edit"]["layout"],
            branch_slots_match=same,
            scope="Changed racks, native counts and flat addresses",
            unchanged_unresolved=[g["split"] for g in untouched],
        )
        if not same or r["edit"]["layout"] == "flat":
            r["automation_check"] = "review_needed"
    if cid == SERUM and r["sparse_defaults"]:
        r["default_handling"] = (
            "Elided keys observed in 2.0.20, see sparse_defaults. Not independently read as scalar values."
        )
    if topology and not changed_after_load:
        synth_binding.confirm(cid, j, r, prior, expected, actual, z, differences)
    unresolved = False
    if r.get("automation_check") == "review_needed" and not differences and not changed_after_load:
        unresolved = synth_verify.consequence(r, edits)
        r.update(
            patch_status="readback_matched",
            automatic_retry_allowed=False,
            automation_notice=r["automation_report"]["reasons"],
            review_hint="Patch loaded. Existing Cubase points were not remapped. See automation_report for affected bindings.",
        )
    return dict(
        status="incomplete" if changed_after_load or differences or unresolved else "applied",
        state=actual,
        readback_differences=differences,
        readback_scope="requested structural fields, not audible equivalence",
    )


def _unsettled(receipt):
    # Stop other jobs on a genuinely unresolved host operation. A successful
    # non-replayable write is common and is not itself a reason to stop.
    if receipt.get("busy") or receipt.get("reason") in ("modal_dialog_open","loading_progress"):
        return "modal_dialog_open"
    if (
        receipt.get("receipt_pending")
        or receipt.get("applied_pending")
        or receipt.get("outcome") in ("receipt_pending", "applied_pending")
        or receipt.get("status") in ("receipt_pending", "applied_pending")
    ):
        return "pending_native_receipt"
    if (
        receipt.get("result_unknown")
        or receipt.get("outcome") in ("unknown", "result_unknown")
        or receipt.get("status") in ("unknown", "result_unknown")
    ):
        return "native_result_unknown"
    return None


def _halt(results, r, reason, receipt):
    markers = {
        k: receipt[k]
        for k in (
            "request_id",
            "receipt_id",
            "retain_request_id",
            "busy",
            "modal_request_id",
            "outcome",
            "result_unknown",
            "receipt_pending",
            "applied_pending",
        )
        if receipt.get(k) is not None
    }
    if reason == "pending_native_receipt":
        markers["receipt_pending"] = True
    elif reason == "native_result_unknown":
        markers["result_unknown"] = True
    if receipt.get("outcome")=="receipt_pending":
        markers["receipt_pending"]=True
    if reason in ("dialog_during_batch","modal_dialog_open"):
        markers["busy"]=True
        reason="modal_dialog_open"
    markers.update(automatic_retry_allowed=False, retryable=False)
    r.update(status="incomplete", **markers)
    return dict(status="incomplete", results=results, stopped=True, reason=reason, **markers)


def run(studio, jobs, checkpoint=None):
    if isinstance(jobs, dict):
        jobs = [jobs]
    if not jobs:
        raise ValueError("Provide one or more synth_patch jobs")
    results = []
    from .facade import BridgeError, ModalDialogUp

    for i, j in enumerate(jobs):
        if checkpoint:
            checkpoint()
        try:
            if not isinstance(j, dict):
                raise ValueError("Expected an object")
            j = synth_init.prepare(j)
            if "track" in j and j.get("action") in (
                "search",
                "preview",
                "bank",
                "map",
                "editor_result",
                "wire",
                "arp",
            ):
                raise ValueError(
                    "Use editor_session for editor_result. Search, preview, map, wire, arp and bank take no track."
                )
            ts = (
                project_targets(studio, j["track"])
                if "track" in j and j.get("action") != "guide"
                else [None]
            )
            if len(ts) > 1 and "output" in j and "{i}" not in j["output"]:
                raise ValueError("Use {i} in output for multiple selected instruments")
            prepared=None
            if "wire" in j and j.get("action")=="apply" and "track" in j:
                from . import synth_wire_apply
                prepared=synth_wire_apply.prepare(j,ts,checkpoint)
        except (ModalDialogUp, BridgeError) as exc:
            if not results:
                raise
            results.append(dict(index=i, status="incomplete", attempted=False, error=str(exc)))
            if isinstance(exc,ModalDialogUp):
                return _halt(results,results[-1],"modal_dialog_open",dict(modal_request_id=str(exc.request_id)))
            return dict(
                status="incomplete",
                results=results,
                stopped=True,
                automatic_retry_allowed=False,
                retryable=False,
            )
        except (KeyError, ValueError, TypeError, OSError, IndexError, OverflowError, AttributeError, StopIteration, struct.error, zipfile.BadZipFile, ZstdError, EOFError) as exc:
            results.append(dict(index=i, status="incomplete", error=str(exc)))
            continue
        for index, t in enumerate(ts):
            r = dict(index=i, track=t, attempted=False)
            job = prepared[index] if prepared is not None else dict(j)
            if "output" in job and isinstance(job["output"], str):
                job["output"] = job["output"].replace("{i}", str(index))
            try:
                if checkpoint:
                    checkpoint()
                r.update(command(studio, job, r, t, checkpoint))
                if r.get("class_id") == SERUM and isinstance(r.get("state"), dict):
                    synth_envelopes.serum_view(r["state"])
                if isinstance(r.get("edit"), dict) and r["edit"].get("range_warnings"):
                    r["range_warnings"] = r["edit"].pop("range_warnings")
                if (r.get("state") or {}).get("inactive_matrix_targets"):
                    r["inactive_matrix_targets"] = r["state"]["inactive_matrix_targets"]
                if (
                    job.get("action") != "capabilities"
                    and job.get("detail") != "full"
                    and not job.get("include_capabilities")
                ):
                    r.pop("capabilities", None)
                if job.get("action") != "wire" and (job.get("rack_bank") or r.get("rack_bank") or r.get("route")==nexus_edit.ROUTE) and (r.get("rack") or r.get("rack_after")):
                    from . import synth_view

                    view = job
                    if r.get("next") and job.get("edits") and "detail" not in job and "fields" not in job:
                        view = dict(job, detail="brief")
                    synth_view.rack_view(r, view)
                compact_init = r.get("source_kind") == "plugin_init" and "detail" not in job
                if "state" in r and (compact_init or job.get("detail") in ("brief", "summary") or "fields" in job):
                    from . import synth_view

                    if "fields" in job:
                        r["state"] = synth_view.select(r["state"], job["fields"])
                    else:
                        r["available_fields"] = list(r["state"])
                        r["state"] = synth_view.brief(r["state"], r.get("class_id"))
            except ModalDialogUp:
                if not any(x.get("attempted") for x in results) and not r["attempted"]:
                    raise
                r.update(
                    status="incomplete",
                    error="Cubase dialog open. Inspect before continuing. No replay.",
                )
                return _halt([*results, r], r, "dialog_during_batch", r)
            except BridgeError as exc:
                r.update(
                    status="incomplete",
                    error=str(exc),
                    outcome=getattr(exc, "outcome", None),
                    request_id=str(getattr(exc, "request_id", "")),
                )
                reason = _unsettled(r) or "bridge_error"
                return _halt([*results, r], r, reason, r)
            except (
                ValueError,
                KeyError,
                TypeError,
                OSError,
                IndexError,
                OverflowError,
                AttributeError,
                StopIteration,
                struct.error,
                zipfile.BadZipFile,
                ZstdError,
                EOFError,
            ) as exc:
                r.update(status="incomplete", error=_reason(exc) or type(exc).__name__)
                if r.get("attempted"):
                    r["automatic_retry_allowed"] = False
                    if r.get("native", {}).get("status") in (
                        "loaded",
                        "applied",
                        "no_change",
                    ):
                        r["outcome"] = "native_completed_review_readback"
            results.append(r)
            native = r.get("native") or {}
            reason = _unsettled(native)
            if reason:
                return _halt(results, r, reason, native)
            if r.get("attempted") and r["status"] == "incomplete":
                r.update(automatic_retry_allowed=False, retryable=False)
                for key in ("request_id", "receipt_id", "retain_request_id", "outcome"):
                    if native.get(key) is not None:
                        r.setdefault(key, native[key])
    all_ok = all(r["status"] in ("ok", "saved", "applied", "no_change") for r in results)
    reply = dict(status="ok" if all_ok else "incomplete", results=results)
    if not all_ok and any(r.get("attempted") or r.get("status") == "saved" for r in results):
        reply.update(automatic_retry_allowed=False, retryable=False)
    return reply
