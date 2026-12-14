"""Typed observations of the Key Editor's standard non-CC MIDI lanes."""

from __future__ import annotations

from math import isfinite
import re
from struct import pack
from typing import TYPE_CHECKING, Annotated, Literal, NotRequired, TypedDict

from pydantic import Field

from .contracts import MidiPartRead
from .editor_selection import EditorSelection
from .mailbox import BridgeError, MailboxSession
from .midi_values import read_event_payload
from .music import Tick

if TYPE_CHECKING:
    from .host import Part


MidiLaneKind = Literal["pitch_bend", "program_change", "channel_pressure", "poly_pressure", "sysex"]
_Channel = Annotated[int, Field(ge=1, le=16, description="MIDI channel number, 1 through 16.")]
_SevenBit = Annotated[int, Field(ge=0, le=127)]
_Normalized = Annotated[float, Field(ge=0, le=1, description="Cubase's stored normalized value.")]
_Shape = Literal["linear", "bezier_parameters", "hold"]


class _LanePoint(TypedDict):
    id: str
    start_tick: Tick
    project_tick: NotRequired[Tick]


class _ChannelPoint(_LanePoint):
    channel: _Channel


class PitchBendEvent(_ChannelPoint):
    kind: Literal["pitch_bend"]
    value: Annotated[int, Field(ge=0, le=16383, description="Unsigned 14-bit MIDI value, centered at 8192.")] | None
    signed_value: Annotated[int, Field(ge=-8192, le=8191, description="MIDI pitch wheel steps from the center.")] | None
    normalized: _Normalized
    shape: NotRequired[_Shape]


class ProgramChangeEvent(_ChannelPoint):
    kind: Literal["program_change"]
    program_number: Annotated[_SevenBit, Field(description="Raw MIDI program number, 0 through 127.")]


class ChannelPressureEvent(_ChannelPoint):
    kind: Literal["channel_pressure"]
    pressure: _SevenBit | None
    normalized: _Normalized
    shape: NotRequired[_Shape]


class PolyPressureEvent(_ChannelPoint):
    kind: Literal["poly_pressure"]
    note_number: Annotated[_SevenBit, Field(description="MIDI key number to which the pressure applies.")]
    pressure: _SevenBit | None
    normalized: _Normalized
    shape: NotRequired[_Shape]


class SysExEvent(_LanePoint):
    kind: Literal["sysex"]
    channel: None
    message_hex: Annotated[str, Field(description="Complete MIDI SysEx message as hex, including F0 and F7.")]
    message_byte_count: Annotated[int, Field(ge=2)]


MidiLaneEvent = Annotated[
    PitchBendEvent | ProgramChangeEvent | ChannelPressureEvent | PolyPressureEvent | SysExEvent,
    Field(discriminator="kind"),
]


class MidiLanesResult(MidiPartRead):
    events: list[MidiLaneEvent]
    event_count: int


_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_SYSEX = re.compile(r"f0[0-9a-f]*f7")
_LANES: dict[int, tuple[MidiLaneKind, str]] = {
    3: ("program_change", "program_change"),
    4: ("channel_pressure", "channel_pressure"),
    5: ("pitch_bend", "pitch_bend14"),
    6: ("poly_pressure", "poly_pressure"),
    7: ("sysex", "sysex"),
}
_SHAPES = {0: "linear", 1: "bezier_parameters", 2: "hold"}


def read_midi_lanes(session: MailboxSession, part: Part, kind: MidiLaneKind | None = None,
                   selection: EditorSelection | None = None) -> MidiLanesResult:
    """Read controller points with their stored MIDI values, timing, and optional editor scope."""
    from .host import event_read_result, selected_editor_events

    if selection is not None and (
        selection.status != "complete" or selection.part != part or selection.event_ids is None
        or not _is_handle(selection.view_token)
    ):
        raise BridgeError("Cubase did not establish the current Key Editor selection for this MIDI part.")

    reply = read_event_payload(session, part, selection.view_token if selection is not None else None)
    events = _index_rows(reply["payload"]["events"])
    coordinates = _index_rows(reply.get("stored_event_coordinates"))
    family_values = _index_rows(reply.get("family_events"))
    if (reply.get("read_only") is not True or reply.get("pid") != part.project.pid
            or reply.get("thread") != part.project.thread or reply.get("family_event_census_complete") is not True
            or events is None or coordinates is None or family_values is None
            or reply.get("known_mixed_event_count") != len(events) or coordinates.keys() != events.keys()
            or any(not _integer(row.get("kind"), 1, 7) for row in events.values())
            or family_values.keys() != {event_id for event_id, row in events.items() if row["kind"] in _LANES}):
        raise BridgeError("Cubase did not verify a complete MIDI controller lane census.", request_id=reply.get("id"))

    decoded = []
    for event_id, row in events.items():
        if event_id not in family_values:
            continue
        event = _decode_lane(row, family_values[event_id], coordinates[event_id])
        if event is None:
            raise BridgeError("Cubase returned inconsistent MIDI controller lane values or timing.",
                              request_id=reply.get("id"))
        decoded.append(event)

    selected_ids = events.keys()
    if selection is not None:
        if not _selection_matches(reply, events, part.ref):
            raise BridgeError("Cubase did not verify all typed event selections in the current Key Editor.",
                              request_id=reply.get("id"))
        selected = selected_editor_events(reply, list(events.values()), selection)
        selected_ids = {row["event_id"] for row in selected}

    points = [event for event in decoded if event["id"] in selected_ids and (kind is None or event["kind"] == kind)]
    result = event_read_result(session, part, reply, points)
    result.update(events=points, event_count=len(points))
    if selection is not None:
        result["selection_scope"] = "editor_selection"
    return result


def _decode_lane(event: dict, family: dict, coordinate: dict) -> dict | None:
    native_kind = event["kind"]
    kind, native_lane = _LANES[native_kind]
    tick = _number(event.get("stored_start_native"))
    scalar = _number(event.get("getter_start_scalar"))
    if (family.get("family") != native_lane or tick is None or scalar is None
            or coordinate.get("kind") != native_kind or event.get("stored_length_native") is not None
            or not _stored_tick_matches(tick, coordinate.get("stored_start_native_hex"))
            or _number(coordinate.get("getter_start_scalar")) != scalar
            or _number(family.get("start_native_context_seconds")) != scalar):
        return None
    point = {"id": event["event_id"], "kind": kind, "start_tick": tick}

    channel = event.get("channel_zero_based")
    if coordinate.get("channel_zero_based") != channel or family.get("ordinary_midi1_channel") != channel:
        return None
    if kind == "sysex":
        if channel is not None or coordinate.get("display_channel") is not None:
            return None
        return _decode_sysex(point, event, family)
    if not _integer(channel, 0, 15) or coordinate.get("display_channel") != channel + 1:
        return None
    point["channel"] = channel + 1

    word = event.get("typed_word")
    value = family.get("value")
    canonical = family.get("canonical_value_known")
    if type(word) is not int or word != family.get("typed_word_raw_diagnostic") or type(canonical) is not bool:
        return None
    maximum = 16383 if kind == "pitch_bend" else 127
    if ((canonical and not _integer(value, 0, maximum))
            or (not canonical and ("value" not in family or value is not None))):
        return None
    if kind == "program_change":
        return dict(point, program_number=value) if canonical and word == value else None

    normalized = _number(family.get("normalized_scalar"))
    if (normalized is None or not 0 <= normalized <= 1
            or _number(event.get("typed_normalized")) != normalized
            or (canonical and normalized != _midi_normalized(value, maximum))):
        return None
    point["normalized"] = normalized
    shape = event.get("CC_shape")
    if isinstance(shape, dict) and _integer(shape.get("kind"), 0, 2) and shape.get("semantic") == _SHAPES[shape["kind"]]:
        point["shape"] = shape["semantic"]
    if kind == "pitch_bend":
        return dict(point, value=value, signed_value=value - 8192 if canonical else None)
    if kind == "poly_pressure":
        if not _integer(word, 0, 127) or family.get("note_number") != word:
            return None
        point["note_number"] = word
    return dict(point, pressure=value)


def _decode_sysex(point: dict, event: dict, family: dict) -> dict | None:
    message = family.get("message_hex")
    count = family.get("message_byte_count")
    if (family.get("canonical_payload_known") is not True or family.get("channel_applicable") is not False
            or event.get("typed_word") is not None or event.get("typed_normalized") is not None
            or not isinstance(message, str) or message != event.get("sysex_message_hex")
            or type(count) is not int or count < 2 or len(message) != 2 * count or not _SYSEX.fullmatch(message)):
        return None
    return dict(point, channel=None, message_hex=message, message_byte_count=count)


def _selection_matches(reply: dict, events: dict[str, dict], part_ref: str) -> bool:
    rows = _index_rows(reply.get("selection_rows"))
    selected = reply.get("selected_event_ids")
    if (reply.get("editor_selection_requested") is not True or reply.get("editor_selection_complete") is not True
            or rows is None or rows.keys() != events.keys() or not isinstance(selected, list)
            or any(not _is_handle(event_id) for event_id in selected) or len(selected) != len(set(selected))):
        return False
    return (
        all(row.get("part_id") == part_ref and row.get("family") == events[event_id]["kind"] + 1
            and row.get("selected_known") is True and type(row.get("selected")) is bool
            for event_id, row in rows.items())
        and set(selected) == {event_id for event_id, row in rows.items() if row["selected"]}
    )


def _index_rows(rows: object) -> dict[str, dict] | None:
    if not isinstance(rows, list):
        return None
    indexed = {}
    for row in rows:
        event_id = row.get("event_id") if isinstance(row, dict) else None
        if not _is_handle(event_id) or event_id in indexed:
            return None
        indexed[event_id] = row
    return indexed


def _is_handle(value: object) -> bool:
    return isinstance(value, str) and _HANDLE.fullmatch(value) is not None


def _integer(value: object, low: int, high: int) -> bool:
    return type(value) is int and low <= value <= high


def _number(value: object) -> int | float | None:
    if type(value) in (int, float):
        try:
            if isfinite(value):
                return value
        except OverflowError:
            pass
    return None


def _stored_tick_matches(tick: int | float, native_hex: object) -> bool:
    # JSON can deserialize the bridge's decimal "-0" as integer zero.
    return native_hex == pack(">d", tick).hex() or (tick == 0 and native_hex == "8000000000000000")


def _midi_normalized(value: int, maximum: int) -> float:
    # Cubase's pivot is exactly 0.5 for both the pressure and pitch-bend encodings.
    center = (maximum + 1) // 2
    if value <= center:
        return value * (1.0 / (2 * center))
    return (value - center) * (1.0 / (2 * (maximum - center))) + 0.5
