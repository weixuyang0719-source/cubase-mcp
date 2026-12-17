"""Windows user and system folders for desktop and minimal stdio environments."""
from __future__ import annotations

import os
from pathlib import Path

# SHGetFolderPathW CSIDLs, read only. MCP clients can start with a minimal environment.
_FOLDERS = {
    "LOCALAPPDATA": 0x1C, "APPDATA": 0x1A, "USERPROFILE": 0x28,
    "ProgramFiles": 0x26, "CommonProgramFiles": 0x2B, "ProgramData": 0x23,
    "Documents": 0x05, "PublicDocuments": 0x2E,
}


def _shell_folder(name):
    if os.name == "nt":
        import ctypes

        buf = ctypes.create_unicode_buffer(260)
        if ctypes.windll.shell32.SHGetFolderPathW(None, _FOLDERS[name], None, 0, buf) == 0:
            if buf.value and Path(buf.value).is_absolute():
                return Path(buf.value)
    return None


def folder(name):
    if name not in _FOLDERS:
        raise ValueError("Unknown system folder")
    if name == "PublicDocuments":
        root = os.environ.get("PUBLIC")
        if root and Path(root).is_absolute():
            return Path(root) / "Documents"
    elif name != "Documents":
        path = os.environ.get(name)
        if path and Path(path).is_absolute():
            return Path(path)
    path = _shell_folder(name)
    if path:
        return path
    if name == "Documents":
        try:
            return Path.home() / "Documents"
        except RuntimeError:
            pass
    raise ValueError(f"Cannot locate Windows folder {name}. Check the MCP process environment.")


def complete_env(filtered):
    """Fill only known Windows folders. Do not forward the host manifest or user secrets."""
    env = dict(filtered)
    if os.name != "nt":
        return env
    present = {key.casefold() for key in env}
    for key in ("CommonProgramFiles", "ProgramFiles", "ProgramData", "LOCALAPPDATA", "APPDATA", "USERPROFILE"):
        if key.casefold() not in present:
            value = _shell_folder(key)
            if value:
                env[key] = str(value)
    return env
