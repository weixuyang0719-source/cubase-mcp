"""Deterministic symbolic music-theory engine for LLM composition in Cubase (C3 = MIDI 60).

Grounded in multi-agent symbolic composition literature (ComposerX ISMIR 2024, Loop Copilot 2024):
offloads error-prone pitch/voicing/rhythm/micro-timing arithmetic from the LLM into a verified engine
so agents can author progressions, voice-led chords, arpeggios, basslines, and drum grooves cleanly.
"""

from __future__ import annotations

from dataclasses import dataclass
import random
import re
from typing import Any, Literal

from ..musical_notation import midi_to_note_name as format_pitch

PatternKind = Literal[
    "block",
    "arp_up",
    "arp_down",
    "arp_updown",
    "comp_syncopated",
    "piano_ballad",
    "melody_motif",
    "bass_root",
    "bass_octave",
    "bass_walking",
    "ostinato_8th",
    "ostinato_16th",
    "drum_four_on_floor",
    "drum_boom_bap",
    "drum_halftime",
    "drum_trap",
    "drum_pop_rock",
]



def normalize_pattern(value: object) -> object:
    """Blind r32 sent 'drum_half_time' for 'drum_halftime': match names ignoring case, '_', '-' and spaces."""
    if not isinstance(value, str):
        return value
    squash = re.sub(r"[\s_\-]", "", value).casefold()
    names = {re.sub(r"_", "", name): name for name in PatternKind.__args__}
    return names.get(squash) or names.get("drum" + squash) or value


VelocityContour = Literal["flat", "crescendo", "decrescendo", "arch", "accent_downbeat"]

_PC: dict[str, int] = {
    "C": 0, "B#": 0,
    "C#": 1, "Db": 1,
    "D": 2,
    "D#": 3, "Eb": 3,
    "E": 4, "Fb": 4,
    "F": 5, "E#": 5,
    "F#": 6, "Gb": 6,
    "G": 7,
    "G#": 8, "Ab": 8,
    "A": 9,
    "A#": 10, "Bb": 10,
    "B": 11, "Cb": 11,
}

_SCALES: dict[str, tuple[int, ...]] = {
    "major": (0, 2, 4, 5, 7, 9, 11),
    "minor": (0, 2, 3, 5, 7, 8, 10),
    "natural_minor": (0, 2, 3, 5, 7, 8, 10),
    "harmonic_minor": (0, 2, 3, 5, 7, 8, 11),
    "melodic_minor": (0, 2, 3, 5, 7, 9, 11),
    "dorian": (0, 2, 3, 5, 7, 9, 10),
    "phrygian": (0, 1, 3, 5, 7, 8, 10),
    "lydian": (0, 2, 4, 6, 7, 9, 11),
    "mixolydian": (0, 2, 4, 5, 7, 9, 10),
    "pentatonic_major": (0, 2, 4, 7, 9),
    "pentatonic_minor": (0, 3, 5, 7, 10),
    "blues": (0, 3, 5, 6, 7, 10),
}

# Chord quality -> semitone intervals above root
_CHORD_INTERVALS: dict[str, tuple[int, ...]] = {
    "": (0, 4, 7),
    "maj": (0, 4, 7),
    "M": (0, 4, 7),
    "m": (0, 3, 7),
    "min": (0, 3, 7),
    "-": (0, 3, 7),
    "dim": (0, 3, 6),
    "o": (0, 3, 6),
    "aug": (0, 4, 8),
    "+": (0, 4, 8),
    "5": (0, 7),
    "sus2": (0, 2, 7),
    "sus4": (0, 5, 7),
    "sus": (0, 5, 7),
    "6": (0, 4, 7, 9),
    "m6": (0, 3, 7, 9),
    "add9": (0, 4, 7, 14),
    "madd9": (0, 3, 7, 14),
    "add2": (0, 2, 4, 7),
    "madd2": (0, 2, 3, 7),
    "2": (0, 2, 7),  # pop/guitar 'C2' = Csus2 (blind r26)
    "7": (0, 4, 7, 10),
    "dom7": (0, 4, 7, 10),
    "maj7": (0, 4, 7, 11),
    "M7": (0, 4, 7, 11),
    "m7": (0, 3, 7, 10),
    "min7": (0, 3, 7, 10),
    "-7": (0, 3, 7, 10),
    "mMaj7": (0, 3, 7, 11),
    "dim7": (0, 3, 6, 9),
    "o7": (0, 3, 6, 9),
    "m7b5": (0, 3, 6, 10),
    "ø7": (0, 3, 6, 10),
    "ø": (0, 3, 6, 10),
    "7sus4": (0, 5, 7, 10),
    "9": (0, 4, 7, 10, 14),
    "maj9": (0, 4, 7, 11, 14),
    "M9": (0, 4, 7, 11, 14),
    "m9": (0, 3, 7, 10, 14),
    "min9": (0, 3, 7, 10, 14),
    "7b9": (0, 4, 7, 10, 13),
    "7#9": (0, 4, 7, 10, 15),
    "7#11": (0, 4, 7, 10, 18),
    "11": (0, 4, 7, 10, 14, 17),
    "m11": (0, 3, 7, 10, 14, 17),
    "13": (0, 4, 7, 10, 14, 21),
    "maj13": (0, 4, 7, 11, 14, 21),
    "m13": (0, 3, 7, 10, 14, 21),
    # Blind r30/r32: common jazz/pop spellings (aliases below map ^/triangle/degree signs onto these names).
    "9sus4": (0, 5, 7, 10, 14),
    "13sus4": (0, 5, 7, 10, 14, 21),
    "7sus2": (0, 2, 7, 10),
    "6/9": (0, 4, 7, 9, 14),
    "m6/9": (0, 3, 7, 9, 14),
    "add4": (0, 4, 5, 7),
    "add11": (0, 4, 7, 17),
    "aug7": (0, 4, 8, 10),
    "augmaj7": (0, 4, 8, 11),
    "7b5": (0, 4, 6, 10),
    "maj7#11": (0, 4, 7, 11, 18),
    "9#11": (0, 4, 7, 10, 14, 18),
    "7b13": (0, 4, 7, 10, 20),
    "mmaj9": (0, 3, 7, 11, 14),
}

# Spelling -> name in _CHORD_INTERVALS (applied after removing spaces and parentheses; '^', 'Δ', '△' read as 'maj').
_SPELLINGS: dict[str, str] = {
    "9sus": "9sus4", "13sus": "13sus4", "7sus": "7sus4", "sus7": "7sus4", "sus9": "9sus4",
    "69": "6/9", "6add9": "6/9", "m69": "m6/9", "-6/9": "m6/9", "-69": "m6/9",
    "mmaj7": "mMaj7", "minmaj7": "mMaj7", "-maj7": "mMaj7", "mm7": "mMaj7",
    "-maj9": "mmaj9", "minmaj9": "mmaj9",
    "°": "dim", "°7": "dim7", "dim5": "dim",
    "-7b5": "m7b5", "min7b5": "m7b5", "m7-5": "m7b5", "halfdim": "m7b5", "halfdim7": "m7b5",
    "+7": "aug7", "7#5": "aug7", "7+5": "aug7", "7aug": "aug7", "7+": "aug7",
    "+maj7": "augmaj7", "maj7#5": "augmaj7", "maj7+5": "augmaj7",
    "7-5": "7b5", "maj7+11": "maj7#11", "-9": "m9", "-11": "m11", "-13": "m13", "-6": "m6",
    "dom": "7", "dom9": "9", "majadd9": "add9", "madd4": "m", "msus4": "sus4",
}
_SPELLING_ALIASES = {k.casefold(): v for k, v in _SPELLINGS.items()}
_OCTAVE_ONLY_DIGITS = frozenset("01348")  # a single digit after the root that is no chord quality is an octave
_ACCEPTED_BRIEF = ("Accepted after the root: '' / m / dim (°) / aug (+) / 5 / sus2 / sus4 / 6 / m6 / 6/9 / add9 / add2 / "
                   "7 / maj7 (^7, Δ7, M7) / m7 (-7) / mMaj7 / m7b5 (ø) / dim7 (°7) / 7sus4 (7sus) / 9 / maj9 / m9 / 9sus4 "
                   "(9sus) / 7b9 / 7#9 / 7#11 / 7b5 / aug7 (7#5) / 11 / m11 / 13 / maj13 / m13; optional slash bass "
                   "('C/E') and octave digit ('Bb1' = Bb at octave 1, Cubase C3 = MIDI 60)")

_CHORD_RE = re.compile(r"^([A-Ga-g](?:#|[bB])?)([^/]*?)(?:/([A-Ga-g](?:#|[bB])?))?$")
_CHORD_QUALITY_ALIASES = {quality.casefold(): quality for quality in _CHORD_INTERVALS if quality not in {"M", "M7", "M9"}}
_ROMAN_RE = re.compile(r"^([#b]?)(VII|VI|IV|V|III|II|I|vii|vi|iv|v|iii|ii|i)(.*)$")
_ROMAN_DEGREE = {"i": 0, "ii": 1, "iii": 2, "iv": 3, "v": 4, "vi": 5, "vii": 6}


@dataclass(frozen=True)
class ParsedChord:
    symbol: str
    root_pc: int
    intervals: tuple[int, ...]
    bass_pc: int
    beats: float | None = None
    is_rest: bool = False
    quality: str = ""
    octave: int | None = None  # register written in the symbol ('Bb1'); None = the octave argument


def _canonical_quality(quality: str) -> str | None:
    """Name in _CHORD_INTERVALS for a written chord quality, or None."""
    q = quality.strip()
    if q in _CHORD_INTERVALS:
        return q
    if q.casefold() in _CHORD_QUALITY_ALIASES:
        return _CHORD_QUALITY_ALIASES[q.casefold()]
    triangle = any(sym in q for sym in "^Δ△")
    q = re.sub(r"[\s(),]", "", q).replace("Δ", "maj").replace("△", "maj").replace("^", "maj")
    if triangle and q in ("maj", "-maj", "mmaj"):
        q += "7"  # C^ / CΔ = Cmaj7, C-Δ = CmMaj7
    if q in _CHORD_INTERVALS:
        return q
    return _CHORD_QUALITY_ALIASES.get(q.casefold()) or _SPELLING_ALIASES.get(q.casefold())


def octave_notation(chords: list[str]) -> bool:
    """True when every chord in the list is a root plus one digit and at least one digit can only be an octave
    ('D2', 'Bb1', 'G1', 'A1' - blind r30): then '2' in that list is an octave too, not sus2."""
    toks = [c.split(":", 1)[0].strip() for c in chords if isinstance(c, str) and c.strip().lower() not in ("nc", "n.c.", "rest", "-")]
    shaped = [re.fullmatch(r"[A-Ga-g](?:#|b)?(\d)", t) for t in toks]
    return bool(toks) and all(shaped) and any(m.group(1) in _OCTAVE_ONLY_DIGITS for m in shaped)


@dataclass(frozen=True)
class ComposedNote:
    pitch: int
    start_beats: float
    duration_beats: float
    velocity: int
    channel: int = 1

    def to_agent_dict(self, *, start_tick: int, grid_bar_beat_fn=None) -> dict[str, Any]:
        out: dict[str, Any] = {
            "pitch": format_pitch(self.pitch),
            "midi_pitch": self.pitch,
            "start_tick": start_tick,
            "duration_beats": round(self.duration_beats, 4),
            "velocity": self.velocity,
            "channel": self.channel,
        }
        if grid_bar_beat_fn is not None:
            out["start"] = grid_bar_beat_fn(start_tick)
        return out


def parse_key(key: str) -> tuple[int, tuple[int, ...]]:
    """Parse key strings like 'C', 'Am', 'F# minor', 'Eb dorian', 'D major' -> (tonic_pc, scale_intervals)."""
    cleaned = key.strip()
    if not cleaned:
        raise ValueError("Key cannot be empty (e.g. 'C major', 'Am', 'F# dorian').")
    parts = cleaned.split(maxsplit=1)
    root_part = parts[0]
    mode_part = parts[1].strip().lower().replace(" ", "_") if len(parts) > 1 else ""
    if not mode_part and len(root_part) >= 2 and root_part.endswith("m") and root_part[:-1] in _PC:
        root_part, mode_part = root_part[:-1], "minor"
    elif not mode_part:
        mode_part = "major"
    if root_part not in _PC:
        raise ValueError(f"Unknown key tonic {root_part!r}. Use A..G with optional # or b.")
    if mode_part not in _SCALES:
        raise ValueError(f"Unknown scale/mode {mode_part!r}. Supported: {', '.join(sorted(_SCALES))}.")
    return _PC[root_part], _SCALES[mode_part]


def parse_chord(symbol: str, *, key: str = "C major", octave_digits: bool = False) -> ParsedChord:
    """Parse chord symbols ('Cmaj7', 'F#m7b5', 'Dm/F'), Roman numerals ('vi', 'V7', 'bVII'),
    rests ('NC', 'rest'), and optional ':beats' duration suffix (e.g. 'Dm7:2', 'G7:2', 'Cmaj7:4')."""
    tok = symbol.strip()
    if not tok:
        raise ValueError("Chord symbol cannot be empty.")

    custom_beats: float | None = None
    if ":" in tok:
        base_tok, dur_tok = tok.rsplit(":", 1)
        try:
            custom_beats = float(dur_tok.strip())
        except ValueError as exc:
            # Accept '<root>:<quality>' shorthand like 'Bb:maj7' or 'D:m9' (d13-b58) when no numeric suffix is given.
            if re.fullmatch(r"[A-Ga-g][#b]?", base_tok.strip()) and dur_tok.strip():
                tok = base_tok.strip() + dur_tok.strip()
            else:
                raise ValueError(f"Invalid chord duration suffix in {symbol!r}; expected '<chord>:<beats>' e.g. 'Dm7:2'.") from exc
        else:
            if custom_beats <= 0.0 or custom_beats > 64.0:
                raise ValueError(f"Chord duration beats must be in (0, 64], got {custom_beats} in {symbol!r}.")
            tok = base_tok.strip()
            if not tok:
                raise ValueError(f"Missing chord symbol before ':' in {symbol!r}.")
            if ":" in tok:
                r_part, q_part = tok.split(":", 1)
                if re.fullmatch(r"[A-Ga-g][#b]?", r_part.strip()) and q_part.strip():
                    tok = r_part.strip() + q_part.strip()

    tok = tok.replace("6/9", "69")  # '6/9' is a quality, not a slash bass
    if tok.lower() in ("nc", "n.c.", "rest", "-"):
        return ParsedChord(symbol=tok, root_pc=0, intervals=(), bass_pc=0, beats=custom_beats, is_rest=True)

    # 1) Try Roman numeral first (if unambiguous Roman form, avoiding 'I' confusion only since I is not a note A..G!)
    rm = _ROMAN_RE.fullmatch(tok)
    if rm is not None:
        acc, numeral, suffix = rm.group(1), rm.group(2), rm.group(3)
        tonic_pc, scale = parse_key(key)
        deg = _ROMAN_DEGREE[numeral.lower()]
        if len(scale) < 7:
            raise ValueError(f"Roman numerals require a 7-note scale, got key {key!r}.")
        shift = 1 if acc == "#" else -1 if acc == "b" else 0
        root_pc = (tonic_pc + scale[deg] + shift) % 12
        is_minor = numeral.islower()
        # Handle slash bass on Roman numeral if present
        bass_pc = root_pc
        if "/" in suffix:
            suffix, bass_str = suffix.split("/", 1)
            bass_str = bass_str.strip().capitalize()
            if bass_str not in _PC:
                raise ValueError(f"Unknown slash bass {bass_str!r} in {symbol!r}.")
            bass_pc = _PC[bass_str]
        qual = _canonical_quality(suffix) or suffix.strip()
        if qual in ("", "7", "9", "11", "13", "6", "add9") and is_minor:
            qual = "m" + qual
        if qual not in _CHORD_INTERVALS:
            raise ValueError(f"Unsupported chord quality {qual!r} in Roman numeral {symbol!r}. {_ACCEPTED_BRIEF}.")
        return ParsedChord(symbol=tok, root_pc=root_pc, intervals=_CHORD_INTERVALS[qual], bass_pc=bass_pc,
                           beats=custom_beats, quality=qual)

    # 2) Explicit chord symbol
    cm = _CHORD_RE.fullmatch(tok)
    if cm is None:
        raise ValueError(f"Cannot parse chord symbol {symbol!r}. Examples: 'Cmaj7', 'Am9', 'G7b9', 'Dm/F', 'vi7', 'Dm7:2'.")
    root_str, qual_str, bass_str = cm.group(1).capitalize(), cm.group(2).strip(), cm.group(3)
    octave = None
    digit = re.fullmatch(r"(.*?)(\d)", qual_str)
    if digit and _canonical_quality(digit.group(1)) is not None and (
            octave_digits or (digit.group(2) in _OCTAVE_ONLY_DIGITS and _canonical_quality(qual_str) is None)):
        # Blind r30: 'Bb1' = Bb at octave 1 (a register, not a chord quality).
        octave, qual_str = int(digit.group(2)), digit.group(1)
    canonical = _canonical_quality(qual_str)
    if canonical is None:
        raise ValueError(f"Unsupported chord quality {qual_str!r} in {symbol!r}. {_ACCEPTED_BRIEF}.")
    root_pc = _PC[root_str]
    bass_pc = _PC[bass_str.capitalize()] if bass_str else root_pc
    return ParsedChord(symbol=tok, root_pc=root_pc, intervals=_CHORD_INTERVALS[canonical], bass_pc=bass_pc,
                       beats=custom_beats, quality=canonical, octave=octave)


def voice_lead_chord(
    chord: ParsedChord,
    prev_voicing: list[int] | None,
    *,
    center_midi: int = 60,
    min_midi: int = 48,
    max_midi: int = 81,
    include_bass_octave: bool = False,
) -> list[int]:
    """Choose a smooth, minimal-movement voicing within [min_midi, max_midi] (Cubase C3=60)."""
    target_center = sum(prev_voicing) / len(prev_voicing) if prev_voicing else float(center_midi)
    pcs = list(dict.fromkeys((chord.root_pc + iv) % 12 for iv in chord.intervals))

    best_voicing: list[int] | None = None
    best_cost = float("inf")

    # Search compact close/drop inversions across octaves around target_center
    for inv in range(len(pcs)):
        rotated = pcs[inv:] + pcs[:inv]
        for base_oct in range(2, 7):
            notes: list[int] = []
            prev_n = base_oct * 12 + rotated[0] - 1
            for pc in rotated:
                n = (prev_n // 12) * 12 + pc
                while n <= prev_n:
                    n += 12
                notes.append(n)
                prev_n = n
            if notes[0] < min_midi or notes[-1] > max_midi:
                continue
            if prev_voicing:
                mean_pitch = sum(notes) / len(notes)
                cost = abs(mean_pitch - target_center) * 1.4
                # L1 voice-leading distance between closest voices
                for n in notes:
                    cost += min(abs(n - p) for p in prev_voicing)
                # Gentle preference for keeping top note smooth
                cost += 0.6 * abs(notes[-1] - prev_voicing[-1])
            else:
                # First chord: anchor bottom note near requested octave (C3=60) with bass/root at bottom
                cost = abs(notes[0] - center_midi) * 1.2
                if notes[0] % 12 != chord.bass_pc:
                    cost += 6.0
            if cost < best_cost:
                best_cost = cost
                best_voicing = notes

    if best_voicing is None:
        # Fallback clamping around center_midi
        base = max(min_midi, min(max_midi - 12, (center_midi // 12) * 12 + chord.root_pc))
        best_voicing = [max(0, min(127, base + iv)) for iv in chord.intervals]

    if include_bass_octave or chord.bass_pc != chord.root_pc:
        bass = best_voicing[0] - 12
        while bass % 12 != chord.bass_pc:
            bass -= 1
        while bass < max(28, min_midi - 15):
            bass += 12
        if bass < best_voicing[0]:
            best_voicing = [bass, *best_voicing]
    return best_voicing


def _apply_velocity_contour(
    base_vel: int,
    frac: float,
    beat_in_bar: float,
    contour: VelocityContour,
    rng: random.Random,
    humanize_velocity: int,
) -> int:
    delta = 0.0
    if contour == "crescendo":
        delta = (frac - 0.5) * 28.0
    elif contour == "decrescendo":
        delta = (0.5 - frac) * 28.0
    elif contour == "arch":
        delta = (1.0 - abs(frac - 0.5) * 2.0) * 24.0 - 8.0
    elif contour == "accent_downbeat":
        is_down = abs(beat_in_bar - round(beat_in_bar)) < 0.05 and int(round(beat_in_bar)) == 0
        is_beat = abs(beat_in_bar - round(beat_in_bar)) < 0.05
        delta = 12.0 if is_down else (3.0 if is_beat else -8.0)
    jitter = rng.randint(-humanize_velocity, humanize_velocity) if humanize_velocity > 0 else 0
    return max(1, min(127, int(round(base_vel + delta + jitter))))


def _bass_midi(octave: int, bass_pc: int) -> int:
    """Compute bass MIDI pitch using Cubase convention (C3=60 => octave=1 -> C1=36), preserving pitch class."""
    n = (octave + 2) * 12 + bass_pc
    while n < 24:
        n += 12
    while n > 72:
        n -= 12
    return n


def compose_progression(
    chords: list[str],
    *,
    key: str = "C major",
    pattern: PatternKind = "block",
    beats_per_chord: float = 4.0,
    beats_per_bar: float = 4.0,
    octave: int = 3,
    velocity: int | list[int] = 92,
    velocity_contour: VelocityContour = "accent_downbeat",
    gate: float = 0.92,
    swing: float = 0.0,
    humanize_velocity: int = 6,
    humanize_timing_beats: float = 0.0,
    voice_lead: bool = True,
    channel: int = 1,
    seed: int = 42,
) -> dict[str, Any]:
    """Generate a musically voiced, structured note list ready for Cubase MIDI insertion."""
    if not chords and not pattern.startswith("drum_"):
        raise ValueError("Provide at least one chord (e.g. ['Cmaj7', 'Am9', 'Dm7', 'G7']).")
    if beats_per_chord <= 0 or beats_per_bar <= 0:
        raise ValueError("beats_per_chord and beats_per_bar must be positive.")
    if not 0.05 <= gate <= 1.5:
        raise ValueError("gate must be in 0.05..1.5.")
    if not 0.0 <= swing <= 0.45:
        raise ValueError("swing must be in 0.0..0.45 (0=straight, 0.16=triplet shuffle).")
    if not 0 <= octave <= 6:
        raise ValueError("octave must be in 0..6 (Cubase C3=60 -> octave=3).")
    # Blind r27: a list gives one velocity per chord (cycled when shorter than the progression).
    velocities = list(velocity) if isinstance(velocity, (list, tuple)) else [velocity]
    if not velocities or any(type(v) is not int or not 1 <= v <= 127 for v in velocities):
        raise ValueError("velocity must be 1..127 (or a list of such values, one per chord).")
    velocity = velocities[0]
    if not 1 <= channel <= 16:
        raise ValueError("channel must be 1..16.")

    rng = random.Random(seed)
    center_midi = (octave + 2) * 12  # Cubase C3 = 60 -> (3+2)*12 = 60
    min_midi = max(24, center_midi - 12)
    max_midi = min(108, center_midi + 18)

    raw_notes: list[ComposedNote] = []
    voicing_summary: list[dict[str, Any]] = []

    if pattern.startswith("drum_"):
        total_bars = max(1, len(chords) if chords else 4)
        total_beats = total_bars * beats_per_bar
        # Standard GM Drum Map (Cubase C1=36 Kick, D1=38 Snare, F#1=42 Closed Hat, A#1=46 Open Hat)
        KICK, SNARE, CHH, OHH = 36, 38, 42, 46
        for bar_idx in range(total_bars):
            bar_start = bar_idx * beats_per_bar
            if pattern == "drum_four_on_floor":
                for b in range(int(beats_per_bar)):
                    raw_notes.append(ComposedNote(KICK, bar_start + b, 0.25, min(127, velocity + 14), channel))
                    if b in (1, 3):
                        raw_notes.append(ComposedNote(SNARE, bar_start + b, 0.25, min(127, velocity + 6), channel))
                    raw_notes.append(ComposedNote(CHH, bar_start + b, 0.2, max(40, velocity - 18), channel))
                    raw_notes.append(ComposedNote(OHH if b == 3 else CHH, bar_start + b + 0.5, 0.25, max(45, velocity - 6), channel))
            elif pattern == "drum_boom_bap":
                for pos, vel_off in ((0.0, 14), (1.75, 4), (2.5, 10)):
                    if pos < beats_per_bar:
                        raw_notes.append(ComposedNote(KICK, bar_start + pos, 0.25, min(127, velocity + vel_off), channel))
                for pos in (1.0, 3.0):
                    if pos < beats_per_bar:
                        raw_notes.append(ComposedNote(SNARE, bar_start + pos, 0.25, min(127, velocity + 10), channel))
                step = 0.0
                while step < beats_per_bar - 1e-6:
                    raw_notes.append(ComposedNote(CHH, bar_start + step, 0.2, max(40, velocity - (14 if step % 1.0 else 4)), channel))
                    step += 0.5
            elif pattern == "drum_trap":
                # Modern trap: syncopated 808 kick, half-time snare/clap on beat 3, crisp 16th hats + bar-end 32nd roll
                for pos, vel_off in ((0.0, 16), (0.75, 4), (2.25, 10), (3.5, 6)):
                    if pos < beats_per_bar:
                        raw_notes.append(ComposedNote(KICK, bar_start + pos, 0.35, min(127, velocity + vel_off), channel))
                if 2.0 < beats_per_bar:
                    raw_notes.append(ComposedNote(SNARE, bar_start + 2.0, 0.25, min(127, velocity + 14), channel))
                step = 0.0
                while step < beats_per_bar - 1e-6:
                    if step >= beats_per_bar - 0.5 and (bar_idx % 2 == 1):
                        # Crisp 32nd-note hi-hat trap roll at end of even bars
                        raw_notes.append(ComposedNote(CHH, bar_start + step, 0.1, max(45, velocity - 12), channel))
                        raw_notes.append(ComposedNote(CHH, bar_start + step + 0.125, 0.1, max(45, velocity - 4), channel))
                    else:
                        vel_h = max(38, velocity - (18 if (step % 0.5) > 0.01 else 6))
                        raw_notes.append(ComposedNote(CHH, bar_start + step, 0.15, vel_h, channel))
                    step += 0.25
            elif pattern == "drum_pop_rock":
                # Punchy pop/rock 8th-note groove + bar-4 crash/tom turnaround
                CRASH, TOM_HI, TOM_LOW = 49, 48, 43
                if bar_idx == 0:
                    raw_notes.append(ComposedNote(CRASH, bar_start, 0.5, min(127, velocity + 10), channel))
                for pos, vel_off in ((0.0, 14), (1.5, 6), (2.0, 12), (2.5, 4)):
                    if pos < beats_per_bar:
                        raw_notes.append(ComposedNote(KICK, bar_start + pos, 0.25, min(127, velocity + vel_off), channel))
                for pos in (1.0, 3.0):
                    if pos < beats_per_bar:
                        raw_notes.append(ComposedNote(SNARE, bar_start + pos, 0.25, min(127, velocity + 12), channel))
                step = 0.0
                while step < beats_per_bar - 1e-6:
                    if bar_idx == total_bars - 1 and step >= beats_per_bar - 1.0:
                        tom = TOM_HI if step < beats_per_bar - 0.5 else TOM_LOW
                        raw_notes.append(ComposedNote(tom, bar_start + step, 0.25, min(127, velocity + 8), channel))
                    else:
                        raw_notes.append(ComposedNote(CHH, bar_start + step, 0.2, max(42, velocity - (14 if step % 1.0 else 4)), channel))
                    step += 0.5
            else:  # drum_halftime
                for pos, vel_off in ((0.0, 14), (1.5, 6), (3.5, 2)):
                    if pos < beats_per_bar:
                        raw_notes.append(ComposedNote(KICK, bar_start + pos, 0.25, min(127, velocity + vel_off), channel))
                if 2.0 < beats_per_bar:
                    raw_notes.append(ComposedNote(SNARE, bar_start + 2.0, 0.25, min(127, velocity + 12), channel))
                step = 0.0
                while step < beats_per_bar - 1e-6:
                    raw_notes.append(ComposedNote(CHH, bar_start + step, 0.2, max(40, velocity - 12), channel))
                    step += 0.5
    else:
        register_digits = octave_notation(chords)
        parsed_chords = [parse_chord(sym, key=key, octave_digits=register_digits) for sym in chords]
        chord_beats = [ch.beats if ch.beats is not None else beats_per_chord for ch in parsed_chords]
        total_beats = sum(chord_beats)
        tonic_pc, scale_iv = parse_key(key)
        scale_pcs = {(tonic_pc + iv) % 12 for iv in scale_iv}
        prev_v: list[int] | None = None
        cursor_b = 0.0

        for idx, (ch, ch_len) in enumerate(zip(parsed_chords, chord_beats)):
            start_b = cursor_b
            cursor_b += ch_len
            velocity = velocities[idx % len(velocities)]
            if ch.is_rest:
                voicing_summary.append({"chord": ch.symbol, "start_beat": start_b, "beats": ch_len, "notes": []})
                continue
            ch_oct = octave if ch.octave is None else ch.octave  # 'Bb1': the symbol's own register
            ch_center = (ch_oct + 2) * 12
            if voice_lead:
                voicing = voice_lead_chord(ch, prev_v if ch.octave is None else None, center_midi=ch_center,
                                           min_midi=max(24, ch_center - 12), max_midi=min(108, ch_center + 18))
            else:
                base = (ch_oct + 2) * 12 + ch.root_pc
                voicing = [max(0, min(127, base + iv)) for iv in ch.intervals]
            prev_v = voicing
            bass_note = _bass_midi(ch_oct, ch.bass_pc)
            read_as = {"quality": ch.quality or "major", **({"octave": ch.octave} if ch.octave is not None else {})}
            if pattern == "bass_root":
                voicing_summary.append({"chord": ch.symbol, **read_as, "start_beat": start_b, "beats": ch_len, "notes": [format_pitch(bass_note)]})
            elif pattern == "bass_octave":
                voicing_summary.append({"chord": ch.symbol, **read_as, "start_beat": start_b, "beats": ch_len, "notes": [format_pitch(bass_note), format_pitch(min(127, bass_note + 12))]})
            elif pattern == "bass_walking":
                voicing_summary.append({"chord": ch.symbol, **read_as, "start_beat": start_b, "beats": ch_len, "bass_root": format_pitch(bass_note)})
            else:
                voicing_summary.append({"chord": ch.symbol, **read_as, "start_beat": start_b, "beats": ch_len, "notes": [format_pitch(p) for p in voicing]})

            if pattern == "block":
                dur = ch_len * gate
                for p in voicing:
                    raw_notes.append(ComposedNote(p, start_b, dur, velocity, channel))
            elif pattern in ("arp_up", "arp_down", "arp_updown"):
                step = 0.5
                seq = list(voicing)
                if pattern == "arp_down":
                    seq = list(reversed(seq))
                elif pattern == "arp_updown" and len(seq) > 2:
                    seq = seq + list(reversed(seq[1:-1]))
                k = 0
                t = 0.0
                while t < ch_len - 1e-6:
                    p = seq[k % len(seq)]
                    dur = min(step * gate, ch_len - t)
                    raw_notes.append(ComposedNote(p, start_b + t, max(0.05, dur), velocity, channel))
                    t += step
                    k += 1
            elif pattern == "comp_syncopated":
                hits = [(0.0, 1.25), (1.5, 0.75), (2.5, 1.25)]
                t_off = 0.0
                while t_off < ch_len - 1e-6:
                    for off, dur in hits:
                        pos = t_off + off
                        if pos >= ch_len - 1e-6:
                            break
                        actual_dur = min(dur * gate, ch_len - pos)
                        for p in voicing:
                            raw_notes.append(ComposedNote(p, start_b + pos, max(0.05, actual_dur), velocity, channel))
                    t_off += 4.0
            elif pattern == "piano_ballad":
                # Expressive two-hand broken-chord piano ballad (LH root+5th, RH rising/falling chord tones)
                lh_root = _bass_midi(max(1, ch_oct - 1), ch.bass_pc)
                lh_fifth = min(127, lh_root + 7)
                raw_notes.append(ComposedNote(lh_root, start_b, ch_len * gate, max(45, velocity - 4), channel))
                if ch_len >= 1.0:
                    raw_notes.append(ComposedNote(lh_fifth, start_b + 0.5, max(0.25, (ch_len - 0.5) * gate), max(40, velocity - 12), channel))
                rh = list(voicing) + ([min(127, voicing[0] + 12)] if voicing else [])
                t = 1.0
                k = 0
                while t < ch_len - 1e-6 and rh:
                    p = rh[k % len(rh)]
                    raw_notes.append(ComposedNote(p, start_b + t, min(0.5 * gate, ch_len - t), max(40, velocity - (6 if k % 2 else 0)), channel))
                    t += 0.5
                    k += 1
            elif pattern == "melody_motif":
                # Scale- & chord-tone-aware expressive lead melody with rhythmic phrasing and passing tones
                chord_tones = sorted({min(108, p + (12 if p < center_midi else 0)) for p in voicing})
                if not chord_tones:
                    chord_tones = [center_midi]
                motif_rhythm = [(0.0, 1.0), (1.0, 0.5), (1.5, 1.0), (2.5, 0.5), (3.0, 0.75)]
                contour_idx = [0, 1, 2, 1, len(chord_tones) - 1] if idx % 2 == 0 else [len(chord_tones) - 1, 1, 2, 0, 1]
                t_off = 0.0
                while t_off < ch_len - 1e-6:
                    for m_i, (off, dur) in enumerate(motif_rhythm):
                        pos = t_off + off
                        if pos >= ch_len - 1e-6:
                            break
                        target_p = chord_tones[contour_idx[m_i % len(contour_idx)] % len(chord_tones)]
                        # Add subtle diatonic passing tone on offbeat pickup notes
                        if m_i in (1, 3) and rng.random() < 0.45:
                            cand = target_p + (2 if (target_p + 2) % 12 in scale_pcs else (1 if (target_p + 1) % 12 in scale_pcs else 0))
                            if 36 <= cand <= 108:
                                target_p = cand
                        actual_dur = min(dur * gate, ch_len - pos)
                        vel_m = min(127, velocity + (6 if m_i in (0, 2) else -4))
                        raw_notes.append(ComposedNote(target_p, start_b + pos, max(0.1, actual_dur), vel_m, channel))
                    t_off += 4.0
            elif pattern == "bass_root":
                raw_notes.append(ComposedNote(bass_note, start_b, ch_len * gate, min(127, velocity + 6), channel))
            elif pattern == "bass_octave":
                step = 0.5
                t = 0.0
                k = 0
                while t < ch_len - 1e-6:
                    p = bass_note if k % 2 == 0 else min(127, bass_note + 12)
                    raw_notes.append(ComposedNote(p, start_b + t, min(step * gate, ch_len - t), velocity, channel))
                    t += step
                    k += 1
            elif pattern == "bass_walking":
                next_ch = parsed_chords[(idx + 1) % len(parsed_chords)]
                next_oct = octave if next_ch.octave is None else next_ch.octave
                next_bass = _bass_midi(next_oct, next_ch.bass_pc) if not next_ch.is_rest else bass_note
                fifth = bass_note + 7 if bass_note + 7 <= 60 else bass_note - 5
                third = bass_note + (ch.intervals[1] if len(ch.intervals) > 1 else 4)
                approach = next_bass - 1 if next_bass > bass_note else next_bass + 1
                walk = [bass_note, third, fifth, approach]
                step = 1.0
                k = 0
                t = 0.0
                while t < ch_len - 1e-6:
                    raw_notes.append(ComposedNote(max(24, min(72, walk[k % 4])), start_b + t, min(step * gate, ch_len - t), velocity, channel))
                    t += step
                    k += 1
            elif pattern in ("ostinato_8th", "ostinato_16th"):
                step = 0.5 if pattern == "ostinato_8th" else 0.25
                t = 0.0
                while t < ch_len - 1e-6:
                    dur = min(step * gate, ch_len - t)
                    for p in voicing:
                        raw_notes.append(ComposedNote(p, start_b + t, max(0.05, dur), velocity, channel))
                    t += step

    # Apply swing, velocity contour, and subtle humanization deterministically
    final_notes: list[ComposedNote] = []
    for n in raw_notes:
        sb = n.start_beats
        # Offbeat 8th swing
        sub = sb % 1.0
        if swing > 0.0 and abs(sub - 0.5) < 0.02:
            sb += swing * 0.5
        if humanize_timing_beats > 0.0:
            sb = max(0.0, sb + rng.uniform(-humanize_timing_beats, humanize_timing_beats))
        frac = (sb / total_beats) if total_beats > 0 else 0.0
        vel = _apply_velocity_contour(n.velocity, frac, sb % beats_per_bar, velocity_contour, rng, humanize_velocity)
        final_notes.append(ComposedNote(n.pitch, sb, n.duration_beats, vel, n.channel))

    final_notes.sort(key=lambda x: (x.start_beats, x.pitch))
    return {
        "octave_notation": (not pattern.startswith("drum_")) and octave_notation(chords),
        "key": key,
        "pattern": pattern,
        "total_beats": total_beats,
        "note_count": len(final_notes),
        "voicings": voicing_summary,
        "notes": final_notes,
    }
