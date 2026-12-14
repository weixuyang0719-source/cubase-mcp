"""Build-51 fast MIDI read: ONE `read_midi_parts` request per Part replaces `inspect_midi_family_context_snapshot`
(12.7 s per call on the d50 Parts) for whole-Part note / CC reads. Capability-gated (midi_part_events.available);
returns None when it does not apply (old bridge, editor-selection scope) so the legacy read runs unchanged.

Native reply (midi-part-tick.inc): parts[i] = {part_id, ok, origin:{tick,bbt,seconds}, rows:[[event_id, kind, channel,
data1, data2_normalized, tick, length_tick, bbt, seconds, length_seconds, release_byte, note_expression, muted]],
event_count, returned}. `tick` is the PROJECT tick (origin + stored local tick); data2 is the host's 7-bit
normalized value (encode7 in midi-tick-core.hpp), decoded here back to 0..127.
Results keep the legacy shapes (start_tick part-local, project_start_tick / project_end_tick / project_tick) and add
`native_path: "read_midi_parts"` and per-row `bbt` / `seconds` from the bridge."""

from __future__ import annotations

import math
from typing import TYPE_CHECKING

from . import midi_caps, midi_part_events as mpe
from .mailbox import BridgeError, MailboxSession
from .tick_inputs import TICK_READ_OP, bbt3_to_cubase, read_midi_parts_wire

if TYPE_CHECKING:
    from .host import Part

COLUMNS = ["event_id", "kind", "channel", "data1", "data2_normalized", "tick", "length_tick", "bbt", "seconds",
           "length_seconds", "release_byte", "note_expression", "muted"]


def decode7(norm: float) -> int:
    """Inverse of the bridge's encode7: v <= 64 -> v/128, else (v-64)/126 + 0.5."""
    if not isinstance(norm, (int, float)) or not math.isfinite(norm):
        raise BridgeError("Cubase returned a non-finite MIDI value.")
    v = norm * 128.0 if norm <= 0.5 else (norm - 0.5) * 126.0 + 64.0
    return max(0, min(127, int(round(v))))


def _tick(value) -> int | float:
    return int(value) if isinstance(value, (int, float)) and float(value).is_integer() else value


def read_part(session: MailboxSession, part: "Part", kinds: list[str] | None, controllers: list[int] | None = None,
              *, cohort: bool = False, seconds: bool = True) -> dict | None:
    """One read_midi_parts request. Build 52 adds `bounds` and `shared_copy` (cohort=True: one track-tree walk);
    on build 52 the cohort walk is skipped unless asked for. Build 51 never gets the cohort key.
    kinds=None requests a complete census, including SysEx on bridges without an explicit SysEx filter."""
    if not mpe.available(part.project):
        return None
    if cohort and not midi_caps.engine52(part.project):
        return None  # shared-copy facts need build 52
    key = cohort if midi_caps.engine52(part.project) else None
    reply = session.call(read_midi_parts_wire([part.ref], kinds=kinds, controllers=controllers, seconds=seconds, cohort=key))
    census = kinds is None and controllers is None
    # A rejected read grammar can use the family snapshot. Never turn a transport exception,
    # project switch, bad Part ID or ambiguous outcome into another attempt.
    if census:
        if (reply.get("read_only") is False or reply.get("project_touched") is True
                or reply.get("submitted") is True or reply.get("result_unknown") or reply.get("outcome") == "unknown"):
            raise BridgeError("Cubase did not confirm a read-only MIDI census.", request_id=reply.get("id"))
        if (reply.get("ok") is False and reply.get("error") == "unknown_kind"
                and reply.get("project_touched") is False):
            return None
    parts = reply.get("parts")
    if (reply.get("ok") is not True or reply.get("columns") != COLUMNS
            or not isinstance(parts, list) or len(parts) != 1 or not isinstance(parts[0], dict)):
        raise BridgeError(f"Cubase could not read the MIDI Part: {reply.get('error') or 'incomplete read_midi_parts reply'}",
                          request_id=reply.get("id"))
    entry = parts[0]
    if (entry.get("ok") is False and entry.get("part_id") == part.ref and isinstance(entry.get("error"), str)
            and (not census or (entry["error"] in ("event_block_unreadable", "unknown_kind")
                                and reply.get("project_touched") is False))):
        # Live d52 (build 52.1): a Part with 2,000 notes + 2,000 CC answered event_block_unreadable (nothing read,
        # project untouched). The caller then reads / edits that Part the legacy way.
        return None
    rows = entry.get("rows")
    if (entry.get("ok") is not True or entry.get("part_id") != part.ref or not isinstance(rows, list)
            or entry.get("returned") != len(rows) or (census and entry.get("event_count") != len(rows))
            or any(not isinstance(r, list) or len(r) != len(COLUMNS) for r in rows)):
        raise BridgeError(f"Cubase could not read the MIDI Part: {entry.get('error') or 'incomplete rows'}",
                          request_id=reply.get("id"))
    origin = (entry.get("origin") or {}).get("tick")
    if not isinstance(origin, (int, float)):
        raise BridgeError("Cubase did not return the Part's tick origin.", request_id=reply.get("id"))
    return {"origin": origin, "rows": [dict(zip(COLUMNS, r)) for r in rows], "request_id": reply.get("id"),
            "bounds": entry.get("bounds"), "shared_copy": entry.get("shared_copy")}


def unshared_rows(session: MailboxSession, part: "Part", kinds: list[str]) -> dict | None:
    """Build 52 pre-edit read: rows + Part bounds + shared-copy cohort in ONE request (replaces the legacy
    inspect_midi_part_linked_cohort / family snapshot reads). Refuses a Shared Copy like the legacy path did."""
    read = read_part(session, part, kinds, cohort=True)
    if read is None:
        return None
    shared = read.get("shared_copy") or {}
    if shared.get("scanned") is not True or shared.get("is_shared") is not False or part.ref not in (shared.get("cohort_part_ids") or []):
        raise BridgeError("Cubase could not verify this MIDI part as unshared (Shared Copies are edited by the legacy "
                          "path only)." if shared.get("is_shared") else "Cubase could not read the Part's shared-copy facts.",
                          request_id=read.get("request_id"))
    read["by_id"] = {r["event_id"]: r for r in read["rows"]}
    return read


def snapshot(session: MailboxSession, part: "Part", kinds: tuple[str, ...]) -> dict | None:
    """Legacy `inspect_midi_family_context_snapshot` shape for Notes / CC planning reads (ids, values, stored local
    ticks) from ONE read_midi_parts request. Only callers that read Notes / CC alone use it (opt-in `fast_kinds`)."""
    if any(k not in ("note", "cc") for k in kinds):
        return None
    read = read_part(session, part, list(kinds))
    if read is None:
        return None
    events, notes, ccs = [], 0, 0
    for r in read["rows"]:
        local = _tick(r["tick"] - read["origin"])
        if r["kind"] == "note":
            notes += 1
            events.append({"event_id": r["event_id"], "kind": 1, "note_pitch": r["data1"],
                           "note_velocity_projection": decode7(r["data2_normalized"]), "channel_zero_based": r["channel"],
                           "stored_start_native": local, "stored_length_native": _tick(r["length_tick"] or 0)})
        elif r["kind"] == "cc":
            ccs += 1
            events.append({"event_id": r["event_id"], "kind": 2, "CC_number": r["data1"],
                           "CC_value_integer_projection": decode7(r["data2_normalized"]), "channel_zero_based": r["channel"],
                           "stored_start_native": local})
    return {"id": read["request_id"], "ok": True, "native_path": TICK_READ_OP, "content_origin_tick": _tick(read["origin"]),
            "payload": {"events": events, "complete": True, "event_count": len(events)},
            "note_count": notes if "note" in kinds else None, "cc_count": ccs if "cc" in kinds else None}


def _base(part: "Part", read: dict) -> dict:
    out = {"part_id": part.id, "part_name": part.node.get("name"), "complete": True, "timing_unit": "part_local_native_tick",
           "content_origin_tick": _tick(read["origin"]), "native_path": TICK_READ_OP}
    # d58py (d11): part_duplicate needs the legacy `part_bounds`; build 52's read_midi_parts reply carries the stored
    # Part start/end ticks itself (bounds.source = stored_Part_primary_start_length_pinned_getters).
    bounds = read.get("bounds") if isinstance(read.get("bounds"), dict) else {}
    start, end = ((bounds.get(k) or {}).get("tick") if isinstance(bounds.get(k), dict) else None for k in ("start", "end"))
    if type(start) in (int, float) and type(end) in (int, float) and math.isfinite(start) and math.isfinite(end) and end >= start:
        out["part_bounds"] = {"project_start_tick": _tick(start), "project_end_tick": _tick(end),
                              "content_origin_tick": _tick(read["origin"])}
    return out


def notes(session: MailboxSession, part: "Part") -> dict | None:
    read = read_part(session, part, ["note"])
    if read is None:
        return None
    out = []
    for r in read["rows"]:
        if r["kind"] != "note":
            continue
        start, length = r["tick"], r["length_tick"] or 0
        out.append({"id": r["event_id"], "pitch": r["data1"], "velocity": decode7(r["data2_normalized"]),
                    "channel": r["channel"] + 1, "start_tick": _tick(start - read["origin"]), "duration_ticks": _tick(length),
                    "project_start_tick": _tick(start), "project_end_tick": _tick(start + length),
                    "bbt": bbt3_to_cubase(r["bbt"]), "seconds": r["seconds"]})
    return _base(part, read) | {"notes": out, "note_count": len(out)}


def controls(session: MailboxSession, part: "Part", controller: int | None = None) -> dict | None:
    read = read_part(session, part, ["cc"], [controller] if controller is not None else None)
    if read is None:
        return None
    out = []
    for r in read["rows"]:
        if r["kind"] != "cc" or (controller is not None and r["data1"] != controller):
            continue
        out.append({"id": r["event_id"], "controller": r["data1"], "value": decode7(r["data2_normalized"]),
                    "channel": r["channel"] + 1, "start_tick": _tick(r["tick"] - read["origin"]),
                    "project_tick": _tick(r["tick"]), "bbt": bbt3_to_cubase(r["bbt"]), "seconds": r["seconds"]})
    return _base(part, read) | {"controls": out, "control_count": len(out)}
