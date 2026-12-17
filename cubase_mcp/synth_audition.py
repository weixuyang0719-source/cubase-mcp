"""Render a short reproducible VST3 phrase in a separate process, without live inputs."""

import array
from contextlib import ExitStack
from uuid import uuid4
import math
import os
from tempfile import TemporaryDirectory
from pathlib import Path
import sys
import wave

from . import synth_desk as desk
from .synth_codec import sha, fresh

# 480 ticks per quarter. Timing and pitches match the lab phrase. Octave labels
# are intentionally absent so the musical numbers travel between hosts.
DEFAULT = (
    (60, 0, 129.6, 92),
    (67, 240, 172.8, 98),
    (74, 600, 115.2, 92),
    (71, 840, 216, 92),
    (67, 1200, 480, 96),
    (60, 1920, 355.2, 84),
    (64, 1920, 355.2, 84),
    (71, 1920, 355.2, 84),
    (74, 2640, 192, 98),
)


def _number(v):
    n = float(v)
    if isinstance(v, bool) or not math.isfinite(n):
        raise ValueError("Expected a finite musical value")
    return n


def _integer(v):
    n = _number(v)
    if not n.is_integer():
        raise ValueError("Expected an integer, got " + str(v))
    return int(n)


def _time(row, key, *aliases):
    names = [k for k in (key, *aliases) if k in row]
    if not names:
        raise ValueError(f"missing {key}. Use pitch=60, start_tick=0, duration_ticks=240, velocity=96")
    values = [_number(row[k]) for k in names]
    if any(x != values[0] for x in values[1:]):
        raise ValueError(f"conflicting tick values for {', '.join(names)}")
    return values[0]


def _start_tick(note, origin):
    # midi_read_notes: position=formatted bar number, tick=in-cell offset. Neither
    # is an alias for the part-local start_tick, including at the next downbeat.
    if "start_tick" in note:
        return _time(note, "start_tick", "position_tick", "start_ticks")
    if "project_start_tick" in note and note["project_start_tick"] is not None:
        return _number(note["project_start_tick"]) - origin
    start = note.get("start")
    if isinstance(start, dict) and "project_tick" in start:
        return _number(start["project_tick"]) - origin
    return _time(note, "position", "start", "tick", "position_tick", "start_ticks")


def _part(j, studio):
    if j.get("part") is None and j.get("scope") != "editor_selection":
        return j, None
    if j.get("notes") is not None:
        raise ValueError("Use either notes or a live MIDI part for audition")
    if studio is None or not hasattr(studio, "midi_read_notes"):
        raise ValueError("For an offline preview, provide notes or a midi_read_notes result")
    part = studio.midi_read_notes(j.get("part"), scope=j.get("scope", "part"), include_mute=True)
    note = dict(part_id=part.get("part_id"), part_name=part.get("part_name"), complete=part.get("complete"))
    job = dict(j, notes=part)
    if "bpm" not in job:
        job["bpm"] = studio.transport_read()["bpm"]
        note["tempo_source"] = "transport_at_cursor"
    else:
        note["tempo_source"] = "requested"
    note["performance"] = "Part notes at a constant BPM. No tempo map, MIDI inserts or host automation."
    return job, note


def phrase(j):
    """Accept midi_read_notes results or part-local note rows, preserving fractional ticks."""
    src = j.get("notes")
    part = src if isinstance(src, dict) else {}
    rows = part.get("notes", part.get("added")) if isinstance(src, dict) else src
    if isinstance(src, dict) and rows is None:
        raise ValueError("Provide a MIDI part with notes or a note list")
    tempo = _number(j.get("bpm", 120))
    tpq = _number(j.get("ticks_per_quarter", part.get("ticks_per_quarter", 480)))
    rate = _integer(j.get("sample_rate", 44100))
    if min(tpq, rate, tempo) <= 0:
        raise ValueError("Use positive bpm, ticks_per_quarter and sample_rate")
    per_tick = 60.0 * rate / tempo / tpq
    if rows is None:
        rows = [
            dict(pitch=p, start_tick=a * tpq / 480, duration_ticks=b * tpq / 480, velocity=v)
            for p, a, b, v in DEFAULT
        ]
    if not isinstance(rows, list):
        raise ValueError("notes expects a MIDI Part readback or list of notes")
    events = []
    bounds = part.get("part_bounds") or {}
    start_at = bounds.get("project_start_tick")
    origin = part.get("content_origin_tick")
    if origin is None:
        origin = bounds.get("content_origin_tick")
    if origin is None:
        origin = start_at
    if origin is None:
        # Bare absolute events have no part origin. Treat equivalent spellings alike.
        absolute = []
        for i, note in enumerate(rows):
            if not isinstance(note, dict) or "start_tick" in note:
                continue
            if note.get("muted") is True and not j.get("include_muted"):
                continue
            tick = note.get("project_start_tick")
            if tick is None and isinstance(note.get("start"), dict):
                tick = note["start"].get("project_tick")
            if tick is not None:
                try:
                    absolute.append(_number(tick))
                except (TypeError, ValueError, OverflowError) as exc:
                    raise ValueError(f"Note {i}: {exc}") from exc
        origin = min(absolute, default=0)
    origin = _number(origin)
    shift = origin - _number(start_at) if start_at is not None else 0
    cutoff = None
    if start_at is not None and bounds.get("project_end_tick") is not None:
        cutoff = _number(bounds["project_end_tick"]) - _number(start_at)
        if cutoff <= 0:
            cutoff = None
    muted = outside = clipped = 0
    for i, q in enumerate(rows):
        try:
            if not isinstance(q, dict):
                raise ValueError("Use an object for each note")
            if q.get("muted") is True and not j.get("include_muted"):
                muted += 1
                continue
            start = _start_tick(q, origin) + shift
            length = _time(q, "duration_ticks", "length", "length_ticks", "duration", "duration_tick")
            if length > 0 and cutoff is not None:
                end_tick = min(cutoff, start + length)
                if end_tick <= 0 or start >= cutoff:
                    outside += 1
                    continue
                if start < 0 or start + length > cutoff:
                    clipped += 1
                    start = max(0, start)
                    length = end_tick - start
            pitch = _integer(q["pitch"])
            velocity = _integer(q.get("velocity", 100))
            ch = _integer(q.get("channel", 1))
            if (
                start < 0
                or length <= 0
                or not 0 <= pitch <= 127
                or not 1 <= velocity <= 127
                or not 1 <= ch <= 16
            ):
                raise ValueError(
                    "Use part-local tick offsets, positive duration_ticks, pitch 0..127, velocity 1..127 and channel 1..16"
                )
            first = round(start * per_tick)
            end = max(first + 1, round((start + length) * per_tick))
            events.append((first, end, pitch, velocity, ch - 1))
        except (KeyError, TypeError, ValueError, OverflowError) as e:
            raise ValueError(f"Note {i}: {e}") from e
    if "frames" in j:
        frames = _integer(j["frames"])
    elif "seconds" in j:
        frames = round(rate * _number(j["seconds"]))
    elif "duration_ticks" in j:
        frames = round(per_tick * _number(j["duration_ticks"]))
    elif src is None:
        frames = round(per_tick * 8 * tpq)
    elif cutoff is not None:
        frames = round(per_tick * cutoff)
    else:
        frames = max((x[1] for x in events), default=0) + round(rate * 0.5)
    tail = round(rate * _number(j.get("tail_seconds", 0)))
    if frames <= 0 or tail < 0:
        raise ValueError("Provide a positive excerpt and nonnegative tail_seconds")
    stop = frames
    truncated = sum(start < stop < end for start, end, *_ in events)
    omitted = sum(start >= stop for start, *_ in events)
    events = [(start, min(end, stop), *fields) for start, end, *fields in events if start < stop]
    frames = stop + tail
    text = f"{rate} {frames} {tempo:.17g}\n" + "".join(" ".join(map(str, e)) + "\n" for e in events)
    blob = text.encode("ascii")
    return blob, dict(
        sample_rate=rate,
        frames=frames,
        bpm=tempo,
        ticks_per_quarter=tpq,
        notes=len(events),
        content_frames=stop,
        tail_frames=tail,
        omitted_notes=omitted,
        truncated_notes=truncated,
        muted_omitted=muted,
        outside_part=outside,
        clipped_to_part=clipped,
        phrase_sha256=sha(blob),
        channels=2,
    )


def _render(preset, notes, fmt, cp, resources):
    # Each side uses its own instance. Parallel loading can spike commit or
    # collide in a sample library. No pre-existing device or insert chain used.
    if cp:
        cp()
    d = resources.enter_context(desk.transient())
    cid = desk._supply(d, preset)
    fresh(d / "phrase.tsv", notes)
    proc = desk._start(d, cid, "render")
    desk._finished(d, proc, cp)
    audio = d / "preview.f32"
    if audio.stat().st_size != fmt["frames"] * 8:
        raise ValueError("Offline preview stopped at the wrong frame")
    from .core.loudness import _stream

    with audio.open("rb") as f:
        lufs, tp, peak = _stream(f, fmt["sample_rate"], 2, 3, 4, fmt["frames"])
    return dict(
        wave=audio,
        instrument=desk._identity(d, cid),
        input_sha256=sha(preset),
        raw_lufs=lufs,
        raw_peak=peak,
        peak_estimate=tp,
        silent=peak == 0.0,
    )


def _gains(items, match):
    levels = [q["raw_lufs"] for q in items]
    matched = bool(match and len(items) > 1 and None not in levels)
    trims = [(min(levels) - q["raw_lufs"]) if matched else 0.0 for q in items]
    ceiling = max([1.0, *(q["peak_estimate"] * 10.0 ** (trim / 20.0) for q, trim in zip(items, trims))])
    for q, gain in zip(items, trims):
        # Only turn down. Never clip or extrapolate from a meter with no reading.
        if ceiling > 1.0:
            gain -= 20.0 * math.log10(ceiling / 0.98)
        q["gain_db"] = gain
        q["estimated_lufs"] = q["raw_lufs"] + gain if q["raw_lufs"] is not None else None
    return matched


def _save(output, rows, fmt, cp):
    output.parent.mkdir(exist_ok=True, parents=True)
    if output.suffix.casefold() != ".wav":
        raise ValueError("Use a new WAV path")
    with TemporaryDirectory(dir=output.parent, prefix=".audition-") as temp:
        staged = Path(temp) / "preview.wav"
        _pcm(staged, rows, fmt, cp)
        if cp:
            cp()
        if os.name == "nt":
            staged.rename(output)
        else:
            os.link(staged, output)


def _pcm(output, rows, fmt, cp):
    from .core.loudness import _np

    with output.open("xb") as file, wave.open(file, "wb") as wf:
        wf.setparams((2, 2, fmt["sample_rate"], fmt["frames"] * len(rows), "NONE", ""))
        for row in rows:
            gain = 10.0 ** (row["gain_db"] / 20.0) * 32767.0
            with row.pop("wave").open("rb") as f:
                while block := f.read(8 * 32768):
                    if cp:
                        cp()
                    if _np is not None:
                        values = _np.frombuffer(block, dtype="<f4")
                        pcm = (
                            _np.rint(values.astype("float64") * gain)
                            .clip(-32768, 32767)
                            .astype("<i2")
                            .tobytes()
                        )
                    else:
                        vals = array.array("f", block)
                        if sys.byteorder != "little":
                            vals.byteswap()
                        ints = array.array("h", (max(-32768, min(32767, round(x * gain))) for x in vals))
                        if sys.byteorder != "little":
                            ints.byteswap()
                        pcm = ints.tobytes()
                    wf.writeframesraw(pcm)
    with wave.open(str(output), "rb") as f:
        if (
            f.getnchannels() != 2
            or f.getframerate() != fmt["sample_rate"]
            or f.getnframes() != fmt["frames"] * len(rows)
        ):
            raise ValueError("Incomplete WAV preview")


def _file(f, j):
    raw = Path(f).read_bytes()
    if not j.get("as_stored"):
        cid, state, emit = desk.decode(raw)
        if cid == desk.VITAL:
            repair = desk.synth_vital_pcm.prepare(state, raw, Path(f))
            if repair and repair[0] != state["settings"]["sample"]:
                state["settings"]["sample"] = repair[0]
                raw = emit(state)
    return raw


def _inputs(raw, j, cp, studio):
    """Always start each variant from the same unmodified input, including after a failed trial."""
    from .synth_patch import draft
    from .synth_bank import Rack

    from . import synth_init
    from .synth_bank import named_bank
    explicit_bank = j.get("rack_bank")
    from .synth_codec import NEXUS, decode

    entries = j.get("variants")
    if entries is None:
        entries = [{}]
    if not isinstance(entries, list) or not entries:
        raise ValueError("variants takes a list of edits or preset sources, each with an optional label")
    bank = Rack(j["rack_bank"]) if j.get("rack_bank") else None
    base = j.get("edits") or []
    # Share a fresh starting state within this comparison only. No cross-job cache.
    templates = {}
    if synth_init.token(j.get("source")):
        templates[synth_init.family(j.get("plugin"))] = raw

    def initial(plugin):
        cid = synth_init.family(plugin)
        if cid not in templates:
            templates[cid] = synth_init.capture(cid, cp)
        return templates[cid]

    against = j.get("against")
    if against:
        if synth_init.token(against):
            first = initial(decode(raw)[0])
        elif against == "original":
            if j.get("editor_session"):
                _, first = desk._manifest(desk._directory(desk._key(j["editor_session"])))
            else:
                first = raw
        else:
            first = _file(against, j)
        yield desk._prepare(first, j, cp), dict(role="reference", label="Init" if synth_init.token(against) else "original")
    for index, v in enumerate(entries):
        if cp:
            cp()
        if isinstance(v, str):
            v = dict(source=v)
        if isinstance(v, list):
            v = dict(edits=v)
        if not isinstance(v, dict):
            raise ValueError(f"variants[{index}] needs edits, source, or an editor take")
        try:
            if sum(k in v for k in ("source", "editor_session", "rack_from")) > 1:
                raise ValueError("Use source, rack_from or editor_session for each variant")
            local_bank = bank
            if "rack_from" in v:
                selected = v.get("rack_bank") or explicit_bank or named_bank(v["rack_from"])
                if local_bank is None or selected != j.get("rack_bank"):
                    local_bank = Rack(selected)
                candidate = local_bank.preset(v["rack_from"])[0]
            elif "editor_session" in v:
                _, candidate, _, _ = desk.read_take(v)
            elif synth_init.token(v.get("source")) or (v.get("plugin") and not v.get("source")):
                local_bank = None
                candidate = initial(v.get("plugin") or decode(raw)[0])
            else:
                candidate = (
                    _file(v["source"], j) if v.get("source") and v["source"] != j.get("source") else raw
                )
            edits = base + v.get("edits", [])
            name = v.get("rack_from") or (Path(v["source"]).stem if v.get("source") else j.get("rack_from"))
            if v.get("plugin") and not (v.get("rack_from") or v.get("editor_session")) and (not v.get("source") or synth_init.token(v.get("source"))):
                name = f"{v['plugin']} Init"
            note = dict(role="candidate", label=v.get("label", v.get("name", name or f"take {index + 1}")))
            if edits:
                if local_bank and decode(candidate)[0] != NEXUS:
                    local_bank = None
                candidate, changes = draft(studio, candidate, edits, local_bank, cp=cp)
                note["patch_sha256"] = sha(candidate)
                if changes.get("destination"):
                    note["rack"] = changes["destination"]
                    if "label" not in v and "name" not in v:
                        note["label"] = note["rack"]
                if "handles" in changes:
                    note["handles"] = changes["handles"]
            candidate = desk._prepare(candidate, j, cp)
            for controls in (j.get("parameters"), v.get("parameters")):
                if controls:
                    from .synth_panel import audition_patch
                    candidate, changes = audition_patch(candidate, controls, cp)
                    note.setdefault("parameters", []).extend(changes)
                    note["patch_sha256"] = sha(candidate)
            yield candidate, note
        except (ValueError, TypeError, KeyError, OSError) as exc:
            raise ValueError(f"variants[{index}]: {exc}") from exc


def audition(raw, j, cp, *, studio=None):
    j, origin = _part(j, studio)
    blob, fmt = phrase(j)
    if origin is not None:
        fmt["midi_source"] = origin
    output = Path(j["output"]).resolve() if j.get("output") else None
    if output is not None and (output.exists() or output.suffix.casefold() != ".wav"):
        raise ValueError("Use a new WAV output path")
    if output is None:
        output = desk._home() / "previews" / (uuid4().hex + ".wav")
    with ExitStack() as resources:
        rows = []
        for data, label in _inputs(raw, j, cp, studio):
            rows.append(dict(_render(data, blob, fmt, cp, resources), **label))
            if j.get("analyze", j.get("hearing", True)) and rows[-1].get("wave"):
                from . import synth_hearing

                rows[-1]["hearing"] = synth_hearing.summary(rows[-1]["wave"], fmt, blob, cp)
        matched = _gains(rows, j.get("match_loudness", True))
        compared = bool(len(rows) > 1 and j.get("analyze", j.get("hearing", True)))
        if compared:
            from . import synth_hearing

            synth_hearing.compare(rows, cp)
        for i, q in enumerate(rows):
            q["start_frame"] = i * fmt["frames"]
            q["start_seconds"] = q["start_frame"] / fmt["sample_rate"]
        raw_report = None
        if "sound_report" in j:
            from .synth_sound_report import report

            raw_report = report(rows, fmt, blob, j.get("sound_report"), cp)
        _save(output, rows, fmt, cp)
    return dict(
        **({"sound_report": raw_report} if raw_report is not None else {}),
        status="saved",
        output=str(output),
        rendered=rows,
        phrase=fmt,
        match_loudness=matched,
        **(
            {
                "comparison": "vs_first = same-frame stereo difference after output gains. Spectrum in Hz bands, pp = percentage points. Free-running oscillators and modulation can vary across renders."
            }
            if compared
            else {}
        ),
        scope="Offline instrument main output. Reference first if given, then the variants in order. No Cubase automation, inserts, device or transport.",
        route="isolated_vst3_audio",
        cubase_changed=False,
    )
