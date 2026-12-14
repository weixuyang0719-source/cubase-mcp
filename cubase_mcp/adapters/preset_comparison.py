"""Byte evidence for an unchanged VST3 component. Does not perform any writes."""
from __future__ import annotations

from datetime import date
from hashlib import sha256
from pathlib import Path
import re
import struct

from ..core.state_snapshot import parse_state_archive, parse_vstpreset


# Look for an explicitly named, quoted ISO date value. A date-like byte sequence
# in a binary payload, preset name or parameter value is not sufficient.
_DATE = re.compile(
    rb'''(?<![a-zA-Z0-9_.:-])(["']?)(?P<field>(?:(?:save|saved|creation|created|modified|modification|serialization)[_ -]?)?date)\1'''
    rb'''[ \t]*[:=][ \t]*(["'])(?P<value>[0-9]{4}-[0-9]{2}-[0-9]{2})\3''', re.IGNORECASE)


def _xftp_date(component: bytes, first: int) -> tuple[int, date] | None:
    """Pianoteq XFTP body begins with two LE length-prefixed strings."""
    offset = component.find(b"XFTP", max(0, first - 21), first)
    if offset < 0 or offset + 26 > len(component):
        return None
    size, length = struct.unpack_from("<II", component, offset + 4)
    start = offset + 12
    end = start + 10
    name_len, = struct.unpack_from("<I", component, end)
    if (length != 10 or offset + 8 + size > len(component) or 18 + name_len > size
            or not re.fullmatch(rb"Pianoteq [0-9][ -~]*", component[end + 4:end + 4 + name_len])
            or not re.fullmatch(rb"[0-9]{4}/[0-9]{2}/[0-9]{2}", component[start:end])):
        return None
    try:
        return start, date.fromisoformat(component[start:end].decode("ascii").replace("/", "-"))
    except ValueError:
        return None


def _differences(target: bytes, observed: bytes) -> dict:
    result = dict(preset_bytes=len(target), observed_bytes=len(observed),
                  target_component_sha256=sha256(target).hexdigest())
    if len(target) != len(observed):
        return dict(result, difference="different_lengths")
    count = 0
    first = last = None
    # Skip identical blocks without creating a list of potentially millions of differences.
    for offset in range(0, len(target), 65536):
        a = target[offset:offset + 65536]
        b = observed[offset:offset + 65536]
        if a == b:
            continue
        if first is None:
            first = offset + next(i for i, pair in enumerate(zip(a, b)) if pair[0] != pair[1])
        last = offset + len(a) - 1 - next(i for i, pair in enumerate(zip(reversed(a), reversed(b)))
                                          if pair[0] != pair[1])
        count += sum(x != y for x, y in zip(a, b))
    if first is None:
        return dict(result, difference="identical", differing_bytes=0)
    result.update(difference="unclassified", differing_bytes=count, first_byte_offset=first, last_byte_offset=last)
    if last - first >= 10:
        return result
    for match in _DATE.finditer(target, max(0, first - 80), first + 12):
        start, end = match.span("value")
        if start <= first and last < end:
            try:
                left = date.fromisoformat(target[start:end].decode("ascii"))
                right = date.fromisoformat(observed[start:end].decode("ascii"))
            except ValueError:
                continue
            if right.isoformat().encode("ascii") != observed[start:end]:
                continue
            result.update(difference="within_one_labeled_date", field=match["field"].decode("ascii"),
                          preset_date=left.isoformat(), observed_date=right.isoformat(),
                          date_offset=start, day_delta=(right - left).days)
            break
    return result


def unchanged_component_evidence(path: Path, file_sha: str, archive_dir: Path, receipt: int, applied: dict) -> dict:
    """Compare target Comp against bytes bound to this apply receipt and both reported hashes."""
    try:
        count = applied.get("archive_transition_count")
        # IPSTv1 transition 0 is the capture. Current builds also identify the
        # final applied frame. Do not guess the latest transition by directory order.
        if count is not None and (type(count) is not int or count < 2):
            return dict(status="unavailable", reason="invalid_archive_transition_count")
        seq = count - 1 if count is not None else 0
        data = (archive_dir / f"state-{receipt}-{seq}.bin").read_bytes()
        archive = parse_state_archive(data)
        if (archive.receipt != receipt or archive.phase != (2 if seq else 0)
                or not archive.original.complete or not archive.expected.complete):
            return dict(status="unavailable", reason="archive_receipt_or_phase_mismatch")
        if seq:
            # Fields not exposed by parse_state_archive: expectedKnown, everSetter,
            # applyAttempts, restoreAttempts and the preset digest text.
            if (struct.unpack_from("<5Q", data, 24) != (1, 1, 1, 0, 64)
                    or data[64:128] != file_sha.encode("ascii")):
                return dict(status="unavailable", reason="archive_preset_digest_or_attempt_mismatch")
        del data
        original, observed = archive.original, archive.expected
        if (original.component_sha256 != applied.get("original_component_sha256")
                or observed.component_sha256 != applied.get("last_owned_component_sha256")
                or original.component != observed.component):
            return dict(status="unavailable", reason="archive_component_hash_mismatch")
        data = path.read_bytes()
        if sha256(data).hexdigest() != file_sha:
            return dict(status="unavailable", reason="preset_file_changed_since_submission")
        fuid, component, controller = parse_vstpreset(data)
        if (original.processor_fuid != fuid or observed.processor_fuid != fuid
                or applied.get("processor_FUID_ASCII", fuid) != fuid):
            return dict(status="unavailable", reason="processor_identity_mismatch")
        comparison = _differences(component, observed.component)
        # Confine this exception to the observed processor & binary schema.
        # Entire component equality outside the date is proved by first/last.
        if (fuid == "565354507439717069616E6F74657120" and not controller
                and comparison["difference"] == "unclassified"):
            first = comparison["first_byte_offset"]
            left = _xftp_date(component, first)
            right = _xftp_date(observed.component, first)
            if (left and right and left[0] == right[0] and left[0] <= first
                    and comparison["last_byte_offset"] < left[0] + 10):
                comparison.update(difference="pianoteq_xftp_date_only", date_offset=left[0],
                                  preset_date=left[1].isoformat(), observed_date=right[1].isoformat(),
                                  day_delta=(right[1] - left[1]).days)
        return dict(status="compared", scope="VST3 Comp only", archive_sequence=seq,
                    observed_component_sha256=applied["last_owned_component_sha256"], **comparison)
    except (OSError, ValueError, struct.error, OverflowError, MemoryError):
        # Diagnostic data must never interrupt the existing restore/settle sequence.
        return dict(status="unavailable", reason="archive_or_preset_unreadable")
