"""Insert standard non-CC controller points into one verified unshared MIDI Part."""

from __future__ import annotations

from collections.abc import Callable
from typing import TYPE_CHECKING, Annotated, Literal, NotRequired, TypedDict, cast

from pydantic import BaseModel, ConfigDict, Field

from .control_insert import _FamilyInsertPoint, _FamilyInsertResult, _add_family_points
from .mailbox import MailboxSession
from .midi_lanes import MidiLaneEvent, _midi_normalized
from .music import MusicalPosition, ScoreGrid

if TYPE_CHECKING:
    from .host import Part


class _ChannelLanePoint(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)

    channel: int = Field(ge=1, le=16, description="MIDI channel number, 1 through 16.")
    position: MusicalPosition = Field(description="Project bar, beat and tick, or an absolute project tick.")


class PitchBendPoint(_ChannelLanePoint):
    kind: Literal["pitch_bend"]
    value: int = Field(ge=0, le=16383, description="Unsigned 14-bit MIDI value, centered at 8192.")


class ProgramChangePoint(_ChannelLanePoint):
    kind: Literal["program_change"]
    program_number: int = Field(ge=0, le=127, description="Raw MIDI program number, 0 through 127.")


class ChannelPressurePoint(_ChannelLanePoint):
    kind: Literal["channel_pressure"]
    pressure: int = Field(ge=0, le=127, description="Raw MIDI channel pressure, 0 through 127.")


class PolyPressurePoint(_ChannelLanePoint):
    kind: Literal["poly_pressure"]
    note_number: int = Field(ge=0, le=127, description="MIDI key number to which the pressure applies.")
    pressure: int = Field(ge=0, le=127, description="Raw MIDI key pressure, 0 through 127.")


MidiLanePoint = Annotated[
    PitchBendPoint | ProgramChangePoint | ChannelPressurePoint | PolyPressurePoint,
    Field(discriminator="kind"),
]


class PendingMidiLaneInsert(TypedDict):
    insert_request_id: str
    retain_request_id: str | None
    events: list[MidiLaneEvent]


class AddMidiLanePointsResult(_FamilyInsertResult):
    added: list[MidiLaneEvent]
    pending_batch: NotRequired[PendingMidiLaneInsert]


def add_midi_lane_points(session: MailboxSession, part: Part, points: list[MidiLanePoint],
                        grid: ScoreGrid | None = None,
                        checkpoint: Callable[[], None] | None = None) -> AddMidiLanePointsResult:
    """Add owned controller points at musical positions and verify their exact native readback."""
    prepared = [_prepare_point(point) for point in points]
    return cast(AddMidiLanePointsResult, _add_family_points(session, part, prepared, grid, checkpoint,
                                                            result_key="events", subject="MIDI lane"))


def _prepare_point(point: MidiLanePoint) -> _FamilyInsertPoint:
    channel = point.channel - 1
    fields = {"kind": point.kind, "channel": point.channel}
    if isinstance(point, PitchBendPoint):
        normalized = _midi_normalized(point.value, 16383)
        return _FamilyInsertPoint(
            point.position, ("b", channel, point.value),
            {"kind": 5, "channel_zero_based": channel, "typed_normalized": normalized},
            dict(fields, value=point.value, signed_value=point.value - 8192, normalized=normalized),
        )
    if isinstance(point, ProgramChangePoint):
        return _FamilyInsertPoint(
            point.position, ("p", channel, point.program_number),
            {"kind": 3, "channel_zero_based": channel, "typed_word": point.program_number},
            dict(fields, program_number=point.program_number),
        )

    normalized = _midi_normalized(point.pressure, 127)
    if isinstance(point, ChannelPressurePoint):
        return _FamilyInsertPoint(
            point.position, ("a", channel, point.pressure),
            {"kind": 4, "channel_zero_based": channel, "typed_normalized": normalized},
            dict(fields, pressure=point.pressure, normalized=normalized),
        )
    return _FamilyInsertPoint(
        point.position, ("y", channel, point.note_number, point.pressure),
        {"kind": 6, "channel_zero_based": channel, "typed_word": point.note_number, "typed_normalized": normalized},
        dict(fields, note_number=point.note_number, pressure=point.pressure, normalized=normalized),
    )
