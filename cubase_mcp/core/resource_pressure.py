"""Small, local Windows commit snapshots. No polling thread, host queries, gating or retries."""
from __future__ import annotations

import ctypes as C
import os
import sys
from contextlib import contextmanager
from functools import lru_cache, wraps
from threading import RLock

_MIB = 1024 * 1024
_NUMERIC_LOCK = RLock()


@contextmanager
def numeric_import():
    """Only during optional DSP library import. Keep explicit policy and restore before use."""
    with _NUMERIC_LOCK:
        use_default = sys.platform == "win32" and not any(
            key in os.environ for key in ("OPENBLAS_NUM_THREADS", "GOTO_NUM_THREADS", "OMP_NUM_THREADS",
                                          "OPENBLAS_DEFAULT_NUM_THREADS"))
        if use_default:
            os.environ["OPENBLAS_NUM_THREADS"] = "1"
        try:
            yield
        finally:
            if use_default and os.environ.get("OPENBLAS_NUM_THREADS") == "1":
                os.environ.pop("OPENBLAS_NUM_THREADS", None)


class _Performance(C.Structure):
    _fields_ = ([("cb", C.c_uint32)] + [(key, C.c_size_t) for key in (
        "CommitTotal", "CommitLimit", "CommitPeak", "PhysicalTotal", "PhysicalAvailable",
        "SystemCache", "KernelTotal", "KernelPaged", "KernelNonpaged", "PageSize")]
        + [(key, C.c_uint32) for key in ("HandleCount", "ProcessCount", "ThreadCount")])


@lru_cache(maxsize=1)
def _reader():
    if sys.platform != "win32":
        return None
    fn = C.WinDLL("psapi").GetPerformanceInfo
    fn.argtypes, fn.restype = (C.POINTER(_Performance), C.c_uint32), C.c_int
    return fn


def _report(used: int, limit: int, physical: int) -> dict | None:
    if min(used, physical) < 0 or limit <= 0:
        return None
    free = max(0, limit - used)
    # Advisory only. Budget for one additional analysis or instrument load is unknown.
    level = "critical" if free <= 512 * _MIB else "low" if free <= 2048 * _MIB else "normal"
    report = {"commit_available_mib": round(free / _MIB, 1), "commit_limit_mib": round(limit / _MIB, 1),
              "committed_mib": round(used / _MIB, 1), "physical_available_mib": round(physical / _MIB, 1),
              "level": level}
    if level != "normal":
        report["advice"] = ("Low Windows commit headroom. Stagger large instrument loads, exports and analysis. "
                            "Prefer short, sequential audio checks. Check cubase_status before the next heavy step.")
    return report


def snapshot() -> dict | None:
    """System commit differs from free physical memory and page-file space."""
    try:
        fn = _reader()
        if fn is None:
            return None
        data = _Performance()
        data.cb = C.sizeof(data)
        if not fn(C.byref(data), data.cb) or not data.PageSize:
            return None
        return _report(data.CommitTotal * data.PageSize, data.CommitLimit * data.PageSize,
                       data.PhysicalAvailable * data.PageSize)
    except (AttributeError, OSError, ValueError, MemoryError, C.ArgumentError):
        return None


def annotate(out, start=None, *, status=False):
    """Keep the native result intact. Sampled boundaries are not a continuous high-water mark."""
    if not isinstance(out, dict):
        return out
    try:
        end = snapshot()
        if status and end:
            return {**out, "system_memory": end}
        if not status and any(x and x["level"] != "normal" for x in (start, end)):
            detail = {k: v for k, v in (("before", start), ("after", end)) if v is not None}
            return {**out, "memory_pressure": detail}
    except MemoryError:
        pass
    return out


def observed(fn):
    """Include at most one advisory for a whole batch, with explicit status reads always available."""
    status = fn.__name__ == "status"

    @wraps(fn)
    def call(*args, **kwargs):
        from . import batch_scope
        scope = batch_scope.current()
        if not status and scope is not None and not scope.per_call:
            return fn(*args, **kwargs)
        start = None if status else snapshot()
        return annotate(fn(*args, **kwargs), start, status=status)
    return call
