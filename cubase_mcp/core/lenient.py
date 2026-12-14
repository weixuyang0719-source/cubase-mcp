"""Constraint audit, part 2 (borderline items 3, 6, 7, 8): requests whose intent is obvious are carried out and the
adjustment is reported, instead of refusing. Pure helpers; the facade applies them before any write."""
from __future__ import annotations

import math
from pathlib import Path
from typing import Any

from .automation import _PLUGIN_EDIT_CAPACITY

# Host ranges of the numeric level controls (dB). Only these are clamped; indexes, positions, pan law choices and
# normalized automation values keep their refusals.
LEVEL_RANGES: dict[str, tuple[float, float]] = {
    "volume_db": (-60.0, 6.0),      # mixer fader (top +6 dB)
    "send_level_db": (-60.0, 6.0),  # send fader
    "gain_db": (-60.0, 24.0),       # audio event (clip) gain
}


def clamp_level(value: Any, kind: str) -> tuple[float, dict | None]:
    """(value to write, report or None). NaN, infinities, bools and non-numbers are still refused."""
    low, high = LEVEL_RANGES[kind]
    if type(value) not in (int, float) or not math.isfinite(float(value)):
        raise ValueError(f"Nothing was written: {kind} must be a finite number of dB ({low:g}..{high:+g}); got {value!r}.")
    v = float(value)
    used = min(max(v, low), high)
    if used == v:
        return v, None
    return used, {"field": kind, "clamped_from": v, "used": used, "host_range_db": [low, high]}


def clean_stem(file_stem: str) -> str:
    stem = file_stem.strip()
    return stem[:-4] if stem.lower().endswith(".wav") else stem


def free_export_stem(directory: str | Path, file_stem: str) -> str:
    """The requested stem if '<stem>.wav' does not exist, else '<stem> 2', '<stem> 3', ... (the default-stem scheme)."""
    base = clean_stem(file_stem)
    stem, n = base, 2
    while (Path(directory) / f"{stem}.wav").exists():
        stem, n = f"{base} {n}", n + 1
    return stem


def renamed_output(directory: str | Path, requested_stem: str, used_stem: str) -> dict | None:
    if clean_stem(requested_stem) == used_stem:
        return None
    return {"requested": str(Path(directory) / f"{clean_stem(requested_stem)}.wav"),
            "used": str(Path(directory) / f"{used_stem}.wav")}


def swap_range(start: float | None, end: float | None) -> tuple[float | None, float | None, bool]:
    """Swap a range given end-before-start (cycle markers). Equal or partial ranges are left to the usual checks."""
    if start is not None and end is not None and end < start:
        return end, start, True
    return start, end, False


def plugin_add_summary(out: dict, requested: int) -> dict:
    """Counts for a (possibly multi-batch) plugin add_points result: never claim more than was read back."""
    read_back = len(out.get("added") or [])
    pending = len((out.get("pending_batch") or {}).get("points") or [])
    summary = {"points_requested": requested, "points_read_back": read_back}
    if pending:
        summary["points_written_unfinalized"] = pending
    if len(out.get("batches") or []) > 1 or out.get("status") != "applied":
        summary["batch_size"] = _PLUGIN_EDIT_CAPACITY
    if out.get("status") != "applied" and (read_back or pending):
        summary["partial"] = True
        summary["partial_note"] = (f"Only {read_back} of {requested} points were written and read back"
                                   + (f" ({pending} more written, history entry not finalized)" if pending else "")
                                   + "; the remaining points were not added. Re-read the lane before retrying the rest.")
    return summary
