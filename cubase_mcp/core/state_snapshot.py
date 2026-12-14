"""Instrument state snapshots: the bridge's durable capture archive (IPSTv1) -> a standard VST3 .vstpreset.

`instrument_preset_state:action=capture` writes `state-<receipt>-<seq>.bin` (instrument-preset-state-archive.hpp):
  8 bytes "IPSTv1\\0\\0", u64 receipt, u64 phase, u64 expectedKnown, u64 everSetter, u64 applyAttempts,
  u64 restoreAttempts, text presetSha256, frame original, frame expected
  frame = u64 pid, project, track, channel, device, component, controller, text processorFuid,
          u64 formalFuidMappingVerified, u64 complete, u64 n + comp bytes, u64 n + cont bytes
  text  = u64 n + bytes; all integers little-endian.
The .vstpreset written here is the VST3 SDK container (vstpresetfile.cpp): 'VST3', int32 version 1, 32 ASCII class-id
chars, int64 offset of the chunk list; data chunks 'Comp' / 'Cont'; list 'List' int32 count + {id, int64 offset,
int64 size}. That is exactly what the bridge's own preset reader (instrument-preset-container.hpp) accepts.
"""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import struct
from pathlib import Path

_MAGIC = b"IPSTv1\x00\x00"
_STATE_LIMIT = 16 * 1024 * 1024


@dataclass(frozen=True)
class StateFrame:
    processor_fuid: str
    component: bytes
    controller: bytes
    complete: bool

    @property
    def component_sha256(self) -> str:
        return hashlib.sha256(self.component).hexdigest()

    @property
    def controller_sha256(self) -> str:
        return hashlib.sha256(self.controller).hexdigest()


@dataclass(frozen=True)
class StateArchive:
    receipt: int
    phase: int
    original: StateFrame
    expected: StateFrame


class _Reader:
    def __init__(self, data: bytes):
        self.data, self.pos = data, 0

    def take(self, n: int) -> bytes:
        if n < 0 or self.pos + n > len(self.data):
            raise ValueError("Truncated instrument state archive.")
        out = self.data[self.pos:self.pos + n]
        self.pos += n
        return out

    def u64(self) -> int:
        return struct.unpack("<Q", self.take(8))[0]

    def blob(self, limit: int) -> bytes:
        n = self.u64()
        if n > limit:
            raise ValueError("Instrument state archive field exceeds its bound.")
        return self.take(n)


def _frame(r: _Reader) -> StateFrame:
    for _ in range(7):  # pid, project, track, channel, device, component, controller (process-local identities)
        r.u64()
    fuid = r.blob(64).decode("ascii")
    r.u64()  # formalFuidMappingVerified
    complete = bool(r.u64())
    comp = r.blob(_STATE_LIMIT)
    cont = r.blob(_STATE_LIMIT)
    return StateFrame(fuid.upper(), comp, cont, complete)


def parse_state_archive(data: bytes) -> StateArchive:
    r = _Reader(data)
    if r.take(8) != _MAGIC:
        raise ValueError("Not an IPSTv1 instrument state archive.")
    receipt, phase = r.u64(), r.u64()
    for _ in range(4):
        r.u64()
    r.blob(128)  # presetSha256 text
    original = _frame(r)
    expected = _frame(r)
    if r.pos != len(data):
        raise ValueError("Trailing bytes after the instrument state archive.")
    return StateArchive(receipt, phase, original, expected)


def first_archive_file(directory: Path, receipt: int) -> Path:
    """The capture transition of `receipt` (sequence 0 = the untouched original state)."""
    path = Path(directory) / f"state-{receipt}-0.bin"
    if not path.is_file():
        raise ValueError(f"Capture archive {path.name} not found in {directory}.")
    return path


def _valid_fuid(text: str) -> bool:
    return len(text) == 32 and all(c in "0123456789ABCDEF" for c in text) and any(c != "0" for c in text)


def build_vstpreset(processor_fuid: str, component: bytes, controller: bytes = b"") -> bytes:
    fuid = processor_fuid.upper()
    if not _valid_fuid(fuid):
        raise ValueError("A 32-hex-digit processor class id is required.")
    if not component:
        raise ValueError("Component state is required for a .vstpreset.")
    if len(component) > _STATE_LIMIT or len(controller) > _STATE_LIMIT:
        raise ValueError("Instrument state exceeds 16 MiB.")
    header = 48
    chunks = [(b"Comp", component)] + ([(b"Cont", controller)] if controller else [])
    body, table, offset = b"", [], header
    for cid, data in chunks:
        table.append((cid, offset, len(data)))
        body += data
        offset += len(data)
    out = b"VST3" + struct.pack("<i", 1) + fuid.encode("ascii") + struct.pack("<q", offset) + body
    out += b"List" + struct.pack("<i", len(table))
    for cid, off, size in table:
        out += cid + struct.pack("<qq", off, size)
    return out


def parse_vstpreset(data: bytes) -> tuple[str, bytes, bytes]:
    """(class id, Comp, Cont) - same acceptance rules as the bridge's reader, for tests and verification."""
    if len(data) < 48 or data[:4] != b"VST3" or struct.unpack_from("<i", data, 4)[0] != 1:
        raise ValueError("Version-1 VST3 preset header required.")
    fuid = data[8:40].decode("ascii").upper()
    if not _valid_fuid(fuid):
        raise ValueError("Preset class id must be 32 hex digits.")
    table = struct.unpack_from("<q", data, 40)[0]
    if table < 48 or table > len(data) - 8 or data[table:table + 4] != b"List":
        raise ValueError("Preset chunk list missing.")
    n = struct.unpack_from("<i", data, table + 4)[0]
    chunks: dict[bytes, bytes] = {}
    for i in range(n):
        p = table + 8 + 20 * i
        cid = data[p:p + 4]
        off, size = struct.unpack_from("<qq", data, p + 4)
        if off < 48 or off > table or size > table - off:
            raise ValueError("Preset chunk outside the data area.")
        chunks[cid] = data[off:off + size]
    if b"Comp" not in chunks:
        raise ValueError("Preset has no component chunk.")
    return fuid, chunks[b"Comp"], chunks.get(b"Cont", b"")


def snapshot_to_vstpreset(archive_file: Path, out_file: Path) -> dict:
    """Write the ORIGINAL (captured) frame of a capture archive as a .vstpreset; returns what was written."""
    arc = parse_state_archive(Path(archive_file).read_bytes())
    frame = arc.original
    if not frame.complete:
        raise ValueError("The captured state is not complete; no snapshot written.")
    data = build_vstpreset(frame.processor_fuid, frame.component, frame.controller)
    out_file = Path(out_file)
    out_file.parent.mkdir(parents=True, exist_ok=True)
    tmp = out_file.with_suffix(out_file.suffix + ".tmp")
    tmp.write_bytes(data)
    tmp.replace(out_file)
    return {"path": str(out_file), "class_id": frame.processor_fuid, "component_sha256": frame.component_sha256,
            "controller_sha256": frame.controller_sha256, "bytes": len(data), "file_sha256": hashlib.sha256(data).hexdigest()}


VITAL_CLASS_ID = "56535456697461766974616C00000000"


def vital_file_to_vstpreset(vital_path: Path, out_file: Path | None = None) -> bytes:
    """Wrap a native `.vital` JSON preset in Vital 1.5.5's JUCE VST3 `Comp` chunk (`VstW`/`CcnK`/`FBCh`/`Vita`)."""
    import json
    src = Path(vital_path)
    raw = json.loads(src.read_text(encoding="utf-8"))
    if not isinstance(raw, dict) or "settings" not in raw:
        raise ValueError(f"{src.name!r} is not a valid Vital JSON preset.")
    if not raw.get("preset_name"):
        raw["preset_name"] = src.stem
    jbytes = json.dumps(raw, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    payload = jbytes + (b"\x00" * 17) + b"JUCEPrivateData"
    fxb_body = (
        b"FBCh"
        + struct.pack(">I", 2)
        + b"Vita"
        + struct.pack(">I", 0x00010505)
        + struct.pack(">I", 0)
        + (b"\x00" * 128)
        + struct.pack(">I", len(payload))
        + payload
    )
    comp = (
        b"VstW"
        + struct.pack(">III", 8, 1, 0)
        + b"CcnK"
        + struct.pack(">I", len(fxb_body))
        + fxb_body
    )
    vst_bytes = build_vstpreset(VITAL_CLASS_ID, comp)
    if out_file is not None:
        dst = Path(out_file)
        dst.parent.mkdir(parents=True, exist_ok=True)
        tmp = dst.with_suffix(dst.suffix + ".tmp")
        tmp.write_bytes(vst_bytes)
        tmp.replace(dst)
    return vst_bytes
