"""Create an empty MIDI Part at exact musical or explicitly linear project endpoints."""

from collections.abc import Callable
from math import isfinite
import re
from time import monotonic, perf_counter_ns, sleep
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from . import transaction as _txn
from .mailbox import BridgeError, MailboxSession
from .music import Position, ProjectPosition, ProjectSeconds, ScoreGrid, Tick, resolve_tick
from .project_time import map_project_ticks
from .prewrite_refusals import PreWriteRefusal, load_registry

if TYPE_CHECKING:
    from .host import Project


_REF = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_TOKEN = re.compile(r"[0-9a-f]{16}")
_TRACK_FAMILIES = ("native_midi_track_event", "native_instrument_track_event")
_LATE_ARCHIVE_SECONDS = 12.0
_CREATE_PROOF_FLAGS = (
    "ok", "Submit_called", "one_original_Add", "native_history_owned", "effect_verified", "receipt_preserved",
    "old_known_music_Audio_tree_selection_preserved",
)


class CreatePartResult(TypedDict):
    project_id: str
    track_id: str
    name: str
    status: Literal["applied", "incomplete"]
    outcome: Literal["retained", "not_submitted", "unknown", "applied_pending"]
    part_id: NotRequired[str]
    requested_start_project_tick: NotRequired[Tick]
    requested_end_project_tick: NotRequired[Tick]
    start_project_seconds: NotRequired[float]
    end_project_seconds: NotRequired[float]
    request_id: NotRequired[str]
    retain_request_id: NotRequired[str]
    receipt_id: NotRequired[str]
    recovered_from_archive: NotRequired[bool]
    error: NotRequired[str]
    conflict_stage: NotRequired[str]
    conflict_detail: NotRequired[str]
    factory_called: NotRequired[bool]
    Submit_called: NotRequired[bool]
    part_capture: NotRequired[dict[str, dict[str, int]]]
    preview_request_id: NotRequired[str]
    part_client_elapsed_us: NotRequired[dict[str, int]]
    failure_phase: NotRequired[str]


def _attach_capture(result: CreatePartResult, phase: str, reply: dict) -> None:
    sample = reply.get("part_capture")
    if isinstance(sample, dict):
        counters = {k: v for k, v in sample.items() if type(v) is int and v >= 0}
        if counters:
            result.setdefault("part_capture", {})[phase] = counters


def _before_factory(reply: dict) -> bool:
    """Older bridges omit Submit_called on these exact pre-factory errors.
    Never upgrade an ambiguous transaction, active receipt or partial write.
    """
    if reply.get("ok") is not False or _txn.outcome_unknown(reply):
        return False
    if any(reply.get(f) is not False for f in (
            "Submit_called", "factory_called", "mutation_submitted", "write_attempted",
            "submitted", "receipt_preserved", "one_original_Add", "effect_verified",
            "native_history_owned") if f in reply):
        return False
    if any(reply.get(f) for f in ("receipt_id", "receipt", "new_Part_ref", "submit_count",
                                  "failed_effect_undo_restored_before", "result_unknown")):
        return False
    # D79 also attests target-resolution errors which had no registry entry.
    if all(reply.get(k) is False for k in ("factory_called", "Submit_called", "write_attempted")):
        return True
    code = reply.get("error")
    return isinstance(code, str) and code in load_registry().get("create_midi_part", {})


def _describe_refusal(result: CreatePartResult, reply: dict) -> None:
    if not _before_factory(reply):
        return
    result.update(factory_called=False, Submit_called=False)
    if isinstance(stage := reply.get("conflict_stage"), str) and stage:
        result["conflict_stage"] = stage
    if isinstance(detail := reply.get("conflict_detail"), str) and detail:
        result["conflict_detail"] = detail


def _target(project: "Project", frame: dict, track_id: str | None) -> tuple[str, str, str]:
    if (frame.get("active_root") != project.root or frame.get("formal_track_traversal_complete") is not True
            or frame.get("two_track_snapshots_stable") is not True or frame.get("active_root_unchanged") is not True
            or not isinstance(frame.get("tree"), list)):
        raise BridgeError("Cubase could not verify the current track tree.")
    prefix = f"{project.id}."
    if track_id is None:
        refs = frame.get("selected_track_refs")
        if frame.get("selected_set_complete") is not True or not isinstance(refs, list) or len(refs) != 1:
            raise BridgeError("Select one MIDI or instrument track in Cubase, or give its current track ID.")
        ref = refs[0]
        track_id = f"{prefix}{ref}"
    else:
        ref = track_id.removeprefix(prefix) if track_id.startswith(prefix) else None
    if not isinstance(ref, str) or not _REF.fullmatch(ref):
        raise BridgeError("Use a track ID from the active Cubase project.")
    matches = [node for node in frame["tree"] if node.get("event_ref") == ref]
    if (len(matches) != 1 or matches[0].get("formal_track_compatible") is not True
            or matches[0].get("native_concrete_class_verified") is not True
            or matches[0].get("native_class_family") not in _TRACK_FAMILIES):
        raise BridgeError("Choose one verified MIDI or instrument track for the empty Part.")
    path = matches[0].get("event_path")
    if (not isinstance(path, list) or not 1 <= len(path) <= 8
            or any(type(item) is not int or not 0 <= item <= 4095 for item in path)):
        raise BridgeError("Cubase did not expose a qualified position for the MIDI or instrument track.")
    return track_id, ref, ".".join(map(str, path))


def _range_message(seconds: list[float]) -> str:
    """Blind r29: name the values (a swapped start/end was sent) instead of only restating the rule."""
    start, end = seconds
    if 0 <= end <= start:
        return (f"Nothing was written: the Part end ({end:.3f} s) is not later than its start ({start:.3f} s). "
                "Pass start < end, e.g. start='5:1', end='13:1' (were start and end swapped?).")
    return ("Nothing was written: the Part must start at or after 0 s and end within Cubase's supported project range "
            f"(got {start:.3f} s .. {end:.3f} s).")


def _positions(session: MailboxSession, project: "Project", endpoints: tuple[ProjectPosition, ProjectPosition],
               grid: ScoreGrid | None) -> tuple[list[Tick | None], list[float]]:
    ticks = [None if isinstance(pos, ProjectSeconds) else resolve_tick(pos, grid) for pos in endpoints]
    mapped = iter(map_project_ticks(session, project, [tick for tick in ticks if tick is not None]))
    seconds = [pos.project_seconds if isinstance(pos, ProjectSeconds) else next(mapped) for pos in endpoints]
    if not 0 <= seconds[0] < seconds[1] <= 1_000_000:
        raise ValueError(_range_message(seconds))
    return ticks, seconds


def _valid_token(value: object) -> bool:
    return isinstance(value, str) and _TOKEN.fullmatch(value) is not None and int(value, 16) > 0


def _wait_original_archive(session: MailboxSession, project: "Project", request_id: int | None) -> dict:
    if type(request_id) is not int or not 0 < request_id < 2**64:
        return {}
    deadline = monotonic() + _LATE_ARCHIVE_SECONDS
    while True:
        reply = session.archived_result(request_id)
        if reply:
            identity = (reply.get("id"), reply.get("pid"), reply.get("thread"), reply.get("protocol"))
            return reply if identity == (request_id, project.pid, project.thread, 1) else {}
        remaining = deadline - monotonic()
        if remaining <= 0:
            return {}
        sleep(min(remaining, 0.15))


def _original_creation_matches(
    reply: dict, preview: dict, request_id: int, track_ref: str, path: str, name: str,
) -> bool:
    ref = reply.get("new_Part_ref")
    if (
        not all(reply.get(flag) is True for flag in _CREATE_PROOF_FLAGS)
        or type(reply.get("new_Part_child_count")) is not int
        or reply["new_Part_child_count"] != 0
        or not isinstance(ref, str)
        or not _REF.fullmatch(ref)
        or reply.get("receipt_id") != f"{request_id:016x}"
        or not all(key in preview and reply.get(key) == preview[key] for key in (
            "requested_start_seconds", "requested_end_seconds", "effective_start_seconds", "effective_end_seconds",
            "parent_native_start", "parent_native_end", "parent_origin_native", "overlap_policy",
        ))
        or not isinstance(reply.get("current_tree"), list)
    ):
        return False

    tree = reply["current_tree"]
    matches = [row for row in tree if isinstance(row, dict) and row.get("event_ref") == ref]
    if len(matches) != 1:
        return False
    row = matches[0]
    event_path = row.get("event_path")
    return (
        row.get("parent_event_ref") == track_ref
        and row.get("native_concrete_class_verified") is True
        and row.get("native_class_family") == "midi_part"
        and row.get("name_complete") is True
        and row.get("name") == name
        and isinstance(event_path, list)
        and all(type(index) is int and index >= 0 for index in event_path)
        and len(event_path) == len(path.split(".")) + 1
        and ".".join(map(str, event_path[:-1])) == path
    )


def _inspect_retain_eligibility(session: MailboxSession, project: "Project", receipt: str, ref: str) -> bool:
    try:
        reply = session.call(f"inspect_created_midi_part_receipt:{project.wire}:receipt_id={receipt}")
    except BridgeError as exc:
        reply = _wait_original_archive(session, project, exc.request_id)
    return (
        all(reply.get(key) is True for key in (
            "ok", "read_only", "active_owned_root", "effect_verified", "exclusive_pending_owner", "Retain_eligible",
        ))
        and reply.get("receipt_id") == receipt
        and reply.get("new_Part_ref") == ref
        and reply.get("submitted_result_unknown") is False
        and reply.get("history_command_called") is False
        and reply.get("receipt_modified") is False
    )


def _format_interval(lo_sec: float, hi_sec: float, lo_tick: int | None, hi_tick: int | None,
                     grid: ScoreGrid | None) -> dict:
    out: dict = {"start_seconds": round(lo_sec, 6), "end_seconds": round(hi_sec, 6)}
    if grid is not None and type(lo_tick) is int and type(hi_tick) is int:
        try:
            from ..musical_notation import format_tick_position
            out["start"] = format_tick_position(grid, lo_tick)["formatted"]
            out["end"] = format_tick_position(grid, hi_tick)["formatted"]
        except (ValueError, KeyError, TypeError):
            pass
    return out


def _overlap_conflicts(session: MailboxSession, project: "Project", track_id: str,
                       start_sec: float, end_sec: float, *,
                       exclude_part_id: str | None = None,
                       overlap_refs: list[str] | None = None,
                       grid: ScoreGrid | None = None,
                       new_ticks: tuple[int | None, int | None] = (None, None)) -> list[dict]:
    """Return structured conflicts for Parts on `track_id` strictly intersecting `(start_sec, end_sec)`."""
    try:
        from .arrangement import read_arrangement
        items = read_arrangement(session, project, [track_id], 0, 128)["items"]
    except (BridgeError, ValueError, KeyError, TypeError):
        return []
    if grid is None:
        try:
            from .host import project_reads
            grid = ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
        except (BridgeError, ValueError, KeyError, TypeError):
            grid = None
    ref_set = set(overlap_refs or ())
    eps = 1e-6
    conflicts: list[dict] = []
    for item in items:
        pid = item.get("id")
        if exclude_part_id and pid == exclude_part_id:
            continue
        p_lo, p_hi = item.get("project_start_seconds"), item.get("project_end_seconds")
        if type(p_lo) not in (int, float) or type(p_hi) not in (int, float):
            continue
        lo, hi = max(float(start_sec), float(p_lo)), min(float(end_sec), float(p_hi))
        if hi - lo <= eps:
            continue
        ref = str(pid).rsplit(".", 1)[-1] if isinstance(pid, str) else ""
        if ref_set and ref not in ref_set:
            continue
        it_lo_tick = item.get("project_start_tick") if type(item.get("project_start_tick")) is int else None
        it_hi_tick = item.get("project_end_tick") if type(item.get("project_end_tick")) is int else None
        ov_lo_tick = max(new_ticks[0], it_lo_tick) if (type(new_ticks[0]) is int and it_lo_tick is not None) else None
        ov_hi_tick = min(new_ticks[1], it_hi_tick) if (type(new_ticks[1]) is int and it_hi_tick is not None) else None
        conflicts.append({
            "id": pid,
            "name": item.get("name"),
            "part_range": _format_interval(float(p_lo), float(p_hi), it_lo_tick, it_hi_tick, grid),
            "overlap_range": _format_interval(lo, hi, ov_lo_tick, ov_hi_tick, grid),
        })
    return conflicts


def overlap_hint(session: MailboxSession, project: "Project", track_id: str, seconds: list,
                 grid: ScoreGrid | None = None) -> str:
    """Name the existing Part(s) a refused new Part would overlap, and how to proceed. Read-only, best effort."""
    advice = ("Choose a start/end that does not overlap an existing Part on this track, move or delete that Part "
              "first, or pass allow_overlap=true to place the new Part on top of it.")
    try:
        from .arrangement import read_arrangement
        items = read_arrangement(session, project, [track_id], 0, 64)["items"]
    except (BridgeError, ValueError, KeyError, TypeError):
        return "Nothing was created. " + advice
    if grid is None:
        try:
            from .host import project_reads
            grid = ScoreGrid.from_native(project_reads(session, project, "inspect_time_grid")[0])
        except (BridgeError, ValueError, KeyError, TypeError):
            grid = None
    lo, hi = float(seconds[0]), float(seconds[1])
    timed = [i for i in items if type(i.get("project_start_seconds")) in (int, float)
             and type(i.get("project_end_seconds")) in (int, float)]
    hits = [i for i in timed if min(hi, float(i["project_end_seconds"])) - max(lo, float(i["project_start_seconds"])) > 1e-6]

    def where(i: dict) -> str:
        if grid is not None and type(i.get("project_start_tick")) is int and type(i.get("project_end_tick")) is int:
            try:
                from ..musical_notation import format_tick_position
                a, b = (format_tick_position(grid, i[k])["formatted"] for k in ("project_start_tick", "project_end_tick"))
                return f"{a}-{b}"
            except (ValueError, KeyError, TypeError):
                pass
        return f"{i['project_start_seconds']:.3f}s-{i['project_end_seconds']:.3f}s"

    named = "; ".join(f"{i.get('name')!r} ({where(i)}, id {i.get('id')})" for i in hits[:4])
    last = max(timed, key=lambda i: i["project_end_seconds"], default=None)
    free = f" The last Part on this track ends at {where(last).split('-', 1)[1]}." if last else ""
    head = f"Nothing was created. It overlaps existing Part {named}." if named else "Nothing was created."
    return f"{head}{free} {advice}"


def create_midi_part(session: MailboxSession, project: "Project", track_id: str | None, name: str,
                    start: ProjectPosition, end: ProjectPosition, allow_overlap: bool = True,
                    checkpoint: Callable[[], None] | None = None, *,
                    resolve_track: Callable[[dict, str], str] | None = None) -> CreatePartResult:
    from .host import checked, project_track_grid

    if (not name.strip() or len(name.encode("utf-16-le")) // 2 > 255
            or any(ord(char) < 32 or ord(char) == 127 for char in name)):
        raise ValueError("Use a nonempty Part name of at most 255 UTF-16 code units without control characters.")
    started = perf_counter_ns()
    uses_grid = isinstance(start, Position) or isinstance(end, Position)
    tracks, grid = project_track_grid(session, project, uses_grid, view="tracks")
    # Resolve names and qualify the exact ref/path against the same fresh frame.
    if resolve_track is not None and track_id is not None:
        track_id = resolve_track(tracks, track_id)
    track_id, track_ref, path = _target(project, tracks, track_id)
    endpoints = (start, end)
    ticks, seconds = _positions(session, project, endpoints, grid)
    policy = "allow_overlap" if allow_overlap else "refuse_overlap"
    scope = f"expected_pid={project.pid}:expected_root={project.root}"
    prepared = perf_counter_ns()
    try:
        preview = checked(session, f"preview_create_midi_part:{scope}:track_path={path}:track_ref={track_ref}"
                           f":start={seconds[0]:.17g}:end={seconds[1]:.17g}:name_utf8={name.encode('utf-8').hex()}"
                           f":overlap_policy={policy}")
    except BridgeError as exc:
        if "overlaps_existing_Part" not in str(exc):
            raise
        raise BridgeError(f"{exc} {overlap_hint(session, project, track_id, seconds, grid)}", outcome=exc.outcome,
                          request_id=exc.request_id) from exc
    token = preview.get("plan_token")
    if (not _valid_token(token) or preview.get("read_only") is not True
            or preview.get("two_complete_snapshots_stable") is not True
            or preview.get("factory_called") is not False or preview.get("Submit_called") is not False
            or [preview.get("requested_start_seconds"), preview.get("requested_end_seconds")] != seconds):
        raise BridgeError("Cubase did not expose a stable empty Part creation plan.", request_id=preview["id"])
    # Deploy 33: no second grid/tick read to re-check our own conversion (the plan token pins the seconds).

    result: CreatePartResult = {"project_id": project.id, "track_id": track_id, "name": name,
                                "status": "incomplete", "outcome": "not_submitted"}
    _attach_capture(result, "preview", preview)
    if preview.get("id") is not None:
        result["preview_request_id"] = str(preview["id"])
    # Client wall clock, including mailbox waits, distinct from native capture time and UI stalls.
    planned = perf_counter_ns()
    timing = {"target_and_time": (prepared - started) // 1000, "preview": (planned - prepared) // 1000}
    result["part_client_elapsed_us"] = timing
    recovered = False
    pre = None
    try:
        # Pass 4: create + its receipt retain travel in one transaction when the bridge has transactions.
        reply = _txn.queued_write(session, f"create_midi_part:{scope}:expected_plan={token}", checkpoint)
        pre = _txn.pre_retain(session, reply, lambda f: (
            f"control_created_midi_part:{scope}:receipt_id={f('receipt_id')}:action=retain"))
        _txn.force(reply)
    except PreWriteRefusal as exc:
        # Preserve the existing MCP tool error. Studio callers get the same
        # diagnostics in structured form when the raw reply reaches us.
        if exc.operation != "create_midi_part" or not _before_factory(exc.reply):
            raise
        stage = exc.reply.get("conflict_stage")
        if not isinstance(stage, str) or not stage:
            raise
        detail = exc.reply.get("conflict_detail")
        reason = f"{stage} ({detail})" if isinstance(detail, str) and detail else stage
        raise PreWriteRefusal(exc.operation, exc.code, f"At {reason}. {exc.hint}",
                              exc.request_id, exc.reply) from exc
    except BridgeError as exc:
        pre = None  # the exchange failed: a recovered creation is retained on its own below
        timing["create_exchange"] = (perf_counter_ns() - planned) // 1000
        result["failure_phase"] = "create_exchange"
        result.update(outcome="unknown" if exc.outcome == "unknown" else "not_submitted", error=str(exc))
        request_id = exc.request_id
        if request_id is not None:
            result["request_id"] = str(request_id)
        if exc.outcome != "unknown" or type(request_id) is not int or not 0 < request_id < 2**64:
            return result
        result["receipt_id"] = f"{request_id:016x}"
        reply = _wait_original_archive(session, project, request_id)
        if not _original_creation_matches(reply, preview, request_id, track_ref, path, name):
            return result
        recovered = True
        result["recovered_from_archive"] = True
        result.pop("error")
        result.pop("failure_phase")
    else:
        timing["create_exchange"] = (perf_counter_ns() - planned) // 1000
    result["request_id"] = str(reply["id"])
    _attach_capture(result, "create", reply)
    _describe_refusal(result, reply)
    settled = _txn.settled_text(reply)
    if settled:
        result["failure_phase"] = "transaction"
        result.update(outcome="unknown" if _txn.outcome_unknown(reply) else "not_submitted", error=settled)
        return result
    ref, receipt = reply.get("new_Part_ref"), reply.get("receipt_id")
    actual = [reply.get(f"effective_{bound}_seconds") for bound in ("start", "end")]
    if (not all(reply.get(flag) is True for flag in _CREATE_PROOF_FLAGS)
            or reply.get("new_Part_child_count") != 0 or not isinstance(ref, str) or not _REF.fullmatch(ref)
            or not _valid_token(receipt) or not all(type(value) in (float, int) and isfinite(value) for value in actual)
            or actual[0] >= actual[1]):
        not_submitted = reply.get("Submit_called") is False or result.get("factory_called") is False
        result["failure_phase"] = "before_factory" if result.get("factory_called") is False else "create_result"
        result.update(outcome="not_submitted" if not_submitted else "unknown",
                      error=reply.get("error") or "Cubase did not verify the requested empty MIDI Part.")
        return result
    result.update(part_id=f"{project.id}.{ref}", start_project_seconds=actual[0],
                  end_project_seconds=actual[1], outcome="applied_pending")
    if ticks[0] is not None:
        result["requested_start_project_tick"] = ticks[0]
    if ticks[1] is not None:
        result["requested_end_project_tick"] = ticks[1]
    if recovered and not _inspect_retain_eligibility(session, project, receipt, ref):
        result["failure_phase"] = "retain_eligibility"
        result["error"] = "The archived creation is verified. Its original receipt is pending a qualified Retain."
        return result
    try:
        retained = _txn.retain_now(session, pre,
                                   f"control_created_midi_part:{scope}:receipt_id={receipt}:action=retain")
    except BridgeError as exc:
        result["failure_phase"] = "retain_exchange"
        result["error"] = str(exc)
        if exc.request_id is not None:
            result["retain_request_id"] = str(exc.request_id)
        return result
    result["retain_request_id"] = str(retained.get("id") or result["request_id"])
    if _txn.by_transaction(retained):
        pass  # one receipt for the whole transaction: nothing per item to release
    elif (retained.get("ok") is not True or retained.get("receipt_released") is not True
            or retained.get("new_Part_ref") != ref or retained.get("history_command_called") is not False
            or retained.get("project_content_changed") is not False
            or (recovered and (
                retained.get("receipt_id") != receipt
                or retained.get("known_original_creation_effect_verified") is not True
                or retained.get("metadata_only") is not True
                or retained.get("mutation_submitted") is not False
            ))):
        result["failure_phase"] = "retain_result"
        result["error"] = retained.get("error") or "Cubase has not confirmed release of the original creation."
        return result
    result.update(status="applied", outcome="retained")
    # Only report overlap when native preview actually observed overlapping Part refs (never match config key
    # `overlap_policy`, which previously triggered false overlap notes even on empty tracks and touching Parts).
    overlap_refs = [str(r) for r in (preview.get("overlapping_Part_refs") or []) if isinstance(r, str) and r]
    if overlap_refs:
        conflicts = _overlap_conflicts(
            session, project, track_id, float(actual[0]), float(actual[1]),
            exclude_part_id=result["part_id"], overlap_refs=overlap_refs, grid=grid,
            new_ticks=(ticks[0], ticks[1]),
        )
        if conflicts:
            result["overlaps"] = conflicts  # type: ignore[typeddict-unknown-key]
            result["overlap"] = {"overlapping_Part_refs": overlap_refs, "count": len(conflicts)}  # type: ignore[typeddict-unknown-key]
            desc = "; ".join(
                f"{c.get('name')!r} (id {c.get('id')}, overlap "
                f"{c['overlap_range'].get('start', str(c['overlap_range']['start_seconds']) + 's')}-"
                f"{c['overlap_range'].get('end', str(c['overlap_range']['end_seconds']) + 's')})"
                for c in conflicts[:4]
            )
            result["note"] = (  # type: ignore[typeddict-unknown-key]
                f"The new Part overlaps existing Part(s) on this track: {desc}. Where Parts overlap Cubase plays the top one."
            )
        else:
            # Native preview flagged overlapping refs, e.g. arrangement read unavailable in mock tests.
            result["overlap"] = {"overlapping_Part_refs": overlap_refs}  # type: ignore[typeddict-unknown-key]
            result["note"] = (  # type: ignore[typeddict-unknown-key]
                "The new Part overlaps an existing Part on this track; where Parts overlap Cubase plays the top one."
            )
    return result
