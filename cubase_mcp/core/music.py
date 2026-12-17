"""Public music coordinates and translation to the observed project meter map."""

from __future__ import annotations

from bisect import bisect_right
from dataclasses import dataclass
from fractions import Fraction
from typing import Annotated

from pydantic import BaseModel, ConfigDict, Field, StrictInt, model_validator


Tick = StrictInt | Annotated[float, Field(strict=True, allow_inf_nan=False)]


TICKS_PER_16TH = 120   # project ticks (480/quarter); also Cubase's default MIDI Display Resolution per 16th


class Position(BaseModel):
    # With `sixteenth` it is Cubase's own Bars+Beats display, bar.beat.16th.tick (tick inside that 16th, 0..119);
    # without it `tick` counts from the beat (480/quarter; past the beat reads as an offset).

    model_config = ConfigDict(extra="forbid")

    bar: int = Field(ge=1, strict=True, description="Bar, from 1.")
    beat: int = Field(default=1, ge=1, strict=True, description="Beat (the signature's denominator note), from 1.")
    sixteenth: int | None = Field(default=None, ge=1, strict=True, description="16th in the beat, from 1.")
    tick: int = Field(default=0, ge=0, strict=True,
                      description="From the beat (480/quarter); with sixteenth, 0..119.")

    @model_validator(mode="after")
    def _display_tick(self):
        if self.sixteenth is not None and self.tick >= TICKS_PER_16TH:
            raise ValueError(f"In bar.beat.16th.tick the tick lies inside the 16th (0..{TICKS_PER_16TH - 1}); "
                             f"got {self.tick}.")
        return self

    @property
    def beat_tick(self) -> int:
        """Ticks from the start of the beat (480/quarter)."""
        return self.tick if self.sixteenth is None else (self.sixteenth - 1) * TICKS_PER_16TH + self.tick


class ProjectTick(BaseModel):
    model_config = ConfigDict(extra="forbid")

    project_tick: Tick = Field(description="Absolute project tick, 480/quarter.")


MusicalPosition = Position | ProjectTick


class ProjectSeconds(BaseModel):
    model_config = ConfigDict(extra="forbid")

    project_seconds: float = Field(ge=0, strict=True, allow_inf_nan=False,
                                   description="Seconds from the project start.")


ProjectPosition = MusicalPosition | ProjectSeconds


def resolve_tick(position: MusicalPosition, grid: ScoreGrid | None) -> Tick:
    if isinstance(position, ProjectTick):
        return position.project_tick
    if grid is None:
        raise ValueError("Cubase did not report a qualified musical grid.")
    return grid.tick(position)


class Note(BaseModel):
    model_config = ConfigDict(extra="forbid", json_schema_extra={
        "oneOf": [
            {"required": ["end"], "properties": {"end": {"type": "object"}, "duration_ticks": {"type": "null"}}},
            {"required": ["duration_ticks"], "properties": {"duration_ticks": {"type": "number"},
                                                          "end": {"type": "null"}}},
        ],
    })

    pitch: int = Field(ge=0, le=127, strict=True, description="MIDI note number. 60 is middle C.")
    velocity: int = Field(ge=1, le=127, strict=True)
    channel: int = Field(default=1, ge=1, le=16, strict=True)
    start: MusicalPosition
    end: MusicalPosition | None = Field(default=None, description="Exclusive end at a project musical position.")
    duration_ticks: Tick | None = Field(default=None, gt=0)

    @model_validator(mode="after")
    def check_length(self):
        if (self.end is None) == (self.duration_ticks is None):
            raise ValueError("Specify either end or duration_ticks.")
        return self


@dataclass(frozen=True)
class Meter:
    bar_index: int
    native_tick: int
    beats: int
    beat_unit: int

    def beat_ticks(self, ppq: int) -> Fraction:
        return Fraction(ppq * 4, self.beat_unit)


@dataclass(frozen=True)
class ScoreGrid:
    ppq: int
    meters: tuple[Meter, ...]

    @classmethod
    def from_native(cls, frame: dict):
        ppq = frame.get("ppq")
        signature = frame.get("time_signature") or {}
        check = signature.get("crosscheck") or {}
        if (type(ppq) is not int or ppq <= 0 or check.get("matches") is not True
                or check.get("host_constant") != 4 * ppq
                or signature.get("events_complete") is not True
                or signature.get("event_position_native_qualified") is not True):
            raise ValueError("Cubase did not report a qualified musical grid.")
        try:
            meters = tuple(Meter(row["position_bar_index"], row["position_native"],
                                 row["numerator"], row["denominator"]) for row in signature["events"])
        except (TypeError, KeyError) as exc:
            raise ValueError("Cubase did not report readable meter anchors.") from exc
        if not meters or (meters[0].bar_index, meters[0].native_tick) != (0, 0):
            raise ValueError("The meter map does not start at project bar 1.")
        for meter in meters:
            if any(type(value) is not int for value in (
                    meter.bar_index, meter.native_tick, meter.beats, meter.beat_unit)):
                raise ValueError("Cubase returned non-integer meter anchors.")
            if meter.beats < 1 or meter.beat_unit < 1:
                raise ValueError("Cubase returned an invalid time signature.")
        for first, second in zip(meters, meters[1:]):
            bars = second.bar_index - first.bar_index
            if bars <= 0 or second.native_tick != first.native_tick + bars * first.beats * first.beat_ticks(ppq):
                raise ValueError("The reported meter anchors disagree.")
        return cls(ppq, meters)

    def tick(self, position: Position) -> int:
        bar_index = position.bar - 1
        meter = self.meters[bisect_right(self.meters, bar_index, key=lambda item: item.bar_index) - 1]
        beat_ticks = meter.beat_ticks(self.ppq)
        if position.beat > meter.beats:
            raise ValueError(f"Bar {position.bar} has {meter.beats} beats of {beat_ticks} ticks.")
        if position.sixteenth is not None and position.beat_tick >= beat_ticks:
            per_beat = max(1, int(beat_ticks // TICKS_PER_16TH))
            raise ValueError(f"Bar {position.bar} is in {meter.beats}/{meter.beat_unit}: a beat holds {per_beat} "
                             f"16th(s), so {position.bar}.{position.beat}.{position.sixteenth}.{position.tick} "
                             "does not exist.")
        # Blind r26: '9:1:480' (a tick count past the beat) is read as an offset from that beat, i.e. 9:2:0 in 4/4.
        distance = ((bar_index - meter.bar_index) * meter.beats + position.beat - 1) * beat_ticks
        absolute = meter.native_tick + distance + position.beat_tick
        if absolute.denominator != 1:
            raise ValueError("This musical position falls between Cubase native ticks.")
        return int(absolute)

    def describe(self) -> dict:
        return {"ticks_per_quarter": self.ppq, "meter_changes": [
            {"bar": meter.bar_index + 1, "numerator": meter.beats, "denominator": meter.beat_unit}
            for meter in self.meters]}
