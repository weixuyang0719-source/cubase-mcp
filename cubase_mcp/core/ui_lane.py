"""The bridge's second mailbox lane (build 7583990f+) plus read-only Win32 fallbacks.

The main lane (`bridge-request.txt`) is served by the bridge only between handlers: when a handler raises a
modal Cubase dialog, the request stays unanswered and every later call reports "Cubase did not reply". The
UI lane (`bridge-ui-request.txt` -> `bridge-ui-response.json`) is served by the same host UI-thread tick even
then, and only accepts `ui_*` window operations, so a caller can see and answer the dialog that blocks.

The fallbacks here never click or type: they enumerate this machine's Cubase windows and render one with
PrintWindow, which needs neither focus nor a z-order change.
"""

from __future__ import annotations

from contextlib import suppress
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import struct
import sys
from tempfile import NamedTemporaryFile
import threading
from time import monotonic, sleep, time_ns
import zlib

from .mailbox import BridgeError

UI_LANE_OPS = frozenset({"ui_status", "ui_windows", "ui_press", "ui_set_text", "ui_close", "ui_capture", "ui_input", "ui_command"})


def utf16_hex(text: str) -> str:
    return "".join(f"{unit:04x}" for unit in struct.unpack(f"<{len(text.encode('utf-16-le')) // 2}H", text.encode("utf-16-le")))


# The lane is one request file and one response file: two callers in this process (a tool call and the
# OpenDialogWatch thread, or concurrent tool calls) must not overwrite each other's request.
_LANE_LOCK = threading.RLock()
_LAST_ID = [0]


_UI_READS = ("ui_status", "ui_windows", "ui_capture", "ui_active_window")


class UiLane:
    """Client for the UI lane. Single-token ASCII commands; replies carry lane='ui'."""

    def __init__(self, root: Path, timeout: float = 5.0) -> None:
        self.root = Path(root)
        self.request = self.root / "bridge-ui-request.txt"
        self.response = self.root / "bridge-ui-response.json"
        self.timeout = timeout
        self._last = 0

    def call(self, command: str) -> dict:
        if not command.startswith("ui_") or not command.isascii() or any(c.isspace() for c in command):
            raise ValueError("UI lane commands are single ASCII tokens starting with 'ui_'.")
        if not command.startswith(_UI_READS):
            from . import batch_scope
            batch_scope.note_write(command.partition(":")[0])  # a click/answer can change what a cached read saw
        with _LANE_LOCK:
            return self._call(command)

    def _call(self, command: str) -> dict:
        self._last = _LAST_ID[0] = max(time_ns(), self._last + 1, _LAST_ID[0] + 1)
        rid = self._last
        payload = f"{rid} {command}\n".encode("ascii")
        staged = None
        try:
            with NamedTemporaryFile(dir=self.root, prefix="mcp-ui-request-", delete=False) as tmp:
                staged = Path(tmp.name)
                tmp.write(payload)
            deadline = monotonic() + self.timeout
            while True:
                try:
                    os.replace(staged, self.request)
                    break
                except PermissionError as exc:
                    if monotonic() >= deadline:
                        raise BridgeError("Cubase's UI request file is busy. Nothing was submitted.") from exc
                    sleep(0.02)
            while monotonic() < deadline:
                try:
                    reply = json.loads(self.response.read_text(encoding="utf-8"))
                except (OSError, ValueError):
                    reply = {}
                if isinstance(reply, dict) and reply.get("id") == rid:
                    if reply.get("protocol") != 1 or reply.get("lane") != "ui":
                        raise BridgeError(f"Invalid UI-lane reply for request {rid}.", request_id=rid)
                    return reply
                sleep(0.02)
            raise BridgeError(
                f"Cubase did not answer the UI lane (request {rid}). The loaded bridge may predate it, or Cubase "
                "is not running its UI thread.", outcome="unknown", request_id=rid)
        except OSError as exc:
            raise BridgeError("Could not exchange the Cubase UI-lane request.") from exc
        finally:
            if staged is not None:
                with suppress(OSError):
                    staged.unlink(missing_ok=True)
            for _ in range(50):
                # Cubase (or a reader) may hold the file open for a moment: on Windows the unlink then fails.
                try:
                    if self.request.read_bytes() == payload:
                        self.request.unlink()
                    break
                except FileNotFoundError:
                    break
                except OSError:
                    sleep(0.005)


# ---- read-only Win32 fallbacks (no clicks, no focus) -------------------------------------------------

def _user32():
    user = ctypes.WinDLL("user32", use_last_error=True)
    return user


def external_census(pid: int) -> list[dict]:
    """Same shape as the native `ui_windows` rows, built from outside the process (read-only)."""
    if sys.platform != "win32":
        return []
    user = _user32()
    enum_proc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))

    def text(h) -> str:
        buf = ctypes.create_unicode_buffer(512)
        user.GetWindowTextW(h, buf, 512)
        return buf.value

    def cls(h) -> str:
        buf = ctypes.create_unicode_buffer(256)
        user.GetClassNameW(h, buf, 256)
        return buf.value

    tops: list[int] = []

    @enum_proc
    def each(h, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(h, ctypes.byref(owner))
        if owner.value == pid and user.IsWindowVisible(h):
            tops.append(h)
        return True

    user.EnumWindows(each, 0)
    disabled = sum(1 for h in tops if not user.IsWindowEnabled(h))
    rows = []
    for h in tops:
        kids: list[dict] = []

        @enum_proc
        def child(c, _):
            kind = cls(c)
            if kind.lower() in ("button", "edit", "static"):
                kids.append({"kind": kind.lower(), "handle": f"{c:x}", "text": text(c),
                             "visible": bool(user.IsWindowVisible(c)), "enabled": bool(user.IsWindowEnabled(c))})
            return True

        user.EnumChildWindows(h, child, 0)
        enabled = bool(user.IsWindowEnabled(h))
        rows.append({
            "handle": f"{h:x}", "class": cls(h), "title": text(h), "visible": True, "enabled": enabled,
            "likely_modal": enabled and disabled > 0,
            "buttons": [k for k in kids if k["kind"] == "button"],
            "edits": [k for k in kids if k["kind"] == "edit"],
            "statics": [k for k in kids if k["kind"] == "static"],
            "source": "external_read_only_census",
        })
    return rows


def external_capture(hwnd: int) -> tuple[bytes, int, int]:
    """PrintWindow(PW_RENDERFULLCONTENT) from outside the process; returns top-down BGRA."""
    user, gdi = _user32(), ctypes.WinDLL("gdi32")
    rect = wintypes.RECT()
    if not user.GetWindowRect(wintypes.HWND(hwnd), ctypes.byref(rect)):
        raise BridgeError("The window no longer exists.")
    w, h = rect.right - rect.left, rect.bottom - rect.top
    if not (0 < w <= 8192 and 0 < h <= 8192):
        raise BridgeError("The window has no capturable size.")
    # 64-bit handles: every prototype is declared, or ctypes truncates them to C int.
    gdi.CreateCompatibleDC.argtypes = (wintypes.HDC,)
    gdi.CreateCompatibleDC.restype = wintypes.HDC
    gdi.CreateCompatibleBitmap.argtypes = (wintypes.HDC, ctypes.c_int, ctypes.c_int)
    gdi.CreateCompatibleBitmap.restype = wintypes.HBITMAP
    gdi.SelectObject.argtypes = (wintypes.HDC, wintypes.HGDIOBJ)
    gdi.SelectObject.restype = wintypes.HGDIOBJ
    gdi.DeleteObject.argtypes = (wintypes.HGDIOBJ,)
    gdi.DeleteDC.argtypes = (wintypes.HDC,)
    gdi.GetDIBits.argtypes = (wintypes.HDC, wintypes.HBITMAP, wintypes.UINT, wintypes.UINT, ctypes.c_void_p,
                              ctypes.c_void_p, wintypes.UINT)
    user.GetWindowDC.argtypes = (wintypes.HWND,)
    user.GetWindowDC.restype = wintypes.HDC
    user.ReleaseDC.argtypes = (wintypes.HWND, wintypes.HDC)
    user.PrintWindow.argtypes = (wintypes.HWND, wintypes.HDC, wintypes.UINT)
    wdc = user.GetWindowDC(wintypes.HWND(hwnd))
    mdc = gdi.CreateCompatibleDC(wdc)
    bmp = gdi.CreateCompatibleBitmap(wdc, w, h)
    old = gdi.SelectObject(mdc, bmp)
    try:
        if not user.PrintWindow(wintypes.HWND(hwnd), mdc, 2):
            raise BridgeError("PrintWindow failed for this window.")

        class BIH(ctypes.Structure):
            _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG), ("biHeight", wintypes.LONG),
                        ("biPlanes", wintypes.WORD), ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
                        ("biSizeImage", wintypes.DWORD), ("a", wintypes.LONG), ("b", wintypes.LONG),
                        ("c", wintypes.DWORD), ("d", wintypes.DWORD)]

        bi = BIH(ctypes.sizeof(BIH), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
        buf = ctypes.create_string_buffer(w * h * 4)
        gdi.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bi), 0)
        return buf.raw, w, h
    finally:
        gdi.SelectObject(mdc, old)
        gdi.DeleteObject(bmp)
        gdi.DeleteDC(mdc)
        user.ReleaseDC(wintypes.HWND(hwnd), wdc)


def read_bmp(path: Path) -> tuple[bytes, int, int]:
    """Read the 32-bpp BMP the native `ui_capture` writes; returns top-down BGRA."""
    data = path.read_bytes()
    if data[:2] != b"BM" or len(data) < 54:
        raise BridgeError("The capture file is not a bitmap.")
    offset = struct.unpack_from("<I", data, 10)[0]
    w, h, _, bpp = struct.unpack_from("<iiHH", data, 18)
    if bpp != 32 or w <= 0 or h == 0:
        raise BridgeError("Unexpected capture bitmap format.")
    pixels = data[offset:offset + w * abs(h) * 4]
    if h > 0:  # bottom-up
        stride = w * 4
        pixels = b"".join(pixels[y * stride:(y + 1) * stride] for y in range(h - 1, -1, -1))
    return pixels, w, abs(h)


def bgra_to_png(buf: bytes, w: int, h: int, max_side: int = 1568) -> tuple[bytes, int, int]:
    """Encode top-down BGRA as RGB PNG, nearest-neighbour scaled so the long side is <= max_side."""
    scale = min(1.0, max_side / max(w, h)) if max_side else 1.0
    ow, oh = max(1, round(w * scale)), max(1, round(h * scale))
    xs = [min(w - 1, int(x / scale)) for x in range(ow)]
    pixels = memoryview(buf).cast("I")
    identity = ow == w
    rows = []
    for y in range(oh):
        sy = min(h - 1, int(y / scale))
        line = pixels[sy * w:(sy + 1) * w]
        px = line.tobytes() if identity else struct.pack(f"<{ow}I", *(line[x] for x in xs))
        rgb = bytearray(ow * 3)
        rgb[0::3] = px[2::4]
        rgb[1::3] = px[1::4]
        rgb[2::3] = px[0::4]
        rows.append(b"\x00" + bytes(rgb))

    def chunk(tag: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", ow, oh, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(b"".join(rows), 6)) + chunk(b"IEND", b""))
    return png, ow, oh


def image_is_uniform(buf: bytes) -> bool:
    pixels = memoryview(buf).cast("I")
    if not len(pixels):
        return True
    first = pixels[0] & 0xFFFFFF
    step = max(1, len(pixels) // 4096)
    return all((pixels[i] & 0xFFFFFF) == first for i in range(0, len(pixels), step))


__all__ = ["UiLane", "UI_LANE_OPS", "utf16_hex", "external_census", "external_capture", "read_bmp", "bgra_to_png",
           "image_is_uniform"]
