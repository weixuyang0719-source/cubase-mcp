"""Cubase 15 host discovery, detached launch, startup dialog diagnostics, and bridge readiness polling.

Designed for safe MCP stdio execution:
- Never inherits MCP stdin/stdout/stderr pipes (prevents JSON-RPC stream corruption).
- On Windows the local process provider owns cold starts, outside the MCP process tree.
- Never spawns a duplicate Cubase15.exe when the host is already running.
- Detects Safe Mode / crash-recovery / license / audio-driver dialogs via lightweight Win32 EnumWindows.
- Optionally opens a .cpr project headlessly via Ticket 5 (`open_native_project`) once the bridge is ready.
"""

from __future__ import annotations

from collections.abc import Callable
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import subprocess
import sys
import time
from typing import Any

_DEFAULT_IMAGE_NAME = "Cubase15.exe"

# Modal dialogs that require human click and will NEVER dismiss themselves (fail-fast after 6s).
_HUMAN_ACTION_BLOCKERS: tuple[str, ...] = (
    "safe mode",
    "safe start",
    "安全模式",
    "选择工程文件夹",
    "select project folder",
    "set project folder",
    "此工程文件已被移动",
    "missing ports",
    "unmapped ports",
    "crash",
    "崩溃",
)

# Secondary startup dialogs (reported on timeout or offline status, excluding transient license checks).
_SECONDARY_BLOCKERS: tuple[str, ...] = (
    "activation manager",
    "elicenser",
    "audio driver",
    "asio",
)

# Project editing dialogs have specific captions. Match the whole caption so a
# Cubase project named like a dialog does not trip the blocker check.
_PROJECT_MODAL_TITLES = frozenset(("add track", "添加轨道"))


# Normal transient startup progress windows that clear automatically.
_TRANSIENT_STARTUP_PATTERNS: tuple[str, ...] = (
    "checking license",
    "检查许可证",
    "initializing",
    "正在初始化",
)


def find_cubase_executable(override: str | Path | None = None) -> Path | None:
    """Locate Cubase15.exe via explicit override, CUBASE_EXE_PATH, standard install dirs, or Windows Registry."""
    candidates: list[Path] = []
    if override is not None:
        p = Path(override)
        return p if p.is_file() else None

    env_path = os.environ.get("CUBASE_EXE_PATH", "").strip()
    if env_path:
        candidates.append(Path(env_path))

    prog_files = os.environ.get("ProgramFiles", r"C:\Program Files")
    candidates.extend([
        Path(prog_files) / "Steinberg" / "Cubase 15" / "Cubase15.exe",
        Path(r"C:\Program Files\Steinberg\Cubase 15\Cubase15.exe"),
    ])

    for cand in candidates:
        if cand.is_file():
            return cand

    # Fallback: check Windows Registry App Paths & Steinberg install key.
    if sys.platform == "win32":
        try:
            import winreg

            reg_queries = (
                (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\Cubase15.exe", ""),
                (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Steinberg\Cubase 15", "Path"),
            )
            for hive, subkey, value_name in reg_queries:
                try:
                    with winreg.OpenKey(hive, subkey) as key:
                        raw, _ = winreg.QueryValueEx(key, value_name)
                        if isinstance(raw, str) and raw.strip():
                            p = Path(raw.strip().strip('"'))
                            if p.is_dir():
                                p = p / "Cubase15.exe"
                            if p.is_file():
                                return p
                except OSError:
                    continue
        except ImportError:
            pass

    return None


def list_cubase_processes(image_name: str = _DEFAULT_IMAGE_NAME) -> list[int]:
    """Return running PIDs matching image_name (fast Win32 Toolhelp32 snapshot; zero subprocess spawn)."""
    if sys.platform != "win32":
        return []

    TH32CS_SNAPPROCESS = 0x00000002
    INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
    MAX_PATH = 260

    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("cntUsage", wintypes.DWORD),
            ("th32ProcessID", wintypes.DWORD),
            ("th32DefaultHeapID", ctypes.c_size_t),
            ("th32ModuleID", wintypes.DWORD),
            ("cntThreads", wintypes.DWORD),
            ("th32ParentProcessID", wintypes.DWORD),
            ("pcPriClassBase", wintypes.LONG),
            ("dwFlags", wintypes.DWORD),
            ("szExeFile", wintypes.WCHAR * MAX_PATH),
        ]

    kernel32 = ctypes.windll.kernel32
    kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel32.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel32.Process32FirstW.restype = wintypes.BOOL
    kernel32.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel32.Process32NextW.restype = wintypes.BOOL
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    snap = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if not snap or snap == INVALID_HANDLE_VALUE:
        return []

    target = image_name.casefold()
    pids: list[int] = []
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
        ok = kernel32.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            if entry.szExeFile.casefold() == target and entry.th32ProcessID > 0:
                pids.append(int(entry.th32ProcessID))
            ok = kernel32.Process32NextW(snap, ctypes.byref(entry))
    finally:
        kernel32.CloseHandle(snap)
    return sorted(pids)


def inspect_process_windows(pids: list[int]) -> list[str]:
    """Return non-empty titles of visible top-level windows belonging to any PID in pids."""
    if sys.platform != "win32" or not pids:
        return []

    pid_set = set(pids)
    titles: list[str] = []
    user32 = ctypes.windll.user32

    WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def _callback(hwnd: int, _lparam: int) -> bool:
        if not user32.IsWindowVisible(hwnd):
            return True
        proc_id = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(proc_id))
        if int(proc_id.value) not in pid_set:
            return True
        length = user32.GetWindowTextLengthW(hwnd)
        if length > 0:
            buf = ctypes.create_unicode_buffer(length + 1)
            user32.GetWindowTextW(hwnd, buf, length + 1)
            text = buf.value.strip()
            if text and text not in titles:
                titles.append(text)
        return True

    try:
        user32.EnumWindows(WNDENUMPROC(_callback), 0)
    except OSError:
        return []
    return titles


def detect_human_action_blockers(window_titles: list[str]) -> list[str]:
    """Filter visible titles that require human interaction (e.g. Safe Mode) and will never auto-dismiss."""
    matches: list[str] = []
    for title in window_titles:
        low = title.casefold()
        if any(pat in low for pat in _HUMAN_ACTION_BLOCKERS):
            matches.append(title)
    return matches


def detect_blocking_dialogs(window_titles: list[str]) -> list[str]:
    """Detect modal blockers among visible top-level titles already scoped to the Cubase process."""
    matches: list[str] = []
    for title in window_titles:
        low = title.casefold()
        if any(pat in low for pat in _TRANSIENT_STARTUP_PATTERNS):
            continue
        if low in _PROJECT_MODAL_TITLES or any(pat in low for pat in (*_HUMAN_ACTION_BLOCKERS, *_SECONDARY_BLOCKERS)):
            matches.append(title)
    return matches


def _create_local_process(argv: list[str], cwd: Path) -> int:
    """Use the local Windows process provider. No shell parsing or MCP handle inheritance."""
    from win32com.client import GetObject

    service = GetObject(r"winmgmts:\\.\root\cimv2")
    startup = service.Get("Win32_ProcessStartup").SpawnInstance_()
    # Break away from the provider's quota job as well. No console or shared Ctrl+C group.
    startup.CreateFlags = (subprocess.CREATE_BREAKAWAY_FROM_JOB | subprocess.CREATE_NEW_PROCESS_GROUP
                           | subprocess.DETACHED_PROCESS)
    process = service.Get("Win32_Process")
    args = process.Methods_("Create").InParameters.SpawnInstance_()
    args.CommandLine = subprocess.list2cmdline([os.path.abspath(argv[0]), *argv[1:]])
    args.CurrentDirectory = os.path.abspath(cwd)
    args.ProcessStartupInformation = startup
    result = process.ExecMethod_("Create", args)
    if result.ReturnValue or not result.ProcessId:
        raise OSError(f"Win32_Process.Create returned {result.ReturnValue}, PID {result.ProcessId}")
    return int(result.ProcessId)


def _spawn_detached(argv: list[str], cwd: Path) -> int:
    """Never fall back to an MCP child: even job breakaway leaves it in the client's process tree."""
    if sys.platform == "win32":
        try:
            import pythoncom  # pywin32 is already required by the Windows MCP SDK
            import winerror

            # MCP sync tools run on worker threads. Balance only our own COM initialization.
            initialized = False
            try:
                pythoncom.CoInitializeEx(pythoncom.COINIT_APARTMENTTHREADED)
                initialized = True
            except pythoncom.com_error as exc:
                if exc.hresult != winerror.RPC_E_CHANGED_MODE:
                    raise
            try:
                return _create_local_process(argv, cwd)
            finally:
                if initialized:
                    pythoncom.CoUninitialize()
        except Exception as exc:
            raise RuntimeError(
                f"Could not confirm an independent Cubase launch ({exc}). Check cubase_status first. "
                "If Cubase is not running, open it from Windows and reconnect with cubase_status."
            ) from exc
    base_kwargs: dict[str, Any] = {
        "cwd": str(cwd),
        "stdin": subprocess.DEVNULL,
        "stdout": subprocess.DEVNULL,
        "stderr": subprocess.DEVNULL,
        "close_fds": True,
    }
    proc = subprocess.Popen(argv, **base_kwargs)
    return int(proc.pid)


def _same_windows_path(a: str | None, b: str | None) -> bool:
    if not a or not b:
        return False
    try:
        return os.path.normcase(os.path.normpath(a)) == os.path.normcase(os.path.normpath(b))
    except ValueError:
        return a.casefold() == b.casefold()


def launch_cubase_host(
    *,
    probe_status: Callable[[float], dict[str, Any]],
    open_project: Callable[[str], dict[str, Any]] | None = None,
    executable_path: str | Path | None = None,
    project_path: str | None = None,
    wait_for_bridge: bool = True,
    timeout_seconds: float = 120.0,
    poll_interval_seconds: float = 0.5,
    checkpoint: Callable[[], None] | None = None,
    _find_exe: Callable[[str | Path | None], Path | None] = find_cubase_executable,
    _list_pids: Callable[[str], list[int]] = list_cubase_processes,
    _list_windows: Callable[[list[int]], list[str]] = inspect_process_windows,
    _spawn: Callable[[list[str], Path], int] = _spawn_detached,
    _sleep: Callable[[float], None] = time.sleep,
    _monotonic: Callable[[], float] = time.monotonic,
) -> dict[str, Any]:
    """Launch Cubase 15 (if not running), wait until CodexMultiBridge.dll answers, and optionally open a .cpr."""
    if type(timeout_seconds) not in (int, float) or not 5.0 <= float(timeout_seconds) <= 300.0:
        raise ValueError("timeout_seconds must be between 5 and 300.")
    if type(poll_interval_seconds) not in (int, float) or not 0.1 <= float(poll_interval_seconds) <= 5.0:
        raise ValueError("poll_interval_seconds must be between 0.1 and 5.0.")

    resolved_cpr: Path | None = None
    if project_path is not None:
        cleaned = project_path.strip()
        if not cleaned or not cleaned.lower().endswith(".cpr"):
            raise ValueError("project_path must point to an existing .cpr file.")
        resolved_cpr = Path(cleaned)
        if not resolved_cpr.is_absolute() or not resolved_cpr.is_file():
            raise ValueError(f"Project file does not exist or is not an absolute path: {project_path!r}.")

    t0 = _monotonic()
    exe_probe = _find_exe(executable_path)
    image_name = exe_probe.name if exe_probe is not None else _DEFAULT_IMAGE_NAME
    existing_pids = _list_pids(image_name)

    # 1. Quick check: is the native bridge already live?
    initial_probe_timeout = 1.5 if existing_pids else 0.4
    st = probe_status(initial_probe_timeout)
    if checkpoint is not None:
        checkpoint()
    if st.get("connected") is True:
        opened_info: dict[str, Any] | None = None
        if resolved_cpr is not None and not _same_windows_path(st.get("document_path"), str(resolved_cpr)):
            caps = st.get("capabilities") or {}
            if open_project is not None and caps.get("headless_project_open") is True:
                opened_info = open_project(str(resolved_cpr))
                st = probe_status(2.0)
            else:
                opened_info = {
                    "status": "skipped",
                    "reason": "Loaded bridge does not advertise open_native_project (Ticket 5); open the .cpr in Cubase.",
                }
        out: dict[str, Any] = {
            "status": "already_running",
            "launched": False,
            "elapsed_seconds": round(_monotonic() - t0, 2),
            "executable": str(exe_probe) if exe_probe is not None else None,
            **st,
        }
        if opened_info is not None:
            out["project_open"] = opened_info
        return out

    # 2. Decide whether to spawn or attach to an already-starting Cubase process.
    launched = False
    spawned_pid: int | None = None
    exe_used: Path | None = exe_probe

    if not existing_pids:
        # Cubase may have started from the desktop while the mailbox probe ran.
        existing_pids = _list_pids(image_name)
    if not existing_pids:
        if exe_used is None:
            raise FileNotFoundError(
                "Could not locate Cubase15.exe. Pass `executable_path`, set `CUBASE_EXE_PATH`, "
                "or start the MCP server with `--cubase-exe`."
            )
        if exe_used.suffix.lower() != ".exe":
            raise ValueError(f"executable_path must be an .exe file, got: {exe_used}")
        # If wait_for_bridge=False and a .cpr was requested, pass it directly via CLI so Cubase opens it immediately.
        # When wait_for_bridge=True, start Cubase cleanly and prefer Ticket 5 headless open_native_project once connected.
        argv = [str(exe_used)]
        if resolved_cpr is not None and not wait_for_bridge:
            argv.append(str(resolved_cpr))
        spawned_pid = _spawn(argv, exe_used.parent)
        launched = True

    if not wait_for_bridge:
        return {
            "status": "launched" if launched else "already_starting",
            "launched": launched,
            "connected": False,
            "spawned_pid": spawned_pid,
            "process_pids": [spawned_pid] if spawned_pid is not None else existing_pids,
            "executable": str(exe_used) if exe_used is not None else None,
            "elapsed_seconds": round(_monotonic() - t0, 2),
            "actionable_hint": "Cubase 15 is starting. Call `cubase_status` once the splash screen/Hub finishes loading.",
        }

    # 3. Poll until CodexMultiBridge.dll answers `status` (or fail-fast on Safe Mode / early exit).
    deadline = t0 + float(timeout_seconds)
    saw_process = bool(existing_pids) or (spawned_pid is not None)
    last_pids: list[int] = list(existing_pids) or ([spawned_pid] if spawned_pid is not None else [])
    last_windows: list[str] = []
    last_blockers: list[str] = []
    human_blocker_since: float | None = None
    _BLOCKER_FAST_FAIL_SEC = 6.0
    # Give fresh launches a brief grace window before probing the mailbox so the DLL initializes cleanly.
    if launched:
        if checkpoint is not None:
            checkpoint()
        _sleep(min(2.0, float(poll_interval_seconds) * 2.0))

    while _monotonic() < deadline:
        if checkpoint is not None:
            checkpoint()

        now_t = _monotonic()
        current_pids = _list_pids(image_name)
        if current_pids:
            saw_process = True
            last_pids = current_pids
            last_windows = _list_windows(current_pids)
            last_blockers = detect_blocking_dialogs(last_windows)
            human_blockers = detect_human_action_blockers(last_windows)
            if human_blockers:
                if human_blocker_since is None:
                    human_blocker_since = now_t
            else:
                human_blocker_since = None
        elif saw_process and (now_t - t0) > 5.0:
            # Cubase process disappeared after launch -> fail fast!
            return {
                "status": "exited_early",
                "launched": launched,
                "connected": False,
                "retryable": False,
                "spawned_pid": spawned_pid,
                "process_pids": [],
                "executable": str(exe_used) if exe_used is not None else None,
                "elapsed_seconds": round(now_t - t0, 2),
                "visible_windows": last_windows,
                "blocking_dialogs": last_blockers,
                "actionable_hint": "Cubase15.exe exited before CodexMultiBridge.dll came online. Check Cubase crash logs or start it manually once.",
            }

        remaining = deadline - _monotonic()
        if remaining <= 0:
            break
        st = probe_status(min(1.5, max(0.3, remaining)))
        if st.get("connected") is True:
            if checkpoint is not None:
                checkpoint()
            opened_info = None
            if resolved_cpr is not None and not _same_windows_path(st.get("document_path"), str(resolved_cpr)):
                caps = st.get("capabilities") or {}
                if open_project is not None and caps.get("headless_project_open") is True:
                    opened_info = open_project(str(resolved_cpr))
                    st = probe_status(2.5)
                else:
                    opened_info = {
                        "status": "skipped",
                        "reason": "Bridge connected without open_native_project (Ticket 5); open the .cpr manually or upgrade to the 623-op DLL.",
                    }
            out = {
                "status": "ready",
                "launched": launched,
                "spawned_pid": spawned_pid,
                "executable": str(exe_used) if exe_used is not None else None,
                "elapsed_seconds": round(_monotonic() - t0, 2),
                **st,
            }
            if opened_info is not None:
                out["project_open"] = opened_info
            return out

        # Fail fast if a human-action modal (like Safe Mode) stays on screen >= 6s instead of burning the whole timeout!
        if human_blocker_since is not None and (_monotonic() - human_blocker_since) >= _BLOCKER_FAST_FAIL_SEC:
            return {
                "status": "blocked_by_dialog",
                "launched": launched,
                "connected": False,
                "retryable": False,
                "spawned_pid": spawned_pid,
                "process_pids": last_pids,
                "executable": str(exe_used) if exe_used is not None else None,
                "elapsed_seconds": round(_monotonic() - t0, 2),
                "visible_windows": last_windows,
                "blocking_dialogs": last_blockers,
                "actionable_hint": (
                    f"Cubase 15 (PID {last_pids}) is blocked on a modal startup dialog requiring human action: "
                    f"{last_blockers}. Dismiss it in Cubase (choose Normal Start — do NOT disable third-party plugins in Safe Mode), "
                    "then call `cubase_status`."
                ),
            }

        _sleep(min(float(poll_interval_seconds), max(0.05, deadline - _monotonic())))

    # 4. Timed out waiting for bridge readiness — return rich diagnostics (including Safe Mode detection!).
    if last_blockers:
        hint = (
            f"Cubase 15 is running (PID {last_pids}), but a startup dialog appears to be blocking initialization: "
            f"{last_blockers}. Dismiss it in Cubase (avoid 'Disable third-party plugins' in Safe Mode), then call `cubase_status`."
        )
    elif last_pids:
        hint = (
            f"Cubase 15 is running (PID {last_pids}), but CodexMultiBridge.dll did not answer within {timeout_seconds:.0f}s. "
            "It may still be scanning VST plugins or waiting on a modal dialog. Call `cubase_status` shortly or inspect the Cubase window."
        )
    else:
        hint = (
            f"Cubase15.exe did not stay running and the bridge did not respond within {timeout_seconds:.0f}s. "
            "Verify the Cubase 15 installation and CodexMultiBridge.dll."
        )

    return {
        "status": "timeout",
        "launched": launched,
        "connected": False,
        "spawned_pid": spawned_pid,
        "process_pids": last_pids,
        "executable": str(exe_used) if exe_used is not None else None,
        "elapsed_seconds": round(_monotonic() - t0, 2),
        "visible_windows": last_windows,
        "blocking_dialogs": last_blockers,
        "actionable_hint": hint,
    }
