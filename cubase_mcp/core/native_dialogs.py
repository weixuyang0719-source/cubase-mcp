"""Read the native modal windows and identify file chooser controls."""

from collections.abc import Callable
import ctypes
from ctypes import wintypes
import os
import re

from .mailbox import BridgeError


def window_handle(value: object) -> str | None:
    if isinstance(value, str) and re.fullmatch(r"[0-9a-fA-F]{1,16}", value) and int(value, 16):
        return f"{int(value, 16):x}"
    return None


def visible_dialog_windows(read: Callable[[str], dict], hwnd: str | None = None) -> list[dict]:
    scope = f":window={hwnd}" if hwnd is not None else ""
    frame = read(f"inspect_host_dialogs:detail=1{scope}")
    windows = frame.get("windows")
    if not isinstance(windows, list):
        raise BridgeError("Cubase did not report its native windows.")
    if frame.get("windows_truncated") is True and hwnd is None and os.name == "nt" and type(frame.get("pid")) is int:
        # Cubase caps the census across all windows, including hidden plugin windows.
        # Fill omissions from the visible, process-owned HWNDs with scoped bridge reads.
        known = {window_handle(row.get("handle")): row for row in windows if row.get("visible") is True}
        visible = []
        for handle in _visible_process_windows(frame["pid"]):
            visible.extend([known[handle]] if handle in known else visible_dialog_windows(read, handle))
        return visible
    if frame.get("windows_truncated") is not False:
        raise BridgeError("Cubase did not report a complete native window inventory.")
    return [row for row in windows if row.get("visible") is True]


def _visible_process_windows(pid: int) -> list[str]:
    user = ctypes.WinDLL("user32", use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user.EnumWindows.argtypes = (callback_type, wintypes.LPARAM)
    user.EnumWindows.restype = wintypes.BOOL
    user.IsWindowVisible.argtypes = (wintypes.HWND,)
    user.IsWindowVisible.restype = wintypes.BOOL
    user.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    user.GetWindowThreadProcessId.restype = wintypes.DWORD
    windows = []

    @callback_type
    def collect(hwnd, _):
        owner_pid = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner_pid))
        if owner_pid.value == pid and user.IsWindowVisible(hwnd):
            windows.append(f"{hwnd:x}")
        return True

    if not user.EnumWindows(collect, 0):
        raise BridgeError("Windows could not enumerate Cubase's visible windows.")
    return windows


def file_dialog_controls(window: dict, filename_control_id: int) -> tuple[dict, dict]:
    edits = [row for row in window.get("controls", []) if row.get("id") == filename_control_id
             and row.get("class") == "Edit" and row.get("visible") is True and row.get("enabled") is True
             and window_handle(row.get("handle")) is not None]
    buttons = [row for row in window.get("buttons", []) if row.get("id") == 1
               and row.get("class") == "Button" and row.get("visible") is True and row.get("enabled") is True
               and window_handle(row.get("handle")) is not None]
    if (window.get("controls_truncated") is not False or window.get("buttons_truncated") is not False
            or len(edits) != 1 or len(buttons) != 1):
        raise BridgeError("Cubase did not expose unique filename and confirmation controls.")
    return edits[0], buttons[0]
