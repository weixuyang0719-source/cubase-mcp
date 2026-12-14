"""Bind visible MixConsole format icons to unique track names without changing focus or selection."""
from __future__ import annotations

from collections import Counter
import base64
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

from ..core.mailbox import BridgeError
from ..core.ui_lane import read_bmp, utf16_hex


def key(name):
    return re.sub(r"\s+", "", name or "").casefold()


def _hash(image, box):
    h = 14695981039346656037
    tile = image.crop(box)
    for r, g, b in (tile.get_flattened_data() if hasattr(tile,"get_flattened_data") else tile.getdata()):
        h = ((h ^ ((r << 16) | (g << 8) | b)) * 1099511628211) & ((1 << 64) - 1)
    return h


def _ocr(directory, chinese, count):
    # Keep one OCR engine for the entire observed set of strips. One crop per result,
    # never align OCR output by counting non-empty lines (one missing word shifts every track).
    from .win_ocr import _SCRIPT
    body = _SCRIPT[_SCRIPT.index('$ErrorActionPreference'): _SCRIPT.index('$file = Await')]
    read = _SCRIPT[_SCRIPT.index('$file = Await'): _SCRIPT.index('[Console]::OutputEncoding')]
    ps = r"""
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Lang = $env:CUBASE_OCR_LANG
$Region = ''
""" + body + r"""
for ($i=0; $i -lt [int]$env:CUBASE_OCR_COUNT; $i++) {
    $Path = Join-Path $env:CUBASE_OCR_ROOT "$i.png"
""" + read + r"""
    $v = $result.Text -replace '[\r\n]', ' '
    Write-Output "$i $v"
    $bitmap.Dispose()
    $stream.Dispose()
}
"""
    lang = "zh-Hans-CN" if chinese else "en-US"
    env = dict(os.environ, CUBASE_OCR_LANG=lang, CUBASE_OCR_COUNT=str(count), CUBASE_OCR_ROOT=str(directory))
    run = subprocess.run([str(Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"),
                          "-NoProfile", "-NonInteractive", "-EncodedCommand",
                          base64.b64encode(ps.encode("utf-16-le")).decode("ascii")],
                         capture_output=True, timeout=30, env=env, creationflags=subprocess.CREATE_NO_WINDOW)
    if run.returncode:
        raise BridgeError("Windows OCR did not identify the MixConsole strip names.")
    result = {}
    for line in run.stdout.decode("utf-8-sig").splitlines():
        i, _, label = line.partition(" ")
        if i.isdecimal():
            result[int(i)] = label.strip()
    return result


def _labels(image, strips, chinese, directory):
    from PIL import Image, ImageOps
    for index, strip in enumerate(strips):
        tile = image.crop(strip["name_box"]).convert("L")
        w, h = tile.size
        # Exclude the selected strip's colour underline and the neighbouring strip.
        tile = tile.crop((2, h // 8, w - 2, h - h // 6))
        if tile.getpixel((0, 0)) < 128:
            tile = ImageOps.invert(tile)
        tile = ImageOps.autocontrast(tile)
        tile = tile.resize((tile.width * 3, tile.height * 3), Image.Resampling.LANCZOS)
        ImageOps.expand(tile, 10, 255).save(directory / f"{index}.png")
        # Single digits are frequently ignored by Windows OCR. Use three copies of the
        # same visible number, rejecting inconsistent readings. Do not infer a channel
        # number from a handle serial or count visible strips from the left edge.
        l, top, right, bottom = strip["name_box"]
        scale = (bottom - top) / 52
        number = image.crop((max(l, right-round(42*scale)), top-round(30*scale),
                             right-round(3*scale), top-round(7*scale))).convert("L")
        if number.getpixel((0, 0)) < 128:
            number = ImageOps.invert(number)
        number = ImageOps.autocontrast(number)
        number = number.resize((number.width*4, number.height*4), Image.Resampling.LANCZOS)
        bbox = ImageOps.invert(number).getbbox()
        if bbox:
            number = number.crop(bbox)
        copies = Image.new("L", (number.width*3 + 32, number.height+24), 255)
        for k in range(3):
            copies.paste(number, (12 + (number.width+4)*k, 12))
        copies.save(directory / f"{index+len(strips)}.png")
    primary = _ocr(directory, chinese, 2*len(strips))
    if chinese:
        # A project can contain both Chinese and Latin names. English OCR is
        # better at Latin punctuation and numbers. Keep genuine CJK readings.
        try:
            latin = _ocr(directory, False, 2*len(strips))
        except BridgeError:
            return primary
        for i, value in latin.items():
            if value and not re.search(r"[\u3400-\u9fff]",primary.get(i,"")):
                primary[i] = value
    return primary


def _clipped(image, strip, text):
    """Differentiate a clipped label from a shorter, complete name or a missed OCR token."""
    if text.endswith(("…", "...")):
        return True
    l, t, r, b = strip["name_box"]
    h = b - t
    area = image.crop((l+2, t+h//5, r-2, b-h//4)).convert("L")
    if not area.width or not area.height:
        return False
    bg = area.getpixel((0, 0))
    ink = area.point(lambda v: 255 if abs(v-bg) > 28 else 0).getbbox()
    return bool(ink and area.width - ink[2] <= max(2, round(h*.12)))


def _assign(image, strips, labels, names, channels):
    """Bind by observed number, native order and neighbours. A prefix never picks a track."""
    requested = Counter(key(name) for name in names)
    mixer_counts = Counter(key(c.get("name")) for c in channels)
    order = [key(c.get("name")) for c in channels if c.get("role") not in ("InputChannel","OutputChannel")]
    candidates = {}
    for i, strip in enumerate(strips):
        digits = key(labels.get(i+len(strips)))
        n = len(digits)//3
        if not n or not digits.isascii() or not digits.isdigit() or digits != digits[:n]*3:
            continue
        ordinal = int(digits[:n])
        if not 1 <= ordinal <= len(order):
            continue
        label = order[ordinal-1]
        if not label or requested[label] != 1 or mixer_counts[label] != 1:
            continue
        visible = key(labels.get(i))
        if visible != label:
            if not _clipped(image,strip,visible):
                continue
            prefix = visible.removesuffix("…").removesuffix("...")
            if not prefix or not label.startswith(prefix):
                continue
        candidates[i] = (ordinal, label)
    counts = Counter(label for _, label in candidates.values())
    matches = {}
    for i, (ordinal,label) in candidates.items():
        if counts[label] != 1:
            continue
        strip = strips[i]
        def adjacent(d):
            if i+d not in candidates or candidates[i+d][0] != ordinal+d:
                return False
            peer = strips[i+d]
            a, b = (strip,peer) if d==1 else (peer,strip)
            l,t,r,bottom = a["name_box"]
            left,top,_,end = b["name_box"]
            return abs(t-top) <= 2 and abs(bottom-end) <= 2 and 0 <= left-r <= max(4,(bottom-t)//5)
        if len(order)>1 and not (adjacent(-1) or adjacent(1)):
            continue
        l, t, r, b = strip["guard_box"]
        x, y = strip["point"]
        if not (0 <= l <= x < r <= image.width and 0 <= t <= y < b <= image.height):
            continue
        wire = f"{image.width}:{image.height}:{l}:{t}:{r}:{b}:{x}:{y}:{_hash(image, strip['guard_box']):016x}"
        matches[label] = (strip["configuration"], wire)
    return matches


def prepare(image, names, channels):
    from .channel_icons import identify_strips
    strips = identify_strips(image)
    if not strips:
        return {}
    chinese = any(re.search(r"[\u3400-\u9fff]", name or "") for name in names)
    with TemporaryDirectory(prefix="cubase-format-ocr-") as work:
        labels = _labels(image, strips, chinese, Path(work))
    return _assign(image, strips, labels, names, channels)


def capture(lane, project, hwnd, names, channels):
    from PIL import Image
    with TemporaryDirectory(prefix="cubase-strip-") as folder:
        path = Path(folder) / "frame.bmp"
        reply = lane.call(f"ui_capture:{hwnd}:{utf16_hex(str(path))}")
        if (reply.get("ok") is not True or reply.get("pid") != project.pid or
                reply.get("thread") != project.thread or reply.get("uniform_image") is not False):
            raise BridgeError(reply.get("error") or "Project window capture unavailable.")
        pixels, w, h = read_bmp(path)
        image = Image.frombytes("RGB", (w, h), pixels, "raw", "BGRX")
    return prepare(image, names, channels)


def guarded_click(lane, project, hwnd, token):
    return lane.call(f"ui_input:{hwnd}:strip:{project.pid}:{token}:enable=1")
