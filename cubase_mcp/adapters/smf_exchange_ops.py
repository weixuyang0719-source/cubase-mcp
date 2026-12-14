"""Offline Standard MIDI File (SMF) inspection and Type 1 <-> Type 0 lossless exchange.

Integrates Astra's verified RE-P0-10.2 standalone SMF exchange contract:
- Strict MThd / MTrk / final End-Of-Track structural validation (no SMPTE, no Type 2).
- Type 1 split requires an explicit meta-only conductor track (track 0); global timing/marker
  meta events outside track 0 are rejected rather than silently reassigned.
- Type 1 bundle accepts an explicit meta-only Type 0 conductor + 1..65534 Type 0 parts,
  converting mixed PPQs via exact integer LCM (<= 32767) with zero tick rounding.
- All writes are exclusive-create (`xb`) and verified by full round-trip + readback SHA-256.
- File-layer only: never mutates a Cubase project directly (`host_state: "not_submitted"`).
"""

from __future__ import annotations

from hashlib import sha256
import io
import json
import math
from pathlib import Path
import struct
from typing import Any

GLOBAL_META_TYPES = frozenset(
    ("set_tempo", "time_signature", "key_signature", "smpte_offset", "marker", "cue_marker")
)


def _require_mido():
    try:
        import mido  # type: ignore[import-untyped]
    except ImportError as exc:
        raise RuntimeError(
            "The 'mido' package is required for SMF exchange operations. Install it with: pip install mido"
        ) from exc
    return mido


def _digest(data: bytes) -> str:
    return sha256(data).hexdigest()


def validate_smf_structure(data: bytes) -> tuple[int, int, int]:
    """Validate strict SMF Type 0/1 PPQ framing and final End-Of-Track on every MTrk."""
    if len(data) < 14 or data[:4] != b"MThd":
        raise ValueError("Not a Standard MIDI File (missing MThd header).")
    size, fmt, count, ppq = struct.unpack_from(">IHHH", data, 4)
    if (
        size != 6
        or fmt not in (0, 1)
        or count < 1
        or (fmt == 0 and count != 1)
        or not 1 <= ppq <= 32767
    ):
        raise ValueError("Only strict Type 0/1 PPQ headers (1..32767) are accepted; SMPTE and Type 2 are unsupported.")
    off = 14
    for idx in range(count):
        if off + 8 > len(data) or data[off : off + 4] != b"MTrk":
            raise ValueError(f"Missing MTrk chunk {idx}.")
        nbytes = struct.unpack_from(">I", data, off + 4)[0]
        end = off + 8 + nbytes
        if end > len(data) or nbytes < 4 or data[end - 3 : end] != b"\xff\x2f\x00":
            raise ValueError(f"Track {idx} has missing or invalid final End Of Track.")
        off = end
    if off != len(data):
        raise ValueError("Trailing bytes after final MTrk or header track count mismatch.")
    return fmt, count, ppq


def _read_smf(path: str | Path) -> tuple[Any, str]:
    mido = _require_mido()
    p = Path(path)
    if p.suffix.lower() in (".wav", ".wave", ".aif", ".aiff", ".mp3", ".flac"):
        raise ValueError(f"{p.name} is an audio file, not a Standard MIDI File (.mid). "
                         "Import audio with audio_import(track=<Audio track>, media_id=... or source_path=...).")
    if p.is_dir():
        # Blind r27: a folder was passed; use its only .mid file, or list the choices.
        from .wav_verify_ops import single_file_in_folder
        found = single_file_in_folder(p, (".mid", ".midi", ".smf"))
        if found is None:
            raise ValueError(f"{str(p)!r} is a folder with no .mid files directly inside it (or one level below). "
                             "Pass the full path of one Standard MIDI File (.mid).")
        p = found
    if not p.is_file():
        raise ValueError(f"MIDI file does not exist: {p}")
    data = p.read_bytes()
    fmt, count, ppq = validate_smf_structure(data)
    midi = mido.MidiFile(file=io.BytesIO(data), clip=False)
    if len(midi.tracks) != count or midi.ticks_per_beat != ppq or midi.type != fmt:
        raise ValueError("SMF header conflicts with decoded tracks.")
    for tr in midi.tracks:
        if sum(x.type == "end_of_track" for x in tr) != 1 or tr[-1].type != "end_of_track":
            raise ValueError("Invalid End Of Track placement inside decoded MIDI track.")
    return midi, _digest(data)


def _rows(track: Any):
    tick = 0
    for msg in track:
        tick += msg.time
        yield tick, msg


def _canonical(track: Any, *, include_eot: bool = True) -> list[tuple[int, Any]]:
    return [(tick, msg.copy(time=0)) for tick, msg in _rows(track) if include_eot or msg.type != "end_of_track"]


def _encode_smf(mid: Any) -> bytes:
    mido = _require_mido()
    buf = io.BytesIO()
    mid.save(file=buf)
    data = buf.getvalue()
    validate_smf_structure(data)
    rt = mido.MidiFile(file=io.BytesIO(data), clip=False)
    if (rt.type, rt.ticks_per_beat, len(rt.tracks)) != (mid.type, mid.ticks_per_beat, len(mid.tracks)):
        raise ValueError("Encoded MIDI header failed round-trip check.")
    if any(_canonical(a) != _canonical(b) for a, b in zip(mid.tracks, rt.tracks)):
        raise ValueError("Encoded MIDI events failed round-trip check.")
    return data


def _save_new(path: str | Path, data: bytes) -> dict[str, Any]:
    p = Path(path)
    try:
        with p.open("xb") as f:
            f.write(data)
    except FileExistsError as exc:
        raise ValueError(f"Output path already exists (overwrite refused): {p}") from exc
    seen = p.read_bytes()
    if seen != data:
        raise OSError(f"Output bytes changed on write/read verification: {p}")
    return {"name": p.name, "path": str(p.resolve()), "sha256": _digest(seen), "bytes": len(seen)}


def _target_ppq(ticks: list[int]) -> int:
    result = math.lcm(*ticks)
    if result > 32767:
        raise ValueError(f"Cannot retain exact tick positions in a legal PPQ (LCM={result} > 32767); no rounding.")
    return result


def _convert_track(track: Any, old_ppq: int, new_ppq: int) -> Any:
    mido = _require_mido()
    if new_ppq % old_ppq != 0:
        raise ValueError("PPQ rescale would round event positions.")
    factor = new_ppq // old_ppq
    return mido.MidiTrack([msg.copy(time=msg.time * factor) for msg in track])


def _encode_type0(track: Any, ppq: int) -> bytes:
    mido = _require_mido()
    m = mido.MidiFile(type=0, ticks_per_beat=ppq)
    m.tracks.append(track)
    return _encode_smf(m)


def inspect_smf_file(source: str | Path) -> dict[str, Any]:
    """Read-only structural and musical summary of a strict Type 0 or Type 1 Standard MIDI File."""
    midi, file_sha = _read_smf(source)
    p = Path(source).resolve()
    tracks_out: list[dict[str, Any]] = []
    for idx, tr in enumerate(midi.tracks):
        abs_rows = list(_rows(tr))
        eot_tick = abs_rows[-1][0] if abs_rows else 0
        channels = sorted({msg.channel + 1 for _, msg in abs_rows if hasattr(msg, "channel")})
        note_on_count = sum(1 for _, msg in abs_rows if msg.type == "note_on" and msg.velocity > 0)
        cc_count = sum(1 for _, msg in abs_rows if msg.type == "control_change")
        global_metas = sorted({msg.type for _, msg in abs_rows if msg.is_meta and msg.type in GLOBAL_META_TYPES})
        meta_only = all(msg.is_meta for _, msg in abs_rows)
        tracks_out.append(
            {
                "track_index": idx,
                "track_name": tr.name,
                "meta_only": meta_only,
                "channels_1based": channels,
                "note_on_count": note_on_count,
                "cc_count": cc_count,
                "event_count": len(abs_rows),
                "global_meta_types": global_metas,
                "end_of_track_tick": eot_tick,
            }
        )
    return {
        "schema": "offline-smf-inspect-v1",
        "path": str(p),
        "sha256": file_sha,
        "smf_type": midi.type,
        "ppq": midi.ticks_per_beat,
        "track_count": len(midi.tracks),
        "tracks": tracks_out,
        "host_state": "not_submitted",
    }


def split_type1_smf(source: str | Path, target_dir: str | Path) -> dict[str, Any]:
    """Split a strict Type 1 SMF (explicit meta-only conductor + music tracks) into Type 0 files + manifest.json."""
    midi, ident = _read_smf(source)
    if midi.type != 1 or len(midi.tracks) < 2:
        raise ValueError("split requires a Type 1 SMF with a dedicated conductor track plus at least one music track.")
    conductor = midi.tracks[0]
    if any(not x.is_meta for x in conductor):
        raise ValueError("Track 0 is not a dedicated meta-only conductor track.")
    for track in midi.tracks[1:]:
        if any(x.type in GLOBAL_META_TYPES for x in track):
            raise ValueError("Global timing/marker meta events found outside conductor track 0; no authority guessed.")

    todo: list[tuple[str, bytes, dict[str, Any] | None]] = [("conductor.mid", _encode_type0(conductor, midi.ticks_per_beat), None)]
    for j, tr in enumerate(midi.tracks[1:], 1):
        info = {
            "source_index": j,
            "track_name": tr.name,
            "channels_1based": sorted({x.channel + 1 for x in tr if hasattr(x, "channel")}),
            "end_of_track_tick": _canonical(tr)[-1][0],
        }
        todo.append((f"part-{j:03d}.mid", _encode_type0(tr, midi.ticks_per_beat), info))

    # Validate everything in memory before creating target_dir (refuse pre-existing directory).
    d = Path(target_dir)
    try:
        d.mkdir(parents=False, exist_ok=False)
    except FileExistsError as exc:
        raise ValueError(f"Output directory already exists (must be a new folder): {d}") from exc
    except FileNotFoundError as exc:
        raise ValueError(f"Parent directory does not exist for target_dir: {d}") from exc

    report: dict[str, Any] = {
        "schema": "offline-smf-fanout-v1",
        "source_path": str(Path(source).resolve()),
        "source_sha256": ident,
        "output_dir": str(d.resolve()),
        "ppq": midi.ticks_per_beat,
        "conductor": None,
        "parts": [],
        "host_state": "not_submitted",
    }
    for name, data, info in todo:
        written = _save_new(d / name, data)
        if info is None:
            report["conductor"] = written
        else:
            report["parts"].append({**info, **written})
    _save_new(d / "manifest.json", (json.dumps(report, ensure_ascii=False, indent=2) + "\n").encode("utf-8"))
    return report


def bundle_type1_smf(conductor: str | Path, parts: list[str | Path], dest: str | Path) -> dict[str, Any]:
    """Bundle an explicit meta-only Type 0 conductor and 1..65534 Type 0 part files into one lossless Type 1 SMF."""
    mido = _require_mido()
    c_mid, c_sha = _read_smf(conductor)
    if c_mid.type != 0 or any(not x.is_meta for x in c_mid.tracks[0]):
        raise ValueError("conductor must be a single Type 0 meta-only MIDI file.")
    if not parts or len(parts) > 65534:
        raise ValueError("Provide between 1 and 65534 Type 0 part files.")
    read_parts = [_read_smf(p) for p in parts]
    if any(m.type != 0 or any(x.type in GLOBAL_META_TYPES for x in m.tracks[0]) for m, _ in read_parts):
        raise ValueError("Each part must be Type 0 and must not define global timing/marker meta events.")

    ppq = _target_ppq([c_mid.ticks_per_beat] + [m.ticks_per_beat for m, _ in read_parts])
    out = mido.MidiFile(type=1, ticks_per_beat=ppq)
    out.tracks.append(_convert_track(c_mid.tracks[0], c_mid.ticks_per_beat, ppq))
    out.tracks.extend(_convert_track(m.tracks[0], m.ticks_per_beat, ppq) for m, _ in read_parts)
    data = _encode_smf(out)
    written = _save_new(dest, data)
    return {
        "schema": "offline-smf-type1-bundle-v1",
        "conductor_sha256": c_sha,
        "parts_sha256": [s for _, s in read_parts],
        "output": written,
        "ppq": ppq,
        "tracks": len(out.tracks),
        "host_state": "not_submitted",
    }
