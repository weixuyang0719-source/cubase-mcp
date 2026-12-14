"""Convert a WAV to what Cubase's headless import accepts: PCM 24-bit, mono/stereo, at the project's sample rate.

Deploy 28 (blind r36c): the headless import never converts (the native handler refuses any convert flag and any rate
other than the project's, before writing anything), so a sample the search offered could not be used. The MCP converts
it itself into the project's Audio folder and imports that copy; the source file is only read.

Reads RIFF/WAVE PCM 8/16/24/32-bit, IEEE float 32/64-bit and WAVE_FORMAT_EXTENSIBLE with either sub-format.
Resampling: scipy.signal.resample_poly (polyphase, Kaiser window) when scipy is installed; otherwise the conversion is
refused with a plain reason (nothing is written).
"""

from __future__ import annotations

from math import gcd
import os
from pathlib import Path
import struct

from .resource_pressure import numeric_import

_BLOCK = 32768

_PCM, _FLOAT, _EXTENSIBLE = 1, 3, 0xFFFE


class WavFormatError(ValueError):
    pass


def read_wav_header(path: str | os.PathLike) -> dict:
    """{format, channels, sample_rate, bits, block_align, data_offset, data_bytes} of a RIFF/WAVE file (no samples read)."""
    p = Path(path)
    size = p.stat().st_size
    with p.open("rb") as f:
        riff = f.read(12)
        if len(riff) < 12 or riff[:4] != b"RIFF" or riff[8:12] != b"WAVE":
            raise WavFormatError("not a RIFF/WAVE file")
        fmt = None
        pos = 12
        while pos + 8 <= size:
            f.seek(pos)
            tag, length = struct.unpack("<4sI", f.read(8))
            body = pos + 8
            if tag == b"fmt ":
                raw = f.read(min(length, 40))
                if len(raw) < 16:
                    raise WavFormatError("fmt chunk too short")
                code, channels, rate, _byte_rate, align, bits = struct.unpack_from("<HHIIHH", raw)
                if code == _EXTENSIBLE and len(raw) >= 26:
                    code = struct.unpack_from("<H", raw, 24)[0]  # first two bytes of the sub-format GUID
                fmt = {"format": "pcm" if code == _PCM else "float" if code == _FLOAT else f"code_{code}",
                       "channels": channels, "sample_rate": rate, "bits": bits, "block_align": align}
            elif tag == b"data":
                if fmt is None:
                    raise WavFormatError("data chunk before fmt chunk")
                return {**fmt, "data_offset": body, "data_bytes": min(length, size - body)}
            pos = body + length + (length & 1)
    raise WavFormatError("missing fmt or data chunk")


def _decode(raw, h, np):
    frames = len(raw) // h["block_align"]
    ch, bits = h["channels"], h["bits"]
    if h["format"] == "float":
        dtype = {32: "<f4", 64: "<f8"}.get(bits)
        if dtype is None:
            raise WavFormatError(f"{bits}-bit float samples")
        x = np.frombuffer(raw, dtype=dtype).astype(np.float64)
    elif bits == 8:
        x = (np.frombuffer(raw, dtype=np.uint8).astype(np.float64) - 128.0) / 128.0
    elif bits == 16:
        x = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32768.0
    elif bits == 24:
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
        v = np.where(v & 0x800000, v - 0x1000000, v)
        x = v.astype(np.float64) / 8388608.0
    elif bits == 32:
        x = np.frombuffer(raw, dtype="<i4").astype(np.float64) / 2147483648.0
    else:
        raise WavFormatError(f"{bits}-bit PCM samples")
    return x[: frames * ch].reshape(frames, ch)


def _pcm24(x, np):
    v = np.clip(np.round(x * 8388607.0), -8388608, 8388607).astype(np.int32)
    b = np.empty((v.size, 3), dtype=np.uint8)
    flat = v.reshape(-1)
    b[:, 0], b[:, 1], b[:, 2] = flat & 0xFF, (flat >> 8) & 0xFF, (flat >> 16) & 0xFF
    return memoryview(b).cast("B")


def _blocks(src, h, frames, np, resample):
    """Bound same-rate decoding. Keep the original whole-wave FIR when changing rates."""
    with src.open("rb") as f:
        f.seek(h["data_offset"])
        step = _BLOCK if resample is None else max(frames, 1)
        for start in range(0, frames, step):
            length = min(frames-start, step) * h["block_align"]
            data = f.read(length)
            if len(data) != length:
                raise WavFormatError("WAV was truncated during conversion.")
            decoded = _decode(data, h, np)
            del data
            if resample is None:
                yield decoded
            else:
                fn, up, down = resample
                converted = fn(decoded, up, down, axis=0)
                del decoded
                for j in range(0, len(converted), _BLOCK):
                    yield converted[j:j + _BLOCK]


def _write_blocks(dest, chunks, rate, ch, np):
    align = ch * 3
    tmp = dest.with_name(dest.name + ".part")
    peak, frames = 0.0, 0
    f = tmp.open("xb")  # never remove another conversion's temporary file
    try:
        with f:
            f.write(bytes(44))
            for x in chunks:
                frames += len(x)
                peak = max(peak, float(np.max(np.abs(x))))
                f.write(_pcm24(x, np))
            length = frames * align
            if length & 1:
                f.write(b"\x00")
            f.seek(0)
            f.write(b"RIFF" + struct.pack("<I", 36 + length + (length & 1)) + b"WAVE"
                    + b"fmt " + struct.pack("<IHHIIHH", 16, _PCM, ch, rate, rate * align, align, 24)
                    + b"data" + struct.pack("<I", length))
        # A manual import can claim the same name during a long conversion.
        # Do not replace that file. The caller can resolve a fresh destination.
        if os.name == "nt":
            os.rename(tmp, dest)
        else:
            os.link(tmp, dest)
            tmp.unlink()
    except BaseException:
        tmp.unlink(missing_ok=True)
        raise
    return frames, peak


def free_path(folder: Path, stem: str, suffix: str = ".wav") -> Path:
    """folder/stem.wav, or 'stem 2.wav', 'stem 3.wav' ... (never an existing file)."""
    cand, n = folder / f"{stem}{suffix}", 2
    while cand.exists():
        cand, n = folder / f"{stem} {n}{suffix}", n + 1
    return cand


def convert_wav(src: str | os.PathLike, dest_folder: str | os.PathLike, *, rate: int | None = None) -> dict:
    """Write a 24-bit PCM copy of `src` (at `rate` when given) into dest_folder; returns what was done.

    Mono/stereo only (Cubase's headless import takes no more channels). Raises WavFormatError/ImportError with a plain
    reason; nothing is left behind on failure."""
    src = Path(src)
    h = read_wav_header(src)
    if h["channels"] not in (1, 2):
        raise WavFormatError(f"{h['channels']} channels (only mono or stereo can be imported)")
    width = h["bits"] // 8
    if (h["format"] not in ("pcm", "float") or h["block_align"] != width * h["channels"]
            or h["bits"] not in ((32, 64) if h["format"] == "float" else (8, 16, 24, 32))):
        raise WavFormatError(f"unsupported WAV encoding ({h['format']}, {h['bits']}-bit)")
    frames = h["data_bytes"] // h["block_align"]
    to_rate = int(rate or h["sample_rate"])
    resample = None
    with numeric_import():
        try:
            import numpy as np
        except ImportError as exc:  # pragma: no cover - depends on the install
            raise ImportError("WAV conversion needs numpy, which is not installed") from exc
        if to_rate != h["sample_rate"]:
            try:
                from scipy.signal import resample_poly
            except ImportError as exc:  # pragma: no cover - depends on the install
                raise ImportError("sample-rate conversion needs scipy, which is not installed") from exc
            g = gcd(to_rate, h["sample_rate"])
            resample = (resample_poly, to_rate // g, h["sample_rate"] // g)
    folder = Path(dest_folder)
    folder.mkdir(parents=True, exist_ok=True)
    tag = f"{to_rate // 1000 if to_rate % 1000 == 0 else round(to_rate / 1000, 1)}k 24bit"
    dest = free_path(folder, f"{src.stem} ({tag})")
    chunks = _blocks(src, h, frames, np, resample)
    try:
        frames, peak = _write_blocks(dest, chunks, to_rate, h["channels"], np)
    finally:
        chunks.close()
    return {"file": str(dest), "from": {"sample_rate": h["sample_rate"], "bits": h["bits"], "format": h["format"],
                                        "channels": h["channels"]},
            "to": {"sample_rate": to_rate, "bits": 24, "format": "pcm", "channels": h["channels"]},
            "frames": frames, "clipped": peak > 1.0}
