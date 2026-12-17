"""One NEXUS sound and a freely assembled Snap Heap insert, independent and reusable."""

from __future__ import annotations

from contextlib import ExitStack
from pathlib import Path
from tempfile import TemporaryDirectory
from uuid import uuid4

from . import synth_audition, synth_bank, synth_desk, synth_heap
from . import synth_wire_audio, synth_wire_sdk as sdk
from .synth_codec import compact, fresh, sha


def _voice(job, cp):
    name = job.get("rack_from")
    source = job.get("source")
    if name and source:
        raise ValueError("Give a source file or a rack_from name")
    key = job.get("rack_bank")
    if name and not key:
        key = synth_bank.named_bank(name)
    bank = synth_bank.Rack(key, cp) if key else None
    ref = None
    if name:
        data, file = bank.preset(synth_bank.string(name))
        ref = file.name
    elif source:
        path = Path(source)
        data = path.read_bytes()
        ref = path.name
    elif job.get("parameters") or job.get("voice_edits") or job.get("revision"):
        raise ValueError("Supply source=<preset file> or rack_bank with rack_from to edit a NEXUS voice")
    else:
        return None, {}, {}, None
    if job.get("revision") is not None and sha(data) != job["revision"]:
        raise ValueError("The voice source changed since the requested revision")
    raw, fxp = sdk.sound_file(data)
    anchor={}
    use_names = job.get("gesture") is not None or job.get("parameters") or "layer_sends" in job
    if job.get("voice_edits"):
        from .synth_patch import draft

        raw, _ = draft(None,raw,job["voice_edits"],bank,cp=cp,anchor=anchor,
                      layer_sends="layer_sends" in job)
        fxp = False
    if not anchor and use_names:
        from . import synth_nexus_edit, synth_nexus_macro
        if bank and not fxp and any(x["id"]==synth_bank.content_id(raw) for x in bank.variants):
            anchor=bank.inspect(raw)
        elif "layer_sends" in job and "layer_gates" not in job:
            anchor=synth_nexus_edit.inspect(raw,{"fields":["graph","macro_values"],"detail":"brief"},cp)
            anchor["private_view_used"]=True
        elif synth_nexus_macro.named_controls(job.get("parameters")) or job.get("gesture"):
            anchor=synth_nexus_edit.labels(raw,cp)
            anchor["private_view_used"]=True
    names = {
        f"M{k[6:]}": v["name"]
        for k, v in anchor.get("graph", {}).items()
        if k.startswith("macro:") and isinstance(v, dict) and v.get("name")
    }
    labels = {v: k for k, v in names.items() if list(names.values()).count(v) == 1}
    return (raw, fxp), anchor, labels, ref


def _fx(job):
    src = job.get("fx_source")
    old = Path(src).read_bytes() if src else None
    if job.get("fx_revision") is not None and (not old or sha(old) != job["fx_revision"]):
        raise ValueError("The effect source changed since the requested revision")
    if not src and not any(k in job for k in ("edits", "parallel", "macros", "lanes", "fx")):
        return None, None, None
    if "lanes" in job and "fx" in job:
        raise ValueError("Give a single fx chain or a list of lanes")
    lanes = [job["fx"]] if "fx" in job else job.get("lanes")
    from . import synth_wire_assets as assets

    lanes, edits, requests = assets.extract(lanes, job.get("edits"))
    state = sdk.decode_fx(old) if src else None
    patch, info = synth_heap.build(state, lanes, job.get("parallel"), job.get("macros"), edits)
    embedded = assets.bind(patch, info["handles"], requests)
    return sdk.encode_fx(patch, old, embedded), patch, info


def rack_info(patch, staged, reported, full):
    if reported:
        info = synth_heap._summary(patch["model"], staged)
        info["basis"] = "Snap Heap getState"
    else:
        info = staged
    from . import synth_wire_assets

    info = dict(info)
    info["assets"] = synth_wire_assets.describe(patch)
    info["automation_slots"] = synth_heap.automation(patch)
    if full:
        return info
    buses = {i for n in info["parallel"] for i in (n, n + 1)}
    lanes = [
        d
        for d in info["lanes"]
        if d["bus"] in buses
        or d["fx"]
        or d.get("gain") != 1
        or d.get("pan")
        or d.get("mute")
        or d.get("solo")
        or not d.get("enabled", True)
        or d.get("mix") != 1
        or d.get("post") != 1
    ]
    take = ("basis", "parallel", "modulations", "master")
    slim = {k: info[k] for k in take}
    slim["lanes"] = lanes
    for key in ("automation_slots", "assets"):
        if info[key]:
            slim[key] = info[key]
    slim["macros"] = [
        v for v in info["macros"] if v["links"] or v["value"] or v["name"] != f"Macro {v['slot']}"
    ]
    slim["refs"] = {k: v for k, v in info["handles"].items() if not k.startswith("new:")}
    if info.get("automation_changes"):
        slim["automation_changes"] = info["automation_changes"]
    return slim


def _write(stage, out, reply, name, payload):
    filename = name + ".vstpreset"
    fresh(stage / filename, payload)
    reply[name] = dict(path=str(out / filename), sha256=sha(payload))


def replay_fields(job, fields):
    """Only carry musical input. Drop track IDs, paths and unrelated readback metadata."""
    answer = {k: job[k] for k in fields if k in job}
    if answer.get("notes") is None:
        return answer

    def clean(row):
        if not isinstance(row, dict):
            return row
        keys = (
            "pitch",
            "velocity",
            "channel",
            "muted",
            "start_tick",
            "position_tick",
            "start_ticks",
            "project_start_tick",
            "position",
            "start",
            "tick",
            "duration_ticks",
            "length",
            "length_ticks",
            "duration",
            "duration_tick",
        )
        kept = {k: row[k] for k in keys if k in row}
        if isinstance(kept.get("start"), dict):
            kept["start"] = {k: v for k, v in kept["start"].items() if k == "project_tick"}
        if (
            "start_tick" in row
            or row.get("project_start_tick") is not None
            or isinstance(row.get("start"), dict)
        ):
            kept.pop("position", None)
            kept.pop("tick", None)
            if not isinstance(row.get("start"), dict):
                kept.pop("start", None)
        return kept

    notes = answer["notes"]
    if isinstance(notes, dict):
        subset = {k: notes[k] for k in ("ticks_per_quarter", "content_origin_tick") if k in notes}
        if isinstance(notes.get("part_bounds"), dict):
            subset["part_bounds"] = {
                k: v
                for k, v in notes["part_bounds"].items()
                if k in ("content_origin_tick", "project_start_tick", "project_end_tick")
            }
        subset["notes"] = [clean(n) for n in notes.get("notes", notes.get("added", []))]
        answer["notes"] = subset
    elif isinstance(notes, list):
        answer["notes"] = [clean(n) for n in notes]
    return answer


def _directory(job):
    p = (
        Path(job["output"]).expanduser()
        if job.get("output")
        else synth_desk._home() / "wires" / uuid4().hex
    )
    if p.exists() or p.is_symlink() or p.suffix.casefold() in (".wav", ".vstpreset", ".fxp", ".json"):
        raise ValueError(
            "wire output is a fresh folder for the related files. Omit output for a unique folder."
        )
    return p.resolve()


def create(studio, job, cp):
    """Build outside the host. Only an explicit live MIDI Part can query Cubase."""
    if any(job.get(k) is not None for k in ("editor_session", "editor_take", "track", "slot_index")):
        raise ValueError(
            "wire builds files. Use source, rack_from or fx_source. Use apply with track and wire to attach an insert."
        )
    if job.get("plugin") and str(job["plugin"]).casefold() not in ("nexus", "nexus 5", "snap heap"):
        raise ValueError("wire pairs NEXUS and Snap Heap. Use edit for other synth engines.")
    if "automation_from" in job:
        from .synth_wire_plan import plan

        return plan(job)
    if job.get("options") == "fx":
        from . import synth_snapins

        return dict(status="ok", scope="Snap Heap insert", fx=list(synth_snapins.choices().values()))
    if job.get("options"):
        from . import synth_snapins, synth_phase

        name = str(job["options"])
        nested = synth_snapins.nested(name)
        if nested:
            code = nested["type_id"]
            model = synth_phase.model(nested)
        else:
            code, _, model = synth_snapins.template(name)
        controls = {
            k: v for k, v in model.items() if k not in ("$type", "defaults", "macro_modulation_sources")
        }
        return dict(
            status="ok",
            scope="Snap Heap insert",
            type=synth_snapins.choices()[code],
            type_id=code,
            defaults=controls,
            units="Native preset fields. Use params for these controls. Use bypass and ref for the device.",
            files={"Convolver": "impulse=<WAV>", "Filter Table": "filter_table=<wavetable WAV>"}.get(
                synth_snapins.choices()[code]
            ),
        )
    if "replay" in job:
        from .synth_wire_replay import recall

        job = recall(job)
    if "layer_sends" in job:
        from . import synth_wire_layers, synth_wire_stack

        job = synth_wire_layers.single(job, synth_wire_stack.SOURCE)
    if "layer_gates" in job:
        raise ValueError("Use layer_gates with layer_sends on the same voice")
    if "voices" in job:
        from . import synth_wire_stack

        return synth_wire_stack.create(studio, job, cp)
    if "buses" in job or "stems" in job:
        raise ValueError("Use voices for named buses and stems")
    output = _directory(job)
    voice, anchor, names, source_name = _voice(job, cp)
    fx, patch, staged = _fx(job)
    if not voice and not fx:
        raise ValueError(
            "Try rack_from='First Voice', lanes=[['Delay'],['Reverb']], parallel=[1] or options='fx'"
        )
    if not fx and job.get("preview") in ("ab", "pair"):
        raise ValueError("Add an FX chain for an A/B preview, or use preview=true")
    if cp:
        cp()
    part = None
    if job.get("part") is not None or job.get("scope") == "editor_selection":
        job, part = synth_audition._part(job, studio)
    output.parent.mkdir(exist_ok=True, parents=True)
    with TemporaryDirectory(prefix=".wire-", dir=output.parent) as tmp:
        stage = Path(tmp) / "rack"
        stage.mkdir()
        with ExitStack() as stack:
            voice, fx, patch, state, preview, perf = synth_wire_audio.render(
                job, stack, cp, stage, voice, fx, patch, anchor, names
            )
        reply = dict(
            status="saved",
            route="isolated_vst3_wire",
            cubase_changed=False,
            editor_opened=False,
            output=str(output),
            scope="Snap Heap is an external insert. NEXUS retains its own routing."
            if fx
            else "NEXUS sound only",
        )
        if anchor.get("private_view_used"):reply["private_view_used"]=True
        if voice:
            _write(stage, output, reply, "voice", voice)
            reply["voice"]["source"] = source_name
        if fx:
            _write(stage, output, reply, "fx", fx)
            reply["rack"] = rack_info(patch, staged, "fx" in state, job.get("detail") == "full")
        if part:
            reply["midi"] = part
        if state:
            reply["sdk"] = state
        if perf:
            reply["performance"] = dict(
                path=str(output / "performance.json"),
                targets=len(perf["paths"]),
                scope="offline performance. Neither preset contains this time curve.",
            )
        if preview:
            reply["preview"] = dict(preview, path=str(output / preview["file"]))
        redo = replay_fields(
            job,
            (
                "bpm",
                "ticks_per_quarter",
                "sample_rate",
                "frames",
                "duration_ticks",
                "seconds",
                "tail_seconds",
                "preview",
                "gesture",
                "match",
                "match_loudness",
                "preview_lufs",
                "notes",
                "include_muted",
            ),
        )
        if voice:
            redo.update(source=str(output / "voice.vstpreset"), revision=reply["voice"]["sha256"])
        if fx:
            redo.update(fx_source=str(output / "fx.vstpreset"), fx_revision=reply["fx"]["sha256"])
        if perf:
            # Persist resolved parameter IDs, so replay does not depend on the old label bank.
            gs = job["gesture"] if isinstance(job["gesture"], list) else [job["gesture"]]
            redo["gesture"] = [
                dict(
                    g,
                    to={
                        ("fx." if row["stage"] == "fx" else "nexus.") + str(row["parameter_id"]): row[
                            "range"
                        ]
                        for row in perf["paths"]
                        if row["gesture"] == i
                    },
                )
                for i, g in enumerate(gs)
            ]
        fresh(stage / "replay.json", compact(dict(jobs=dict(redo, action="wire"))))
        reply["replay"] = str(output / "replay.json")
        reply["routing"] = str(output / "routing.json")
        fresh(stage / "routing.json", compact(reply))
        if cp:
            cp()
        stage.rename(output)
    return reply
