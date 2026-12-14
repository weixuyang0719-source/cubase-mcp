"""One repeat spec for every "place this several times" input (deploy 27, phase 3).

Shape (same in audio_event_edit duplicate, part_duplicate, automation_edit add_points, midi_add_notes):
    {"every": <length>, "count": N}        N placements made by the call
    {"every": <length>, "until": <pos>}    placements whose start lies before <pos>
<length>: a number = quarter-note beats; or text '2 beats', '1 bar', '240 ticks', '0.5s'; a grid value '1/16', '1/8T'
(triplet), '1/8D' (dotted); or Cubase's length fields bars.beats.16ths.ticks ('0.1.2.0' = a beat and two 16ths). Bars follow the meter map
(placement k is k*n bars later at the same beat/tick), so meter changes are honoured. Relative offsets inside a
pattern (automation points, notes) use the same length syntax.
"""

from __future__ import annotations

from bisect import bisect_right
from dataclasses import dataclass
import math
import re
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field, model_validator

from .music import Position, ScoreGrid

MAX_PLACEMENTS = 4096  # pass 3 (owner: no count cap beyond Cubase's); was 256

Unit = Literal["beat", "bar", "tick", "s", "bbst"]
_UNITS: dict[str, Unit] = {
    "": "beat", "b": "beat", "beat": "beat", "beats": "beat", "q": "beat",
    "bar": "bar", "bars": "bar", "m": "bar",
    "t": "tick", "tick": "tick", "ticks": "tick",
    "s": "s", "sec": "s", "secs": "s", "second": "s", "seconds": "s",
}
_LENGTH = re.compile(r"\s*([+-]?(?:\d+(?:\.\d*)?|\.\d+))\s*([a-z]*)\s*", re.I)


class Repeat(BaseModel):
    """count placements (or all before until), every apart; without a start, the first is one step after the source."""

    model_config = ConfigDict(extra="forbid")

    every: float | str = Field(description="Beats, '1 bar', '240 ticks', '0.5s', '1/16', '1/8T', '1/8D' or '0.1.2.0'.")
    count: int | None = Field(default=None, ge=1, le=MAX_PLACEMENTS)
    until: str | None = None

    @model_validator(mode="after")
    def _one_limit(self):
        if self.count is None and self.until is None:
            raise ValueError("repeat needs count or until (or both: it stops at whichever comes first).")
        if parse_length(self.every).amount <= 0:
            raise ValueError("repeat.every must be a positive length.")
        return self


class Follow(BaseModel):
    """Place the pattern at each audio event / MIDI part start on track (notes: each note start)."""

    model_config = ConfigDict(extra="forbid")

    track: str
    notes: bool = False
    pitch: int | str | None = Field(default=None, description="Notes of this pitch only (60 or 'C3').")


@dataclass(frozen=True)
class Length:
    amount: float
    unit: Unit
    parts: tuple[int, int, int, int] | None = None   # unit 'bbst': bars, beats, 16ths, ticks (Cubase length fields)

    def label(self) -> str:
        if self.parts is not None:
            return ".".join(map(str, self.parts)) + " (bars.beats.16ths.ticks)"
        n = f"{self.amount:g}"
        return {"beat": f"{n} beats", "bar": f"{n} bars", "tick": f"{n} ticks", "s": f"{n}s"}[self.unit]


def parse_length(value: float | int | str) -> Length:
    """'2' / 2 -> 2 beats; '1 bar'; '240 ticks'; '0.5s'; '-1 beat' (offsets may be negative); a grid value
    '1/16' / '1/8T' / '1/8D' (ticks); Cubase's four length fields '0.1.2.0' (bars.beats.16ths.ticks, by count)."""
    if isinstance(value, bool):
        raise ValueError("A length is a number of beats or text like '1 bar', '240 ticks', '0.5s'.")
    if isinstance(value, (int, float)):
        if not math.isfinite(value):
            raise ValueError("A length must be finite.")
        return Length(float(value), "beat")
    from .tick_inputs import grid_ticks
    text = str(value).strip()
    neg = text.startswith("-")
    g = grid_ticks(text.lstrip("+-"))
    if g is not None:
        return Length(float(-g if neg else g), "tick")
    four = re.fullmatch(r"(\d+)[.:](\d+)[.:](\d+)[.:](\d+)", text)
    if four:
        parts = tuple(int(x) for x in four.groups())
        if parts[3] >= 120:
            raise ValueError(f"In bars.beats.16ths.ticks the ticks lie inside a 16th (0..119); got {value!r}.")
        return Length(float(sum(parts)), "bbst", parts)
    m = _LENGTH.fullmatch(text)
    unit = _UNITS.get(m.group(2).lower()) if m else None
    if not m or unit is None:
        raise ValueError(f"Unrecognised length {value!r}: use beats (2), '1 bar', '240 ticks', '0.5s', a grid value "
                         "('1/16', '1/8T', '1/8D') or bars.beats.16ths.ticks ('0.1.2.0').")
    return Length(float(m.group(1)), unit)


class TimeAxis:
    """Tick arithmetic on the project's meter map and tempo map (both read from Cubase)."""

    def __init__(self, grid: ScoreGrid | None, tempo=None, ppq: int | None = None):
        self.grid, self.tempo = grid, tempo
        self.ppq = grid.ppq if grid is not None else (ppq or 480)

    def shift(self, tick: float, length: Length, times: float = 1.0) -> float:
        """`tick` moved by `times` x `length` (bars on the meter map, seconds on the tempo map)."""
        n = length.amount * times
        if length.unit == "bbst":
            bars, beats, sixteenths, ticks = length.parts
            if bars:
                tick = self.shift(tick, Length(float(bars), "bar"), times)
            if beats:
                if self.grid is None:
                    raise ValueError("Cubase did not report a qualified meter map, so beats of a bars.beats length "
                                     "cannot be counted; give the step in ticks.")
                meter = self.grid.meters[bisect_right([m.native_tick for m in self.grid.meters], tick) - 1]
                tick += float(meter.beat_ticks(self.grid.ppq)) * beats * times
            return tick + (sixteenths * 120 + ticks) * times
        if length.unit == "tick":
            return tick + n
        if length.unit == "beat":
            return tick + n * self.ppq
        if length.unit == "s":
            if self.tempo is None:
                raise ValueError("Cubase did not report a tempo map, so seconds cannot be converted; use beats.")
            return float(self.tempo.seconds_to_tick(self.tempo.tick_to_seconds(tick) + n))
        if self.grid is None:
            raise ValueError("Cubase did not report a qualified meter map, so bars cannot be used; use beats.")
        if abs(n - round(n)) > 1e-9:
            raise ValueError(f"{length.label()} is not a whole number of bars; give the step in beats instead.")
        from ..musical_notation import beat_coordinates
        if tick < 0 or not math.isfinite(tick):
            raise ValueError("Bars cannot be counted before the project start.")
        source_bar, beat, in_beat = beat_coordinates(self.grid, tick)
        bar = source_bar + int(round(n))
        if bar < 1:
            raise ValueError("That many bars earlier lies before bar 1.")
        return float(self.grid.tick(Position(bar=bar, beat=beat, tick=0))) + in_beat


def placements(axis: TimeAxis, first: float, every: float | str, count: int | None = None,
               until: float | None = None, *, skip_first: bool = False) -> list[float]:
    """Start ticks: first, first+every, ... (count of them, or those before `until`); `skip_first` starts at first+every."""
    step = parse_length(every)
    if step.amount <= 0:
        raise ValueError("repeat.every must be a positive length.")
    out: list[float] = []
    k = 1 if skip_first else 0
    while True:
        if count is not None and len(out) >= count:
            break
        t = axis.shift(first, step, k)
        if until is not None and t >= until - 1e-6:
            break
        if len(out) >= MAX_PLACEMENTS:
            raise ValueError(f"repeat would make more than {MAX_PLACEMENTS} placements; use a larger step or an earlier until.")
        out.append(t)
        k += 1
    if not out:
        raise ValueError("repeat makes no placement before `until`.")
    return out


def placements_seconds(first: float, step_seconds: float, count: int | None = None, until: float | None = None,
                       *, skip_first: bool = False) -> list[float]:
    """Seconds-domain placements (audio copies stepped in seconds)."""
    if step_seconds <= 0:
        raise ValueError("repeat.every must be a positive length.")
    out: list[float] = []
    k = 1 if skip_first else 0
    while count is None or len(out) < count:
        t = first + k * step_seconds
        if until is not None and t >= until - 1e-9:
            break
        if len(out) >= MAX_PLACEMENTS:
            raise ValueError(f"repeat would make more than {MAX_PLACEMENTS} placements; use a larger step or an earlier until.")
        out.append(t)
        k += 1
    if not out:
        raise ValueError("repeat makes no placement before `until`.")
    return out
