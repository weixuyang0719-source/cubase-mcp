"""Headless same-rate WAV import into Pool + explicit Audio track placement (Ticket 3, 6638+ bridge).

Wraps:
- `import_wav_to_track_headless` (JUNK-safe PCM16/24 preflight -> direct Pool attach -> explicit MAudioTrackEvent Add)
- `retain_wav_import` / `undo_wav_import` / `reconcile_wav_import`
"""

from __future__ import annotations

from collections.abc import Callable
import math
from pathlib import Path
import re
from typing import TYPE_CHECKING, Any

from ..core import transaction as txn
from ..core.mailbox import BridgeError, MailboxSession

if TYPE_CHECKING:
    from ..core.host import Project

_HEX_REF = re.compile(r"[1-9a-f][0-9a-f]{0,15}")


def supports_headless_wav_import(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in ("import_wav_to_track_headless", "retain_wav_import", "undo_wav_import", "reconcile_wav_import")
    )


def _plain_seconds(value: float) -> str:
    if type(value) not in (int, float) or not math.isfinite(float(value)) or not 0.0 <= float(value) <= 1_000_000.0:
        raise ValueError("position_seconds must be a finite number in 0..1000000.")
    text = f"{float(value):.9f}".rstrip("0").rstrip(".")
    return text if text else "0"


_FILE_ATTRIBUTE_REPARSE_POINT = 0x400


def preflight_wav_source(path: str) -> dict[str, Any]:
    """Check, before any native write, what the bridge's neon_riff::read_pcm + Input::open will demand.

    Mirrors riff_pcm_preflight.hpp (complete RIFF, exactly one 16-byte PCM fmt chunk, 16/24-bit, consistent
    block_align/byte_rate, non-empty aligned data, zero pad bytes) plus a regular, non-reparse file on a local
    fixed drive and at most two channels. Raises ValueError with a recovery hint; never contacts Cubase.
    Stage E r3: a mistyped path reached the native import and came back as an opaque refused write."""
    import os
    import stat
    import struct

    hint = "Use the media_id from media_search, or the exact absolute path it reports."
    p = Path(path)
    if path.startswith("\\\\") or len(p.drive) != 2:
        raise ValueError(f"WAV source must be on a local drive letter path, got {path!r}. {hint}")
    try:
        info = os.lstat(p)
    except FileNotFoundError:
        parent = p.parent
        nearby = []
        if parent.is_dir():
            nearby = sorted(c.name for c in parent.iterdir() if c.suffix.lower() == ".wav")[:6]
        where = f" WAV files in that folder: {nearby}." if nearby else " Its folder has no WAV files or does not exist."
        raise ValueError(f"WAV source does not exist: {path}.{where} {hint}") from None
    if not stat.S_ISREG(info.st_mode) or getattr(info, "st_file_attributes", 0) & _FILE_ATTRIBUTE_REPARSE_POINT:
        raise ValueError(f"WAV source must be a regular file, not a link/reparse point or folder: {path}.")
    size = info.st_size

    def fail(why: str) -> None:
        raise ValueError(f"WAV source {path} is not importable headlessly: {why}. Cubase's headless import needs "
                         "a complete RIFF/WAVE PCM 16- or 24-bit mono/stereo file; convert it first or pick another.")

    with p.open("rb") as stream:
        def read(at: int, n: int) -> bytes:
            stream.seek(at)
            data = stream.read(n)
            if len(data) != n:
                fail("truncated file")
            return data

        if size < 44:
            fail("file shorter than a WAV header")
        riff = read(0, 12)
        if riff[:4] != b"RIFF" or riff[8:12] != b"WAVE":
            fail("not a RIFF/WAVE file")
        if struct.unpack_from("<I", riff, 4)[0] + 8 != size:
            fail("RIFF length does not match the file size (truncated or trailing bytes)")
        fmt = data = None
        pos = 12
        while pos < size:
            if size - pos < 8:
                fail("truncated chunk header")
            tag, length = struct.unpack("<4sI", read(pos, 8))
            body, padded = pos + 8, length + (length & 1)
            if padded > size - body:
                fail("chunk runs past the end of the file")
            if length & 1 and read(body + length, 1) != b"\x00":
                fail("non-zero chunk pad byte")
            if tag == b"fmt ":
                if fmt is not None or length != 16:
                    fail("duplicate or non-16-byte fmt chunk (WAVE_FORMAT_EXTENSIBLE is not accepted)")
                fmt = struct.unpack("<HHIIHH", read(body, 16))
                code, channels, rate, byte_rate, align, bits = fmt
                if code != 1:
                    fail(f"format code {code} is not integer PCM")
                if bits not in (16, 24):
                    fail(f"{bits}-bit samples (only 16 or 24 bit)")
                if not channels or not rate or channels * (bits // 8) != align or rate * align != byte_rate:
                    fail("inconsistent channels/sample_rate/block_align/byte_rate")
            elif tag == b"data":
                if fmt is None or data is not None or not length or length % fmt[4]:
                    fail("data chunk missing fmt first, duplicated, empty or not frame-aligned")
                data = length
            pos = body + padded
        if fmt is None or data is None:
            fail("missing fmt or data chunk")
    if fmt[1] > 2:
        fail(f"{fmt[1]} channels (mono or stereo only)")
    return {"channels": fmt[1], "sample_rate": fmt[2], "bits_per_sample": fmt[5], "frames": data // fmt[4]}


def _validate_wav_path(path: str) -> str:
    if not isinstance(path, str) or not path.strip():
        raise ValueError("Provide an absolute local .wav path.")
    cleaned = path.strip().replace("/", "\\")
    if not cleaned.lower().endswith(".wav"):
        raise ValueError("Headless WAV import requires a .wav path.")
    p = Path(cleaned)
    if not p.is_absolute() or any(part in (".", "..") for part in p.parts):
        raise ValueError("Provide a normalized absolute local .wav path.")
    return cleaned


def import_wav_headless(
    session: MailboxSession,
    project: Project,
    source_path: str,
    track_ref: str,
    position_seconds: float,
    *,
    copy_to_project_audio: bool = False,
    convert_sample_rate: bool = False,
    convert_bit_depth: bool = False,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Import a same-rate PCM16/24 WAV (including JUNK-first WAVs) onto an explicit Audio track with zero dialogs."""
    cleaned = _validate_wav_path(source_path)
    header = preflight_wav_source(cleaned)
    if not isinstance(track_ref, str) or _HEX_REF.fullmatch(track_ref) is None:
        raise ValueError(f"Invalid Audio track_ref: {track_ref!r}.")
    sec_str = _plain_seconds(position_seconds)
    path_hex = cleaned.encode("utf-8").hex()
    wire = (
        f"import_wav_to_track_headless:{project.wire}"
        f":source_path_utf8_hex={path_hex}"
        f":track_ref={track_ref}"
        f":position_seconds={sec_str}"
        f":copy_to_project_audio={1 if copy_to_project_audio else 0}"
        f":convert_sample_rate={1 if convert_sample_rate else 0}"
        f":convert_bit_depth={1 if convert_bit_depth else 0}"
    )

    result: dict[str, Any] = {
        "source_path": cleaned,
        "track_ref": track_ref,
        "status": "incomplete",
        "headless": True,
        "native_dialog_invoked": False,
        "file_deleted": False,
    }
    pre = None
    retain_ref = lambda f: f"retain_wav_import:{project.wire}:receipt_id={f('receipt_id')}"  # noqa: E731
    try:
        reply, pre = txn.write_with_retain(session, wire, retain_ref, checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc),
                      outcome=exc.outcome, result_unknown=exc.outcome == "unknown")
        if exc.pending_batch:
            result["pending_batch"] = exc.pending_batch
        return result

    result["request_id"] = str(reply["id"])
    for field in ("submitted", "pool_attachment_attempted", "effect_verified"):
        if field in reply:
            result[field] = reply[field]
    if txn.outcome_unknown(reply):
        result.update(result_unknown=True, automatic_retry_allowed=False)
    if isinstance(reply.get("import_timing"), dict):
        result["import_timing"] = reply["import_timing"]
    receipt_id = reply.get("receipt_id")
    count = reply.get("source_channels")
    confirmed = type(count) is int and count > 0
    result["source_channels"] = count if confirmed else (header or {}).get("channels")
    result["source_channels_from"] = ("pool" if confirmed else
                                      "wav_header" if result["source_channels"] else "unknown")
    for key in (
        "pool_clip_state",
        "dest_audio_path",
        "sample_rate",
        "bit_depth",
        "event_ref",
        "start_seconds",
        "end_seconds",
        "receipt_id",
        "project_audio_copy_created",
        "native_history_owned",
        "pool_clip_retained",
        "recovery_kind",
    ):
        result[key] = reply.get(key)
    if isinstance(reply.get("event_ref"), str):
        result["event_id"] = f"{project.id}.{reply['event_ref']}"

    if reply.get("ok") is not True or reply.get("effect_verified") is not True or type(receipt_id) is not int or receipt_id <= 0:
        if isinstance(pre, txn.LazyReply) and pre.pending:
            session.discard("not_sent_wav_import_was_not_verified")
        result["error"] = reply.get("error") or "Cubase did not verify headless WAV import."
        if type(receipt_id) is int and receipt_id > 0:
            reconcile = f"reconcile_wav_import:{project.wire}:receipt_id={receipt_id}"
            result["reconcile_operation"] = reconcile
            if reply.get("submitted") is False and reply.get("pool_attachment_attempted") is False:
                # Nothing reached the timeline or the Pool (live 88320ebe: a pre-submit refusal left
                # this receipt pending and blocked every later write). The native reconcile only
                # releases a receipt whose history and timeline still equal the pre-import state.
                try:
                    settled = session.call(reconcile, writes=True)
                except BridgeError as exc:
                    result["reconcile_error"] = str(exc)
                else:
                    result["reconcile_request_id"] = str(settled.get("id"))
                    result["receipt_released"] = settled.get("ok") is True and settled.get("receipt_released") is True
                    result["recovery_kind"] = settled.get("recovery_kind")
                    if result["receipt_released"]:
                        result.pop("reconcile_operation")
        return result

    try:
        kept = txn.retain_now(session, pre, f"retain_wav_import:{project.wire}:receipt_id={receipt_id}")
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            reconcile_operation=f"reconcile_wav_import:{project.wire}:receipt_id={receipt_id}",
            error=f"WAV imported (request {result['request_id']}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if isinstance(kept.get("import_timing"), dict):
        result["retain_timing"] = kept["import_timing"]
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["reconcile_operation"] = f"reconcile_wav_import:{project.wire}:receipt_id={receipt_id}"
        result["error"] = kept.get("error") or "WAV imported, but receipt was not released."
        return result
    result["status"] = "imported"
    return result


def undo_wav_import_native(
    session: MailboxSession,
    project: Project,
    receipt_id: int,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Undo the timeline audio event of an owned Ticket 3 WAV import (Pool clip & WAV on disk stay intact)."""
    if type(receipt_id) is not int or receipt_id <= 0:
        raise ValueError("receipt_id must be a positive integer.")
    reply = session.call(f"undo_wav_import:{project.wire}:receipt_id={receipt_id}", writes=True, checkpoint=checkpoint)
    ok = reply.get("ok") is True and reply.get("timeline_event_undone") is True and reply.get("receipt_released") is True
    return {
        "status": "undone" if ok else "incomplete",
        "request_id": str(reply["id"]),
        "receipt_id": receipt_id,
        "timeline_event_undone": bool(reply.get("timeline_event_undone")),
        "pool_clip_retained": bool(reply.get("pool_clip_retained")),
        "file_deleted": bool(reply.get("file_deleted")),
        "recovery_kind": reply.get("recovery_kind"),
        "error": reply.get("error"),
    }
