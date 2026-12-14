"""Read-only live mixer channel meters & master loudness/True Peak (Ticket 6, b50f+ bridge).

Wraps:
- `inspect_mixer_channel_meters` (19-pin Audio channel local VU delegates; never fabricates 0 dB)
- `inspect_master_loudness` (passive Main Mix `bigMeter` read; never creates meter or calls ResetLoudness)
"""

from __future__ import annotations

import math
from typing import TYPE_CHECKING, Any

from ..core.mailbox import BridgeError, MailboxSession
from ..core.plugins import _channel_address

if TYPE_CHECKING:
    from ..core.host import Project


def supports_mixer_channel_meters(project: Project) -> bool:
    return project.supports("inspect_mixer_channel_meters") or project.supports("inspect_mixer_channel_meter")


def supports_master_loudness(project: Project) -> bool:
    return project.supports("inspect_master_loudness")


def _linear_to_db(value: object) -> float | None:
    if type(value) not in (int, float) or not math.isfinite(float(value)):
        return None
    v = float(value)
    if v <= 0.0:
        return None
    return round(20.0 * math.log10(v), 3)


# What each native cell is (measured live on build 7583990f, Retrologue + kHs Compressor during playback):
# VUMeterValue moves with the signal every read; VUMeterPeakValue is the channel's numeric peak readout and holds
# its highest value until the meters are reset (it did not move across 10 reads nor with the compressor on/off);
# VUMeterMaxValue stayed 0 (the meter's hold marker, only set while Hold Peaks is enabled).
CHANNEL_METER_FIELDS = {
    "level_db": "current meter level (VUMeterValue) - follows the signal now; use this for 'how loud is it now'",
    "peak_db": "held peak (VUMeterPeakValue): highest level since the meters were last reset; it does not fall",
    "max_hold_db": "meter hold marker (VUMeterMaxValue); 0/None unless Cubase's Hold Peaks option is on",
    "clip": "clip indicator latch",
}


def _cache_value(row: dict[str, Any], name: str) -> object:
    for cell in row.get("native_meter_cache") or []:
        if isinstance(cell, dict) and cell.get("name") == name and cell.get("available") is True:
            return cell.get("value")
    return None


def _annotate_channel_row(row: dict[str, Any]) -> dict[str, Any]:
    out = dict(row)
    if out.get("availability") == "live":
        level = _cache_value(out, "VUMeterValue")
        out["level"] = level if type(level) in (int, float) else None
        out["level_db"] = _linear_to_db(level)  # None for silence (0.0) or a missing cell
        if out["level"] == 0:
            out["silent_now"] = True
        out["peak_db"] = _linear_to_db(out.get("peak"))
        out["max_hold_db"] = _linear_to_db(out.get("max_hold"))
    elif (out.get("availability") == "stale" and out.get("availability_reason") == "recent_native_meter_change_unverified"
          and out.get("transport_playing") is True and _cache_value(out, "VUMeterValue") is not None):
        # Pass 4 (live, build 33): during playback a steady signal (a held tone, a sustained pad) leaves Cubase's meter
        # cells unchanged between reads, and the bridge only calls a row "live" when the value moves. The cells are
        # still Cubase's own meter values for this channel, read while playing: report them, marked as such.
        level, peak = _cache_value(out, "VUMeterValue"), _cache_value(out, "VUMeterPeakValue")
        out["level"] = level if type(level) in (int, float) else None
        out["level_db"] = _linear_to_db(level)
        out["peak_db"] = _linear_to_db(peak) if type(peak) in (int, float) else out["level_db"]
        out["max_hold_db"] = _linear_to_db(_cache_value(out, "VUMeterMaxValue"))
        clip = _cache_value(out, "VUMeterClipValue")
        out["clip"] = bool(clip) if isinstance(clip, bool) else out.get("clip")
        out["measurement"] = "meter_cache_steady"
        out["measurement_note"] = ("read from Cubase's meter while playing; unchanged between two reads (steady signal "
                                   "or silence), so the bridge did not mark it live")
    else:
        out["level"] = out["level_db"] = None
        out["peak_db"] = None
        out["max_hold_db"] = None
    return out


def channel_meters_wire(project: Project, *, channel_id: str | None = None, offset: int = 0, limit: int = 32) -> str:
    op = "inspect_mixer_channel_meters" if project.supports("inspect_mixer_channel_meters") else "inspect_mixer_channel_meter"
    if channel_id is not None:
        native, _ = _channel_address(project, channel_id)
        return f"{op}:{project.wire}:track_id={native}"
    if type(offset) is not int or not 0 <= offset <= 65535:
        raise ValueError("offset must be an integer 0..65535.")
    if type(limit) is not int or not 1 <= limit <= 64:
        raise ValueError("limit must be an integer 1..64.")
    return f"{op}:{project.wire}:offset={offset}:limit={limit}"


def parse_channel_meters(reply: dict[str, Any]) -> dict[str, Any]:
    if not isinstance(reply, dict) or reply.get("ok") is not True or reply.get("read_only") is not True:
        raise BridgeError(
            (reply or {}).get("error") or "Cubase could not inspect mixer channel meters.",
            request_id=(reply or {}).get("id"),
        )
    raw_channels = reply.get("channels")
    channels = [_annotate_channel_row(r) for r in raw_channels if isinstance(r, dict)] if isinstance(raw_channels, list) else []
    return {
        "ok": True,
        "read_only": True,
        "source": reply.get("source"),
        "owner_scope_verified": bool(reply.get("owner_scope_verified")),
        "channel_count": reply.get("channel_count"),
        "channels": channels,
        "field_semantics": CHANNEL_METER_FIELDS,
        "request_id": str(reply.get("id")),
    }


def read_mixer_channel_meters(
    session: MailboxSession,
    project: Project,
    *,
    channel_id: str | None = None,
    offset: int = 0,
    limit: int = 32,
) -> dict[str, Any]:
    """Read live or cached channel peak/max_hold/clip meters (read-only, Ticket 6 b50f+)."""
    return parse_channel_meters(session.call(channel_meters_wire(project, channel_id=channel_id, offset=offset,
                                                                 limit=limit)))


def master_loudness_wire(project: Project) -> str:
    return f"inspect_master_loudness:{project.wire}"


def parse_master_loudness(reply: dict[str, Any]) -> dict[str, Any]:
    if not isinstance(reply, dict) or reply.get("ok") is not True or reply.get("read_only") is not True:
        raise BridgeError(
            (reply or {}).get("error") or (reply or {}).get("availability_reason") or "Cubase could not inspect master loudness.",
            request_id=(reply or {}).get("id"),
        )
    return {
        "ok": True,
        "read_only": True,
        "availability": reply.get("availability"),
        "availability_reason": reply.get("availability_reason"),
        "momentary_lufs": reply.get("momentary_lufs"),
        "short_term_lufs": reply.get("short_term_lufs"),
        "integrated_lufs": reply.get("integrated_lufs"),
        "momentary_max_lufs": reply.get("momentary_max_lufs"),
        "short_term_max_lufs": reply.get("short_term_max_lufs"),
        "loudness_range_lu": reply.get("loudness_range_lu"),
        "true_peak_dbtp": reply.get("true_peak_dbtp"),
        "gate_state": reply.get("gate_state"),
        "measurement_enabled": reply.get("measurement_enabled"),
        "sample_timestamp_ms": reply.get("sample_timestamp_ms"),
        "transport_playing": reply.get("transport_playing"),
        "timestamp_basis": reply.get("timestamp_basis"),
        "native_diagnostics": reply.get("native_diagnostics"),
        "request_id": str(reply.get("id")),
    }


def read_master_loudness(
    session: MailboxSession,
    project: Project,
) -> dict[str, Any]:
    """Passively read current-project Main output LUFS / LRA / True Peak (read-only, Ticket 6 b50f+)."""
    return parse_master_loudness(session.call(master_loudness_wire(project)))


def read_meter_sample(session: MailboxSession, project: Project, *, channels_wire: str | None, loudness: bool,
                      prime_channels: bool) -> tuple[dict[str, Any] | None, str | None, dict[str, Any] | None, str | None]:
    """g7: one meter sample in ONE exchange (read_batch when the bridge has it): [channels priming read], channels,
    Main loudness. Channel rows are live only when the previous channel read is <= 500 ms old, so a priming read
    precedes the kept one when samples are further apart; loudness is never primed back to back (a reading only
    counts as live when it changed since the previous one). Returns (channels, channels_error, loudness, loudness_error)."""
    from ..core import transaction as txn
    cmds: list[str] = []
    if channels_wire is not None:
        cmds += [channels_wire, channels_wire] if prime_channels else [channels_wire]
    if loudness:
        cmds.append(master_loudness_wire(project))
    if not cmds:
        return None, None, None, None
    try:
        _reply, items = txn.read_items(session, cmds)
    except BridgeError as exc:
        items = None
        failure = str(exc)
    else:
        failure = None
    if items is None:
        items = []
        for c in cmds:
            try:
                items.append(session.call(c))
            except BridgeError as exc:
                items.append({"ok": False, "error": str(exc)})
    ch = ch_err = ml = ml_err = None
    pos = 0
    if channels_wire is not None:
        pos = 2 if prime_channels else 1
        try:
            ch = parse_channel_meters(items[pos - 1])
        except BridgeError as exc:
            ch_err = str(exc) or failure
    if loudness:
        try:
            ml = parse_master_loudness(items[pos])
        except BridgeError as exc:
            ml_err = str(exc) or failure
    return ch, ch_err, ml, ml_err
