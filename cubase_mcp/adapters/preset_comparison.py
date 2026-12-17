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
        # A label-only edit in Serum 2 may leave the entire audio engine
        # unchanged. Serialization may differ in representation, not meaning.
        # Require the exact post-set frame from the identified receipt.
        if (seq and fuid=="56534558667350736572756D20320000" and controller
                and applied.get("controller_state")=="present" and applied.get("controller_result")==0
                and applied.get("controller_setState_calls")==1 and applied.get("state_unstable") is False
                and original.controller_sha256==applied.get("original_controller_sha256")
                and observed.controller_sha256==applied.get("last_owned_controller_sha256")):
            try:
                from ..synth_formats import serum_payload_match
                match = serum_payload_match(component, controller, observed)
            except Exception:
                # No guess if this version cannot be interpreted.
                match = False
            if match:
                comparison.update(difference="serum_processor_and_controller_fields_match",
                                  serialized_difference=comparison["difference"],
                                  controller_changed=original.controller!=observed.controller,
                                  observed_controller_sha256=observed.controller_sha256,
                                  omitted_ui_metadata=["presetHasBeenEdited","FXRack.defaultPlainValues"])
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


def _serum_sub_default(left: bytes, right: bytes) -> str | None:
    """Serum 2.0.20 materializes Sub level 0.75² on some parameter refreshes."""
    from ..synth_codec import xfer, pack

    def ordered(v):
        if isinstance(v, dict):
            return {k: ordered(v[k]) for k in sorted(v)}
        if isinstance(v, list):
            return [ordered(x) for x in v]
        return v

    def checked(chunk):
        meta, tree = xfer(chunk)
        for part in (meta, tree):
            if (part.get("product"), part.get("component"), part.get("productVersion")) != (
                    "Serum2", "processor", "2.0.20"):
                raise ValueError("Unexpected processor or version")
        from hashlib import md5

        stream_start = 25 + struct.unpack_from("<Q", chunk, 9)[0]
        if meta.pop("hash", None) != md5(chunk[stream_start:], usedforsecurity=False).hexdigest():
            raise ValueError("Serum compressed content hash does not match")
        osc = tree["Oscillator4"]
        params = osc["plainParams"]
        if params == "default":
            params = osc["plainParams"] = {}
        if not isinstance(params, dict):
            raise ValueError("Unexpected Sub data")
        explicit = "kParamVolume" in params
        if explicit:
            v = params.pop("kParamVolume")
            if type(v) is not float or v != 0.5625:
                raise ValueError("Sub level is not default")
        return explicit, pack(ordered([meta, tree]))

    x, before = checked(left)
    y, after = checked(right)
    if x == y or before != after:
        return None
    return "elided" if x else "materialized"


def serum_after_refresh(path: Path, file_sha: str, archive_dir: Path, receipt: int,
                        applied: dict, seen: dict, kept: dict) -> dict | None:
    """Only inspect an existing, already released observed-state archive. Never load, settle or restore here."""
    fuid = "56534558667350736572756D20320000"
    if applied.get("processor_FUID_ASCII") != fuid:
        return None
    try:
        seq = seen.get("archive_transition_count")
        if (type(seq) is not int or seq < 2 or applied.get("archive_transition_count") != seq
                or kept.get("archive_transition_count") != seq + 1
                or kept.get("ok") is not True or kept.get("receipt_settled") is not True
                or kept.get("settled_receipt_id") != receipt or kept.get("receipt_pending") is not False
                or kept.get("released_observed_state") is not True or kept.get("state_setter_called") is not False
                or applied.get("receipt_id") != receipt or seen.get("receipt_id") != receipt
                or seen.get("processor_FUID_ASCII") != fuid or seen.get("phase") != 2
                or seen.get("ok") is not True or seen.get("state_unstable") is not False
                or seen.get("current_state_matches_owned_expected") is not False
                or applied.get("ok") is not True or applied.get("state_unstable") is not False
                or applied.get("host_dirty_notification_accepted") is not True
                or (applied.get("parameter_cache_refresh") or {}).get("accepted") is not True
                or applied.get("controller_state") != "present" or applied.get("controller_result") != 0
                or applied.get("controller_setState_calls") != 1 or applied.get("component_setState_calls") != 1):
            return dict(status="unavailable", reason="observed_frame_not_qualified")
        data = (archive_dir / f"state-{receipt}-{seq}.bin").read_bytes()
        frame = parse_state_archive(data)
        old, observed = frame.original, frame.expected
        if (frame.receipt != receipt or frame.phase != 8
                or not old.complete or not observed.complete
                or struct.unpack_from("<5Q", data, 24) != (1, 1, 1, 0, 64)
                or data[64:128] != file_sha.encode("ascii")
                or old.processor_fuid != fuid or observed.processor_fuid != fuid
                or old.component_sha256 != applied.get("original_component_sha256")
                or old.controller_sha256 != applied.get("original_controller_sha256")
                or observed.component_sha256 != seen.get("fresh_component_sha256")
                or observed.controller_sha256 != seen.get("fresh_controller_sha256")):
            return dict(status="unavailable", reason="observed_archive_mismatch")
        del data
        raw = path.read_bytes()
        if sha256(raw).hexdigest() != file_sha:
            return dict(status="unavailable", reason="preset_file_changed_since_submission")
        submitted_id, comp, cont = parse_vstpreset(raw)
        if submitted_id != fuid or not cont or cont != observed.controller:
            return dict(status="different", reason="controller_or_identity_differs")
        direction = _serum_sub_default(comp, observed.component)
        if not direction:
            return dict(status="different", reason="processor_fields_not_equivalent")
        return dict(status="compared", difference="serum_2_0_20_explicit_sub_default",
                    sub_level=0.5625, path="Oscillator4.plainParams.kParamVolume", direction=direction,
                    metadata_recomputed=["hash"], controller_bytes_match=True, archive_sequence=seq,
                    target_component_sha256=sha256(comp).hexdigest(),
                    observed_component_sha256=observed.component_sha256,
                    observed_controller_sha256=observed.controller_sha256)
    except Exception as exc:
        # Optional decoding may fail for new revisions, missing files and foreign states.
        return dict(status="unavailable", reason=type(exc).__name__)
