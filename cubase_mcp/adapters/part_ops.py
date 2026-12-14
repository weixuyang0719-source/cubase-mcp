"""Background-safe MIDI Part geometry edits (move, resize, slip, stretch) and deletion."""

from __future__ import annotations

from collections.abc import Callable
from itertools import batched
import math
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core import transaction as txn
from ..core.mailbox import BridgeError, MailboxSession

if TYPE_CHECKING:
    from ..core.host import Part, Project

PartEditAction = Literal["move", "resize_left", "resize_right", "slip", "stretch_left", "stretch_right", "split"]
_TOKEN16 = re.compile(r"[0-9a-f]{16}")
_DELETE_BATCH = 8
_DELTA_BATCH = 8
_SETTLED = object()  # a chunk that was verified and kept before the next one was sent
_SLIP_RETAIN = "retain_midi_part_slip_delta"
_SLIP_UNDO = "undo_midi_part_slip_delta"


class PartEditResult(TypedDict):
    part_id: str
    action: PartEditAction
    requested_seconds: float
    accepted_seconds: float | None
    status: Literal["applied", "incomplete"]
    left_part_id: NotRequired[str | None]
    right_part_id: NotRequired[str | None]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


class PartsBatchDeltaResult(TypedDict):
    project_id: str
    mode: Literal["move", "slip"]
    delta_seconds: float
    targets: list[dict]
    status: Literal["applied", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


class DeletePartsResult(TypedDict):
    project_id: str
    deleted_part_ids: list[str]
    operation_count: int
    status: Literal["applied", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


def _read_part_bounds_seconds(session: MailboxSession, part: Part) -> tuple[float, float]:
    """Read current Part start and end in canonical project seconds."""
    reply = session.call(
        f"inspect_midi_part_endpoint_frames:{part.project.wire}:part_paths={part.path}:scope=part_bounds"
    )
    rows = reply.get("parts") or []
    if reply.get("ok") is not True or len(rows) != 1 or not isinstance(rows[0], dict):
        raise BridgeError("Cubase could not verify current MIDI part bounds before editing.", request_id=reply.get("id"))
    row = rows[0]
    start = ((row.get("Part_start") or {}).get("native_inverse_scalar") or {}).get("value")
    end = ((row.get("Part_end") or {}).get("native_inverse_scalar") or {}).get("value")
    if type(start) not in (int, float) or type(end) not in (int, float) or not (0 <= start < end):
        raise BridgeError("Cubase did not report valid project second bounds for this MIDI part.", request_id=reply.get("id"))
    return float(start), float(end)


def edit_midi_part(
    session: MailboxSession,
    part: Part,
    action: PartEditAction,
    target_seconds: float,
    checkpoint: Callable[[], None] | None = None,
) -> PartEditResult:
    """Move, resize, slip, or time-stretch an existing MIDI Part and retain the native receipt."""
    if not math.isfinite(target_seconds) or not 0 <= target_seconds <= 1_000_000:
        raise ValueError("Target position must be finite and within 0..1,000,000 project seconds.")

    result: PartEditResult = {
        "part_id": part.id,
        "action": action,
        "requested_seconds": target_seconds,
        "accepted_seconds": None,
        "status": "incomplete",
    }

    if action in ("stretch_left", "stretch_right"):
        side = "left" if action == "stretch_left" else "right"
        wire = (
            f"stretch_midi_part_content:{part.project.wire}:{part.selector()}"
            f":side={side}:boundary={target_seconds:.17g}"
        )
        retain_cmd = "retain_midi_part_stretch_content"
        undo_cmd = "undo_midi_part_stretch_content"
    elif action == "resize_left":
        before_start, before_end = _read_part_bounds_seconds(session, part)
        if target_seconds >= before_end:
            raise ValueError("New left boundary must be strictly earlier than the Part's current end.")
        if target_seconds == before_start:
            result.update(accepted_seconds=before_start, status="applied")
            return result
        wire = (
            f"size_midi_parts_moves_contents:{part.project.wire}:parts="
            f"{part.path},{part.ref},normal_left,{target_seconds:.17g},{before_start:.17g},{before_end:.17g}"
        )
        retain_cmd = "retain_midi_part_geometry"
        undo_cmd = "undo_midi_part_geometry"
    else:
        native_action = {"move": "move", "slip": "slip", "resize_right": "size_r"}[action]
        wire = (
            f"edit_midi_part_geometry:{part.project.wire}:action={native_action}"
            f":{part.selector()}:start={target_seconds:.17g}"
        )
        retain_cmd = "retain_midi_part_geometry"
        undo_cmd = "undo_midi_part_geometry"

    try:
        reply, pre = txn.write_with_retain(session, wire, lambda f: retain_cmd, checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    request_id = str(reply["id"])
    result["request_id"] = request_id
    accepted = (
        reply.get("accepted_boundary_seconds")
        or reply.get("accepted_boundary_project_seconds")
        or reply.get("canonical_position_seconds")
    )
    if type(accepted) in (int, float) and math.isfinite(accepted):
        result["accepted_seconds"] = float(accepted)

    if reply.get("error") == "no_change_requested" and reply.get("submitted") is not True:
        # Blind d2-b31: the Part already has that boundary (e.g. resize_right to its current end). Nothing to do.
        result.update(status="no_change", note=f"The Part already has that {action} position; nothing was changed.")  # type: ignore[typeddict-unknown-key]
        return result
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        if reply.get("submitted") is True and reply.get("undo_available") is True and not (
                txn.rolled_back(reply) or txn.retained(pre) or txn.outcome_unknown(reply)):
            try:
                session.call(undo_cmd, writes=True)
                session.call(retain_cmd, writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or f"Cubase did not verify the MIDI part {action} edit."
        return result

    try:
        kept = txn.retain_now(session, pre, retain_cmd)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"MIDI part {action} succeeded (request {request_id}), but receipt finalization failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "MIDI part edit succeeded, but receipt was not released."
        return result
    result["status"] = "applied"
    return result


def delete_midi_parts(
    session: MailboxSession,
    project: Project,
    parts: list[Part],
    *,
    include_contents: bool = False,
    checkpoint: Callable[[], None] | None = None,
) -> DeletePartsResult:
    """Preview, delete, and retain deletion of 1..N MIDI parts in batches of up to 8."""
    if not parts:
        raise ValueError("Provide at least one MIDI part to delete.")
    if len({p.ref for p in parts}) != len(parts):
        raise ValueError("Each MIDI part may appear at most once in a delete request.")

    policy = "include_contents" if include_contents else "empty_only"
    result: DeletePartsResult = {
        "project_id": project.id,
        "deleted_part_ids": [],
        "operation_count": 0,
        "status": "applied",
    }

    for group in batched(parts, _DELETE_BATCH):
        if checkpoint is not None:
            checkpoint()
        targets_wire = ";".join(f"{p.ref}@{p.path}" for p in group)
        preview = session.call(
            f"preview_delete_midi_parts:{project.wire}:content_policy={policy}:targets={targets_wire}"
        )
        plan_token = preview.get("plan_token")
        if preview.get("ok") is not True or not isinstance(plan_token, str) or not _TOKEN16.fullmatch(plan_token):
            err = preview.get("error") or "Cubase refused the MIDI part deletion preflight."
            if err == "nonempty_Part_requires_explicit_include_contents":
                err = (
                    "One or more target MIDI parts contain events. "
                    "Pass include_contents=true to confirm deleting non-empty parts."
                )
            result.update(status="incomplete", request_id=str(preview.get("id")), error=err)
            return result

        retain_of = lambda rid: f"control_deleted_midi_parts:{project.wire}:receipt_id={rid}:action=retain"  # noqa: E731
        try:
            # Pass 4: delete + its receipt retain in one transaction when the bridge has transactions.
            reply, pre = txn.write_with_retain(
                session, f"delete_midi_parts:{project.wire}:expected_plan={plan_token}",
                lambda f: retain_of(f("receipt_id")), checkpoint)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=str(exc),
            )
            return result

        request_id = str(reply["id"])
        receipt_id = reply.get("receipt_id")
        settled = txn.settled_text(reply)
        if settled:
            result.update(status="incomplete", request_id=request_id, error=settled,
                          result_unknown=txn.outcome_unknown(reply))
            return result
        if (
            reply.get("ok") is not True
            or reply.get("Submit_called") is not True
            or reply.get("effect_verified") is not True
            or not isinstance(receipt_id, str)
            or not _TOKEN16.fullmatch(receipt_id)
        ):
            if (reply.get("Submit_called") is True and isinstance(receipt_id, str) and _TOKEN16.fullmatch(receipt_id)
                    and not txn.retained(pre)):
                try:
                    session.call(
                        f"control_deleted_midi_parts:{project.wire}:receipt_id={receipt_id}:action=undo",
                        writes=True,
                    )
                except BridgeError:
                    pass
            result.update(
                status="incomplete",
                request_id=request_id,
                error=reply.get("error") or "Cubase did not verify deletion of the requested MIDI parts.",
            )
            return result

        try:
            kept = txn.retain_now(session, pre, retain_of(receipt_id))
        except BridgeError as exc:
            result.update(
                status="incomplete",
                request_id=request_id,
                retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=f"MIDI parts deleted (request {request_id}), but receipt finalization failed: {exc}",
            )
            return result

        if kept.get("ok") is not True or kept.get("receipt_released") is not True:
            result.update(
                status="incomplete",
                request_id=request_id,
                retain_request_id=str(kept.get("id")),
                error=kept.get("error") or "MIDI parts deleted, but receipt was not released.",
            )
            return result

        result["deleted_part_ids"].extend(p.id for p in group)
        result["operation_count"] += 1
        result["request_id"] = request_id
        result["retain_request_id"] = str(kept.get("id") or request_id)

    return result


CrossingNotePolicy = Literal["split", "keep_left"]


def split_midi_part(
    session: MailboxSession,
    part: Part,
    hwnd: str | None,
    position_seconds: float,
    checkpoint: Callable[[], None] | None = None,
    *,
    crossing_note_policy: CrossingNotePolicy | None = None,
) -> PartEditResult:
    """Split a MIDI Part at a project second position and retain the split receipt.

    When `crossing_note_policy` ('split' or 'keep_left') is specified on a 1c8a+ bridge
    (advertising `reconcile_midi_part_split`), runs background-safely via p0_split::edit
    without requiring Project window focus (hwnd optional) and settles with scoped
    `retain_midi_part_split:...mutation_request_id=...`.
    """
    if not math.isfinite(position_seconds) or not 0 <= position_seconds <= 1_000_000:
        raise ValueError("Split position must be finite and within 0..1,000,000 project seconds.")
    if crossing_note_policy is not None:
        if crossing_note_policy not in ("split", "keep_left"):
            raise ValueError("crossing_note_policy must be 'split' or 'keep_left'.")
    elif not hwnd:
        raise ValueError("Legacy split_midi_part without crossing_note_policy requires a Project window hwnd.")
    result: PartEditResult = {
        "part_id": part.id,
        "action": "split",
        "requested_seconds": position_seconds,
        "accepted_seconds": None,
        "status": "incomplete",
    }
    hwnd_seg = f":hwnd={hwnd}" if hwnd else ""
    wire = (
        f"split_midi_part:{part.project.wire}{hwnd_seg}:{part.selector()}"
        f":position={position_seconds:.17g}"
    )
    if crossing_note_policy is not None:
        wire += f":crossing_note_policy={crossing_note_policy}"
    scoped_retain = crossing_note_policy is not None
    try:
        # Pass 4: split + its receipt retain in one transaction when the bridge has transactions.
        reply, pre = txn.write_with_retain(session, wire, lambda f: (
            f"retain_midi_part_split:{part.project.wire}:mutation_request_id={f('mutation_request_id')}"
            if scoped_retain else "retain_midi_part_split"), checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    req_id = str(reply["id"])
    result["request_id"] = req_id
    settled = txn.settled_text(reply)
    if settled:
        result.update(error=settled, result_unknown=txn.outcome_unknown(reply))
        return result
    acc = reply.get("accepted_position_seconds")
    if type(acc) in (int, float) and math.isfinite(acc):
        result["accepted_seconds"] = float(acc)

    scoped = crossing_note_policy is not None
    mut_id = reply.get("mutation_request_id")
    retain_cmd = (
        f"retain_midi_part_split:{part.project.wire}:mutation_request_id={mut_id}"
        if scoped and mut_id
        else "retain_midi_part_split"
    )
    undo_cmd = (
        f"undo_midi_part_split:{part.project.wire}:mutation_request_id={mut_id}"
        if scoped and mut_id
        else "undo_midi_part_split"
    )

    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or (scoped and str(mut_id) != req_id)
    ):
        if reply.get("submitted") is True and reply.get("undo_available") is True and not txn.retained(pre):
            try:
                session.call(undo_cmd, writes=True)
                session.call(retain_cmd, writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify splitting the MIDI part."
        return result
    try:
        kept = txn.retain_now(session, pre, retain_cmd)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"MIDI part split succeeded (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept.get("id") or req_id)
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "MIDI part split succeeded, but receipt was not released."
        return result
    left_ref = reply.get("left_Part_id")
    right_ref = reply.get("right_Part_id")
    result.update(
        left_part_id=f"{part.project.id}.{left_ref}" if isinstance(left_ref, str) else None,
        right_part_id=f"{part.project.id}.{right_ref}" if isinstance(right_ref, str) else None,
        status="applied",
    )
    return result


def batch_delta_midi_parts(
    session: MailboxSession,
    project: Project,
    parts: list[Part],
    mode: Literal["move", "slip"],
    delta_seconds: float,
    checkpoint: Callable[[], None] | None = None,
) -> PartsBatchDeltaResult:
    """Move or slip MIDI parts by delta_seconds (background-safe, zero UI selection). The native op takes up to 8
    parts; more are sent as chunks of 8 queued in ONE transaction (one History entry; a refused chunk rolls the whole
    tool call back when the bridge has transactions, else the chunks run in order and the result names what stayed)."""
    if not parts:
        raise ValueError(f"Provide at least one MIDI part for batch {mode}.")
    if len({p.ref for p in parts}) != len(parts):
        raise ValueError("Each MIDI part may appear at most once.")
    if not math.isfinite(delta_seconds) or delta_seconds == 0.0 or abs(delta_seconds) > 1_000_000:
        raise ValueError("delta_seconds must be finite, non-zero, and within +/-1,000,000.")

    scoped_slip = mode == "slip" and project.supports(_SLIP_RETAIN) and project.supports(_SLIP_UNDO)
    # All bounds reads first (one exchange when queued), then the checks.
    reads = [session.call(f"inspect_midi_part_endpoint_frames:{project.wire}:part_paths={p.path}:scope=part_bounds")
             for p in parts]
    # The slip CAS consumes signed scalar seconds, separate from the projected native tick.
    part_entries: list[str] = []
    for p, ep in zip(parts, reads):
        rows = ep.get("parts") or []
        if ep.get("ok") is not True or len(rows) != 1 or not isinstance(rows[0], dict):
            raise BridgeError(f"Could not read current bounds for MIDI part {p.id}.")
        row = rows[0]
        if row.get("part_id") != p.ref or row.get("part_path") != p.path:
            raise BridgeError(f"Cubase returned bounds for a different MIDI part than {p.id}.")
        if mode == "move":
            val = ((row.get("Part_start") or {}).get("native_inverse_scalar") or {}).get("value")
        else:
            val = (row.get("formal_content_origin_scalar") or {}).get("value")
        if type(val) not in (int, float) or not math.isfinite(val):
            raise BridgeError(f"Cubase did not return canonical {mode} origin seconds for part {p.id}.")
        if mode == "slip" and not scoped_slip and (val < 0 or val + delta_seconds < 0):
            raise BridgeError("The active Cubase bridge does not support a negative MIDI content origin.")
        # Strict canonical %.17g format required by C++ parser!
        part_entries.append(f"{p.path},{p.ref},{float(val):.17g}")

    op = "move_midi_parts_by_delta" if mode == "move" else "slip_midi_parts_by_delta"
    result: PartsBatchDeltaResult = {
        "project_id": project.id,
        "mode": mode,
        "delta_seconds": delta_seconds,
        "targets": [],
        "status": "incomplete",
    }
    out: dict = result  # type: ignore[assignment]
    chunks = [list(c) for c in batched(part_entries, _DELTA_BATCH)]

    def build(field: Callable[[str], str]) -> str:
        if scoped_slip:
            return f"{_SLIP_RETAIN}:{project.wire}:mutation_request_id={field('mutation_request_id')}"
        return "retain_midi_part_geometry"

    sent: list[tuple] = []
    prev = None
    for chunk in chunks:
        wire = f"{op}:{project.wire}:delta_seconds={float(delta_seconds):.17g}:parts={';'.join(chunk)}"
        try:
            reply = txn.queued_write(session, wire, checkpoint, after=prev)
            pre = txn.pre_retain(session, reply, build)
        except BridgeError as exc:
            out.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
            break
        prev = reply
        sent.append((reply, pre, len(chunk)))
        if pre is None:  # the write already ran (no transaction): settle before the next chunk
            if not _settle_delta(session, project, reply, None, mode, scoped_slip, out):
                break
            sent[-1] = (reply, _SETTLED, len(chunk))
    done = 0
    targets: list = []
    for reply, pre, n in sent:
        if pre is not _SETTLED and not _settle_delta(session, project, reply, pre, mode, scoped_slip, out):
            break
        if "error" in out:
            break
        done += n
        targets += out.pop("_targets", [])
    out.pop("_targets", None)
    if len(chunks) > 1:
        out.update(chunks=len(chunks), parts_moved=done)
        if "error" in out and done:
            out["error"] += f" {done} of {len(parts)} parts were already moved and stay (Undo removes them)."
    if "error" not in out and done == len(parts):
        out.update(targets=targets, status="applied")
    return result


def _settle_delta(session: MailboxSession, project: Project, reply, pre, mode: str, scoped_slip: bool, out: dict) -> bool:
    """Verify one chunk's write and keep it (its retain ran in the same transaction, or is sent now)."""
    try:
        txn.force(reply)
    except BridgeError as exc:
        out.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return False
    req_id = str(reply.get("id"))
    out.setdefault("request_id", req_id)
    retain_cmd, undo_cmd = "retain_midi_part_geometry", "undo_midi_part_geometry"
    if scoped_slip and reply.get("submitted") is True:
        control = f"{project.wire}:mutation_request_id={reply.get('mutation_request_id') or req_id}"
        retain_cmd, undo_cmd = f"{_SLIP_RETAIN}:{control}", f"{_SLIP_UNDO}:{control}"
        if pre is None and reply.get("mutation_request_id") != req_id:
            out["error"] = "Cubase did not bind the submitted slip to the original request."
            return False
    if txn.outcome_unknown(reply):
        out["error"] = txn.unknown_text(reply)
        return False
    if txn.rolled_back(reply):
        out["error"] = (reply.get("error") or f"Cubase refused batch MIDI part {mode}") + \
            " The tool call was rolled back as one transaction: no part moved."
        return False
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        if reply.get("submitted") is True and reply.get("undo_available") is True and not txn.retained(pre):
            try:
                undone = session.call(undo_cmd, writes=True)
                if undone.get("ok") is True and undone.get("receipt_preserved") is True:
                    session.call(retain_cmd, writes=True)
            except BridgeError:
                pass
        out["error"] = reply.get("error") or f"Cubase did not verify batch MIDI part {mode}."
        return False
    try:
        kept = txn.retain_now(session, pre, retain_cmd)
    except BridgeError as exc:
        out.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Batch {mode} succeeded (request {req_id}), but retain failed: {exc}",
        )
        return False
    if kept.get("id") is not None:
        out.setdefault("retain_request_id", str(kept["id"]))
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        out["error"] = kept.get("error") or "Batch part edit succeeded, but receipt was not released."
        return False
    out["_targets"] = reply.get("targets") or []
    return True


# ---------------------------------------------------------------------------
# f994+ Native MIDI Part Glue and Headless Single-Part SMF Export / Import
# ---------------------------------------------------------------------------

def supports_midi_part_glue(project: Project) -> bool:
    return all(project.supports(op) for op in ("glue_midi_parts", "retain_midi_parts_glue", "undo_midi_parts_glue"))


def supports_smf_headless_io(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in (
            "export_midi_file_headless",
            "import_midi_file_headless",
            "retain_midi_file_import",
            "undo_midi_file_import",
        )
    )


GLUE_MAX_PER_EXCHANGE = 64


def glue_midi_parts(
    session: MailboxSession,
    project: Project,
    parts: list[Part],
    hwnd: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Glue 2..64 selected same-track MIDI parts together (build 32: 64 per exchange) and retain the receipt."""
    if not 2 <= len(parts) <= GLUE_MAX_PER_EXCHANGE:
        raise ValueError(f"Provide 2..{GLUE_MAX_PER_EXCHANGE} unique same-track MIDI parts per native glue.")
    if len({p.ref for p in parts}) != len(parts):
        raise ValueError("Each MIDI part may appear at most once in a glue request.")

    targets_wire = ";".join(f"{p.path}@{p.ref}" for p in parts)
    wire = f"glue_midi_parts:{project.wire}:hwnd={hwnd}:targets={targets_wire}"
    result: dict = {
        "project_id": project.id,
        "source_part_ids": [p.id for p in parts],
        "merged_part_id": None,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = str(reply["id"])
    result["request_id"] = req_id
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        if reply.get("submitted") is True and reply.get("undo_available") is True:
            try:
                session.call("undo_midi_parts_glue", writes=True)
                session.call("retain_midi_parts_glue", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify gluing the MIDI parts."
        return result

    try:
        kept = session.call("retain_midi_parts_glue", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"MIDI parts glued (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "MIDI parts glued, but receipt was not released."
        return result

    merged_ref = reply.get("merged_Part_id")
    result.update(
        merged_part_id=f"{project.id}.{merged_ref}" if isinstance(merged_ref, str) else None,
        preserved_stored_event_count=reply.get("preserved_stored_event_count"),
        status="applied",
    )
    return result


def _validate_smf_path_hex(path_str: str) -> str:
    clean = path_str.strip()
    if not clean:
        raise ValueError("SMF file path must be non-empty.")
    lower = clean.lower()
    if not (lower.endswith(".mid") or lower.endswith(".midi")):
        raise ValueError("SMF file path must end with .mid or .midi.")
    raw = clean.encode("utf-8")
    if b"\x00" in raw:
        raise ValueError("SMF file path must not contain NUL bytes.")
    return raw.hex()


def export_midi_part_smf(
    session: MailboxSession,
    part: Part,
    dest_path: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Headlessly export one MIDI Part's stored events to a new Type 0 480-PPQN .mid file (f994+; refuses overwrite)."""
    dest_hex = _validate_smf_path_hex(dest_path)
    wire = (
        f"export_midi_file_headless:{part.project.wire}:{part.selector()}"
        f":dest_path_utf8_hex={dest_hex}"
    )
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    if reply.get("ok") is not True or reply.get("effect_verified") is not True or reply.get("file_published") is not True:
        err = reply.get("error")
        raise BridgeError(err if err else "Cubase could not export the MIDI Part to SMF.", request_id=reply.get("id"))
    return {
        "part_id": part.id,
        "dest_path": dest_path,
        "request_id": str(reply["id"]),
        "status": "applied",
        "after": reply.get("after"),
    }


def import_smf_into_part(
    session: MailboxSession,
    part: Part,
    source_path: str,
    project_tick: int,
    *,
    source_track: int = 0,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Headlessly import one PPQN SMF track into an existing unshared MIDI Part at project_tick and retain (f994+)."""
    if type(source_track) is not int or source_track < 0:
        raise ValueError("source_track must be a non-negative integer (0-based MTrk index).")
    if type(project_tick) is not int or not 0 <= project_tick < (1 << 53):
        raise ValueError("project_tick must be a non-negative integer < 2^53.")
    src_hex = _validate_smf_path_hex(source_path)

    wire = (
        f"import_midi_file_headless:{part.project.wire}:{part.selector()}"
        f":source_track={source_track}:project_tick={project_tick}:source_path_utf8_hex={src_hex}"
    )
    result: dict = {
        "part_id": part.id,
        "source_path": source_path,
        "source_track": source_track,
        "project_tick": project_tick,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = reply["id"]
    result["request_id"] = str(req_id)
    mut_id = reply.get("mutation_request_id")
    rec_id = reply.get("receipt_id")
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or reply.get("history_ownership") is not True
        or str(mut_id) != str(req_id)
        or type(rec_id) is not int
        or rec_id <= 0
    ):
        err = reply.get("error")
        result["error"] = err if err else "Cubase did not verify headless SMF import."
        result["restored_by_owned_undo"] = bool(reply.get("restored_by_owned_undo"))
        return result

    try:
        kept = session.call(
            f"retain_midi_file_import:{part.project.wire}:mutation_request_id={mut_id}:receipt_id={rec_id}",
            writes=True,
        )
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"SMF imported (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("owned_receipt_released") is not True:
        result["error"] = kept.get("error") or "SMF imported, but receipt was not released."
        return result

    result.update(
        source_ppqn=reply.get("source_ppqn"),
        source_sha256=reply.get("source_sha256"),
        ignored_meta_event_count=reply.get("ignored_meta_event_count"),
        new_event_ids=(reply.get("after") or {}).get("new_event_ids") or [],
        status="applied",
    )
    return result
