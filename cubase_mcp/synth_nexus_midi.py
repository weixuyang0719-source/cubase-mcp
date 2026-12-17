"""Nexus ARP MIDI exchange, local files only.

Nexus 5.4.14's own exporter writes type 1, one track, 96 PPQ, channel 1.
An SMF carries performed notes, not the synth's layer graph, Gate knob or ARP mode.
"""

from __future__ import annotations

import io
import math
import re
import struct
from collections import Counter, defaultdict, deque
from fractions import Fraction
from pathlib import Path

if __package__:
    from .adapters import smf_exchange_ops as smf
else:  # Independent tests beside the source checkout
    from cubase_mcp.adapters import smf_exchange_ops as smf

_HINT = (
    "Import each MIDI file into its intended Nexus ARP layer. Import may select Seq. "
    "Mode is an intention only. MIDI lengths do not set or identify Nexus Gate. "
    "Verify the selected layer, rate, mode and Gate in Nexus."
)


def _number(v):
    if isinstance(v, bool):
        raise ValueError("Expected a number, not a switch")
    try:
        return Fraction(str(v).strip())
    except (ValueError, ZeroDivisionError) as e:
        raise ValueError(f"Invalid number or fraction {v!r}") from e


def _int(v, lo, hi, name):
    n = _number(v)
    if n.denominator != 1 or not lo <= n <= hi:
        raise ValueError(f"{name} must be an integer {lo}..{hi}")
    return int(n)


def _rate(value):
    """One written division in whole notes -> exact quarter-note duration."""
    s = re.sub(r"\s+", "", str(value)).lower().replace("triplet", "t").replace("dotted", "d")
    factor = 4
    if s.endswith("t"):
        s, factor = s[:-1], Fraction(8, 3)
    elif s.endswith(("d", ".")):
        s, factor = s[:-1], 6
    n = _number(s) * factor
    if n <= 0:
        raise ValueError("Use a positive division such as 1/8, 1/16T or 1/8D")
    return n


def _label(q):
    whole = q / 4
    for factor, suffix in [(1, ""), (Fraction(2, 3), "T"), (Fraction(3, 2), "D")]:
        candidate = whole / factor
        d = candidate.denominator
        if candidate.numerator == 1 and (d & (d - 1)) == 0:
            return f"1/{d}{suffix}"
    return str(whole)


def _first(d, *names, default=None):
    return next((d[k] for k in names if k in d), default)


def _gate(v):
    s = str(v).strip()
    return _number(s[:-1]) / 100 if s.endswith("%") else _number(v)


def _notes(j, check):
    """Return absolute musical quarters, avoiding floating-point tick drift."""
    part = j.get("notes")
    parent = part if isinstance(part, dict) else {}
    ticks = _int(
        parent.get("ticks_per_quarter", j.get("ticks_per_quarter", j.get("ppq", 96))),
        1,
        32767,
        "ticks_per_quarter",
    )
    base = _int(j.get("ppq", ticks), 1, 32767, "ppq")
    division = _rate(j.get("rate", "1/8"))
    end = Fraction()
    notes = []
    default_pitch = _first(j, "chord", "pitches", "pitch", default=48)
    velocities = j.get("velocities")

    def add(row, pos, length, vel):
        if pos < 0 or length <= 0:
            raise ValueError("Start must be nonnegative and duration positive")
        pitches = _first(row, "chord", "pitches", "pitch", default=default_pitch)
        pitches = pitches if isinstance(pitches, (tuple, list)) else [pitches]
        if not pitches:
            raise ValueError("Empty chord. Use a rest instead")
        channel = _int(row.get("channel", j.get("channel", 1)), 1, 16, "channel")
        velocity = _int(row.get("velocity", vel), 1, 127, "velocity")
        off = _int(row.get("release_velocity", 0), 0, 127, "release_velocity")
        for pitch in pitches:
            notes.append((pos, pos + length, _int(pitch, 0, 127, "pitch"), velocity, channel, off))

    if ("steps" in j) == ("notes" in j):
        raise ValueError("Choose steps or notes")
    if "steps" in j:
        steps = j["steps"]
        if isinstance(steps, str):
            steps = re.sub(r"[\s|,]", "", steps)
        if not isinstance(steps, (list, str)) or not steps:
            raise ValueError("Use a rhythm string or a list of steps")
        if velocities is not None and (not isinstance(velocities, list) or len(velocities) != len(steps)):
            raise ValueError("velocities takes one item per step, including rests")
        for i, cell in enumerate(steps):
            if i % 128 == 0:
                check()
            try:
                if cell in (None, False, ".", "-", "_", "0"):
                    continue
                if cell is True or cell in ("x", "X", "1"):
                    row = {}
                elif isinstance(cell, dict):
                    row = cell
                    if row.get("rest"):
                        continue
                elif isinstance(cell, list):
                    row = {"chord": cell}
                elif type(cell) is int:
                    row = {"velocity": cell}
                else:
                    raise ValueError("Use x for a note, . for rest, or per-step velocity/chord/fields")
                v = j.get("velocity", 127) if velocities is None else velocities[i]
                start = i * division + _number(row.get("offset_ticks", 0)) / ticks
                if "duration_ticks" in row:
                    length = _number(row["duration_ticks"]) / ticks
                else:
                    length = division * _gate(row.get("gate", j.get("gate", 1)))
                add(row, start, length, v)
            except (TypeError, ValueError) as exc:
                raise ValueError(f"step {i + 1}: {exc}") from exc
        end = len(steps) * division
    else:
        rows = parent.get("notes", part)
        if not isinstance(rows, list):
            raise ValueError("notes needs a note list or a MIDI Part readback")
        for i, row in enumerate(rows):
            if i % 128 == 0:
                check()
            try:
                if not isinstance(row, dict):
                    raise ValueError("Expected a note object")
                pos = (
                    _number(
                        _first(
                            row, "start_tick", "position", "start", "tick", "position_tick", "start_ticks"
                        )
                    )
                    / ticks
                )
                length = (
                    _number(
                        _first(row, "duration_ticks", "length", "length_ticks", "duration", "duration_tick")
                    )
                    / ticks
                )
                add(row, pos, length, j.get("velocity", 127))
            except (TypeError, ValueError) as exc:
                raise ValueError(f"note {i + 1}: {exc}") from exc
    end = max(end, max((x[1] for x in notes), default=Fraction()))
    wanted = _first(j, "duration_ticks", "length_ticks", default=parent.get("duration_ticks"))
    if wanted is not None:
        requested = _number(wanted) / ticks
        if requested < end:
            raise ValueError("duration_ticks would cut off the requested pattern")
        end = requested
    if not end:
        raise ValueError("Provide notes or a positive duration_ticks for a silent loop")
    return notes, end, base, ticks


def _tempo(j, ticks):
    entries = j.get("tempos")
    if entries is None and not ("bpm" in j or "tempo" in j) and isinstance(j.get("notes"), dict):
        entries = j["notes"].get("tempos")
    if entries is None:
        bpm = j.get("bpm", j.get("tempo"))
        entries = [] if bpm is None else [dict(bpm=bpm)]
    if not isinstance(entries, list):
        raise ValueError("tempos needs a list of {tick, bpm} or {tick, microseconds_per_quarter}")
    result = []
    for t in entries:
        if not isinstance(t, dict):
            raise ValueError("Expected a tempo object")
        pos = _number(t.get("tick", 0)) / ticks
        if pos < 0:
            raise ValueError("tempo tick must be nonnegative")
        us = t.get("microseconds_per_quarter")
        if us is None:
            bpm = _number(t.get("bpm"))
            if bpm <= 0:
                raise ValueError("bpm must be positive")
            us = round(60_000_000 / bpm)
        result.append((pos, _int(us, 1, 0xFFFFFF, "microseconds_per_quarter")))
    return result


def _encode(j, dest, check):
    mido = smf._require_mido()
    notes, end, base, ticks = _notes(j, check)
    tempo = _tempo(j, ticks)
    meta = [(pos, mido.MetaMessage("set_tempo", tempo=us)) for pos, us in tempo]
    parent = j["notes"] if isinstance(j.get("notes"), dict) else {}
    for sig in j.get("time_signatures", parent.get("time_signatures", [])):
        if not isinstance(sig, dict):
            raise ValueError("time_signatures requires {tick, numerator, denominator}")
        pos = _number(sig.get("tick", 0)) / ticks
        meta.append(
            (
                pos,
                mido.MetaMessage(
                    "time_signature",
                    numerator=_int(sig["numerator"], 1, 255, "numerator"),
                    denominator=_int(sig["denominator"], 1, 1 << 255, "denominator"),
                    clocks_per_click=sig.get("clocks_per_click", 24),
                    notated_32nd_notes_per_beat=sig.get("notated_32nd_notes_per_beat", 8),
                ),
            )
        )
    if any(not 0 <= t[0] <= end for t in meta):
        raise ValueError("Tempo or time signature is outside the loop")
    # A PPQ multiple is preferred. If the requested PPQ cannot be preserved,
    # choose a legal exact grid for the music, never round individual notes.
    need = end.denominator
    for i, r in enumerate(notes):
        if i % 256 == 0:
            check()
        need = math.lcm(need, r[0].denominator, r[1].denominator)
        if need > 32767:
            raise ValueError("MIDI cannot represent these ticks exactly. Use fractions such as '1/3'")
    for pos, _ in meta:
        need = math.lcm(need, pos.denominator)
    ppq = math.lcm(need, base)
    if ppq > 32767:
        ppq = smf._target_ppq([need])
    mid = mido.MidiFile(type=1, ticks_per_beat=ppq)
    tr = mido.MidiTrack()
    mid.tracks.append(tr)
    # The existing SMF helper treats metadata bytes as Latin-1. Pass through UTF-8.
    name = str(j.get("name", dest.stem)).encode("utf8").decode("latin1")
    tr.append(mido.MetaMessage("track_name", name=name))
    events = [(int(q * ppq), 0, msg) for q, msg in meta]
    for i, (a, b, key, v, ch, off) in enumerate(notes):
        if i % 128 == 0:
            check()
        events.append((int(a * ppq), 2, mido.Message("note_on", channel=ch - 1, note=key, velocity=v)))
        events.append((int(b * ppq), 1, mido.Message("note_off", channel=ch - 1, note=key, velocity=off)))
    events.append((int(end * ppq), 3, mido.MetaMessage("end_of_track")))
    previous = 0
    for t, _, msg in sorted(events, key=lambda item: item[:2]):
        if t - previous > 0x0FFFFFFF:
            raise ValueError("Delta time exceeds the SMF variable-length field")
        tr.append(msg.copy(time=t - previous))
        previous = t
    check()
    return smf._encode_smf(mid), ticks


def _text(s):
    try:
        return s.encode("latin1").decode("utf8")
    except UnicodeError:
        return s


def _view(mid, rate, check):
    ppq = mid.ticks_per_beat
    notes, tempos, meters, names, unmatched = [], [], [], [], []
    end = overlaps = 0
    counts = Counter()
    for tr, messages in enumerate(mid.tracks, 1):
        pending = defaultdict(deque)
        tick = 0
        for i, msg in enumerate(messages):
            if i % 256 == 0:
                check()
            tick += msg.time
            counts[msg.type] += 1
            if msg.type == "track_name":
                names.append(dict(track=tr, name=_text(msg.name)))
            elif msg.type == "set_tempo":
                tempos.append(
                    dict(
                        tick=tick,
                        microseconds_per_quarter=msg.tempo,
                        bpm=60_000_000 / msg.tempo if msg.tempo else None,
                    )
                )
            elif msg.type == "time_signature":
                meters.append(
                    dict(
                        tick=tick,
                        numerator=msg.numerator,
                        denominator=msg.denominator,
                        clocks_per_click=msg.clocks_per_click,
                        notated_32nd_notes_per_beat=msg.notated_32nd_notes_per_beat,
                    )
                )
            elif msg.type in ("note_on", "note_off"):
                channel, pitch = msg.channel + 1, msg.note
                q = pending[channel, pitch]
                if msg.type == "note_on" and msg.velocity:
                    overlaps += bool(q)
                    q.append((tick, msg.velocity))
                elif q:
                    start, velocity = q.popleft()
                    notes.append(
                        dict(
                            track=tr,
                            start_tick=start,
                            duration_ticks=tick - start,
                            pitch=pitch,
                            channel=channel,
                            velocity=velocity,
                            release_velocity=msg.velocity,
                            start_quarters=str(Fraction(start, ppq)),
                            duration_quarters=str(Fraction(tick - start, ppq)),
                        )
                    )
                else:
                    unmatched.append(
                        dict(
                            track=tr,
                            tick=tick,
                            channel=channel,
                            pitch=pitch,
                            velocity=msg.velocity,
                            event="note_off",
                        )
                    )
        for (channel, pitch), q in pending.items():
            for start, velocity in q:
                unmatched.append(
                    dict(
                        track=tr,
                        tick=start,
                        channel=channel,
                        pitch=pitch,
                        velocity=velocity,
                        event="note_on",
                    )
                )
        end = max(tick, end)
    notes.sort(key=lambda n: (n["start_tick"], n["track"], n["channel"], n["pitch"]))
    tempos.sort(key=lambda t: t["tick"])
    # Rests are silent gaps in the combined note stream, not articulation switches.
    rests, attacks = [], defaultdict(list)
    played = 0
    gcd = end
    for n in notes:
        a, duration = n["start_tick"], n["duration_ticks"]
        gcd = math.gcd(gcd, a, duration)
        if a > played:
            rests.append(dict(start_tick=played, duration_ticks=a - played))
        played = max(played, a + duration)
        attacks[a].append(n["pitch"])
    if played < end:
        rests.append(dict(start_tick=played, duration_ticks=end - played))
    chords = [dict(start_tick=t, pitches=pitches) for t, pitches in attacks.items() if len(pitches) > 1]
    grid, steps = None, None
    if rate is not None or (notes and gcd):
        q = _rate(rate) if rate is not None else Fraction(gcd, ppq)
        cell = q * ppq
        count = end / cell
        places = [1 + pos / cell for pos in attacks]
        aligned = all(v.denominator == 1 for v in places) and count.denominator == 1
        grid = dict(
            division=_label(q),
            whole_note=str(q / 4),
            step_ticks=str(cell),
            basis="requested" if rate is not None else "event_gcd",
            step_count=int(count) if count.denominator == 1 else str(count),
            occupied_steps=[int(t) if t.denominator == 1 else str(t) for t in places],
        )
        # Do not allocate a string for every possible tick of a long sparse track.
        # occupied_steps is always complete, including sub-step positions.
        if aligned and count <= max(4096, 8 * len(notes)):
            occupied = set(places)
            steps = "".join("x" if t in occupied else "." for t in range(1, int(count) + 1))
    return dict(
        format=mid.type,
        track_count=len(mid.tracks),
        tracks=names,
        ppq=ppq,
        ticks_per_quarter=ppq,
        duration_ticks=end,
        duration_quarters=str(Fraction(end, ppq)),
        bpm=tempos[0]["bpm"] if len(tempos) == 1 and not tempos[0]["tick"] else None,
        tempos=tempos,
        time_signatures=meters,
        event_counts=dict(counts),
        note_count=len(notes),
        notes=notes,
        rests=rests,
        chords=chords,
        grid=grid,
        steps=steps,
        unmatched_events=unmatched,
        same_pitch_overlaps=overlaps,
        note_pairing="FIFO per track/channel/pitch",
        midi_channel_base=1,
    )


def _compare(ref, current):
    """Compare musical positions, not raw tick integers or filenames."""

    def events(view, keys):
        return Counter(tuple(row[k] for k in keys) for row in view["notes"])

    times = ("start_quarters", "duration_quarters")
    pitched = times + ("pitch", "channel")
    all_fields = pitched + ("velocity", "release_velocity")
    before = events(ref, all_fields)
    after = events(current, all_fields)

    def tempo(view):
        return [(Fraction(v["tick"], view["ppq"]), v["microseconds_per_quarter"]) for v in view["tempos"]]

    unmatched = bool(ref["unmatched_events"] or current["unmatched_events"])
    return dict(
        notes_equal=before == after and not unmatched,
        duration_equal=ref["duration_quarters"] == current["duration_quarters"],
        timing_equal=events(ref, times) == events(current, times),
        timing_pitch_channel_equal=events(ref, pitched) == events(current, pitched),
        tempos_equal=tempo(ref) == tempo(current),
        removed_notes=sum((before - after).values()),
        added_notes=sum((after - before).values()),
        unpaired_events=unmatched,
        scope="Quarter-note starts and lengths, pitch, channel, velocities, loop length and tempo. Track names, ARP mode and Gate are not compared.",
    )


_NOTE_FIELDS = ("start_quarters", "duration_quarters", "pitch", "channel", "velocity", "release_velocity")


def _pair_notes(source, against, check):
    """Match exact multiplicities first. Other pairings annotate a diff, never rewrite an event."""
    left = source["notes"]
    right = against["notes"]

    def grouped(notes, keys, indices):
        rows = defaultdict(list)
        for n, i in enumerate(indices):
            if not n % 256:
                check()
            rows[tuple(notes[i][k] for k in keys)].append(i)
        return rows

    available = grouped(right, _NOTE_FIELDS, reversed(range(len(right))))
    pending = {}
    free = dict.fromkeys(range(len(right)))
    for i, row in enumerate(left):
        if not i % 256:
            check()
        candidates = available.get(tuple(row[k] for k in _NOTE_FIELDS))
        if candidates:
            del free[candidates.pop()]
        else:
            pending[i] = None
    del available
    pairs = {}
    for basis, keys in [
        ("same_onset_pitch_channel", ("start_quarters", "pitch", "channel")),
        ("same_voice_length_dynamics", _NOTE_FIELDS[1:]),
        ("same_onset_length_channel_dynamics", tuple(k for k in _NOTE_FIELDS if k != "pitch")),
        ("same_onset_length_pitch_dynamics", tuple(k for k in _NOTE_FIELDS if k != "channel")),
        ("same_pitch_channel", ("pitch", "channel")),
    ]:
        if not pending or not free:
            break
        a = grouped(left, keys, pending)
        b = grouped(right, keys, free)
        for n, (key, indices) in enumerate(a.items()):
            if not n % 256:
                check()
            matches = b.get(key)
            if not matches or len(indices) != len(matches):
                continue
            for m, (i, h) in enumerate(zip(indices, matches)):
                if m and not m % 256:
                    check()
                pairs[i] = (h, basis, len(matches) > 1)
                del pending[i], free[h]
        del a, b
    return pairs, pending, free


def _rhythm(view):
    end = view["duration_ticks"]
    gaps = view["rests"]
    trailing = (
        gaps[-1]["duration_ticks"]
        if gaps and gaps[-1]["start_tick"] + gaps[-1]["duration_ticks"] == end
        else 0
    )
    return dict(
        note_count=view["note_count"],
        duration_ticks=end,
        duration_quarters=view["duration_quarters"],
        rests=len(gaps),
        rest_quarters=str(Fraction(sum(r["duration_ticks"] for r in gaps), view["ppq"])),
        trailing_rest_ticks=trailing,
        trailing_rest_quarters=str(Fraction(trailing, view["ppq"])),
        unmatched_events=len(view["unmatched_events"]),
        same_pitch_overlaps=view["same_pitch_overlaps"],
    )


def _difference(source, against, j, check):
    """Pure before/after analysis. Keep both integer scales and use exact musical fractions."""

    def size(key, default):
        raw = j.get(key, default)
        if raw is None and key == "diff_limit":
            return None
        v = _number(raw)
        if v.denominator != 1 or v < 0:
            raise ValueError(f"{key} must be a nonnegative integer")
        return int(v)

    offset = size("diff_offset", 0)
    limit = size("diff_limit", 16)
    check()
    comp = _compare(source, against)
    # Legacy 'reference' counts changes as a removal and an addition. For
    # 'against', distinguish paired edits from records present on only one side.
    del comp["removed_notes"], comp["added_notes"]

    def meters(view):
        return [
            (
                Fraction(v["tick"], view["ppq"]),
                v["numerator"],
                v["denominator"],
                v["clocks_per_click"],
                v["notated_32nd_notes_per_beat"],
            )
            for v in view["time_signatures"]
        ]

    def gaps(view):
        return [
            (Fraction(g["start_tick"], view["ppq"]), Fraction(g["duration_ticks"], view["ppq"]))
            for g in view["rests"]
        ]

    pairs, only_a, only_b = _pair_notes(source, against, check)
    left = source["notes"]
    right = against["notes"]
    same_ppq = source["ppq"] == against["ppq"]
    changes = []
    by_field = Counter()
    max_start = max_length = Fraction()
    pos = 0

    def wanted():
        return pos >= offset and (limit is None or len(changes) < limit)

    for i, a in enumerate(left):
        if not i % 256:
            check()
        if i in only_a:
            if wanted():
                changes.append(dict(kind="source_only", source=dict(a, note_index=i + 1)))
        elif i in pairs:
            h, basis, ordered = pairs[i]
            b = right[h]
            fields = [k for k in _NOTE_FIELDS if a[k] != b[k]]
            by_field.update(fields)
            dt = Fraction(b["start_tick"], against["ppq"]) - Fraction(a["start_tick"], source["ppq"])
            dl = Fraction(b["duration_ticks"], against["ppq"]) - Fraction(a["duration_ticks"], source["ppq"])
            max_start = max(max_start, abs(dt))
            max_length = max(max_length, abs(dl))
            if wanted():
                delta = dict(start_quarters=str(dt), duration_quarters=str(dl))
                if same_ppq:
                    delta.update(
                        start_ticks=b["start_tick"] - a["start_tick"],
                        duration_ticks=b["duration_ticks"] - a["duration_ticks"],
                    )
                changes.append(
                    dict(
                        kind="changed",
                        paired_by=basis,
                        paired_by_order=ordered,
                        fields=fields,
                        source=dict(a, note_index=i + 1),
                        against=dict(b, note_index=h + 1),
                        delta=delta,
                    )
                )
        else:
            continue
        pos += 1
    for n, h in enumerate(only_b):
        if not n % 256:
            check()
        if wanted():
            changes.append(dict(kind="against_only", against=dict(right[h], note_index=h + 1)))
        pos += 1
    nxt = offset + len(changes)
    return dict(
        comp,
        direction="against_minus_source",
        against=str(j["against"]),
        source_ppq=source["ppq"],
        against_ppq=against["ppq"],
        source_sha256=source["sha256"],
        source_rhythm=_rhythm(source),
        against_rhythm=_rhythm(against),
        rests_equal=gaps(source) == gaps(against),
        time_signatures_equal=meters(source) == meters(against),
        exact_notes=len(left) - len(pairs) - len(only_a),
        changed_notes=len(pairs),
        source_only_notes=len(only_a),
        against_only_notes=len(only_b),
        paired_by_order=sum(ordered for _, _, ordered in pairs.values()),
        changed_fields=dict(by_field),
        max_abs_start_delta_quarters=str(max_start) if pairs else None,
        max_abs_duration_delta_quarters=str(max_length) if pairs else None,
        difference_count=pos,
        differences=changes,
        diff_limit=limit,
        diff_offset=offset,
        next_diff_offset=nxt if changes and nxt < pos else None,
        alignment="Note indices start at 1, musical positions at 0. Exact multisets first, then equal-sized groups by shared fields, in note order. Pairing is descriptive, not an edit history. Ticks are subtracted only at equal PPQ. No audio timing or ARP mode is inferred.",
    )


def _one(j, check):
    check()
    label = j.get("layer")
    if j.get("track") is not None or j.get("editor_session") is not None:
        raise ValueError("ARP MIDI is file-only. Use source for reading or output for a new file.")
    result = dict(
        layer=label,
        mode_intent=j.get("mode"),
        cubase_changed=False,
        host_state="not_submitted",
        native_imported=False,
        hint=_HINT,
    )
    src = j.get("source")
    output = j.get("output")
    if j.get("against") is not None and (src is None or j.get("reference") is not None):
        raise ValueError(
            "Use source and against for a read-only comparison, or reference for a separate job"
        )
    if src is not None:
        if output is not None or "notes" in j or "steps" in j:
            raise ValueError("Read source separately from generating a new pattern")
        mid, digest = smf._read_smf(src)
        result.update(status="ok", source=str(src), sha256=digest)
    else:
        if not output:
            raise ValueError("Provide a new .mid output path")
        path = Path(output)
        if path.suffix.casefold() not in (".mid", ".midi", ".smf"):
            raise ValueError("Use a MIDI output (.mid, .midi or .smf)")
        data, ticks = _encode(j, path, check)
        mid = smf._require_mido().MidiFile(file=io.BytesIO(data), clip=False)
        result.update(input_ticks_per_quarter=ticks)
    rate = j.get("rate", "1/8" if "steps" in j else None)
    result.update(_view(mid, rate, check))
    if j.get("against") is not None:
        check()
        other, digest = smf._read_smf(j["against"])
        result["comparison"] = dict(
            _difference(result, _view(other, rate, check), j, check), against_sha256=digest
        )
    if j.get("reference"):
        other, digest = smf._read_smf(j["reference"])
        result["comparison"] = dict(_compare(_view(other, rate, check), result), reference_sha256=digest)
    if src is None:
        if isinstance(j.get("notes"), dict):
            kinds = j["notes"].get("event_counts", {})
            other = sorted(
                set(kinds)
                - {"track_name", "time_signature", "set_tempo", "note_on", "note_off", "end_of_track"}
            )
            if other:
                result["not_in_new_note_pattern"] = other
        check()
        path.parent.mkdir(parents=True, exist_ok=True)
        proof = smf._save_new(path, data)
        result.update(status="saved", output=proof["path"], bytes=proof["bytes"], sha256=proof["sha256"])
    return result


class _Interrupted(Exception):
    pass


def arp(j=None, cp=None, **kwargs):
    """One file or independent layer jobs. Never starts the plug-in or a DAW."""
    if j is not None and not isinstance(j, dict):
        raise ValueError("Expected an arp job")
    args = {**(j or {}), **kwargs}

    def check():
        if cp:
            try:
                cp()
            except Exception as exc:
                raise _Interrupted() from exc

    try:
        layers = args.pop("layers", None)
        if layers is None:
            return _one(args, check)
        if not isinstance(layers, dict) or not layers:
            raise ValueError("layers expects a mapping of layer labels to file jobs")
        shared_read = args.get("source") is not None and all(
            isinstance(spec, dict) and spec.get("against", args.get("against")) is not None
            for spec in layers.values()
        )
        if (len(layers) > 1 and "output" in args) or ("source" in args and not shared_read):
            raise ValueError("Supply each layer's source or output in the layer job")
        out = {}
        for label, spec in layers.items():
            check()
            try:
                if not isinstance(spec, dict):
                    raise ValueError("Expected a layer object")
                out[label] = _one({**args, **spec, "layer": label}, check)
            except (
                ValueError,
                KeyError,
                TypeError,
                OSError,
                EOFError,
                IndexError,
                OverflowError,
                struct.error,
                RuntimeError,
            ) as exc:
                out[label] = dict(layer=label, status="incomplete", error=str(exc) or type(exc).__name__)
        ok = all(row["status"] in ("ok", "saved") for row in out.values())
        return dict(
            status="ok" if ok else "incomplete",
            layers=out,
            host_state="not_submitted",
            cubase_changed=False,
            native_imported=False,
            hint=_HINT,
        )
    except _Interrupted as stop:
        raise stop.__cause__ from None
