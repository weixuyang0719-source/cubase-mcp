"""Qualify and project MIDI timing from the bridge's stored endpoint frames."""

from collections.abc import Callable
from dataclasses import dataclass
from math import isfinite
from typing import TYPE_CHECKING

from .mailbox import BridgeError

if TYPE_CHECKING:
    from .host import Part, Project


Tick = int | float


@dataclass(frozen=True)
class PartTimeline:
    project_start_tick: Tick
    project_end_tick: Tick
    content_origin_tick: Tick | None

    def project_note_bounds(self, start_tick: Tick, duration_ticks: Tick) -> tuple[Tick, Tick] | None:
        origin = self.content_origin_tick
        start, duration = _number(start_tick), _number(duration_ticks)
        if origin is None or start is None or duration is None or duration < 0:
            return None
        project_start = _number(start + origin)
        project_end = _number((start + duration) + origin)
        if project_start is None or project_end is None:
            return None
        return project_start, project_end


@dataclass(frozen=True)
class _Context:
    descriptor: dict
    origin_descriptor: dict
    origin: Tick


def read_part_timeline(read: Callable[[str], dict], project: 'Project',
                       part: 'Part', note_frame: dict) -> PartTimeline | None:
    """Supply optional timeline context for a complete existing note snapshot."""
    if not _complete_note_frame(note_frame, project):
        return None
    command = f"inspect_midi_part_endpoint_frames:{project.wire}:part_paths={part.path}:scope=part_bounds"
    try:
        reply = read(command)
    except (BridgeError, OSError):
        return None
    return parse_part_timeline(reply, project, part, note_frame)


def parse_part_timeline(reply: dict, project: 'Project', part: 'Part',
                        note_frame: dict) -> PartTimeline | None:
    """Use stored absolute Part endpoints and independently qualify the content origin."""
    if not _complete_note_frame(note_frame, project) or not isinstance(reply, dict):
        return None
    rows = reply.get("parts")
    if (reply.get("ok") is not True or reply.get("read_only") is not True
            or reply.get("observation_scope") != "part_bounds" or reply.get("event_payload_observed") is not False
            or reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or reply.get("expected_pid") != project.pid
            or reply.get("active_root_before") != project.root or reply.get("active_root_after") != project.root
            or reply.get("active_root_unchanged") is not True or reply.get("history_unchanged") is not True
            or reply.get("part_count") != 1 or not isinstance(rows, list) or len(rows) != 1):
        return None
    row = rows[0]
    if (not isinstance(row, dict) or row.get("part_id") != part.ref or row.get("part_path") != part.path
            or row.get("observation_scope") != "part_bounds" or row.get("event_payload_observed") is not False
            or "events" not in row or row["events"] is not None or row.get("complete") is not True
            or row.get("two_geometry_snapshots_stable") is not True):
        return None

    parent = _context(row.get("parent_context_for_Part"))
    if (parent is None or parent != _context(note_frame.get("parent_context"))
            or _scalar(row.get("Part_getter_start_scalar")) != note_frame["Part_getter_start_scalar"]
            or _scalar(row.get("Part_getter_duration_scalar")) != note_frame["Part_getter_duration_scalar"]):
        return None
    start = _endpoint(row.get("Part_start"), parent.origin)
    end = _endpoint(row.get("Part_end"), parent.origin)
    if start is None or end is None or end < start:
        return None

    child = _context(row.get("child_context_for_events"))
    origin = None
    if (child is not None and child.descriptor == parent.descriptor
            and child == _context(note_frame.get("child_context"))
            and row.get("content_origin_canonical") is True
            and _scalar(row.get("content_origin_scalar_projected_native")) == child.origin):
        origin = child.origin
    return PartTimeline(start, end, origin)


def _complete_note_frame(frame: dict, project: 'Project') -> bool:
    return (isinstance(frame, dict) and frame.get("ok") is True and frame.get("complete_known_family_context") is True
            and frame.get("pid") == project.pid and frame.get("thread") == project.thread
            and frame.get("active_root_unchanged") is True and frame.get("history_unchanged") is True
            and _number(frame.get("Part_getter_start_scalar")) is not None
            and _number(frame.get("Part_getter_duration_scalar")) is not None)


def _number(value: object) -> Tick | None:
    if type(value) is int or type(value) is float:
        try:
            if isfinite(value):
                return value
        except OverflowError:
            pass
    return None


def _scalar(field: object) -> Tick | None:
    return _number(field.get("value")) if isinstance(field, dict) else None


def _endpoint(field: object, context_origin: Tick) -> Tick | None:
    # The native forward sum is authoritative even when the inverse rounds differently.
    if (not isinstance(field, dict) or field.get("available") is not True
            or field.get("same_input_mapping_repeated_stable") is not True
            or field.get("stored_native_is_projection") is not False
            or _scalar(field.get("origin_native")) != context_origin):
        return None
    return _scalar(field.get("absolute_native"))


def _context(field: object) -> _Context | None:
    if (not isinstance(field, dict) or field.get("descriptor_available") is not True
            or field.get("origin_observed") is not True):
        return None
    descriptor, origin_descriptor = field.get("descriptor"), field.get("origin_descriptor")
    origin = _scalar(field.get("origin_native"))
    if (not isinstance(descriptor, dict) or type(descriptor.get("kind_raw")) is not int
            or descriptor["kind_raw"] != 0 or not descriptor.get("payload8_hex")
            or not isinstance(origin_descriptor, dict) or origin is None):
        return None
    # The native reader pins kind 0 to a tempo-map interface. Primary tokens can
    # change between observations as Cubase acquires each temporary context.
    return _Context(descriptor, origin_descriptor, origin)
