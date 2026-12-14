"""Map musical project coordinates through Cubase's observed tempo map."""

from collections.abc import Sequence
from itertools import batched
from math import isfinite
import re
from typing import TYPE_CHECKING

from .mailbox import BridgeError, MailboxSession
from .music import Tick
from .recovery import exact_tick

if TYPE_CHECKING:
    from .host import Project


_INTERFACE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")


def map_project_ticks(session: MailboxSession, project: "Project", ticks: Sequence[Tick],
                      *, expected_interface: int | None = None) -> list[float]:
    from .host import checked

    mapped = []
    from .midi_caps import coordinate_chunk  # 64 up to build 51 (live d50 crash); build 52+ 10,000
    for group in batched(ticks, coordinate_chunk(project)):
        reply = checked(session, project_tick_mapping_wire(project, group))
        mapped.extend(verify_project_tick_mapping(reply, project, group, expected_interface=expected_interface))
    return mapped


def map_automation_seconds(session: MailboxSession, project: "Project",
                           seconds: Sequence[float]) -> dict[float, tuple[Tick, float]]:
    """Resolve explicit seconds through the active project's own inverse and forward map.

    The result is a coordinate witness for already owned automation points, never a
    search radius. One request per coordinate group, no mutation or transport change.
    """
    from .host import checked
    from .midi_caps import coordinate_chunk
    mapped = {}
    interface = None
    for group in batched(dict.fromkeys(seconds), coordinate_chunk(project)):
        wire = ",".join(f"s{sec:.17g}" for sec in group)
        frame = checked(session, f"inspect_project_native_coordinates:{project.wire}:values={wire}")
        rows = frame.get("results")
        if (not isinstance(rows, list) or len(rows) != len(group)
                or any(not isinstance(r, dict) or r.get("input_kind") != "seconds"
                       or type(r.get("requested_seconds")) not in (int, float) or r["requested_seconds"] != s
                       or type(r.get("requested_native")) not in (int, float)
                       or not isfinite(r["requested_native"]) or r["requested_native"] < 0
                       for s, r in zip(group, rows, strict=True))):
            raise BridgeError("Cubase did not identify each requested automation time.")
        ticks = [r["requested_native"] for r in rows]
        canonical = verify_project_tick_mapping(frame, project, ticks, expected_interface=interface)
        interface = int(frame["mapper_binding"]["map_interface"], 16)
        for sec, tick, actual, row in zip(group, ticks, canonical, rows, strict=True):
            if row.get("seconds_roundtrip_delta") != actual - sec:
                raise BridgeError("Cubase reported an inconsistent automation time round trip.")
            mapped[sec] = tick, actual
    return mapped


def project_tick_mapping_wire(project: "Project", ticks: Sequence[Tick]) -> str:
    values = ",".join(map(str, ticks))
    return f"inspect_project_native_coordinates:{project.wire}:values={values}"


def bars_beats_supported(project: "Project") -> bool:
    """Build 46: inspect_project_native_coordinates takes b<bar>.<beat>[.<tick>] (and s<seconds>) values."""
    supports = getattr(project, "supports", None)
    return bool(supports and supports("inspect_mixconsole_history"))


def _matches_inverse(row: dict, tick: Tick) -> bool:
    """Only the inverse may incur floating-point noise. The forward request must match exactly."""
    back = row.get("returned_native_absolute")
    if row.get("native_roundtrip_exact") is True:
        return back == tick
    return (row.get("native_roundtrip_exact") is False and type(tick) in (int, float)
            and type(back) in (int, float) and back != tick and exact_tick(back, tick)
            and row.get("native_roundtrip_delta") == back - tick)


def map_bars_beats(session: MailboxSession, project: "Project", positions: Sequence) -> list[float] | None:
    """Build 46 one-step read: bar/beat/tick positions -> project seconds in ONE coordinate read (no time-grid read).
    None when the bridge lacks it or refuses a value (e.g. a tick past the beat, which the grid path reads as an
    offset): the caller then uses the grid path. Bar 1 is project zero (`bars_beats_origin`), as on the grid path."""
    if not positions or not bars_beats_supported(project):
        return None
    wire = bars_beats_wire(project, positions)
    try:
        reply = session.call(wire)
    except BridgeError:
        return None
    mapper, rows = reply.get("mapper_binding"), reply.get("results")
    if (reply.get("ok") is not True or reply.get("expected_root") != project.root
            or reply.get("coordinate_space") != "project_absolute"
            or any(reply.get(flag) is not True for flag in ("anchor_unchanged", "tempo_frame_unchanged",
                                                           "current_project_unchanged", "history_unchanged"))
            or not isinstance(mapper, dict) or mapper.get("project_root") != project.root
            or not isinstance(rows, list) or len(rows) != len(positions)):
        return None
    out = []
    for p, row in zip(positions, rows):
        seconds = row.get("project_seconds") if isinstance(row, dict) else None
        if (not isinstance(row, dict) or row.get("ok") is not True or row.get("input_kind") != "bars_beats"
                or row.get("requested_bar") != p.bar or row.get("requested_beat") != p.beat
                or (row.get("requested_tick") or 0) != p.beat_tick
                or (row.get("native_roundtrip_exact") is not True and not (
                    row.get("requested_native") == row.get("native_absolute_coordinate")
                    and _matches_inverse(row, row.get("requested_native"))))
                or type(seconds) not in (int, float) or not isfinite(seconds) or not 0 <= seconds <= 1_000_000):
            return None
        out.append(float(seconds))
    return out


def bars_beats_wire(project: "Project", positions: Sequence) -> str:
    values = [f"b{p.bar}.{p.beat}" + (f".{p.beat_tick}" if p.beat_tick else "") for p in positions]
    return f"inspect_project_native_coordinates:{project.wire}:values={','.join(values)}"


def prefetch_bars_beats(session: MailboxSession, project: "Project", positions: Sequence) -> None:
    """d53c (blind d6: a script loop of 184 single duplicates, 4 exchanges each): queue the coordinate read of these
    bar/beat positions so it rides in the same exchange as the next read the caller uses (the track tree);
    map_bars_beats' identical read is then answered from the tool call's read cache (batch_scope.prefetch)."""
    if positions and bars_beats_supported(project):
        from . import batch_scope
        batch_scope.prefetch(session, bars_beats_wire(project, positions))


def verify_project_tick_mapping(reply: dict, project: "Project", ticks: Sequence[Tick],
                                *, expected_interface: int | None = None) -> list[float]:
    mapper, rows = reply.get("mapper_binding"), reply.get("results")
    interface = mapper.get("map_interface") if isinstance(mapper, dict) else None
    if (reply.get("expected_root") != project.root or reply.get("coordinate_space") != "project_absolute"
            or any(reply.get(flag) is not True for flag in ("anchor_unchanged", "tempo_frame_unchanged",
                                                           "current_project_unchanged", "history_unchanged"))
            or not isinstance(interface, str) or not _INTERFACE.fullmatch(interface)
            or mapper.get("project_root") != project.root
            or (expected_interface is not None and int(interface, 16) != expected_interface)
            or not isinstance(rows, list) or len(rows) != len(ticks)):
        raise BridgeError("Cubase could not verify the active project tempo map.", request_id=reply.get("id"))
    mapped = []
    for tick, row in zip(ticks, rows):
        seconds = row.get("project_seconds") if isinstance(row, dict) else None
        if (type(seconds) not in (int, float) or not isfinite(seconds) or not 0 <= seconds <= 1_000_000
                or row.get("ok") is not True or not _matches_inverse(row, tick)
                or row.get("requested_native") != tick or row.get("native_absolute_coordinate") != tick):
            raise BridgeError("Cubase could not map a requested project tick exactly.", request_id=reply.get("id"))
        mapped.append(float(seconds))
    return mapped
