"""Offline multivoice patch. Each voice is real, each bus gets its own Snap Heap.

A receipt always names the external graph. Nothing is ever flattened into a
purported new private NEXUS oscillator, nor silently installed in a DAW.
"""

from __future__ import annotations

import array
from contextlib import ExitStack
from graphlib import TopologicalSorter, CycleError
import math
from pathlib import Path
import struct
from tempfile import TemporaryDirectory

from . import synth_audition as audio, synth_desk, synth_wire as wire
from . import synth_wire_audio as sounds, synth_wire_motion as ctl, synth_wire_sdk as sdk
from .synth_codec import compact, fresh, sha

SOURCE = {
    "source",
    "rack_bank",
    "rack_from",
    "revision",
    "voice_edits",
    "parameters",
    "notes",
    "transpose",
    "layer_sends",
    "layer_gates",
}
RACK = {"fx", "fx_source", "fx_revision", "lanes", "parallel", "macros", "edits"}
COMMON = {"to", "pan", "gain_db", "gesture"}


def _node(label, spec, voice):
    if (
        not isinstance(label, str)
        or not label.strip()
        or "." in label
        or label.casefold() in ("out", "fx", "nexus")
    ):
        raise ValueError(
            "Give each external node a distinct name without a dot. out, fx and nexus name routing endpoints."
        )
    if isinstance(spec, str) and voice:
        spec = {"source": spec} if spec.lower().endswith((".vstpreset", ".fxp")) else {"rack_from": spec}
    if isinstance(spec, list):
        spec = {"fx": spec}
    if not isinstance(spec, dict):
        raise ValueError("Provide a voice, an FX list or a bus definition")
    unsupported = set(spec) - RACK - COMMON - (SOURCE if voice else set())
    if unsupported:
        raise ValueError(f"Unknown settings {sorted(unsupported)}")
    if "layer_gates" in spec and "layer_sends" not in spec:
        raise ValueError("Use layer_gates with layer_sends")
    dest = spec.get("to", "out")
    if isinstance(dest, str):
        dest = {dest: 0.0}
    if isinstance(dest, list):
        dest = dict.fromkeys(dest, 0.0)
    if not isinstance(dest, dict) or not dest:
        raise ValueError("Route to a bus, out, or a mapping from destination names to send dB")
    return dict(spec, to={name: audio._number(db) for name, db in dest.items()})


def layout(job):
    voices = job["voices"]
    if not voices or not isinstance(voices, (dict, list)):
        raise ValueError("Use voices={'A':'One Up','B':'Slow Triangle'}")
    if isinstance(voices, list):
        voices = {f"v{i}": s for i, s in enumerate(voices, 1)}
    buses = job.get("buses", {})
    if not isinstance(buses, dict) or voices.keys() & buses.keys():
        raise ValueError("Use distinct voice and bus names")
    if set(job) & (SOURCE - {"notes"}):
        raise ValueError("Put the source, parameters and transpose on each voice")
    specs = {}
    incoming = {name: [] for name in [*buses, "out"]}
    for name, spec in {**voices, **buses}.items():
        try:
            data = _node(name, spec, name in voices)
            _stereo(data)
            specs[name] = data
            for target, db in data["to"].items():
                if target not in incoming:
                    raise ValueError(f"No bus {target!r}. Choose from {list(incoming)}")
                _stereo(data, db)
                incoming[target].append((name, db))
        except (ValueError, TypeError, OverflowError) as e:
            raise ValueError(f"node {name}: {e}") from e
    try:
        order = list(
            TopologicalSorter({k: [v for v, _ in paths] for k, paths in incoming.items()}).static_order()
        )
    except CycleError as e:
        raise ValueError(
            f"Audio loop through {e.args[-1]}. Use Delay feedback inside a bus for recirculation."
        ) from e
    specs["out"] = {k: job[k] for k in RACK if k in job}
    global_motion = job.get("gesture", [])
    for g in global_motion if isinstance(global_motion, list) else [global_motion]:
        if not isinstance(g, dict) or not g.get("to"):
            raise ValueError("Give the gesture targets, e.g. A.M1 or room.fx.Air")
        paths = g["to"]
        if isinstance(paths, str):
            paths = {paths: [0, 1]}
        groups = {}
        for addr, limits in paths.items():
            name, _, tail = addr.partition(".")
            if name == "fx":
                name, tail = "out", addr
            if name not in specs or not tail:
                raise ValueError(f"Qualify {addr!r} with a node, e.g. A.M1, space.fx.Air")
            if name not in voices and not tail.casefold().startswith(("fx.", "heap.")):
                tail = "fx." + tail
            if tail in groups.setdefault(name, {}):
                raise ValueError(f"Duplicate control {addr}")
            groups[name][tail] = limits
        for name, t in groups.items():
            a = specs[name].get("gesture", [])
            specs[name]["gesture"] = (a if isinstance(a, list) else [a]) + [dict(g, to=t)]
    return specs, set(voices), incoming, order


def _stereo(s, extra=0):
    g = 10 ** ((audio._number(s.get("gain_db", 0)) + extra) / 20)
    p = audio._number(s.get("pan", 0))
    if not -1 <= p <= 1 or not math.isfinite(g):
        raise ValueError("Use pan from -1 (left) to +1 (right) and finite gain_db")
    return (g * (1 - max(0, p)), g * (1 + min(0, p)))


def _mix(stack, inputs, fmt, cp):
    """Unity-centre stereo balance. Sum unclipped float data in double precision."""
    if len(inputs) == 1 and inputs[0][1] == (1.0, 1.0):
        return inputs[0][0]
    from .core.loudness import _np

    target = stack.enter_context(synth_desk.transient()) / "mix.f32"
    with ExitStack() as files, target.open("xb") as out:
        streams = [(files.enter_context(p.open("rb")), g) for p, g in inputs]
        left = fmt["frames"]
        while left:
            if cp:
                cp()
            n = min(left, 16384)
            if _np is not None:
                buf = _np.zeros((n, 2), dtype="float64")
                for f, g in streams:
                    raw = f.read(n * 8)
                    if len(raw) != n * 8:
                        raise ValueError("Short send to a bus")
                    buf += _np.frombuffer(raw, dtype="<f4").reshape(-1, 2) * _np.asarray(g, dtype="float64")
                if not _np.isfinite(buf).all() or _np.max(_np.abs(buf)) > _np.finfo("float32").max:
                    raise ValueError("Bus exceeded float32 range")
                out.write(buf.astype("<f4").tobytes())
            else:
                values = [0.0] * (2 * n)
                for f, g in streams:
                    raw = f.read(n * 8)
                    if len(raw) != n * 8:
                        raise ValueError("Short send to a bus")
                    for i, v in enumerate(array.array("f", raw)):
                        values[i] += v * g[i % 2]
                if any(not math.isfinite(v) or abs(v) > 3.4028234663852886e38 for v in values):
                    raise ValueError("Bus exceeded float32 range")
                out.write(array.array("f", values).tobytes())
            left -= n
    return target


def _stem(path, pcm, fmt, cp):
    frames, rate = fmt["frames"], fmt["sample_rate"]
    count = 8 * frames
    if count > 0xFFFFFFFF - 48:
        raise ValueError("Stem exceeds RIFF size, shorten the excerpt or omit stems")
    with path.open("xb") as stream, pcm.open("rb") as src:
        stream.write(
            struct.pack(
                "<4sI4s4sIHHIIHH4sII4sI",
                b"RIFF",
                count + 48,
                b"WAVE",
                b"fmt ",
                16,
                3,
                2,
                rate,
                rate * 8,
                8,
                32,
                b"fact",
                4,
                frames,
                b"data",
                count,
            )
        )
        while block := src.read(256 * 1024):
            if cp:
                cp()
            stream.write(block)
        if stream.tell() != count + 56:
            raise ValueError("Incomplete float stem")


_COUNTS = ("notes", "omitted_notes", "truncated_notes", "muted_omitted", "outside_part", "clipped_to_part")


def _notes(j, s, base, fmt, details=None):
    phrase = base
    info = fmt
    if s.get("notes") is not None:
        sub = s["notes"]
        tpq = sub.get("ticks_per_quarter") if isinstance(sub, dict) else None
        phrase, info = audio.phrase(
            dict(
                j,
                notes=sub,
                frames=fmt["content_frames"],
                ticks_per_quarter=fmt["ticks_per_quarter"] if tpq is None else tpq,
            )
        )
    semi = audio._integer(s.get("transpose", 0))
    if details is not None:
        details.update({k: info[k] for k in _COUNTS})
        details.update(
            transpose=semi, ticks_per_quarter=info["ticks_per_quarter"], phrase_sha256=info["phrase_sha256"]
        )
    if not semi:
        return phrase
    head, *rows = phrase.splitlines()
    lines = [head]
    for row in rows:
        v = row.split()
        note = int(v[2]) + semi
        if not 0 <= note <= 127:
            raise ValueError("Transposed MIDI note out of range")
        v[2] = str(note).encode("ascii")
        lines.append(b" ".join(v))
    transposed = b"\n".join(lines) + b"\n"
    if details is not None:
        details["phrase_sha256"] = sha(transposed)
    return transposed


def _prepare(job, specs, voices, order, cp):
    result, anchors = {}, {}
    for name in order:
        if cp:
            cp()
        s = specs[name]
        try:
            voice, anchor, aliases, src = wire._voice(s, cp) if name in voices else (None, {}, {}, None)
            if anchor.get("private_view_used"):s["_private_view_used"]=True
            if name in voices and not voice:
                raise ValueError("Each voice needs rack_from or a NEXUS file")
            if "layer_sends" in s:
                anchors[name] = anchor
            fx, model, meta = wire._fx(s)
            params = sounds.controls(voice[0], s.get("parameters"), anchor) if voice else []
            result[name] = (voice, aliases, src, params, fx, model, meta)
        except (OSError, TypeError, ValueError, KeyError) as exc:
            raise ValueError(f"node {name}: {exc}") from exc
    return result, anchors


def _repeat(s, voice, fx, perf):
    repeat = wire.replay_fields(
        s, ("to", "gain_db", "pan", "transpose", "notes", "layer_sends", "layer_gates")
    )
    if voice:
        repeat.update(source=voice["path"], revision=voice["sha256"])
    if fx:
        repeat.update(fx_source=fx["path"], fx_revision=fx["sha256"])
    if perf:
        g = s["gesture"]
        gs = g if isinstance(g, list) else [g]
        repeat["gesture"] = [
            dict(
                v,
                to={
                    r["stage"] + "." + str(r["parameter_id"]): r["range"] for r in perf if r["gesture"] == i
                },
            )
            for i, v in enumerate(gs)
        ]
    return repeat


def _produce(job, stage, out, stack, cp, graph, plans, phrase, fmt):
    specs, voices, incoming, order = graph
    want = phrase is not None
    compare = job.get("preview") in ("ab", "pair")
    sounds_by_name = {}
    reports = {}
    original = []
    performance = []
    repeat = wire.replay_fields(
        job,
        (
            "notes",
            "bpm",
            "frames",
            "seconds",
            "sample_rate",
            "duration_ticks",
            "tail_seconds",
            "ticks_per_quarter",
            "preview",
            "match",
            "match_loudness",
            "preview_lufs",
            "stems",
            "include_muted",
        ),
    )
    repeat.update(action="wire", voices={}, buses={})
    for num, name in enumerate(order, 1):
        if cp:
            cp()
        try:
            s = specs[name]
            voice, names, src, params, fx, obj, meta = plans[name]
            info = {}
            wave = None
            target = f"node-{num:02}"
            folder = stage / target
            folder.mkdir()
            r = reports[name] = dict(
                kind="voice" if voice else "bus",
                gain_db=s.get("gain_db", 0),
                pan=s.get("pan", 0),
                sends_db=s.get("to", {}),
            )
            curves, paths = ctl.gestures(s.get("gesture"), fmt, obj, voice is not None, names)
            if voice:
                data, fxp = voice
                if want or params or fxp or job.get("reload_check"):
                    notes = _notes(job, s, phrase, fmt, r.setdefault("midi", {})) if want else None
                    saved, obs, wave = sdk.process(
                        stack, data, cp, controls=params, phrase=notes, motion=curves["nexus"]
                    )
                    sounds.context(obs)
                    info["nexus"] = obs
                    if params or fxp:
                        data = saved
                    if compare and "_tap" not in s:
                        original.append((wave, _stereo(s)))
                wire._write(folder, out / target, r, "voice", data)
                r["voice"]["source"] = src
            elif want:
                inputs = [(sounds_by_name[n], _stereo(specs[n], db)) for n, db in incoming[name]]
                wave = _mix(stack, inputs, fmt, cp)
                r["inputs"] = [n for n, _ in incoming[name]]
            if fx:
                if want or job.get("reload_check"):
                    fx, obs, wave = sdk.process(
                        stack, fx, cp, phrase=phrase, feed=wave, motion=curves["fx"]
                    )
                    obj = sdk.decode_fx(fx)
                    info["fx"] = obs
                wire._write(folder, out / target, r, "fx", fx)
                r["rack"] = wire.rack_info(obj, meta, "fx" in info, job.get("detail") == "full")
            if info:
                r["sdk"] = info
            if want:
                sounds_by_name[name] = wave
                if job.get("stems"):
                    _stem(folder / "output.wav", wave, fmt, cp)
                    r["stem"] = str(out / target / "output.wav")
            if paths:
                rendered = ctl.report(paths, fmt, info)["paths"]
                performance.extend(dict(row, node=name) for row in rendered)
            if "_tap" in s:
                # The replay carries the parent, not a second dry input. A new
                # gesture on that parent will also reach the appropriate return.
                r["layer_send"] = s["_tap"]
                continue
            redo = _repeat(s, r.get("voice"), r.get("fx"), paths)
            if name == "out":
                if "gesture" in redo:
                    redo["gesture"] = [
                        dict(g, to={"out." + key: val for key, val in g["to"].items()})
                        for g in redo["gesture"]
                    ]
                repeat.update(redo)
            else:
                repeat["voices" if voice else "buses"][name] = redo
        except (ValueError, OSError, KeyError, TypeError, IndexError, OverflowError) as e:
            raise ValueError(f"node {name}: {e}") from e
    detail = job.get("detail") == "full"
    result = dict(
        status="saved",
        route="isolated_vst3_sends",
        editor_opened=False,
        cubase_changed=False,
        output=str(out),
        order=order,
        scope="External NEXUS instances and Snap Heap buses. Each send is post gain and stereo balance. No Cubase routing or internal NEXUS cables changed.",
        nodes=reports,
    )
    if private:= [k for k in order if specs[k].get("_private_view_used")]:
        result["private_view_used"]=True
        result["private_voice_nodes"]=private
        result["scope"]="NEXUS voices prepared on private copies and sent through external buses. Cubase was untouched."
    taps = {n: r["layer_send"] for n, r in reports.items() if "layer_send" in r}
    if taps:
        result["layer_sends"] = taps
        result["send_scope"] = (
            "External sends use macro-gated copies before voice inserts, with native post-processing. "
            "The original ensemble stays together. A/B excludes the copies on side A."
        )
    if want:
        unprocessed = _mix(stack, original, fmt, cp) if compare else None
        processed = sounds_by_name["out"]
        # A/B is the same voice performances summed vs. the routed result.
        if compare and unprocessed == processed:
            unprocessed = _mix(stack, [*original, (processed, (0.0, 0.0))], fmt, cp)
        preview = sounds.listen(job, cp, stage, fmt, unprocessed, processed)
        events = {n: r["midi"] for n, r in reports.items() if "midi" in r}
        for key in _COUNTS:
            preview[key] = sum(row[key] for row in events.values())
        preview.pop("phrase_sha256", None)
        preview["voice_notes"] = {n: r["notes"] for n, r in events.items()}
        preview["note_count_basis"] = (
            "Sum of MIDI events delivered to each voice, before internal arpeggiators"
        )
        if taps:
            preview["notes_before_send_copies"] = sum(
                r["notes"] for n, r in events.items() if n not in taps
            )
        if compare:
            preview["stages"][0]["label"] = "source voices at their assigned levels"
            preview["stages"][1]["label"] = "all routes"
        result["preview"] = dict(preview, path=str(out / preview["file"]))
    if performance:
        fresh(
            stage / "performance.json",
            compact(
                dict(
                    scope="local song offsets, replayed externally",
                    paths=performance,
                    interpolation="Linear events sampled up to resolution_frames apart or discrete steps. Plugin smoothing follows.",
                    ticks_per_quarter=fmt["ticks_per_quarter"],
                    bpm=fmt["bpm"],
                    sample_rate=fmt["sample_rate"],
                    frames=fmt["frames"],
                )
            ),
        )
        result["performance"] = dict(path=str(out / "performance.json"), targets=len(performance))
    fresh(stage / "replay.json", compact(dict(jobs=repeat)))
    result["replay"] = str(out / "replay.json")
    result["routing"] = str(out / "routing.json")
    fresh(stage / "routing.json", compact(result))
    if not detail:
        result["nodes"] = {
            name: {
                **{k: v for k, v in r.items() if k in ("kind", "gain_db", "pan", "sends_db", "stem")},
                **{k: r[k]["path"] for k in ("voice", "fx") if r.get(k)},
            }
            for name, r in reports.items()
        }
    return result


def timeline(job, graph):
    # All independent parts share one audio clock, even if their PPQ differs.
    phrase, fmt = audio.phrase(job)
    if any(key in job for key in ("seconds", "duration_ticks", "frames")):
        return phrase, fmt
    specs, voices = graph[:2]
    voices = {k for k in voices if "_tap" not in specs[k]}
    separate = [specs[k]["notes"] for k in voices if specs[k].get("notes") is not None]
    if not separate:
        return phrase, fmt
    length = fmt["content_frames"] if len(separate) < len(voices) else 0
    for notes in separate:
        sub_ppq = notes.get("ticks_per_quarter") if isinstance(notes, dict) else None
        sub = dict(
            job, notes=notes, ticks_per_quarter=fmt["ticks_per_quarter"] if sub_ppq is None else sub_ppq
        )
        _, info = audio.phrase(sub)
        length = max(info["content_frames"], length)
    return audio.phrase(dict(job, frames=length))


def create(studio, job, cp):
    output = wire._directory(job)
    graph = layout(job)
    want = job.get("preview", True)
    if type(want) is not bool and want not in ("ab", "pair"):
        raise ValueError("Use preview true, false or 'ab'")
    if not want and (job.get("stems") or any("gesture" in x for x in graph[0].values())):
        raise ValueError("Enable preview to render motion or stems.")
    plans, anchors = _prepare(job, graph[0], graph[1], graph[3], cp)
    if anchors:
        from .synth_wire_layers import expand

        expand(graph, plans, anchors, cp, node=_node, stereo=_stereo)
    part = None
    if want:
        job, part = audio._part(job, studio)
    phrase, fmt = timeline(job, graph) if want else (None, None)
    output.parent.mkdir(exist_ok=True, parents=True)
    with TemporaryDirectory(prefix=".wire-", dir=output.parent) as tmp:
        stage = Path(tmp) / "rack"
        stage.mkdir()
        with ExitStack() as stack:
            result = _produce(job, stage, output, stack, cp, graph, plans, phrase, fmt)
        if cp:
            cp()
        stage.rename(output)
    if part:
        result["midi"] = part
    return result
