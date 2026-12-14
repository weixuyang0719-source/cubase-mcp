"""Read the stock Mixdown's opt-in, read-only process-scoped observation."""

from __future__ import annotations

import ctypes
from contextlib import contextmanager
from ctypes import wintypes
import re
from secrets import token_hex
from struct import Struct
from threading import Lock
from weakref import WeakKeyDictionary


TOKEN_PATTERN = r"[0-9a-f]{32}"
PROJECT_ID_PATTERN = r"[1-9][0-9]{0,9}\.[1-9][0-9]{0,9}\.[1-9a-f][0-9a-f]{0,15}"
SNAPSHOT = Struct("<8sIIIIQQQQ")
PHASES = {1: "pending", 2: "vendor_call_active", 3: "verifying", 4: "finished"}
FILE_MAP_READ = 0x0004
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
SYNCHRONIZE = 0x00100000
WAIT_TIMEOUT = 0x00000102

# The normal service serializes writes. Keep only this Studio's outstanding
# identities here, never a mailbox session, user project or cached phase.
_watch_lock = Lock()
_watching = WeakKeyDictionary()


@contextmanager
def observing_export(studio, project_id: str, status_token: str | None):
    token = validate_token(status_token) if status_token is not None else token_hex(16)
    key = object()
    with _watch_lock:
        _watching.setdefault(studio, {})[key] = (project_id, token)
    try:
        yield token
    finally:
        with _watch_lock:
            _watching[studio].pop(key, None)


def studio_observation(studio, project_id: str | None, status_token: str | None) -> dict:
    """Read the native mapping only. Never perform a mailbox read, poll or dialog action."""
    from ..core.mailbox import BridgeError

    expected = getattr(studio.mailbox, "expected_project_id", None)
    if project_id is not None and expected is not None and expected != project_id:
        raise BridgeError("The export observation must use the attached project's exact ID.")
    if project_id is None or status_token is None:
        with _watch_lock:
            candidates = [(pid, tok) for pid, tok in _watching.get(studio, {}).values()
                          if project_id in (None, pid) and expected in (None, pid) and status_token in (None, tok)]
        if len(candidates) != 1:
            return {"status": "unknown", "busy": None, "in_flight_cancel_supported": False,
                    "failure": "no_unique_active_export_in_this_session",
                    "next": "Use the exact project_id and status_token or mixdown_poll with the returned job_id."}
        project_id, status_token = candidates[0]
    return observe_mixdown_status(project_id, status_token)


def validate_token(value: str) -> str:
    if not isinstance(value, str) or re.fullmatch(TOKEN_PATTERN, value) is None:
        raise ValueError("status_token must contain exactly 32 lowercase hexadecimal characters.")
    return value


def _project_identity(project_id: str) -> tuple[int, int, int]:
    if not isinstance(project_id, str) or re.fullmatch(PROJECT_ID_PATTERN, project_id) is None:
        raise ValueError("Provide the exact project ID from project_overview.")
    pid, thread, root = project_id.split(".")
    if int(pid) > 0xFFFFFFFF or int(thread) > 0xFFFFFFFF:
        raise ValueError("Project PID or bridge thread is out of range.")
    return int(pid), int(thread), int(root, 16)


def _windows() -> ctypes.WinDLL:
    api = ctypes.WinDLL("kernel32", use_last_error=True)
    signatures = {
        "OpenFileMappingW": (wintypes.HANDLE, (wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR)),
        "MapViewOfFile": (ctypes.c_void_p, (wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_size_t)),
        "UnmapViewOfFile": (wintypes.BOOL, (ctypes.c_void_p,)),
        "OpenProcess": (wintypes.HANDLE, (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)),
        "WaitForSingleObject": (wintypes.DWORD, (wintypes.HANDLE, wintypes.DWORD)),
        "GetProcessTimes": (wintypes.BOOL, (wintypes.HANDLE,) + (ctypes.POINTER(wintypes.FILETIME),) * 4),
        "CloseHandle": (wintypes.BOOL, (wintypes.HANDLE,)),
    }
    for name, (result, args) in signatures.items():
        function = getattr(api, name)
        function.restype = result
        function.argtypes = args
    return api


def _decode(data: bytes, identity: tuple[int, int, int]) -> tuple[int, int, int, int] | None:
    signature, version, phase, pid, thread, project, request, job, created = SNAPSHOT.unpack(data)
    if (signature != b"CMCPMIX1" or version != 1 or phase not in PHASES
            or (pid, thread, project) != identity or not request or not job or not created):
        return None
    return phase, request, job, created


def _process_created(api: ctypes.WinDLL, handle: int) -> int | None:
    if api.WaitForSingleObject(handle, 0) != WAIT_TIMEOUT:
        return None
    timestamp, exited, kernel, user = (wintypes.FILETIME() for _ in range(4))
    if api.GetProcessTimes(handle, ctypes.byref(timestamp), ctypes.byref(exited), ctypes.byref(kernel), ctypes.byref(user)):
        return (timestamp.dwHighDateTime << 32) | timestamp.dwLowDateTime
    return None


def observe_mixdown_status(project_id: str, status_token: str) -> dict:
    token = validate_token(status_token)
    identity = _project_identity(project_id)
    pid, _, _ = identity
    unknown = {
        "project_id": project_id,
        "status": "unknown",
        "busy": None,
        "in_flight_cancel_supported": False,
        "failure": "no_matching_live_export_observation",
    }
    api = _windows()
    process = api.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, False, pid)
    if not process:
        return unknown
    try:
        mapping = api.OpenFileMappingW(FILE_MAP_READ, False, f"Local\\CubaseMCP.Mixdown.v1.{pid}.{token}")
        if not mapping:
            return unknown
        try:
            view = api.MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, SNAPSHOT.size)
            if not view:
                return unknown
            try:
                first = _decode(ctypes.string_at(view, SNAPSHOT.size), identity)
                if first is None or _process_created(api, process) != first[3]:
                    return unknown
                second = _decode(ctypes.string_at(view, SNAPSHOT.size), identity)
                if (second is None or second[1:] != first[1:] or second[0] < first[0]
                        or api.WaitForSingleObject(process, 0) != WAIT_TIMEOUT):
                    return unknown
            finally:
                api.UnmapViewOfFile(view)
        finally:
            api.CloseHandle(mapping)
    finally:
        api.CloseHandle(process)
    phase, request, job, _ = second
    return {
        "project_id": project_id,
        "status": PHASES[phase],
        "busy": phase < 4,
        "job_id": job,
        "request_id": str(request),
        "in_flight_cancel_supported": False,
        "observation": "native_export_owned_process_mapping",
    }
