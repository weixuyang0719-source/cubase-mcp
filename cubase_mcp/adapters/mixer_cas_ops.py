"""Extended MixConsole compare-and-set (CAS) reads and writes for f994+ bridges.

Covers all 12 extended `set_mixer_field_raw` / `inspect_mixer_field_raw` fields beyond
basic volume/pan/mute/solo/send_on:
- Channel switches: `recordEnable`, `monitor`, `readEnable`, `writeEnable` (with mandatory `expected_read`),
  `phaseInvert`, `preLowCutOn`, `preHighCutOn`
- Channel normalized controls: `preGain`, `preLowCut`, `preHighCut`
- Send slot (0..7) controls: `send_pre` (1=pre-fader, 0=post-fader), `send_pan` (0..1)
"""

from __future__ import annotations

from collections.abc import Callable
import math
import struct
from typing import TYPE_CHECKING, Any, Literal

from ..core.mailbox import BridgeError, MailboxSession
from ..core.plugins import _channel_address

if TYPE_CHECKING:
    from ..core.host import Project

ExtendedMixerField = Literal[
    "recordEnable",
    "monitor",
    "readEnable",
    "writeEnable",
    "send_pre",
    "send_pan",
    "preGain",
    "phaseInvert",
    "preLowCut",
    "preHighCut",
    "preLowCutOn",
    "preHighCutOn",
]

_SWITCH_FIELDS = frozenset(("recordEnable", "monitor", "readEnable", "writeEnable", "send_pre", "phaseInvert", "preLowCutOn", "preHighCutOn"))
_NORM_FIELDS = frozenset(("send_pan", "preGain", "preLowCut", "preHighCut"))
_SEND_FIELDS = frozenset(("send_pre", "send_pan"))
_ALL_EXTENDED = _SWITCH_FIELDS | _NORM_FIELDS


def supports_extended_mixer_cas(project: Project) -> bool:
    return project.supports("inspect_mixer_field_raw") and project.supports("set_mixer_field_raw")


def _f32(val: float) -> float:
    return struct.unpack("f", struct.pack("f", float(val)))[0]


def inspect_mixer_field(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    field: ExtendedMixerField,
    *,
    send_slot: int = 0,
) -> dict[str, Any]:
    """Read a single extended MixConsole field's raw float, formatted display, and linked flags (f994+)."""
    if field not in _ALL_EXTENDED:
        raise ValueError(f"Unsupported extended mixer field: {field!r}.")
    if field in _SEND_FIELDS:
        if type(send_slot) is not int or not 0 <= send_slot <= 7:
            raise ValueError("send_slot must be 0..7 for send_pre / send_pan.")
    else:
        send_slot = 0

    native, _ = _channel_address(project, channel_id)
    wire = f"inspect_mixer_field_raw:{project.wire}:track_id={native}:field={field}:send_slot={send_slot}"
    reply = session.call(wire)
    cur = reply.get("current")
    if reply.get("ok") is not True or not isinstance(cur, dict):
        raise BridgeError(
            reply.get("error") or f"Cubase could not inspect mixer field {field!r}.",
            request_id=reply.get("id"),
        )
    return {
        "channel_id": channel_id,
        "field": field,
        "key": reply.get("key"),
        "send_slot": send_slot,
        "current": cur,
    }


def inspect_mixer_fields(session: MailboxSession, project: Project, channel_id: str,
                         fields: list[str]) -> dict[str, dict[str, Any]]:
    """d40: several fields of one channel in ONE read-only transaction (one exchange) when the bridge has transactions;
    one read per field otherwise. Same checks as inspect_mixer_field."""
    if len(fields) < 2 or "transaction" not in _caps(session):
        return {f: inspect_mixer_field(session, project, channel_id, f)["current"] for f in fields}  # type: ignore[arg-type]
    from ..core.transaction import read_items
    native, _ = _channel_address(project, channel_id)
    wires = [f"inspect_mixer_field_raw:{project.wire}:track_id={native}:field={f}:send_slot=0" for f in fields]
    reply, items = read_items(session, wires)  # build 44: read_batch (no History session), else the transaction
    if items is None:
        return {f: inspect_mixer_field(session, project, channel_id, f)["current"] for f in fields}  # type: ignore[arg-type]
    out = {}
    for f, item in zip(fields, items):
        cur = item.get("current") if isinstance(item, dict) else None
        if not isinstance(item, dict) or item.get("ok") is not True or not isinstance(cur, dict):
            raise BridgeError((item or {}).get("error") or f"Cubase could not inspect mixer field {f!r}.",
                              request_id=reply.get("id"))
        out[f] = cur
    return out


_PRE_FILTER_EXPONENT: dict[str, float] = {
    "preLowCut": 4.3496,
    "preHighCut": 4.3828,
}


def parse_pre_filter_value(value: float | int | str, field: str) -> tuple[float, float | None]:
    """Accept normalized 0.0..1.0 OR physical Hz (20..20000 or '80 Hz' / '1.2 kHz') for preLowCut / preHighCut.
    Returns (normalized_0_1, requested_hz_or_None). Empirical Cubase 15 curve: hz = 20 + 19980 * x^p."""
    if isinstance(value, bool):
        raise ValueError(f"Pre-filter field {field!r} requires normalized 0.0..1.0 or frequency 20..20000 Hz.")
    hz: float | None = None
    if isinstance(value, str):
        raw_s = value.strip()
        if not raw_s:
            raise ValueError(f"Pre-filter field {field!r} cannot be empty.")
        try:
            num = float(raw_s)
        except ValueError:
            from ..core.param_intent import quantity
            q = quantity(raw_s)
            if q is None or q.dim != "freq" or not math.isfinite(q.value):
                raise ValueError(
                    f"Pre-filter field {field!r} could not parse {value!r}; give normalized 0.0..1.0 or "
                    "frequency 20..20000 Hz (e.g. '80 Hz', '1.2 kHz')."
                ) from None
            hz = float(q.value)
        else:
            if not math.isfinite(num):
                raise ValueError(f"Pre-filter field {field!r} must be finite.")
            if 0.0 <= num <= 1.0:
                return float(num), None
            hz = float(num)
    elif type(value) in (int, float):
        num = float(value)
        if not math.isfinite(num):
            raise ValueError(f"Pre-filter field {field!r} must be finite.")
        if 0.0 <= num <= 1.0:
            return num, None
        hz = num
    else:
        raise ValueError(f"Pre-filter field {field!r} requires normalized 0.0..1.0 or frequency 20..20000 Hz.")

    if not 20.0 <= hz <= 20000.0:
        raise ValueError(
            f"Pre-filter field {field!r} frequency {hz:g} Hz is out of range; give normalized 0.0..1.0 or "
            "20..20000 Hz (e.g. 80 or '80 Hz', '1.2 kHz')."
        )
    p = _PRE_FILTER_EXPONENT.get(field, 4.35)
    frac = max(0.0, min(1.0, (hz - 20.0) / 19980.0))
    return float(frac ** (1.0 / p)), float(hz)


def _report_filter_hz(out: dict, requested: float, raw: float) -> float | None:
    from ..core.param_intent import quantity, same_quantity
    shown = (out.get("after") or {}).get("display")
    q = quantity(shown) if isinstance(shown, str) else None
    if q is None or q.dim not in ("freq", None) or not math.isfinite(q.value):
        q = None
    # These two controls have Hz as their native physical unit even when the
    # host omits the suffix. Keep raw acceptance separate from physical Hz.
    out.update(requested_hz=requested, normalized_used=raw,
               observed_hz=q.value if q else None,
               hz_confirmed=same_quantity(q, requested) if q else None)
    return out["observed_hz"]


def set_mixer_extended_field(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    field: ExtendedMixerField,
    value: bool | float | str,
    *,
    send_slot: int = 0,
    checkpoint: Callable[[], None] | None = None,
    before: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Compare-and-set an extended MixConsole field with fresh readback and Write->Read linkage handling (f994+).
    `before`: the field's current state read by the caller in this same call (saves the re-read; the write is a
    compare-and-set on it, so a change in between is refused by Cubase, not overwritten)."""
    if field not in _ALL_EXTENDED:
        raise ValueError(f"Unsupported extended mixer field: {field!r}.")

    requested_hz: float | None = None
    if field in _SWITCH_FIELDS:
        if isinstance(value, bool):
            target_raw = 1.0 if value else 0.0
        elif value in (0, 1, 0.0, 1.0):
            target_raw = float(value)
        else:
            raise ValueError(f"Switch mixer field {field!r} requires a boolean (or 0/1).")
    elif field in ("preLowCut", "preHighCut"):
        norm_val, requested_hz = parse_pre_filter_value(value, field)
        target_raw = _f32(norm_val)
    else:
        if isinstance(value, bool) or type(value) not in (int, float) or not math.isfinite(value) or not 0.0 <= float(value) <= 1.0:
            raise ValueError(f"Normalized mixer field {field!r} requires a float in 0.0..1.0.")
        target_raw = _f32(float(value))

    if field in _SEND_FIELDS:
        if type(send_slot) is not int or not 0 <= send_slot <= 7:
            raise ValueError("send_slot must be 0..7 for send_pre / send_pan.")
    else:
        send_slot = 0

    if before is None:
        before = inspect_mixer_field(session, project, channel_id, field, send_slot=send_slot)["current"]
    before_raw_val = before.get("raw")
    if type(before_raw_val) not in (int, float) or not math.isfinite(before_raw_val):
        raise BridgeError(f"Mixer field {field!r} is not currently available on channel {channel_id}.")
    exp_raw = _f32(float(before_raw_val))

    if exp_raw == target_raw:
        out_nc: dict[str, Any] = {
            "channel_id": channel_id,
            "field": field,
            "send_slot": send_slot,
            "status": "no_change",
            "before": before,
            "after": before,
        }
        if isinstance(before.get("display"), str):
            out_nc["display_after"] = before["display"]
        if requested_hz is not None:
            _report_filter_hz(out_nc, requested_hz, target_raw)
        return out_nc

    native, _ = _channel_address(project, channel_id)
    wire = (
        f"set_mixer_field_raw:{project.wire}:track_id={native}:field={field}:send_slot={send_slot}"
        f":expected_raw={exp_raw!r}:value={target_raw!r}"
    )
    if field == "writeEnable":
        read_raw = before.get("automation_read_raw")
        if read_raw not in (0, 1, 0.0, 1.0):
            raise BridgeError("Cubase did not report automation_read_raw before toggling writeEnable.")
        wire += f":expected_read={1 if read_raw else 0}"

    result: dict[str, Any] = {
        "channel_id": channel_id,
        "field": field,
        "send_slot": send_slot,
        "status": "incomplete",
        "before": before,
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"])
    result["after"] = reply.get("after")
    if reply.get("compensation") is not None:
        result["compensation"] = reply["compensation"]
    if (
        reply.get("ok") is not True
        or reply.get("mutation_submitted") is not True
        or reply.get("effect_verified") is not True
        or reply.get("journal_complete") is not True
    ):
        err = reply.get("error")
        result["error"] = err if err else f"Cubase did not verify setting mixer field {field!r}."
        result["result_unknown"] = bool(reply.get("result_unknown"))
        return result

    result["status"] = "applied"
    after_obj = result.get("after") if isinstance(result.get("after"), dict) else {}
    if isinstance(after_obj.get("display"), str):
        result["display_after"] = after_obj["display"]
    if requested_hz is not None:
        observed = _report_filter_hz(result, requested_hz, target_raw)
        # At most one correction. Do not adjust a value already inside the
        # display interval. A failed second write cannot inherit the first receipt.
        if (result["hz_confirmed"] is False and 20.0 < requested_hz < 20000.0
                and 20.0 < observed < 20000.0 and type(after_obj.get("raw")) in (int, float)):
            p = _PRE_FILTER_EXPONENT[field]
            refined = _f32(min(1.0, target_raw * ((requested_hz - 20.0) / (observed - 20.0)) ** (1.0 / p)))
            if refined != target_raw:
                r2 = set_mixer_extended_field(session, project, channel_id, field, refined,
                                              send_slot=send_slot, checkpoint=checkpoint, before=after_obj)
                result["first_write"] = {k: result[k] for k in ("request_id", "after", "normalized_used", "observed_hz")}
                result["refinement"] = r2
                result.update(request_id=r2.get("request_id"), after=r2.get("after"))
                result.pop("display_after", None)
                if isinstance((r2.get("after") or {}).get("display"), str):
                    result["display_after"] = r2["after"]["display"]
                _report_filter_hz(result, requested_hz, refined)
                if r2.get("status") not in ("applied", "no_change"):
                    result.update(status="incomplete", result_unknown=r2.get("result_unknown", True),
                                  error=r2.get("error") or "Cubase did not confirm the frequency correction.")
        if result["hz_confirmed"] is not True:
            result["frequency_note"] = "Only the displayed reading can confirm Hz. See observed_hz and normalized_used."
    return result


def _caps(session: object) -> frozenset:
    """The bridge's capabilities (empty for a test double without a real list)."""
    caps = getattr(session, "capabilities", None)
    return frozenset(caps) if isinstance(caps, (set, frozenset, list, tuple)) else frozenset()
