"""Recognize channel configuration glyphs in a raw, unscaled MixConsole frame.

Only the bottom mixer is considered. Coordinates are in the original image,
with exclusive right/bottom edges. No OCR, window access or input here.
"""
from __future__ import annotations

from itertools import groupby
from math import hypot


def _contrast(a, b):
    return max(abs(a[0] - b[0]), abs(a[1] - b[1]), abs(a[2] - b[2]))


def _bands(px, width, height):
    """Find long flat runs just below a horizontal change of background."""
    # Coarse samples only locate likely rows. Resolve the actual edges at
    # full resolution, independently of window position, channel width or DPI.
    sample = range(3, width, 11)
    previous = None
    for y in range(height - 6, max(8, height // 2), -5):
        row = [px[x, y] for x in sample]
        if previous is not None and any(
            a != b and a == c == d and b == e == f
            for a, b, c, d, e, f in zip(row, previous, row[1:], row[2:], previous[1:], previous[2:])
        ):
            # After the transition, avoid the few antialiased edge pixels.
            scan = min(height - 1, y + 8)
            right = 0
            for fill, group in groupby(px[x, scan] for x in range(width)):
                left = right
                right += len(list(group))
                if left < 1 or right >= width or right - left < 38:
                    continue
                x = left + 3
                if px[x, y + 6] != fill or _contrast(px[x, y - 1], fill) < 22:
                    continue
                top = max(range(y, y + 7), key=lambda t: _contrast(px[x, t - 1], px[x, t]))
                if not y < top <= y + 5 or _contrast(px[x, top - 1], px[x, top]) < 16:
                    continue
                if _contrast(px[left - 1, scan], fill) < 12 or _contrast(px[right, scan], fill) < 12:
                    continue
                yield left, top, right, fill
        previous = row


def _name_heights(px, l, t, r, fill, height):
    # The side margins stay flat even where the name covers the whole strip.
    # A selected strip has a shorter, light face plus a track-colour underline.
    limit = min(t + 170, height - 1)
    for y in range(t + 8, limit):
        if _contrast(px[l + 2, y], fill) < 12 or _contrast(px[r - 3, y], fill) < 12:
            continue
        bottom = max(range(y, min(y + 3, limit + 1)), key=lambda k: _contrast(px[l + 2, k - 1], px[l + 2, k]))
        if bottom - t >= 22:
            yield bottom
            extra = round((bottom - t) * 10 / 42)
            if bottom + extra + 2 <= limit:
                b = max(range(bottom + extra - 1, bottom + extra + 2),
                        key=lambda k: _contrast(px[l + 2, k - 1], px[l + 2, k]))
                if _contrast(px[l + 2, b - 1], px[l + 2, b]) >= 18:
                    yield b
        break


def _ring_fit(signal, width, height, stereo, scale):
    """Squared cosine similarity to one or two anti-aliased hollow rings."""
    diameter = min(10.8 * scale, height if stereo else (height + width) / 2)
    offset = (width - height) / 2 if stereo else 0.

    def ring(x, y):
        d = hypot(x, y) / diameter
        return min(1., max(0., (.56 - d) * 9), max(0., (d - .24) * 9))

    norm = dot = energy = 0.0
    for (x, y), level in signal.items():
        dx = abs(x + .5 - width / 2)
        dy = y + .5 - height / 2
        expected = ring(dx - offset, dy)
        if stereo:
            expected = max(expected, ring(dx + offset, dy))
        dot += level * expected
        norm += expected * expected
        energy += level * level
    return dot * dot / (norm * energy) if norm * energy else 0.


def _configuration(px, l, top, r, bottom):
    # Reference geometry in units of a 52-high name band, not screen pixels.
    s = (bottom - top) / 52
    guard = top - round(37 * s)
    if guard < 0 or r - l < 65 * s:
        return None
    a, b = l + round(31 * s), min(r - 1, l + round(71 * s))
    u, v = top - round(29 * s), top - round(10 * s)
    bg = px[(a + b) // 2, top - round(5 * s)]
    if _contrast(px[a, guard], bg) > 12:
        guard += 1  # avoid capturing a fractionally scaled border
    if any(_contrast(px[x, guard], bg) > 12 for x in (a, (a + b) // 2, b - 1)):
        return None
    # Contrast direction reverses on a selected strip. Use one polarity for
    # the entire glyph, including the anti-aliased edges.
    values = {(x, y): px[x, y][1] - bg[1] for x in range(a, b) for y in range(u, v)}
    peak = max(values.values(), key=abs, default=0)
    if abs(peak) < 42:
        return None
    active = [(x, y) for (x, y), level in values.items() if level / peak >= .32]
    x0, x1 = min(x for x, _ in active), max(x for x, _ in active) + 1
    y0, y1 = min(y for _, y in active), max(y for _, y in active) + 1
    w, h = x1 - x0, y1 - y0
    x, y = (x0 + x1 + 1) // 2, (y0 + y1 + 1) // 2
    if not (7.8 * s <= h <= 12.7 * s and 43 * s <= x - l <= 58 * s and 16 * s <= top - y <= 23 * s):
        return None
    stereo = 1.45 <= w / h <= 2.15
    if not stereo and not .80 <= w / h <= 1.24:
        return None
    signal = {(xx - x0, yy - y0): value / peak for (xx, yy), value in values.items()
              if x0 <= xx < x1 and y0 <= yy < y1}
    if _ring_fit(signal, w, h, stereo, s) < .73:
        return None
    # Require the track-type icon to the left and actual lettering below.
    if not any(_contrast(px[xx, y], bg) > 35 for xx in range(l + round(4 * s), a)):
        return None
    fill = px[l + 3, top + 5]
    if not any(_contrast(px[xx, yy], fill) > 30 for yy in range(top + round(17 * s), top + round(32 * s))
               for xx in range(l + 3, r - 3)):
        return None
    return dict(configuration='stereo' if stereo else 'mono', point=(x, y),
                name_box=(l, top, r - 1, bottom), guard_box=(l, guard, r - 1, bottom))


def identify_strips(image) -> list[dict]:
    """Return visible, complete, unambiguous mono/stereo strips, left to right."""
    width, height = image.size
    if image.mode not in ('RGB', 'RGBA') or width < 40 or height < 50:
        return []
    px = image.load()
    hits = []
    for l, t, r, fill in _bands(px, width, height):
        for bottom in _name_heights(px, l, t, r, fill, height):
            result = _configuration(px, l, t, r, bottom)
            if result:
                hits.append(result)
                break
    return sorted(hits, key=lambda strip: strip['point'][0])
