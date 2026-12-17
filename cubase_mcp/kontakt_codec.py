"""Offline Kontakt 8 binary container parser, state fingerprinting, and content verification.

Zero Cubase / mailbox / UI dependencies. Reads only documented/unencrypted container headers
(`hsin`, `DSIN`, `4KIN`, `DSIN(0x6c)` metadata, `DSIN(0x79)` NKS host-automation map, and
unencrypted `DSIN(0x6d)` payloads such as `.nksn` snapshots, empty Kontakt 8 states, and
unencrypted `.nkm`/`.nki` files). Commercial NI encryption (`encrypted=True`) is never touched.
"""

from __future__ import annotations

from dataclasses import dataclass, field, replace
import hashlib
import os
from pathlib import Path
import re
import struct
from typing import Any

KONTAKT_CLASS_ID = "5653544E694B386B6F6E74616B742038"
KONTAKT_EXTS = (".nki", ".nksn", ".nkm")
_K4_MAGICS = (b"\x12\x90\xa8\x7f", b"\x7f\xa8\x90\x12")
_AUDIO_SAMPLE_EXTS = frozenset({".ncw", ".wav", ".aif", ".aiff", ".flac", ".ogg"})
_NKX_PART = re.compile(r"(?i)^(.*?)(?:_(\d+))?\.nkx$")
_MIDI_NOTE_NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")


def midi_note_name(note: int) -> str:
    """Yamaha/Cubase pitch naming: MIDI 60 = C3, MIDI 0 = C-2."""
    n = int(note)
    return f"{_MIDI_NOTE_NAMES[n % 12]}{(n // 12) - 2}"


# ---- FastLZ codec (level 1 & level 2 decompress + valid level 1 literal-run compress) -------------------------

def fastlz_decompress(data: bytes, *, max_output: int = 32 * 1024 * 1024) -> bytes:
    """Decode FastLZ L1/L2 with bounded output, including overlapping runs."""
    return _fastlz(data, max_output)


def _fastlz(data: bytes, limit: int, replacement: bytes | None = None) -> bytes:
    """Decode, or preserve the native stream for a fixed-size component edit.

    Match distances use *decoded* positions. Retain a match exactly when the
    updated bytes can still be copied from its source, also for overlapping
    runs. Otherwise emit literals for just that run. This handles matches whose
    source changed elsewhere, and does not inflate a whole orchestral Multi.
    """
    if not data:
        if replacement:
            raise ValueError("No FastLZ source for this edit.")
        return b""
    out = bytearray()
    i, pos, n = 0, 0, len(data)
    level = (data[0] >> 5) + 1
    if level not in (1, 2):
        raise ValueError(f"Unsupported FastLZ compression level {level}.")
    if replacement is not None:
        limit = min(limit,len(replacement))
    while i < n:
        token = i
        ctrl = data[i] if i else data[0] & 31
        i += 1
        if ctrl < 32:
            count = ctrl + 1
            if i + count > n:
                raise ValueError("Truncated FastLZ literal run.")
            if pos + count > limit:
                raise ValueError("FastLZ output exceeds maximum limit.")
            if replacement is None:
                out.extend(data[i:i+count])
            else:
                out.append(data[token])  # preserve first token's level bits
                out.extend(replacement[pos:pos+count])
            pos += count
            i += count
            continue

        count = (ctrl >> 5) + 2
        if count == 9:
            while True:
                if i >= n:
                    raise ValueError(f"Truncated FastLZ L{level} length.")
                b = data[i]
                i += 1
                count += b
                if level == 1 or b != 255:
                    break
        if i >= n:
            raise ValueError(f"Truncated FastLZ L{level} offset.")
        distance = ((ctrl & 31) << 8) + data[i] + 1
        i += 1
        if level == 2 and distance == 8192:
            if i + 2 > n:
                raise ValueError("Truncated FastLZ L2 far offset.")
            distance = (data[i] << 8) + data[i+1] + 8192
            i += 2
        ref = pos - distance
        if ref < 0 or ref >= pos:
            raise ValueError(f"Invalid FastLZ back-reference {ref} at output offset {pos}.")
        if pos + count > limit:
            raise ValueError("FastLZ output exceeds maximum limit.")
        if replacement is None:
            if count <= distance:
                out.extend(out[ref:ref+count])
            else:
                chunk = out[ref:]
                out.extend((chunk * ((count + distance-1)//distance))[:count])
        elif replacement[ref:ref+count] == replacement[pos:pos+count]:
            out.extend(data[token:i])
        else:
            out.extend(fastlz_compress_literal(replacement[pos:pos+count]))
        pos += count
    if replacement is not None and pos != len(replacement):
        raise ValueError("A FastLZ edit must preserve decoded size.")
    return bytes(out)


def fastlz_compress_literal(data: bytes) -> bytes:
    """Encode bytes as a valid FastLZ level-1 literal stream (zero ambiguity, lossless roundtrip)."""
    if not data:
        return b""
    out = bytearray()
    i, n = 0, len(data)
    while i < n:
        chunk = data[i:i + 32]
        out.append(len(chunk) - 1)  # top 3 bits = 0 -> level 1 literal run of (ctrl + 1) bytes
        out.extend(chunk)
        i += len(chunk)
    return bytes(out)


# ---- State fingerprinting (ignores Kontakt's per-capture random 16-byte hsin UUIDs) ---------------------------

def normalize_hsin_uuids(data: bytes) -> bytes:
    """Return a copy of `data` with every NI `hsin` 16-byte random UUID zeroed out.

    Kontakt 8 writes a fresh random UUID into `hsin` headers on every VST3 getState call, which causes
    raw SHA-256 to differ on consecutive reads of an unchanged Rack (`state_unstable`). Normalizing
    only the 16-byte UUID preserves every real state byte while making unchanged states deterministic.
    """
    if b"hsin" not in data:
        return data
    buf = bytearray(data)
    pos = 0
    n = len(buf)
    while True:
        idx = buf.find(b"hsin", pos)
        if idx < 0:
            break
        # Standard NI hsin header: [idx-4..idx]=u32(1), [idx..idx+4]='hsin', [idx+4..idx+12]=u64(1), [idx+12..idx+28]=uuid
        if idx >= 4 and idx + 28 <= n:
            ver = struct.unpack_from("<I", buf, idx - 4)[0]
            flag = struct.unpack_from("<Q", buf, idx + 4)[0]
            if ver in (1, 2) and flag in (0, 1):
                buf[idx + 12:idx + 28] = b"\x00" * 16
        pos = idx + 4
    return bytes(buf)


def state_fingerprint(comp: bytes) -> str:
    """Deterministic SHA-256 fingerprint of a Kontakt VST3 Comp chunk (stable across random hsin UUIDs)."""
    return hashlib.sha256(normalize_hsin_uuids(comp)).hexdigest()


# ---- Data structures for inspected Kontakt files & Rack states ------------------------------------------------

@dataclass(frozen=True)
class NksParam:
    page: str
    slot_in_page: int
    label: str
    host_automation_id: int
    min_val: float
    max_val: float

    def to_dict(self) -> dict[str, Any]:
        return {
            "page": self.page,
            "slot_in_page": self.slot_in_page,
            "label": self.label,
            "host_automation_id": self.host_automation_id,
            "min_val": round(self.min_val, 6),
            "max_val": round(self.max_val, 6),
        }


@dataclass(frozen=True)
class BMultiSlotInfo:
    slot_index: int
    display_order: int
    instrument_name: str
    low_key: int | None = None
    high_key: int | None = None
    midi_channel: int | str | None = None  # 1..16 | "omni" | None (unknown)
    midi_port: str | None = None
    output: str | None = None
    byte_offset: int | None = None
    byte_length: int | None = None
    output_offset: int | None = None
    library: str | None = None

    def to_dict(self) -> dict[str, Any]:
        d: dict[str, Any] = {
            "slot_index": self.slot_index,
            "display_order": self.display_order,
            "instrument_name": self.instrument_name,
            "midi_port": self.midi_port or "unknown",
            "midi_channel": self.midi_channel if self.midi_channel is not None else "unknown",
            "output": self.output or "unknown",
        }
        if self.low_key is not None and self.high_key is not None:
            d["key_range"] = {
                "low": self.low_key,
                "high": self.high_key,
                "low_note": midi_note_name(self.low_key),
                "high_note": midi_note_name(self.high_key),
            }
        else:
            d["key_range"] = "unknown"
        return d


@dataclass
class KontaktFileInfo:
    kind: str  # instrument | snapshot | multi | bank | vst3_state | classic_k4 | unknown
    format_valid: bool
    encrypted: bool | None = None
    snpid: str | None = None
    kontakt_version: str | None = None
    metadata: dict[str, Any] = field(default_factory=dict)
    nks_pages: list[str] = field(default_factory=list)
    nks_parameters: list[NksParam] = field(default_factory=list)
    parent_nki_hint: str | None = None
    parent_nki_segments: list[str] = field(default_factory=list)
    rack_slots: list[BMultiSlotInfo] = field(default_factory=list)
    slot_list_complete: bool = False
    self_contained_slots: bool = False
    program_list_offset: int | None = None
    slot_order: list[int] = field(default_factory=list)
    outputs: list[str] = field(default_factory=list)
    referenced_files: list[str] = field(default_factory=list)
    automation_table_bytes: int = 0
    route_table_offset: int | None = None
    main_outputs: list[dict] = field(default_factory=list)
    fingerprint: str | None = None
    parse_error: str | None = None

    def to_dict(self) -> dict[str, Any]:
        out: dict[str, Any] = {
            "kind": self.kind,
            "format_valid": self.format_valid,
            "encrypted": self.encrypted,
            "snpid": self.snpid,
            "kontakt_version": self.kontakt_version,
            "metadata": dict(self.metadata),
            "nks_pages": list(self.nks_pages),
            "nks_parameter_count": len(self.nks_parameters),
        }
        if self.parent_nki_hint:
            out["parent_nki_hint"] = self.parent_nki_hint
        if self.rack_slots:
            out["rack_slots"] = [s.to_dict() for s in self.rack_slots]
        if self.outputs:
            out["outputs"] = list(self.outputs)
        if self.fingerprint:
            out["fingerprint"] = self.fingerprint
        if self.parse_error:
            out["parse_error"] = self.parse_error
        return out


# ---- Low-level DSIN / 4KIN / BPar parsers ---------------------------------------------------------------------

def _read_u16str(buf: bytes, pos: int) -> tuple[str, int]:
    """Read length-prefixed UTF-16LE string: u32 char_count + char_count*2 bytes."""
    if pos + 4 > len(buf):
        raise ValueError("Truncated UTF-16LE string length.")
    n = struct.unpack_from("<I", buf, pos)[0]
    pos += 4
    if n > 65536 or pos + n * 2 > len(buf):
        raise ValueError("Invalid UTF-16LE string length.")
    s = buf[pos:pos + n * 2].decode("utf-16-le", errors="replace").rstrip("\x00")
    return s, pos + n * 2


def _find_dsin_chunks(buf: bytes, target_ver: int) -> list[bytes]:
    """Locate all DSIN blocks with version == target_ver (returns full chunk including leading u64 total_size)."""
    out: list[bytes] = []
    pos = 0
    n = len(buf)
    while True:
        idx = buf.find(b"DSIN", pos)
        if idx < 0:
            break
        if idx >= 8 and idx + 12 <= n:
            ver = struct.unpack_from("<I", buf, idx + 4)[0]
            if ver == target_ver:
                sz = struct.unpack_from("<Q", buf, idx - 8)[0]
                if 20 <= sz <= n - (idx - 8):
                    out.append(buf[idx - 8:idx - 8 + sz])
        pos = idx + 4
    return out


def _parse_4kin_header(buf: bytes) -> tuple[str | None, str | None]:
    """Extract (snpid, kontakt_version) from 4KIN(0x3) header if present."""
    pos = 0
    n = len(buf)
    snpid: str | None = None
    version: str | None = None
    while True:
        idx = buf.find(b"4KIN", pos)
        if idx < 0:
            break
        if idx + 12 <= n:
            ver = struct.unpack_from("<I", buf, idx + 4)[0]
            if ver == 3:
                # 4KIN(0x3) carries ASCII version (e.g. '8.4.1.0') and 3-char SNPID (e.g. '079', 'K07') near the header.
                window = buf[idx:min(n, idx + 128)]
                m_ver = re.search(rb"(\d+\.\d+\.\d+\.\d+)", window)
                if m_ver and version is None:
                    version = m_ver.group(1).decode("ascii", errors="ignore")
                # NI SNPID is stored as 4-byte padded ASCII or UTF-16LE 3-char product code right after version block.
                # Look for length-prefixed or null-delimited 3-char uppercase alphanumeric code after 4KIN(3).
                # Empirical offset in Kontakt 8 4KIN(3): version at +24..+32, SNPID as 3 ASCII chars in +40..+80.
                for m_id in re.finditer(rb"\x00([0-9A-Z]{3})\x00", window[16:]):
                    cand = m_id.group(1).decode("ascii")
                    if cand not in ("KIN", "DSI", "HSI", "NI8"):
                        snpid = cand
                        break
                if snpid is None:
                    # Also check length-prefixed UTF-16LE 3-char SNPID (03 00 00 00 c0 00 c1 00 c2 00)
                    for off in range(12, max(12, len(window) - 10)):
                        if struct.unpack_from("<I", window, off)[0] == 3:
                            raw_id = window[off + 4:off + 10]
                            try:
                                cand = raw_id.decode("utf-16-le")
                                if re.fullmatch(r"[0-9A-Z]{3}", cand):
                                    snpid = cand
                                    break
                            except UnicodeDecodeError:
                                pass
        pos = idx + 4
    return snpid, version


def _parse_dsin_6c_metadata(chunk: bytes) -> dict[str, Any]:
    """Parse unencrypted DSIN(0x6c) metadata (title, author, vendor, library, version, tags)."""
    # Chunk layout: [0..8]=sz, [8..12]='DSIN', [12..16]=0x6c, [16..20]=1, [20..44]=DSIN(1) child (24B)
    # Followed by u32 ver + length-prefixed UTF-16LE strings.
    meta: dict[str, Any] = {}
    if len(chunk) < 48:
        return meta
    pos = 20
    # Skip nested DSIN(0x01) header if present
    if pos + 24 <= len(chunk) and chunk[pos + 8:pos + 12] == b"DSIN":
        c_sz = struct.unpack_from("<Q", chunk, pos)[0]
        if 20 <= c_sz <= len(chunk) - pos:
            pos += c_sz
    # Collect clean readable UTF-16LE length-prefixed strings in order
    strings: list[str] = []
    scan = pos
    while scan + 4 <= len(chunk) and len(strings) < 24:
        slen = struct.unpack_from("<I", chunk, scan)[0]
        if 1 <= slen <= 256 and scan + 4 + slen * 2 <= len(chunk):
            raw = chunk[scan + 4:scan + 4 + slen * 2]
            try:
                text = raw.decode("utf-16-le")
            except UnicodeDecodeError:
                scan += 4
                continue
            if text and all(32 <= ord(ch) < 0xFFFE or ch in ("\t", "\n") for ch in text):
                strings.append(text.strip())
                scan += 4 + slen * 2
                continue
        scan += 4
    if strings:
        meta["strings"] = strings
        meta["title"] = strings[0]
        # Heuristic field mapping when standard NI metadata order is present
        for s in strings[1:]:
            low = s.casefold()
            if "vendor" not in meta and any(v in low for v in ("native instruments", "spitfire", "cinematic", "8dio", "heavyocity", "cinesamples", "orchestral tools", "output", "soundiron", "eastwest", "project sam")):
                meta["vendor"] = s
            elif "version" not in meta and re.fullmatch(r"\d+\.\d+(?:\.\d+){0,2}", s):
                meta["version"] = s
        if len(strings) >= 2 and "library" not in meta:
            meta["library"] = strings[1] if strings[1] != meta.get("vendor") else (strings[2] if len(strings) >= 3 else strings[1])
        if len(strings) >= 3 and "author" not in meta:
            meta["author"] = strings[2]
    return meta


def _parse_dsin_79_nks(chunk: bytes) -> tuple[list[str], list[NksParam]]:
    """Parse unencrypted DSIN(0x79) NKS controller pages & exact host_automation_id mappings."""
    pages: list[str] = []
    params: list[NksParam] = []
    if len(chunk) < 56:
        return pages, params
    pos = 20
    if pos + 24 <= len(chunk) and chunk[pos + 8:pos + 12] == b"DSIN":
        c_sz = struct.unpack_from("<Q", chunk, pos)[0]
        if 20 <= c_sz <= len(chunk) - pos:
            pos += c_sz
    if pos + 12 > len(chunk):
        return pages, params
    _ver, has_pages, page_count = struct.unpack_from("<III", chunk, pos)
    pos += 12
    if not has_pages or page_count > 128:
        return pages, params
    try:
        for _ in range(page_count):
            if pos + 8 > len(chunk):
                break
            _pver, param_count = struct.unpack_from("<II", chunk, pos)
            pos += 8
            if param_count > 64:
                break
            page_name, pos = _read_u16str(chunk, pos)
            pages.append(page_name)
            for _j in range(param_count):
                if pos + 4 > len(chunk):
                    break
                _pv = struct.unpack_from("<I", chunk, pos)[0]
                pos += 4
                label, pos = _read_u16str(chunk, pos)
                if pos + 16 > len(chunk):
                    break
                min_v, max_v, host_id, slot_in_page = struct.unpack_from("<ffiI", chunk, pos)
                pos += 16
                if label or host_id >= 0:
                    params.append(NksParam(
                        page=page_name,
                        slot_in_page=slot_in_page,
                        label=label,
                        host_automation_id=host_id,
                        min_val=min_v,
                        max_val=max_v,
                    ))
    except ValueError:
        pass
    return pages, params


def _unpack_dsin_74(b74: bytes, *, decompress_payload: bool = True) -> tuple[bool | None, bytes]:
    """Unpack DSIN(0x74) -> (encrypted_flag, decompressed_dsin_6d_or_empty)."""
    if len(b74) < 48:
        return None, b""
    sz73 = struct.unpack_from("<Q", b74, 20)[0]
    if sz73 < 44 or 20 + sz73 > len(b74):
        return None, b""
    b73 = b74[20:20 + sz73]
    tail74 = b74[20 + sz73:]
    encrypted = bool(tail74[4]) if len(tail74) >= 5 else None
    if encrypted or not decompress_payload:
        return encrypted, b""
    if len(b73) < 57 or b73[28:32] != b"DSIN":
        return encrypted, b""
    comp_flag = b73[48]
    uncomp_sz, comp_sz = struct.unpack_from("<II", b73, 49)
    if 57 + comp_sz > len(b73):
        return encrypted, b""
    raw = b73[57:57 + comp_sz]
    if comp_flag:
        if uncomp_sz > 32 * 1024 * 1024:
            return encrypted, b""
        raw = fastlz_decompress(raw, max_output=max(uncomp_sz + 1024, 65536))
    return encrypted, raw


def _extract_nksn_parent_nki(raw6d: bytes) -> tuple[str | None, list[str]]:
    """Extract parent `.nki` filename & path segments from an unencrypted `.nksn` DSIN(0x6d) payload."""
    # NI stores length-prefixed UTF-16LE path segments (e.g. ['Library', 'Instruments', 'Foo.nki'])
    segments: list[str] = []
    # Scan for '.nki' in UTF-16LE
    needle = ".nki".encode("utf-16-le")
    idx = raw6d.lower().find(needle)
    if idx < 0:
        # Also try ASCII
        m = re.search(rb"([A-Za-z0-9 _\-\.\(\)\[\]]+\.nki)", raw6d, flags=re.IGNORECASE)
        if m:
            name = m.group(1).decode("utf-8", errors="ignore").strip()
            return name, [name]
        return None, []
    # Walk backwards up to 512 bytes to find the length-prefixed UTF-16LE string containing '.nki'
    win_start = max(0, idx - 512)
    best_name: str | None = None
    for off in range(win_start, idx, 2):
        if off < 4:
            continue
        slen = struct.unpack_from("<I", raw6d, off - 4)[0]
        if 5 <= slen <= 260 and off + slen * 2 == idx + len(needle):
            try:
                cand = raw6d[off:off + slen * 2].decode("utf-16-le")
                if cand.lower().endswith(".nki"):
                    best_name = cand
                    break
            except UnicodeDecodeError:
                pass
    if best_name is None:
        # Fallback: decode printable UTF-16LE backwards from idx + 8
        chars: list[str] = []
        p = idx + len(needle) - 2
        while p >= win_start:
            ch = struct.unpack_from("<H", raw6d, p)[0]
            if 32 <= ch < 0xFFFE:
                chars.append(chr(ch))
                p -= 2
            else:
                break
        best_name = "".join(reversed(chars)).strip()
    if best_name:
        segments = [seg for seg in re.split(r"[\\/]+", best_name) if seg]
        return Path(best_name).name, segments
    return None, []


def _program_library(body: bytes, title: str) -> str | None:
    """Look for a complete public library label in this program's metadata only.

    The 4KIN product ID of the outer Multi may name only the last patch
    loaded. It cannot identify the other programs in a multi-timbral rack.
    """
    from .kontakt_profiles import PROFILES
    if not title:
        return None
    # A full length-prefixed title and collection in the same metadata block.
    # Opaque records never reach this parser.
    prefix = body[:8192]
    def encoded(label):
        value = label.encode("utf-16-le")
        return struct.pack("<I",len(value)//2) + value
    start = prefix.find(encoded(title))
    if start < 0:
        return None
    region = prefix[start:start + 2048]
    found = [p.library_name for p in PROFILES if encoded(p.library_name) in region]
    return found[0] if len(found)==1 else None


def _extract_bprogram_name_and_keys(slot_body: bytes) -> tuple[str, int | None, int | None]:
    """Extract Instrument name and (low_key, high_key) from a `0x0029` BProgramSlot chunk."""
    # Byte patterns resembling a one-character name (e.g. U+0100) occur
    # throughout the program header. Read its length field first.
    k = 0
    while True:
        k = slot_body.find(b"\x36\x00", k)
        if k < 0 or k + 6 > len(slot_body):
            return "", None, None
        size = struct.unpack_from("<I", slot_body, k + 2)[0]
        k += 6
        if not 16 <= size <= len(slot_body) - k:
            continue
        p = slot_body[k:k + size]
        if p[:5] != b"\x01\x00\x00\x00\x01":
            continue
        header = struct.unpack_from("<I", p, 7)[0]
        # Header and nested record length. Older compact records have
        # a shorter prefix. Require the key-range signature for that form.
        for pos in (15 + header, *range(16, min(512, len(p) - 4))):
            if pos + 4 > len(p):
                continue
            n = struct.unpack_from("<I", p, pos)[0]
            stop = pos + 4 + n * 2
            if not n or stop > len(p):
                continue
            try:
                candidate = p[pos + 4:stop].decode("utf-16-le").strip()
            except UnicodeDecodeError:
                continue
            if not candidate.isprintable() or candidate in ("", "(null)", "Kontakt"):
                continue
            tail = p[stop:stop + 32]
            for i in (17, 12):
                if (tail[i:i+5] == b"\x00\x00\x80\x3f\x01" and tail[i+7:i+8] == b"\x7f"
                        and tail[i+6] <= tail[i+5] <= 127):
                    return candidate, tail[i+6], tail[i+5]
            if pos == 15 + header:
                return candidate, None, None


def _routing_destinations(body: bytes) -> list[dict]:
    """Public output rows in a Kontakt 8 Multi. Aux returns are not selectable outputs.

    Kontakt numbers destinations within a bus width. Empty or inconsistent
    tables remain unavailable instead of being inferred from output names.
    """
    if len(body)<542 or body[3:7] != (128).to_bytes(4,"little"):
        return []
    flags = int.from_bytes(body[519:535],"little")
    pos, records = 535, []
    widths = {}
    try:
        for i in range(128):
            if not (flags >> i) & 1:
                continue
            if body[pos:pos+3]!=b"\0\x70\0":
                return []
            name, end = _read_u16str(body,pos+3)
            width,aux=struct.unpack_from("<HH",body,end)
            if not name or not name.isprintable() or not width or end+88>len(body):
                return []
            if aux==0xffff:
                ix=widths.get(width,0)
                records.append(dict(name=name,channels=width,ordinal=ix))
                widths[width]=ix+1
            pos=end+88
    except (ValueError,struct.error,UnicodeError):
        return []
    return records if pos==len(body) else []


def _parse_routes(raw, info, start, mask, outputs):
    """K8 VST3, native program identities and routing, calibrated against editor reads."""
    if not info.slot_list_complete or start is None:
        return
    present=[k for k in range(64) if (mask>>k)&1]
    if (len(present)!=len(info.rack_slots) or len(set(info.slot_order))!=len(info.slot_order)
            or not set(present)<=set(info.slot_order)):
        return
    info.main_outputs = outputs
    info.route_table_offset = start
    for i,(sid,item) in enumerate(zip(present,info.rack_slots)):
        code = struct.unpack_from("<H",raw,start+28*sid)[0]
        if code == 0:
            item = replace(item,midi_channel="omni")
        elif 1 <= code <= 16:
            item = replace(item,midi_channel=code,midi_port="A")
        start_rec = info.program_list_offset + item.byte_offset
        if (item.byte_length >= 31 and raw[start_rec+6:start_rec+13]==b"\x01\x51\x00\x12\x00\x00\x00"):
            item = replace(item,output_offset=start_rec+27)
            a,b = struct.unpack_from("<HH",raw,item.output_offset)
            result = next((p["name"] for p in outputs if (p["ordinal"],p["channels"])==(a,b)),None)
            item = replace(item,output=result)
        info.rack_slots[i] = item


def _parse_bmulti(raw6d: bytes, info: KontaktFileInfo) -> None:
    """Parse unencrypted Kontakt BMulti (0x0003) structure into `info`."""
    bm_off = -1
    bm_sz = 0
    for off in range(0, min(512, len(raw6d) - 6)):
        t, sz = struct.unpack_from("<HI", raw6d, off)
        if t == 0x0003 and 24 < sz <= len(raw6d) - off - 6:
            bm_off, bm_sz = off, sz
            break
    if bm_off < 0:
        return
    bm = raw6d[bm_off + 6:bm_off + 6 + bm_sz]

    destinations = []
    # 1. Outputs (0x003e): extract readable UTF-16LE bus labels like 'st. 1', 'Aux 1'
    k3e = bm.find(b"\x3e\x00")
    if 0 <= k3e <= len(bm) - 6:
        s3e = struct.unpack_from("<I", bm, k3e + 2)[0]
        if 8 <= s3e <= len(bm) - k3e - 6:
            b3e = bm[k3e + 6:k3e + 6 + s3e]
            outs: list[str] = []
            p = 0
            while p + 4 <= len(b3e):
                slen = struct.unpack_from("<I", b3e, p)[0]
                if 2 <= slen <= 32 and p + 4 + slen * 2 <= len(b3e):
                    try:
                        lbl = b3e[p + 4:p + 4 + slen * 2].decode("utf-16-le")
                    except UnicodeDecodeError:
                        p += 1
                        continue
                    if lbl and all(32 <= ord(c) < 127 for c in lbl) and any(k in lbl.lower() for k in ("st.", "out", "aux", "kt.", "surr")):
                        if lbl not in outs:
                            outs.append(lbl)
                        p += 4 + slen * 2
                        continue
                p += 1
            info.outputs = outs
            destinations = _routing_destinations(b3e)

    # 2. BProgramList (0x0037) + immediate siblings (0x0048 AutoTable, 0x0049 SlotOrder)
    k37 = 0
    while True:
        k37 = bm.find(b"\x37\x00", k37)
        if k37 < 0 or k37+6 > len(bm):
            break
        s37 = struct.unpack_from("<I", bm, k37 + 2)[0]
        if 4 <= s37 <= len(bm) - k37 - 6:
            b37 = bm[k37 + 6:k37 + 6 + s37]
            # Validate BProgramList: either empty (s37 == 8 and zero slots) or starts with 0x0029 at +4 or +8
            slot_start = -1
            if len(b37) >= 8 and b37[8:10] == b"\x29\x00":
                slot_start = 8
            elif len(b37) >= 6 and b37[4:6] == b"\x29\x00":
                slot_start = 4
            elif len(b37) in (4, 8) and struct.unpack_from("<I", b37, 0)[0] == 0:
                slot_start = len(b37)
            if slot_start >= 0:
                # Parse following chunks (0x0048 AutoTable, 0x0049 SlotOrder) first so we have display order
                nxt = k37 + 6 + s37
                order_map: list[int] = []
                table = None
                for _ in range(6):
                    if nxt + 6 > len(bm):
                        break
                    nt, nsz = struct.unpack_from("<HI", bm, nxt)
                    if nsz > len(bm) - nxt - 6:
                        break
                    nb = bm[nxt + 6:nxt + 6 + nsz]
                    if nt == 0x0048:
                        info.automation_table_bytes = nsz
                        if nsz==64*28 and nxt==k37+6+s37:
                            table = bm_off+6+nxt+6
                    elif nt == 0x0049 and nsz >= 8:
                        cnt = struct.unpack_from("<I", nb, 0)[0]
                        max_ints = min(cnt, (nsz - 4) // 4, 64)
                        order_map = list(struct.unpack_from(f"<{max_ints}I", nb, 4))
                        info.slot_order = order_map
                    nxt += 6 + nsz

                # Parse each 0x0029 BProgramSlot
                p = slot_start
                raw_slots: list[BMultiSlotInfo] = []
                si = 0
                while p + 6 <= len(b37):
                    st, ssz = struct.unpack_from("<HI", b37, p)
                    if st != 0x0029 or p + 6 + ssz > len(b37):
                        break
                    sb = b37[p + 6:p + 6 + ssz]
                    inst_name, lo_k, hi_k = _extract_bprogram_name_and_keys(sb)
                    disp = order_map.index(si) if si in order_map else si
                    raw_slots.append(BMultiSlotInfo(
                        slot_index=si,
                        display_order=disp,
                        instrument_name=inst_name or f"Instrument {si + 1}",
                        library=_program_library(sb,inst_name),
                        low_key=lo_k,
                        high_key=hi_k,
                        midi_channel=None,  # Not guessed from unverified offsets; confirmed via host/ledger/UI
                        midi_port=None,
                        output=None,
                        byte_offset=p,
                        byte_length=6 + ssz,
                    ))
                    p += 6 + ssz
                    si += 1
                info.program_list_offset = bm_off + 6 + k37 + 6
                info.rack_slots = raw_slots
                mask=int.from_bytes(b37[:slot_start],"little")
                occupied=[i for i in range(slot_start*8) if (mask>>i)&1]
                order = [item for item in order_map if item in occupied]
                info.slot_list_complete = (
                    p == len(b37) and len(occupied)==si
                    and (not order_map or sorted(order) == occupied)
                )
                if info.slot_list_complete:
                    info.rack_slots = [
                        replace(row,slot_index=sid,display_order=order_map.index(sid) if order_map else sid)
                        for sid,row in zip(occupied,raw_slots)]
                _parse_routes(raw6d,info,table,mask,destinations)
                break
        k37 += 1

    # 3. Referenced filenames (0x004b after BMulti)
    after_pos = bm_off + 6 + bm_sz
    # Later records include file references owned by this instrument container.
    info.self_contained_slots = info.slot_list_complete and after_pos == len(raw6d)
    while after_pos + 6 <= len(raw6d):
        nt, nsz = struct.unpack_from("<HI", raw6d, after_pos)
        if nsz > len(raw6d) - after_pos - 6:
            break
        if nt == 0x004b:
            b4b = raw6d[after_pos + 6:after_pos + 6 + nsz]
            refs: list[str] = []
            for m in re.finditer(rb"([A-Za-z0-9 _\-\.\(\)\\/]+\.(?:nki|ncw|wav|nkx|nkr))", b4b, re.IGNORECASE):
                val = m.group(1).decode("utf-8", errors="ignore")
                if val not in refs:
                    refs.append(val)
            info.referenced_files = refs[:64]
            break
        after_pos += 6 + nsz


def inspect_kontakt_bytes(data: bytes, *, ext: str = "", decompress_payload: bool = True) -> KontaktFileInfo:
    """Inspect a Kontakt file (`.nki`/`.nksn`/`.nkm`/`.nkb`), `.vstpreset`, or raw VST3 `Comp` chunk."""
    ext_l = ext.lower()
    kind_map = {".nki": "instrument", ".nksn": "snapshot", ".nkm": "multi", ".nkb": "bank"}
    kind = kind_map.get(ext_l, "vst3_state" if not ext_l else "unknown")

    if not data or len(data) < 16:
        return KontaktFileInfo(kind=kind, format_valid=False, parse_error="Empty or truncated Kontakt data.")

    # Unwrap VST3 .vstpreset container if given
    if data[:4] == b"VST3":
        try:
            from .core.state_snapshot import parse_vstpreset
            _fuid, comp, _cont = parse_vstpreset(data)
            data = comp
            if not ext_l or ext_l == ".vstpreset":
                kind = "vst3_state"
        except Exception as exc:
            return KontaktFileInfo(kind=kind, format_valid=False, parse_error=f"Invalid .vstpreset: {exc}")

    # Classic Kontakt 4 standalone .nki / .nkm binary
    if data[:4] in _K4_MAGICS:
        return KontaktFileInfo(
            kind="classic_k4" if kind == "unknown" else kind,
            format_valid=True,
            encrypted=False,
            fingerprint=hashlib.sha256(data).hexdigest(),
        )

    has_ni = (b"hsin" in data[:128]) or (b"DSIN" in data[:256]) or (b"4KIN" in data[:256])
    if not has_ni:
        return KontaktFileInfo(kind=kind, format_valid=False, parse_error="Not a recognized Kontakt NI/DSIN container.")

    info = KontaktFileInfo(
        kind=kind,
        format_valid=True,
        fingerprint=state_fingerprint(data),
    )

    snpid, kver = _parse_4kin_header(data)
    info.snpid = snpid
    info.kontakt_version = kver

    chunks_6c = _find_dsin_chunks(data, 0x6c)
    if chunks_6c:
        info.metadata = _parse_dsin_6c_metadata(chunks_6c[0])

    chunks_79 = _find_dsin_chunks(data, 0x79)
    if chunks_79:
        pages, params = _parse_dsin_79_nks(chunks_79[0])
        info.nks_pages = pages
        info.nks_parameters = params

    chunks_74 = _find_dsin_chunks(data, 0x74)
    if chunks_74:
        try:
            enc, raw6d = _unpack_dsin_74(chunks_74[0], decompress_payload=decompress_payload)
            info.encrypted = enc
            if enc is False and raw6d:
                if kind == "snapshot" or ext_l == ".nksn":
                    pname, segs = _extract_nksn_parent_nki(raw6d)
                    info.parent_nki_hint = pname
                    info.parent_nki_segments = segs
                else:
                    _parse_bmulti(raw6d, info)
        except Exception as exc:
            info.parse_error = f"DSIN(0x74) payload inspect failed: {exc}"

    return info


def inspect_kontakt_file(path: str | os.PathLike, *, decompress_payload: bool = True,
                         max_bytes: int = 16 * 1024 * 1024) -> KontaktFileInfo:
    """Read and inspect a Kontakt `.nki`, `.nksn`, `.nkm`, `.nkb`, or `.vstpreset` file safely."""
    p = Path(path)
    ext = p.suffix.lower()
    if not p.is_file():
        return KontaktFileInfo(kind=ext.lstrip(".") or "unknown", format_valid=False,
                               parse_error=f"File not found: {p}")
    try:
        st = p.stat()
        if st.st_size == 0:
            return KontaktFileInfo(kind=ext.lstrip(".") or "unknown", format_valid=False,
                                   parse_error="File is empty (0 bytes).")
        # For very large monolith .nki files (> max_bytes), read header+metadata window only (never load 2GB monoliths!)
        read_n = min(st.st_size, max_bytes)
        with p.open("rb") as fh:
            data = fh.read(read_n)
        # If truncated, skip decompressing DSIN(0x74) payload while still extracting DSIN(0x6c), DSIN(0x79), 4KIN(0x3)!
        info = inspect_kontakt_bytes(data, ext=ext, decompress_payload=(decompress_payload and st.st_size <= max_bytes))
        return info
    except OSError as exc:
        return KontaktFileInfo(kind=ext.lstrip(".") or "unknown", format_valid=False,
                               parse_error=f"Cannot read file: {exc}")


# ---- Safe unencrypted BMulti slot editor (ONLY when encrypted is False) ---------------------------------------

def _resize_containers(original: bytes, rebuilt: bytes, start: int, stop: int) -> bytes:
    """Update enclosing length-prefixed Kontakt containers, preserving the unedited suffixes."""
    delta = len(rebuilt) - len(original)
    if delta == 0:
        return rebuilt
    out = bytearray(rebuilt)
    for signature in (b"DSIN", b"\x01\x00\x00\x00hsin"):
        pos = 8
        while True:
            pos = original.find(signature, pos, start)
            if pos < 0:
                break
            off = pos - 8
            size = struct.unpack_from("<Q", original, off)[0]
            if stop <= off + size <= len(original):
                struct.pack_into("<Q", out, off, size + delta)
            pos += len(signature)
    return bytes(out)


def program_chunks(data: bytes, info: KontaktFileInfo) -> list[bytes]:
    """Use the already parsed list and boundaries. A bare tag occurs in unrelated arrays."""
    if info.encrypted is not False or not info.slot_list_complete or info.program_list_offset is None:
        raise ValueError("No complete, readable list of instrument slots.")
    blocks = _find_dsin_chunks(data, 0x74)
    if len(blocks) != 1:
        raise ValueError("Ambiguous program container.")
    protected, payload = _unpack_dsin_74(blocks[0], decompress_payload=True)
    if protected is not False:
        raise ValueError("This container requires Kontakt's own editor.")
    result = []
    for item in info.rack_slots:
        if item.byte_offset is None or item.byte_length is None:
            raise ValueError("Missing slot boundaries.")
        offset = info.program_list_offset + item.byte_offset
        blob = payload[offset:offset + item.byte_length]
        if len(blob) != item.byte_length or len(blob) < 6 or struct.unpack_from("<HI", blob) != (0x29, len(blob)-6):
            raise ValueError("Instrument record changed.")
        result.append(blob)
    return result


def extract_unencrypted_slot_chunk(nki_bytes: bytes) -> bytes:
    """Extract a standalone `0x0029` BProgramSlot chunk from an unencrypted `.nki` or 1-slot `.nkm`."""
    chunks_74 = _find_dsin_chunks(nki_bytes, 0x74)
    if not chunks_74:
        raise ValueError("Source file has no DSIN(0x74) payload.")
    enc, raw6d = _unpack_dsin_74(chunks_74[0], decompress_payload=True)
    if enc is not False:
        raise ValueError("Cannot extract slot chunk from an NI-encrypted library file.")
    # Search for a valid 0x0029 BProgramSlot inside BMulti or standalone 0x0029
    k = raw6d.find(b"\x29\x00")
    while k >= 0:
        if k + 6 <= len(raw6d):
            ssz = struct.unpack_from("<I", raw6d, k + 2)[0]
            if 24 <= ssz <= len(raw6d) - k - 6 and b"\x36\x00" in raw6d[k + 6:k + 6 + min(ssz, 256)]:
                return raw6d[k:k + 6 + ssz]
        k = raw6d.find(b"\x29\x00", k + 1)
    raise ValueError("No unencrypted BProgramSlot (0x0029) found in source file.")


def edit_unencrypted_bmulti_slots(
    comp: bytes,
    *,
    operation: str,  # replace_slot | append_slot | remove_slot | reorder_slots
    slot_index: int | None = None,
    slot_chunk: bytes | None = None,
    new_order: list[int] | None = None,
) -> bytes:
    """Surgically edit slots inside an UNENCRYPTED (`enc=0`) Kontakt `Comp` / `.nkm` container.

    Guarantees:
    - Refuses immediately if `encrypted != False` (never touches commercial encrypted NI blobs).
    - Preserves every untouched slot byte-for-byte (e.g. replacing Slot 2 never mutates Slot 1).
    - Rebuilds exact `BProgramList (0x0037)`, `BMulti (0x0003)`, `DSIN(0x73)`, and `DSIN(0x74)` lengths.
    """
    pos = 0
    off74 = -1
    sz74 = 0
    while True:
        idx = comp.find(b"DSIN", pos)
        if idx < 0:
            break
        if idx >= 8 and struct.unpack_from("<I", comp, idx + 4)[0] == 0x74:
            cand_sz = struct.unpack_from("<Q", comp, idx - 8)[0]
            if 20 <= cand_sz <= len(comp) - (idx - 8):
                off74, sz74 = idx - 8, cand_sz
                break
        pos = idx + 4
    if off74 < 0:
        raise ValueError("No DSIN(0x74) block found in Kontakt state.")
    b74 = comp[off74:off74 + sz74]
    enc, raw6d = _unpack_dsin_74(b74, decompress_payload=True)
    if enc is not False:
        raise ValueError("Kontakt state is NI-encrypted (enc=1); binary slot surgery is disabled for safety.")

    # Locate BMulti (0x0003)
    bm_off = -1
    bm_sz = 0
    for o in range(0, min(512, len(raw6d) - 6)):
        t, sz = struct.unpack_from("<HI", raw6d, o)
        if t == 0x0003 and 24 < sz <= len(raw6d) - o - 6:
            bm_off, bm_sz = o, sz
            break
    if bm_off < 0:
        raise ValueError("BMulti (0x0003) block not found in unencrypted Kontakt state.")
    bm = raw6d[bm_off + 6:bm_off + 6 + bm_sz]

    # Locate BProgramList (0x0037)
    k37 = bm.find(b"\x37\x00")
    found_37 = False
    slot_start = 8
    s37 = 0
    while 0 <= k37 <= len(bm)-6:
        s37 = struct.unpack_from("<I", bm, k37 + 2)[0]
        if 4 <= s37 <= len(bm) - k37 - 6:
            b37 = bm[k37 + 6:k37 + 6 + s37]
            if len(b37) >= 8 and b37[8:10] == b"\x29\x00":
                slot_start = 8
                found_37 = True
                break
            if len(b37) >= 6 and b37[4:6] == b"\x29\x00":
                slot_start = 4
                found_37 = True
                break
            if len(b37) in (4, 8) and struct.unpack_from("<I", b37, 0)[0] == 0:
                slot_start = len(b37)
                found_37 = True
                break
        k37 = bm.find(b"\x37\x00", k37 + 1)
    if not found_37:
        raise ValueError("BProgramList (0x0037) not found in unencrypted BMulti.")

    b37 = bm[k37 + 6:k37 + 6 + s37]
    prefix37 = bytearray(b37[:slot_start])
    slots: list[bytes] = []
    p = slot_start
    while p + 6 <= len(b37):
        st, ssz = struct.unpack_from("<HI", b37, p)
        if st != 0x0029 or p + 6 + ssz > len(b37):
            raise ValueError("Unexpected sub-chunk inside BProgramList (0x0037).")
        slots.append(b37[p:p + 6 + ssz])
        p += 6 + ssz

    if p!=len(b37):
        raise ValueError("Unrecognized trailing slot data. Keep the original rack intact.")
    if slot_chunk is not None and (len(slot_chunk)<6 or struct.unpack_from("<I",slot_chunk,2)[0]!=len(slot_chunk)-6):
        raise ValueError("Replacement slot length mismatch.")
    if operation == "replace_slot":
        if slot_index is None or not (0 <= slot_index < len(slots)):
            raise ValueError(f"slot_index {slot_index} out of range (0..{len(slots) - 1}).")
        if not slot_chunk or slot_chunk[:2] != b"\x29\x00":
            raise ValueError("Valid 0x0029 replacement slot chunk is required.")
        slots[slot_index] = slot_chunk
    elif operation == "append_slot":
        if not slot_chunk or slot_chunk[:2] != b"\x29\x00":
            raise ValueError("Valid 0x0029 slot chunk is required to append.")
        slots.append(slot_chunk)
    elif operation == "remove_slot":
        if slot_index is None or not (0 <= slot_index < len(slots)):
            raise ValueError(f"slot_index {slot_index} out of range (0..{len(slots) - 1}).")
        slots.pop(slot_index)
    elif operation == "reorder_slots":
        if not new_order or sorted(new_order) != list(range(len(slots))):
            raise ValueError(f"new_order must be a permutation of 0..{len(slots) - 1}.")
    else:
        raise ValueError(f"Unsupported BMulti slot operation: {operation!r}.")

    # Update a contiguous mask only if the stored mask describes all parsed slots.
    if operation in ("append_slot", "remove_slot"):
        count_before = len(slots) + (1 if operation == "remove_slot" else -1)
        old_mask = int.from_bytes(prefix37, "little")
        if old_mask.bit_length() != count_before or old_mask.bit_count() != count_before:
            raise ValueError("Sparse or unknown slot allocation. Keep native routing intact.")
        if len(slots) > len(prefix37) * 8:
            raise ValueError("The native slot mask cannot represent the new assignment.")
        prefix37[:] = ((1 << len(slots)) - 1).to_bytes(len(prefix37), "little")

    new_b37 = bytes(prefix37) + b"".join(slots)
    new_bm_tail = bytearray(bm[k37 + 6 + s37:])

    if operation in ("append_slot", "remove_slot"):
        q = 0
        while q + 6 <= len(new_bm_tail):
            nt, nsz = struct.unpack_from("<HI", new_bm_tail, q)
            if nsz > len(new_bm_tail) - q - 6:
                raise ValueError("Invalid tail after program list.")
            if nt == 0x49 and nsz >= 4:
                length = struct.unpack_from("<I", new_bm_tail, q+6)[0]
                if 4 + 4 * length > nsz:
                    raise ValueError("Truncated slot order.")
                order = list(struct.unpack_from(f"<{length}I", new_bm_tail, q+10))
                if sorted(order) != list(range(len(order))):
                    raise ValueError("Unrecognized slot-order layout.")
                if length == count_before and nsz == 4 + length*4:
                    if operation == "append_slot":
                        order.append(count_before)
                    else:
                        order = [i - int(i > slot_index) for i in order if i != slot_index]
                    data = struct.pack(f"<I{len(order)}I", len(order), *order)
                    new_bm_tail[q:q+6+nsz] = struct.pack("<HI", nt, len(data)) + data
                elif len(order) < len(slots):
                    raise ValueError("No free position in the slot order.")
                break
            q += 6 + nsz

    # If reordering, update 0x0049 SlotOrder chunk inside new_bm_tail
    if operation == "reorder_slots" and new_order is not None:
        q = 0
        updated_order = False
        while q + 6 <= len(new_bm_tail):
            nt, nsz = struct.unpack_from("<HI", new_bm_tail, q)
            if nsz > len(new_bm_tail) - q - 6:
                break
            if nt == 0x0049 and nsz >= 4 + 4 * len(new_order):
                for idx_pos, slot_val in enumerate(new_order):
                    struct.pack_into("<I", new_bm_tail, q + 6 + 4 + 4 * idx_pos, slot_val)
                updated_order = True
                break
            q += 6 + nsz
        if not updated_order:
            raise ValueError("SlotOrder (0x0049) chunk not found in BMulti.")

    new_bm = bm[:k37] + struct.pack("<HI", 0x0037, len(new_b37)) + new_b37 + bytes(new_bm_tail)
    new_raw6d = raw6d[:bm_off] + struct.pack("<HI", 0x0003, len(new_bm)) + new_bm + raw6d[bm_off + 6 + bm_sz:]

    if len(new_bm) != bm_sz:
        # Recent Kontakt states place the program list inside a sized sub-record.
        # The outer serialized section and BMulti header both contain dimensions.
        shift = len(new_bm) - bm_sz
        mutable = bytearray(new_raw6d)
        bm_end = bm_off + 6 + bm_sz
        if bm_off >= 8 and raw6d[12:16] == b"hsin":
            section = struct.unpack_from("<Q", raw6d, bm_off - 8)[0]
            if bm_off + section != len(raw6d) - 16:
                raise ValueError("Unknown BMulti section size. Use the native editor.")
            struct.pack_into("<Q", mutable, bm_off - 8, section + shift)
            nested = [pos for pos in range(bm_off + 6, bm_off + 6 + k37 - 3)
                      if pos + 4 + struct.unpack_from("<I", raw6d, pos)[0] == bm_end]
            if len(nested) != 1:
                raise ValueError("Cannot isolate a single sized program section.")
            struct.pack_into("<I", mutable, nested[0], bm_end - nested[0] - 4 + shift)
        new_raw6d = _resize_containers(raw6d, bytes(mutable), bm_off, bm_end)

    return _pack_component(comp,b74,off74,sz74,new_raw6d)


def _pack_component(comp,b74,off74,sz74,new_raw6d):
    # Re-pack into DSIN(0x73) + DSIN(0x74) preserving header & tail74
    sz73 = struct.unpack_from("<Q", b74, 20)[0]
    b73 = b74[20:20 + sz73]
    tail74 = b74[20 + sz73:]
    comp_flag = b73[48]
    decoded_size, size_before = struct.unpack_from("<II", b73, 49)
    if 57 + size_before > len(b73):
        raise ValueError("Truncated program payload.")
    if comp_flag and len(new_raw6d) == decoded_size:
        encoded = _fastlz(b73[57:57+size_before],decoded_size,new_raw6d)
    elif comp_flag:
        encoded = fastlz_compress_literal(new_raw6d)
    else:
        encoded = new_raw6d
    new_b73_body = (b73[8:48] + bytes([comp_flag]) + struct.pack("<II", len(new_raw6d), len(encoded))
                    + encoded + b73[57+size_before:])
    new_b73 = struct.pack("<Q", 8 + len(new_b73_body)) + new_b73_body
    new_b74_body = b74[8:20] + new_b73 + tail74
    new_b74 = struct.pack("<Q", 8 + len(new_b74_body)) + new_b74_body

    rebuilt = comp[:off74] + new_b74 + comp[off74 + sz74:]
    return _resize_containers(comp, rebuilt, off74, off74 + sz74)


def route_programs(comp: bytes, requests: list[dict]):
    """Build a single VST3 component edit from the native capture in this operation.

    No opaque payloads, instrument replacement, output creation or fallback drop.
    Return the exact before/after values and preserve unrelated state.
    """
    from .kontakt_panel import _key
    blobs = _find_dsin_chunks(comp,0x74)
    if len(blobs)!=1:
        raise ValueError("No unique rack container.")
    block, = blobs
    offset=comp.find(block)
    protected, payload=_unpack_dsin_74(block,decompress_payload=True)
    if protected is not False or not payload:
        raise ValueError("This rack uses an opaque Kontakt state.")
    info=KontaktFileInfo(kind="component",format_valid=True,encrypted=False)
    _parse_bmulti(payload,info)
    if info.route_table_offset is None or not info.slot_list_complete:
        raise ValueError("Kontakt did not expose this rack's channel table.")
    buf = bytearray(payload)
    changes,seen = [],set()
    for spec in requests:
        slot=spec["slot"]
        hits=[item for item in info.rack_slots if (
            _key(item.instrument_name)==_key(slot) if isinstance(slot,str) else item.slot_index+1==slot)]
        if len(hits)!=1:
            raise ValueError(f"Instrument {slot!r} not uniquely identified. Use inspect(read_state=true) for the list.")
        row, = hits
        sid=row.slot_index
        before,after={},{}
        if spec.get("midi_channel") is not None:
            ch=spec["midi_channel"]
            code=0 if ch=="omni" else ch
            if type(code) is not int or not 0 <= code <= 16 or (not code and ch!="omni"):
                raise ValueError("Use a channel from 1 through 16 or omni.")
            if row.midi_channel is None:
                raise ValueError("Use Kontakt to change a port not supplied by the host.")
            before["midi_channel"],after["midi_channel"]=row.midi_channel,ch
            struct.pack_into("<H",buf,info.route_table_offset+sid*28,code)
        if spec.get("output") is not None:
            outputs = [p for p in info.main_outputs if _key(p["name"])==_key(spec["output"])]
            if row.output is None or row.output_offset is None or len(outputs)!=1:
                raise ValueError(f"Select a single existing Kontakt output for {slot!r}: "
                                 + ", ".join(p["name"] for p in info.main_outputs))
            out,=outputs
            before["output"],after["output"]=row.output,out["name"]
            struct.pack_into("<HH",buf,row.output_offset,out["ordinal"],out["channels"])
        if not after:
            raise ValueError("Specify a MIDI channel or an existing Kontakt output.")
        if any((sid,field) in seen for field in after):
            raise ValueError(f"Two requests target the same field on slot {sid+1}.")
        seen.update((sid,key) for key in after)
        changes.append(dict(slot=sid+1,title=row.instrument_name,before=before,requested=after))
    if buf==payload:
        return comp,changes
    return _pack_component(comp,block,offset,len(block),bytes(buf)),changes


# ---- Kontakt content & library verification ----------------------------------------------------------

@dataclass(frozen=True)
class KontaktContentVerdict:
    ok: bool
    status: str  # monolith_verified | loose_samples_present | embedded_or_classic | snapshot_file | multi_file | file_missing | samples_missing | monolith_incomplete | unreadable_format
    issue_kind: str | None = None
    why_not: str | None = None
    advisory: str | None = None
    library_root: str | None = None
    sample_mode: str | None = None  # monolith | loose | embedded | none
    nkx_groups: int = 0
    loose_sample_count: int = 0
    has_nicnt: bool = False
    has_nkr: bool = False
    is_classic_k4: bool = False

    def to_tuple(self) -> tuple[bool, str | None]:
        return (self.ok, self.why_not)

    def to_dict(self) -> dict[str, Any]:
        return {
            "ok": self.ok,
            "status": self.status,
            "issue_kind": self.issue_kind,
            "why_not": self.why_not,
            "advisory": self.advisory,
            "library_root": self.library_root,
            "sample_mode": self.sample_mode,
            "nkx_groups": self.nkx_groups,
            "loose_sample_count": self.loose_sample_count,
            "has_nicnt": self.has_nicnt,
            "has_nkr": self.has_nkr,
            "is_classic_k4": self.is_classic_k4,
        }


_DIR_SCAN_CACHE: dict[tuple[str, int], dict[str, Any]] = {}


def _scan_samples_dir(samples_dir: Path, *, max_depth: int = 4) -> dict[str, Any]:
    """Recursively inspect a Kontakt library's `Samples/` folder (supports nested dirs like Factory Library 2)."""
    try:
        mtime_ns = samples_dir.stat().st_mtime_ns
    except OSError:
        return {"nkx_by_dir": {}, "loose_count": 0, "empty": True}
    ckey = (os.path.normcase(str(samples_dir)), mtime_ns)
    cached = _DIR_SCAN_CACHE.get(ckey)
    if cached is not None:
        return cached

    nkx_by_dir: dict[str, dict[str, dict[int, int]]] = {}
    loose_count = 0
    stack: list[tuple[Path, int]] = [(samples_dir, 0)]
    visited = 0
    while stack and visited < 600:
        cur, depth = stack.pop()
        visited += 1
        try:
            with os.scandir(cur) as it:
                for entry in it:
                    if entry.is_dir(follow_symlinks=False):
                        if depth < max_depth:
                            stack.append((Path(entry.path), depth + 1))
                    elif entry.is_file(follow_symlinks=False):
                        low = entry.name.lower()
                        if low.endswith(".nkx"):
                            m = _NKX_PART.match(entry.name)
                            if m:
                                try:
                                    sz = entry.stat().st_size
                                except OSError:
                                    continue
                                dkey = os.path.normcase(str(cur))
                                stem = m.group(1).casefold()
                                part = int(m.group(2)) if m.group(2) is not None else 0
                                nkx_by_dir.setdefault(dkey, {}).setdefault(stem, {})[part] = sz
                        elif os.path.splitext(low)[1] in _AUDIO_SAMPLE_EXTS:
                            loose_count += 1
        except OSError:
            continue

    result = {
        "nkx_by_dir": nkx_by_dir,
        "loose_count": loose_count,
        "empty": (not nkx_by_dir and loose_count == 0),
    }
    if len(_DIR_SCAN_CACHE) > 256:
        _DIR_SCAN_CACHE.clear()
    _DIR_SCAN_CACHE[ckey] = result
    return result


def _validate_nkx_groups(nkx_by_dir: dict[str, dict[str, dict[int, int]]]) -> tuple[int, list[str]]:
    """Validate `.nkx` monolith groups (supports 0-based, 1-based, nested dirs, and single-file `*_N.nkx`)."""
    group_count = 0
    problems: list[str] = []
    for _dir, groups in nkx_by_dir.items():
        for name, parts in groups.items():
            group_count += 1
            idx = sorted(parts)
            # Single .nkx file (even if library name ends in `_2.nkx` or `_001.nkx`): check non-empty only!
            if len(idx) == 1:
                if parts[idx[0]] == 0:
                    problems.append(f"{name}: monolith file is empty (0 bytes)")
                continue
            # Multi-part split: allow contiguous 0-based (0..k) OR 1-based (1..k)
            start = idx[0]
            if start not in (0, 1) or idx != list(range(start, start + len(idx))):
                problems.append(f"{name}: split parts {idx} have a missing volume (expected contiguous from {start if start in (0, 1) else '0 or 1'})")
                continue
            if parts[idx[-1]] == 0:
                problems.append(f"{name}: final split part _{idx[-1]} is empty (0 bytes)")
                continue
            non_last = [parts[i] for i in idx[:-1]]
            max_nl = max(non_last)
            min_nl = min(non_last)
            if max_nl == 0:
                problems.append(f"{name}: split part is empty (0 bytes)")
            elif min_nl < 0.90 * max_nl or parts[idx[-1]] > 1.05 * max_nl:
                problems.append(f"{name}: split parts have uneven sizes (possible truncated download)")
    return group_count, problems


def _find_library_root(p: Path) -> tuple[Path | None, Path | None, bool, bool]:
    """Locate (library_root, samples_dir, has_nicnt, has_nkr) for a Kontakt file."""
    # 1. Standard `<library>/Instruments/...`
    inst_root = next((a.parent for a in p.parents if a.name.casefold() == "instruments"), None)
    candidates: list[Path] = []
    if inst_root is not None:
        candidates.append(inst_root)
    # 2. Ancestors up to 3 levels up (handles non-standard layouts like `<lib>/Patches/Foo.nki` + `<lib>/Samples/`)
    for anc in list(p.parents)[:4]:
        if anc not in candidates:
            candidates.append(anc)

    best_root: Path | None = inst_root
    best_samples: Path | None = None
    has_nicnt = False
    has_nkr = False
    for cand in candidates:
        try:
            entries = list(os.scandir(cand))
        except OSError:
            continue
        c_samples = next((Path(e.path) for e in entries if e.is_dir(follow_symlinks=False) and e.name.casefold() == "samples"), None)
        c_nicnt = any(e.is_file(follow_symlinks=False) and e.name.lower().endswith(".nicnt") for e in entries)
        c_nkr = any(e.is_file(follow_symlinks=False) and e.name.lower().endswith(".nkr") for e in entries)
        if c_samples is not None:
            return cand, c_samples, c_nicnt, c_nkr
        if (c_nicnt or c_nkr) and best_root is None:
            best_root, has_nicnt, has_nkr = cand, c_nicnt, c_nkr
    return best_root, best_samples, has_nicnt, has_nkr


def check_kontakt_content(path: str | os.PathLike) -> KontaktContentVerdict:
    """Verify whether a Kontakt `.nki`, `.nksn`, or `.nkm` is ready to load without directory-heuristic false blocks.

    Separates directory guesswork from actual missing content:
    - File missing on disk -> `ok=False`, `issue_kind='file_missing'`
    - Corrupt/0-byte/non-Kontakt header -> `ok=False`, `issue_kind='unreadable_format'`
    - Multi-part `.nkx` with missing volume or 0-byte/truncated part -> `ok=False`, `issue_kind='monolith_incomplete'`
    - Library has no `Samples/` (or empty `Samples/`) and `.nki` is not a classic K4 or embedded monolith -> `ok=False`, `issue_kind='samples_missing'`
    - Complete monolith (0-based, 1-based, nested `Samples/**/*.nkx`, or single `*_N.nkx`) -> `ok=True`, `status='monolith_verified'`
    - Loose samples present in `Samples/**` -> `ok=True`, `status='loose_samples_present'` (runtime `Content Missing` dialog still pauses cleanly as `needs_user` if a sample was relocated)
    - Classic K4 standalone or large embedded `.nki` -> `ok=True`, `status='embedded_or_classic'`
    """
    p = Path(path)
    ext = p.suffix.lower()
    if not p.is_file():
        return KontaktContentVerdict(
            ok=False,
            status="file_missing",
            issue_kind="file_missing",
            why_not=f"Kontakt file does not exist on disk: {p}",
        )
    try:
        st = p.stat()
        with p.open("rb") as fh:
            head = fh.read(256)
    except OSError as exc:
        return KontaktContentVerdict(
            ok=False,
            status="unreadable_format",
            issue_kind="unreadable_format",
            why_not=f"Cannot read Kontakt file {p.name!r}: {exc}",
        )

    if st.st_size < 16:
        return KontaktContentVerdict(
            ok=False,
            status="unreadable_format",
            issue_kind="unreadable_format",
            why_not=f"Kontakt file {p.name!r} is empty or truncated ({st.st_size} bytes).",
        )

    is_k4 = head[:4] in _K4_MAGICS
    is_ni = (b"hsin" in head) or (b"DSIN" in head) or (b"4KIN" in head)
    if not is_k4 and not is_ni:
        return KontaktContentVerdict(
            ok=False,
            status="unreadable_format",
            issue_kind="unreadable_format",
            why_not=f"{p.name!r} does not have a valid Kontakt header (expected NI/DSIN or classic K4).",
        )

    if ext == ".nksn":
        return KontaktContentVerdict(
            ok=True,
            status="snapshot_file",
            sample_mode="none",
            advisory="Snapshot (.nksn) applies parameters to its matching parent Instrument (.nki).",
        )

    if ext == ".nkm":
        root, samples_dir, has_nicnt, has_nkr = _find_library_root(p)
        return KontaktContentVerdict(
            ok=True,
            status="multi_file",
            library_root=str(root) if root else None,
            sample_mode="monolith" if samples_dir else "none",
            has_nicnt=has_nicnt,
            has_nkr=has_nkr,
            advisory="Multi (.nkm) loads a full Rack; specify replace_multi or append when the Rack is occupied.",
        )

    # .nki validation
    root, samples_dir, has_nicnt, has_nkr = _find_library_root(p)
    if samples_dir is not None:
        scan = _scan_samples_dir(samples_dir)
        nkx_by_dir = scan["nkx_by_dir"]
        loose_count = scan["loose_count"]
        if nkx_by_dir:
            gcount, problems = _validate_nkx_groups(nkx_by_dir)
            if problems:
                return KontaktContentVerdict(
                    ok=False,
                    status="monolith_incomplete",
                    issue_kind="monolith_incomplete",
                    why_not=(
                        "This Kontakt library's sample monolith is incomplete ("
                        + "; ".join(problems)[:220]
                        + "); re-download or relocate the missing .nkx volume before loading."
                    ),
                    library_root=str(root) if root else None,
                    sample_mode="monolith",
                    nkx_groups=gcount,
                    loose_sample_count=loose_count,
                    has_nicnt=has_nicnt,
                    has_nkr=has_nkr,
                    is_classic_k4=is_k4,
                )
            return KontaktContentVerdict(
                ok=True,
                status="monolith_verified",
                library_root=str(root) if root else None,
                sample_mode="monolith",
                nkx_groups=gcount,
                loose_sample_count=loose_count,
                has_nicnt=has_nicnt,
                has_nkr=has_nkr,
                is_classic_k4=is_k4,
            )
        if loose_count > 0:
            return KontaktContentVerdict(
                ok=True,
                status="loose_samples_present",
                advisory=(
                    f"Library uses loose audio samples ({loose_count} sample files found under Samples/). "
                    "If Kontakt opens a 'Content Missing' dialog for any relocated file, loading will pause as needs_user."
                ),
                library_root=str(root) if root else None,
                sample_mode="loose",
                loose_sample_count=loose_count,
                has_nicnt=has_nicnt,
                has_nkr=has_nkr,
                is_classic_k4=is_k4,
            )
        # Samples/ folder exists but is completely empty!
        if not is_k4 and st.st_size < 512 * 1024:
            return KontaktContentVerdict(
                ok=False,
                status="samples_missing",
                issue_kind="samples_missing",
                why_not=(
                    f"This Kontakt library's Samples folder ({samples_dir}) contains no .nkx monoliths or audio samples; "
                    "Kontakt would stop with a 'Content Missing' dialog."
                ),
                library_root=str(root) if root else None,
                sample_mode="none",
                has_nicnt=has_nicnt,
                has_nkr=has_nkr,
                is_classic_k4=is_k4,
            )

    # No Samples/ folder found nearby: check if standalone classic K4 or embedded monolith (.nki >= 512 KB)
    if is_k4 or st.st_size >= 512 * 1024:
        return KontaktContentVerdict(
            ok=True,
            status="embedded_or_classic",
            advisory=(
                "Standalone/classic Kontakt .nki without a sibling Samples folder; if external samples are referenced "
                "and missing, Kontakt's 'Content Missing' dialog will pause cleanly as needs_user."
            ),
            library_root=str(root) if root else None,
            sample_mode="embedded",
            has_nicnt=has_nicnt,
            has_nkr=has_nkr,
            is_classic_k4=is_k4,
        )

    return KontaktContentVerdict(
        ok=False,
        status="samples_missing",
        issue_kind="samples_missing",
        why_not=(
            f"No sample content (.nkx or loose audio files) was found near {p.name!r} and the .nki is too small "
            f"({st.st_size} bytes) to contain embedded samples; Kontakt would ask for missing content."
        ),
        library_root=str(root) if root else None,
        sample_mode="none",
        has_nicnt=has_nicnt,
        has_nkr=has_nkr,
        is_classic_k4=is_k4,
    )


def clear_content_cache() -> None:
    """Clear directory scan cache (useful for tests or after disk changes)."""
    _DIR_SCAN_CACHE.clear()
