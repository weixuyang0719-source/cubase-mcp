"""Tick-domain inputs for the bridge's build-51 position convention (capability-gated; not yet live).

Build 51 (native work in progress) reads and edits MIDI Parts in project ticks with ONE position grammar
(position-wire-core.hpp):
    tick      t:<int>                    project ticks (PPQ 480)
    bars      b:<bar>.<beat>[.<tick>]    1-based bar and beat, tick inside the beat; no ruler bar offset
    seconds   s:<seconds>                fallback only
The client sends what the caller gave: a musical position stays musical (no Python seconds round trip).
Every helper here is used only when the bridge advertises the operations in TICK_DOMAIN_OPS; older bridges keep the
seconds-based paths.
"""

from __future__ import annotations

from bisect import bisect_right
import math
from typing import Iterable

from fractions import Fraction
import re

from .music import TICKS_PER_16TH, Position, ProjectSeconds, ProjectTick, ScoreGrid, resolve_tick

# ---- the position grammar every tool takes (Cubase Pro 15 manual: Ruler Time Format, Preferences > MIDI) ---------
# Cubase shows Bars+Beats as FOUR fields, bar.beat.16th.tick, with 120 ticks per 16th by default (Preferences > MIDI >
# MIDI Display Resolution). Project ticks are 480 per quarter, so at the default 1 display tick = 1 project tick.
# Fields are told apart strictly by COUNT, never guessed:
#   1  bar           '5'                 2  bar.beat        '5.2'
#   3  bar.beat.tick '5.2.240'  (tick from the beat, 480/quarter - this server's older form)
#   4  bar.beat.16th.tick '5.2.3.0' (as Cubase shows it)
# Separators '.' or ':' (also mixed). The display resolution is not readable before native build 53: 120 is assumed.
DISPLAY_TICKS_PER_16TH = TICKS_PER_16TH
POSITION_FORMAT = {"musical": "bar.beat.16th.tick, as Cubase's Bars+Beats display shows it",
                   "display_ticks_per_16th": "120 (assumed default)", "tick": "project tick, 480 per quarter"}
# d54.1: build 54 reads the MIDI Display Resolution (core/display_resolution.py). The 4th field of the 4-field form is
# in display ticks: display = internal * N / 120 (Cubase's formatter: tick = trunc(fmod(rem * k, N)), k = N / 120).
_DISPLAY = {"per16": TICKS_PER_16TH, "read": False}


def set_display_resolution(per16: int, *, read: bool) -> None:
    _DISPLAY.update(per16=int(per16), read=bool(read))


def display_ticks_per_16th() -> int:
    return _DISPLAY["per16"]


def display_resolution_read() -> bool:
    return _DISPLAY["read"]


def position_format() -> dict:
    """What positions in a result mean, with the display resolution as read (or the default, said to be assumed)."""
    n = _DISPLAY["per16"]
    return {**POSITION_FORMAT,
            "display_ticks_per_16th": f"{n} (read from Cubase)" if _DISPLAY["read"] else "120 (assumed default)"}


def _to_display(internal_in_16th: float) -> int:
    return int(math.fmod(internal_in_16th * _DISPLAY["per16"] / TICKS_PER_16TH, _DISPLAY["per16"]))


def _from_display(display_tick: int) -> int:
    n = _DISPLAY["per16"]
    if n == TICKS_PER_16TH:
        return display_tick
    # The native display truncates. Nearest rounding can land in the previous bucket
    # (e.g. N=96, display 1 -> project 1 -> display 0). Prefer the first whole tick
    # that reproduces this display. Fine resolutions can have no such whole tick.
    scaled = display_tick * TICKS_PER_16TH
    first = (scaled + n - 1) // n
    if first * n // TICKS_PER_16TH == display_tick:
        return first
    return round(scaled / n)


_FIELDS = re.compile(r"\s*(\d+)(?:\s*[:.]\s*(\d+))?(?:\s*[:.]\s*(\d+))?(?:\s*[:.]\s*(\d+))?\s*")
_GRID = re.compile(r"\s*1\s*/\s*(1|2|4|8|16|32|64|128)\s*(t|d|\.)?\s*", re.I)


def position_fields(text: str) -> Position | None:
    """'5' / '5.2' / '5.2.240' / '5.2.3.0' (or with ':') -> Position by field count; None when not that shape."""
    m = _FIELDS.fullmatch(str(text))
    if not m:
        return None
    f = [int(x) for x in m.groups() if x is not None]
    if len(f) == 4:
        if f[3] >= _DISPLAY["per16"]:
            raise ValueError(f"In bar.beat.16th.tick the tick lies inside the 16th (0..{_DISPLAY['per16'] - 1} at "
                             f"Cubase's MIDI Display Resolution); got {f[3]}.")
        return Position(bar=f[0], beat=f[1], sixteenth=f[2], tick=min(_from_display(f[3]), TICKS_PER_16TH - 1))
    return Position(bar=f[0], beat=f[1] if len(f) > 1 else 1, tick=f[2] if len(f) > 2 else 0)


def cubase_bbt(bar: int, beat: int, beat_tick: float) -> str:
    """bar.beat.16th.tick as Cubase shows it, from a tick inside the beat (480/quarter). The display has whole ticks:
    a fractional tick (a position set in seconds) is shown truncated; the exact value is the row's `tick`."""
    s, t = divmod(beat_tick, TICKS_PER_16TH)
    return f"{bar}.{beat}.{int(s) + 1}.{int(t) if _DISPLAY['per16'] == TICKS_PER_16TH else _to_display(t)}"


def bbt3_to_cubase(text: str | None) -> str | None:
    """The bridge's 'bar.beat.tick' (tick from the beat) -> Cubase's 'bar.beat.16th.tick'; other text unchanged."""
    m = re.fullmatch(r"(\d+)\.(\d+)\.(\d+(?:\.\d+)?)", str(text or ""))
    if not m:
        return text
    tick = float(m.group(3))
    return cubase_bbt(int(m.group(1)), int(m.group(2)), int(tick) if tick.is_integer() else tick)


def grid_ticks(word: str) -> Fraction | None:
    """A grid value as project ticks: '1/16' = 120, '1/8T' = 160 (triplet), '1/8D' or '1/8.' = 360 (dotted)."""
    m = _GRID.fullmatch(str(word))
    if not m:
        return None
    base = Fraction(4 * 480, int(m.group(1)))
    kind = (m.group(2) or "").lower()
    return base * Fraction(2, 3) if kind == "t" else base * Fraction(3, 2) if kind in ("d", ".") else base

TICK_READ_OP = "read_midi_parts"
TICK_EDIT_OP = "edit_midi_part_events"
TICK_DOMAIN_OPS = (TICK_READ_OP, TICK_EDIT_OP)
READ_KINDS = ("note", "cc", "program", "pressure", "pitch_bend", "poly_pressure", "sysex")  # sysex: build 52


def tick_domain(project: object, op: str | None = None) -> bool:
    """True when the bridge advertises the build-51 tick-domain operation(s)."""
    supports = getattr(project, "supports", None)
    if not callable(supports):
        return False
    try:
        return all(supports(name) is True for name in ((op,) if op else TICK_DOMAIN_OPS))
    except Exception:  # noqa: BLE001 - a double without capability data means "not advertised"
        return False


def position_wire(position: Position | ProjectTick | ProjectSeconds, grid: ScoreGrid | None = None) -> str:
    """One wire value in the build-51 grammar. Bars/beats stay bars/beats when the tick fits inside the beat;
    otherwise (an offset past the beat, or a fractional tick) the grid resolves it to a project tick first."""
    if isinstance(position, ProjectSeconds):
        seconds = float(position.project_seconds)
        if not math.isfinite(seconds) or seconds < 0:
            raise ValueError("Seconds must be finite and >= 0.")
        return f"s:{seconds:.17g}"
    if isinstance(position, ProjectTick):
        return _tick_value(position.project_tick)
    if isinstance(position, Position):
        if grid is None:
            # Without the grid only the plain form can be sent; the bridge refuses a tick past the beat by name.
            return f"b:{position.bar}.{position.beat}.{position.beat_tick}"
        meter = grid.meters[bisect_right([m.bar_index for m in grid.meters], position.bar - 1) - 1]
        if position.beat <= meter.beats and position.beat_tick < meter.beat_ticks(grid.ppq):
            return f"b:{position.bar}.{position.beat}.{position.beat_tick}"
        return _tick_value(resolve_tick(position, grid))  # '9:1:480' is an offset past the beat: send the tick
    raise ValueError(f"Unsupported position: {position!r}.")


def _tick_value(tick: float | int) -> str:
    value = float(tick)
    if not math.isfinite(value) or value < 0 or not value.is_integer():
        raise ValueError("Tick input is a whole, non-negative project tick.")
    return f"t:{int(value)}"


def read_midi_parts_wire(part_refs: Iterable[str], *, start: str | None = None, end: str | None = None,
                         kinds: Iterable[str] | None = None, controllers: Iterable[int] | None = None,
                         pitch_range: tuple[int, int] | None = None, seconds: bool = True,
                         cohort: bool | None = None) -> str:
    """`read_midi_parts:parts=<hex>[,<hex>]:from=..:to=..:kinds=..:cc=..:pitch=lo-hi:seconds=0|1` (build 51)."""
    refs = list(part_refs)
    if not refs or any(not ref or any(ch not in "0123456789abcdef" for ch in ref) for ref in refs):
        raise ValueError("Part refs must be lowercase hex handles.")
    fields = [f"{TICK_READ_OP}:parts={','.join(refs)}"]
    if start is not None:
        fields.append(f"from={start}")
    if end is not None:
        fields.append(f"to={end}")
    if kinds is not None:
        kinds = list(kinds)
        bad = [k for k in kinds if k not in READ_KINDS]
        if bad or not kinds:
            raise ValueError(f"kinds must be among {', '.join(READ_KINDS)}.")
        fields.append(f"kinds={','.join(kinds)}")
    if controllers is not None:
        numbers = list(controllers)
        if not numbers or any(type(n) is not int or not 0 <= n <= 127 for n in numbers):
            raise ValueError("Controller numbers are 0..127.")
        fields.append(f"cc={','.join(map(str, numbers))}")
    if pitch_range is not None:
        lo, hi = pitch_range
        if not (0 <= lo <= hi <= 127):
            raise ValueError("pitch range is lo-hi within 0..127.")
        fields.append(f"pitch={lo}-{hi}")
    fields.append(f"seconds={1 if seconds else 0}")
    if cohort is not None:  # build 52 key (default 1 = one track-tree walk); never sent to build 51
        fields.append(f"cohort={1 if cohort else 0}")
    return ":".join(fields)
