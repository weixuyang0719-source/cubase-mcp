"""Music notation, shorthand position parsing, reverse bar:beat formatting, and tempo math.

Pitch naming follows Cubase / Yamaha convention where Middle C (MIDI 60) is C3.
"""

from __future__ import annotations

from bisect import bisect_right
from dataclasses import dataclass
from fractions import Fraction
import math
import re
import struct
from typing import Literal

from .core.tick_inputs import display_ticks_per_16th, position_fields
from .core.music import TICKS_PER_16TH
from .core.music import MusicalPosition, Position, ProjectPosition, ProjectSeconds, ProjectTick, ScoreGrid, Tick

_NOTE_NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
_LETTER_SEMITONE = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
_NOTE_RE = re.compile(r"^\s*([A-Ga-g])\s*([#♯sSbB♭]?)\s*(-?\d+)\s*$")
_TICK_STR_RE = re.compile(r"^\s*tick\s*[:=]\s*(-?\d+(?:\.\d+)?)\s*$", re.IGNORECASE)
_SEC_STR_RE = re.compile(r"^\s*(\d+(?:\.\d+)?)\s*s(?:ec(?:onds?)?)?\s*$", re.IGNORECASE)

# Standard MIDI 1.0 Control Change names commonly used in Cubase.
CC_NAMES: dict[int, str] = {
    0: "Bank Select MSB",
    1: "Modulation",
    2: "Breath Controller",
    4: "Foot Controller",
    5: "Portamento Time",
    6: "Data Entry MSB",
    7: "Channel Volume",
    8: "Balance",
    10: "Pan",
    11: "Expression",
    12: "Effect Control 1",
    13: "Effect Control 2",
    32: "Bank Select LSB",
    64: "Sustain Pedal",
    65: "Portamento On/Off",
    66: "Sostenuto",
    67: "Soft Pedal",
    68: "Legato Footswitch",
    69: "Hold 2",
    70: "Sound Variation",
    71: "Resonance / Timbre",
    72: "Release Time",
    73: "Attack Time",
    74: "Filter Cutoff / Brightness",
    75: "Decay Time",
    76: "Vibrato Rate",
    77: "Vibrato Depth",
    78: "Vibrato Delay",
    84: "Portamento Control",
    91: "Reverb Send",
    92: "Tremolo Depth",
    93: "Chorus Send",
    94: "Detune / Celeste",
    95: "Phaser Depth",
    120: "All Sound Off",
    121: "Reset All Controllers",
    123: "All Notes Off",
}


def cc_name(controller: int) -> str | None:
    """Return the standard human name for a MIDI CC number, if known."""
    return CC_NAMES.get(controller)


def midi_to_note_name(pitch: int) -> str:
    """Convert MIDI pitch 0..127 to Cubase note name (C3 = MIDI 60)."""
    if type(pitch) is not int or not 0 <= pitch <= 127:
        raise ValueError(f"MIDI pitch must be an integer from 0 to 127, got {pitch!r}.")
    octave = (pitch // 12) - 2
    return f"{_NOTE_NAMES[pitch % 12]}{octave}"


def parse_pitch(value: int | str) -> int:
    """Parse an integer MIDI pitch (0..127) or Cubase note name ('C3' = 60, 'F#4', 'Bb2')."""
    if type(value) is int:
        if 0 <= value <= 127:
            return value
        raise ValueError(f"MIDI pitch integer must be in 0..127, got {value}.")
    if isinstance(value, str):
        match = _NOTE_RE.fullmatch(value)
        if not match:
            raise ValueError(
                f"Invalid pitch {value!r}. Use MIDI 0..127 or a Cubase note name like 'C3' (MIDI 60), 'F#4', or 'Bb2'."
            )
        letter = match.group(1).upper()
        accidental = match.group(2)
        octave = int(match.group(3))
        semitone = _LETTER_SEMITONE[letter]
        if accidental in ("#", "♯", "s", "S"):
            semitone += 1
        elif accidental in ("b", "B", "♭"):
            semitone -= 1
        pitch = (octave + 2) * 12 + semitone
        if not 0 <= pitch <= 127:
            raise ValueError(
                f"Note {value!r} resolves to MIDI {pitch}, outside 0..127 (Cubase convention: C3 = 60, range C-2..G8)."
            )
        return pitch
    raise ValueError(f"Pitch must be a MIDI integer (0..127) or note name string (e.g. 'C3'), got {type(value).__name__}.")


def parse_position(
    value: Position | ProjectTick | ProjectSeconds | dict | str,
    *,
    allow_seconds: bool = False,
) -> ProjectPosition:
    """Parse a flexible musical position (string shorthand, dict, or typed model)."""
    if isinstance(value, (Position, ProjectTick)):
        return value
    if isinstance(value, ProjectSeconds):
        if not allow_seconds:
            raise ValueError("This tool requires a musical position (bar/beat/tick or project_tick), not seconds.")
        return value
    if isinstance(value, str):
        if m := _TICK_STR_RE.fullmatch(value):
            raw = m.group(1)
            tick: Tick = float(raw) if "." in raw else int(raw)
            return ProjectTick(project_tick=tick)
        if m := _SEC_STR_RE.fullmatch(value):
            if not allow_seconds:
                raise ValueError(f"Seconds position {value!r} is not allowed here; use 'bar:beat' or project_tick.")
            return ProjectSeconds(project_seconds=float(m.group(1)))
        # Strictly by field count (core/tick_inputs.py): 4 fields = Cubase's bar.beat.16th.tick, 3 = bar:beat:tick.
        if (pos := position_fields(value)) is not None:
            return pos
        raise ValueError(
            f"Invalid position {value!r}. Use Cubase's bar.beat.16th.tick ('3.2.3.0' = bar 3, beat 2, third 16th; "
            f"120 ticks per 16th), 'bar:beat' ('2:1'), 'bar:beat:tick' ('2:1:240', 480/quarter), 'tick:960', "
            f"or {{'bar': 2, 'beat': 1}}."
        )
    if isinstance(value, dict):
        if "project_seconds" in value:
            if not allow_seconds:
                raise ValueError("Seconds position is not allowed here; use bar/beat/tick or project_tick.")
            return ProjectSeconds.model_validate(value)
        if "project_tick" in value:
            return ProjectTick.model_validate(value)
        return Position.model_validate(value)
    raise ValueError(f"Unsupported position value: {value!r}.")


def parse_musical_position(value: MusicalPosition | dict | str) -> MusicalPosition:
    """Parse a musical-only position (no raw seconds)."""
    parsed = parse_position(value, allow_seconds=False)
    assert isinstance(parsed, (Position, ProjectTick))
    return parsed


def tick_literal(value: Tick) -> str:
    """A parseable exact fallback. The position grammar takes plain decimal text, not exponents."""
    if isinstance(value, int) or float(value).is_integer():
        return f"tick:{int(value)}"
    from decimal import Decimal
    return f"tick:{Decimal(str(value)):f}"


def beat_coordinates(grid: ScoreGrid, tick: Tick) -> tuple[int, int, Tick]:
    """Decompose a nonnegative project tick without display rounding. Keep this path for edits."""
    idx = bisect_right(grid.meters, tick, key=lambda m: m.native_tick) - 1
    meter = grid.meters[max(0, idx)]
    unit, remainder = divmod(4 * grid.ppq, meter.beat_unit)
    if remainder:
        unit = 4 * grid.ppq / meter.beat_unit
    bars, in_bar = divmod(tick - meter.native_tick, unit * meter.beats)
    beats, offset = divmod(in_bar, unit)
    return meter.bar_index + int(bars) + 1, int(beats) + 1, offset


def format_tick_position(grid: ScoreGrid, project_tick: Tick) -> dict:
    """Mirror position_wire::tickToDisplay. The tiny bias is in DISPLAY ticks, before meter lookup."""
    if not math.isfinite(project_tick):
        raise ValueError("Project tick must be finite.")
    if project_tick < 0:
        return {"bar": None, "beat": None, "tick": None, "formatted": tick_literal(project_tick)}
    n = display_ticks_per_16th()
    k = n / TICKS_PER_16TH
    # Nudge only the display copy. A sub-tick just before a beat or signature change can now
    # move into the next beat/bar. Splitting first and rounding the remainder produced a fifth 16th.
    whole = isinstance(project_tick, int) or project_tick.is_integer()
    shown = int(project_tick) if whole else project_tick + 0.001 / k
    bar, beat, rem = beat_coordinates(grid, shown)
    sixteenth = int(rem // TICKS_PER_16TH) + 1
    if whole and isinstance(rem, int):
        display_tick = (rem * n // TICKS_PER_16TH) % n
        tick_val = rem
    else:
        display_tick = int(math.fmod(rem * k, n))
        # Keep the original fractional beat coordinate, except where the display actually
        # carried across a project tick. Never feed this projection back into musical edits.
        raw = project_tick - (shown - rem)
        edge = math.floor(rem)
        tick_val = edge if raw <= edge else raw
    return {"bar": bar, "beat": beat, "tick": tick_val, "sixteenth": sixteenth,
            "display_tick": display_tick, "formatted": f"{bar}.{beat}.{sixteenth}.{display_tick}"}


def compact_position(grid: ScoreGrid | None, tempo: "TempoMap | None" = None, *,
                     tick: Tick | None = None, seconds: float | None = None) -> dict | None:
    """One compact position object for a result row: {"bbt": "bar.beat.16th.tick" (as Cubase shows it), "tick":
    project tick (480/quarter), "seconds": s}.

    The project tick is the primary coordinate. When the row only carries seconds, the tick comes from Cubase's
    tempo map (and the reverse for seconds); a key is left out when it cannot be derived. None when nothing is known.
    """
    try:
        if tick is None and seconds is not None and tempo is not None and math.isfinite(seconds):
            tick = tempo.seconds_to_tick(seconds)
        if seconds is None and tick is not None and tempo is not None and math.isfinite(float(tick)):
            seconds = tempo.tick_to_seconds(float(tick))
    except (ValueError, ArithmeticError):
        pass
    out: dict = {}
    if tick is not None and grid is not None and math.isfinite(float(tick)) and tick >= 0:
        pos = format_tick_position(grid, tick)
        out["bbt"] = pos["formatted"]
    if tick is not None and math.isfinite(float(tick)):
        out["tick"] = int(tick) if isinstance(tick, float) and tick.is_integer() else tick
    if seconds is not None and math.isfinite(seconds):
        out["seconds"] = seconds
    return out or None


def duration_beats_to_ticks(beats: float, grid: ScoreGrid, start_tick: Tick | None = None) -> Tick:
    """Convert beat duration (quarter notes in 4/4, or beat unit of the active meter at start_tick) to ticks."""
    if not math.isfinite(beats) or beats <= 0:
        raise ValueError("duration_beats must be a positive finite number.")
    # By convention in DAWs and music theory, 1 beat = 1 quarter note when no meter context overrides,
    # or the active meter's beat unit at start_tick. Here we use quarter-note PPQ (1.0 = quarter note,
    # matching Cubase Key Editor beat notation in 4/4 and standard DAW MCP conventions).
    ticks_exact = Fraction(str(beats)) * grid.ppq
    if ticks_exact.denominator == 1:
        return int(ticks_exact)
    return float(ticks_exact)


def ticks_to_beats(duration_ticks: Tick, ppq: int) -> float:
    """Convert native ticks to quarter-note beats (rounded cleanly)."""
    value = float(duration_ticks) / float(ppq)
    return round(value, 6)


def db_to_linear(db: float | Literal["negative_infinity"]) -> float:
    """Convert dB gain to linear gain (0 dB -> 1.0, -6 dB -> ~0.5012, negative_infinity -> 0.0)."""
    if db == "negative_infinity":
        return 0.0
    if not math.isfinite(db):
        raise ValueError("dB value must be finite or 'negative_infinity'.")
    if db <= -120.0:
        return 0.0
    return float(10.0 ** (db / 20.0))


def linear_to_db(gain: float) -> float | Literal["negative_infinity"]:
    """Convert linear gain to dB."""
    if not math.isfinite(gain) or gain < 0:
        raise ValueError("Linear gain must be nonnegative and finite.")
    if gain <= 1e-6:
        return "negative_infinity"
    return round(20.0 * math.log10(gain), 2)


@dataclass(frozen=True)
class TempoNode:
    tick: float
    seconds: float
    bpm: float
    spb: float
    curve_type_raw: int


@dataclass(frozen=True)
class TempoMap:
    ppq: int
    nodes: tuple[TempoNode, ...]
    fast_path_bpm: float | None = None
    fast_path_mode: bool | None = None

    @classmethod
    def from_native_nodes(cls, frame: dict, ppq: int = 480) -> TempoMap | None:
        fp_bpm = frame.get("fast_path_bpm")
        fp_mode = frame.get("fast_path_mode")
        if fp_mode is True:
            # The pinned fixed-time converters use f32(60 / f32(BPM)) and
            # 480 native ticks per quarter. Tempo Track nodes are inactive.
            if ppq != 480 or type(fp_bpm) not in (float, int) or not math.isfinite(fp_bpm) or fp_bpm <= 0:
                return None

            def float32(value: float) -> float:
                return struct.unpack("<f", struct.pack("<f", value))[0]

            try:
                bpm = float32(fp_bpm)
                spb = float32(60.0 / bpm)
            except (OverflowError, ZeroDivisionError):
                return None
            if not math.isfinite(bpm) or not math.isfinite(spb) or spb <= 0:
                return None
            return cls(ppq, (TempoNode(0.0, 0.0, bpm, spb, 0),), bpm, True)

        raw_nodes = (frame.get("nodes") or {}).get("nodes") if isinstance(frame.get("nodes"), dict) else None
        if not isinstance(raw_nodes, list) or not raw_nodes:
            return None
        parsed: list[TempoNode] = []
        for row in raw_nodes:
            if not isinstance(row, dict) or row.get("payload_valid") is not True:
                return None
            tick = row.get("position_native_coordinate")
            sec = row.get("cached_seconds_raw")
            spb = row.get("seconds_per_beat_raw")
            bpm = row.get("bpm_native_getter_semantics")
            curve = row.get("curve_type_raw", 0)
            if any(type(v) not in (int, float) or not math.isfinite(v) for v in (tick, sec, spb)):
                return None
            if spb <= 0:
                return None
            actual_bpm = float(bpm) if type(bpm) in (int, float) and math.isfinite(bpm) and bpm > 0 else 60.0 / float(spb)
            parsed.append(TempoNode(float(tick), float(sec), actual_bpm, float(spb), int(curve) if type(curve) is int else 0))
        parsed.sort(key=lambda n: n.tick)
        return cls(
            ppq=ppq,
            nodes=tuple(parsed),
            fast_path_bpm=float(fp_bpm) if type(fp_bpm) in (int, float) and math.isfinite(fp_bpm) else None,
            fast_path_mode=fp_mode if isinstance(fp_mode, bool) else None,
        )

    @property
    def initial_bpm(self) -> float:
        return round(self.nodes[0].bpm, 4)

    def bpm_at_tick(self, tick: float) -> float:
        idx = bisect_right(self.nodes, tick, key=lambda n: n.tick) - 1
        idx = max(0, idx)
        return round(self.nodes[idx].bpm, 4)

    def tick_to_seconds(self, tick: float) -> float:
        """Estimate project seconds from native tick using Cubase's cached tempo anchors."""
        if not self.nodes:
            raise ValueError("Tempo map has no nodes.")
        if self.fast_path_mode is True:
            return (self.nodes[0].spb * tick) / self.ppq
        if tick <= self.nodes[0].tick:
            delta_q = (tick - self.nodes[0].tick) / self.ppq
            return self.nodes[0].seconds + delta_q * self.nodes[0].spb
        idx = bisect_right(self.nodes, tick, key=lambda n: n.tick) - 1
        a = self.nodes[idx]
        if idx + 1 >= len(self.nodes):
            return a.seconds + ((tick - a.tick) / self.ppq) * a.spb
        b = self.nodes[idx + 1]
        span_ticks = b.tick - a.tick
        if span_ticks <= 0:
            return a.seconds
        # Detect constant vs BPM-linear ramp using Cubase's cached_seconds_raw difference
        delta_sec_actual = b.seconds - a.seconds
        span_q = span_ticks / self.ppq
        const_sec = span_q * a.spb
        if abs(b.bpm - a.bpm) < 1e-6 or abs(delta_sec_actual - const_sec) <= 1e-5 * max(1.0, delta_sec_actual):
            return a.seconds + ((tick - a.tick) / self.ppq) * a.spb
        # BPM-linear ramp integration matching Cubase's time_grid.inc model
        slope = (b.bpm - a.bpm) / span_q
        delta_q = (tick - a.tick) / self.ppq
        return a.seconds + (60.0 / slope) * math.log1p(slope * delta_q / a.bpm)

    def seconds_to_tick(self, seconds: float) -> float:
        """Convert project seconds back to native project ticks using Cubase's cached tempo anchors."""
        if not self.nodes:
            raise ValueError("Tempo map has no nodes.")
        if self.fast_path_mode is True:
            return (seconds / self.nodes[0].spb) * self.ppq
        if seconds <= self.nodes[0].seconds:
            return self.nodes[0].tick + ((seconds - self.nodes[0].seconds) / self.nodes[0].spb) * self.ppq
        idx = bisect_right(self.nodes, seconds, key=lambda n: n.seconds) - 1
        a = self.nodes[idx]
        if idx + 1 >= len(self.nodes):
            return a.tick + ((seconds - a.seconds) / a.spb) * self.ppq
        b = self.nodes[idx + 1]
        span_sec = b.seconds - a.seconds
        span_ticks = b.tick - a.tick
        if span_sec <= 0 or span_ticks <= 0:
            return a.tick
        span_q = span_ticks / self.ppq
        const_sec = span_q * a.spb
        dt = seconds - a.seconds
        if abs(b.bpm - a.bpm) < 1e-6 or abs(span_sec - const_sec) <= 1e-5 * max(1.0, span_sec):
            return a.tick + (dt / a.spb) * self.ppq
        # Invert BPM-linear ramp: dt = (60/slope) * ln(1 + slope * dQ / bpmA)
        slope = (b.bpm - a.bpm) / span_q
        dq = (a.bpm / slope) * math.expm1(dt * slope / 60.0)
        return a.tick + dq * self.ppq

    def describe(self, grid: ScoreGrid | None = None) -> dict:
        changes = []
        for node in self.nodes:
            entry: dict = {"bpm": round(node.bpm, 4), "project_tick": node.tick, "project_seconds": round(node.seconds, 6)}
            if grid is not None:
                entry["position"] = format_tick_position(grid, node.tick)["formatted"]
            changes.append(entry)
        result = {
            "bpm": self.initial_bpm,
            "is_constant": len(self.nodes) == 1,
            "tempo_changes": changes,
        }
        if self.fast_path_mode is True:
            result["mode"] = "fixed"
        return result
