"""Cubase's MIDI Display Resolution (Preferences > MIDI, "1/16 = N"), read by build 54's bare read-only op
`inspect_midi_display_resolution` (d54 FIX-RESPONSE 2a). Project ticks stay 480 per quarter whatever it is; only the
4th field of bar.beat.16th.tick (the tick inside the 16th) is shown in display ticks: display = internal * N / 120.

The value is a preference, so it is read at most once per REFRESH_S per Cubase process (one exchange) and kept in
tick_inputs, which formats and parses the 4-field form with it. Older bridges: 120 is assumed and said so."""
from __future__ import annotations

import time
from typing import Any

from . import tick_inputs

OP = "inspect_midi_display_resolution"
REFRESH_S = 120.0
_CACHE: dict[str, Any] = {"pid": None, "at": 0.0}
FAILED_HOLD_S = 1800.0
# Live 54.1 wrote this reply without its closing '}'; build 55 closes it (d55 FIX-RESPONSE), so the pin is gone.
_FAILED: set = set()   # Cubase processes whose read failed (not retried: each failure costs the full reply timeout)


def refresh(session: Any, project: Any) -> int | None:
    """Read the resolution when the bridge has the op and the cached value is older than REFRESH_S (or from another
    Cubase process). Returns ticks per 16th, or None when it cannot be read (the default stays assumed)."""
    supports = getattr(project, "supports", None)
    if not callable(supports) or supports(OP) is not True:
        return None
    pid = getattr(project, "pid", None)
    now = time.monotonic()
    if pid in _FAILED or (_FAILED and now - _CACHE.get("failed_at", -1e9) < FAILED_HOLD_S):
        return None  # live gate: a second failure was still paid once; any failure holds every retry for a while
    if _CACHE["pid"] == pid and now - _CACHE["at"] < REFRESH_S:
        return tick_inputs.display_ticks_per_16th() if tick_inputs.display_resolution_read() else None
    value = None
    try:
        # defer=False: inside a tool's deferral scope a queued (lazy) reply raised only when used, outside this try,
        # so the failure was never recorded (live gate: the 6 s timeout paid again every REFRESH_S)
        reply = session.call(OP, defer=False)
        if isinstance(reply, dict) and reply.get("ok") is True:
            inner = reply.get("display_resolution")  # live 54.1 shape: {"display_resolution": {"ok", "ticks_per_sixteenth"}}
            if isinstance(inner, dict) and inner.get("ok") is True:
                value = inner.get("ticks_per_sixteenth")
            elif "ticks_per_sixteenth" in reply:
                value = reply.get("ticks_per_sixteenth")
    except Exception:  # noqa: BLE001 - a display preference never blocks a read
        # Live 54.1: the reply had no closing brace, so the client waited its whole timeout. One failed exchange per
        # Cubase process is enough: the default stays assumed (and said so) until Cubase restarts.
        value = None
    _CACHE.update(pid=pid, at=now)
    if type(value) is int and 60 <= value <= 1000:
        tick_inputs.set_display_resolution(value, read=True)
        return value
    tick_inputs.set_display_resolution(tick_inputs.TICKS_PER_16TH, read=False)
    _FAILED.add(pid)  # live gate: an unusable reply (after the full timeout) was retried every REFRESH_S
    _CACHE["failed_at"] = now
    return None
