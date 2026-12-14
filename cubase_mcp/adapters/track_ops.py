"""Track rename, mixer identity join, track color, project switch, selection, track delete, and folder grouping."""

from __future__ import annotations

from collections.abc import Callable
import re
from typing import TYPE_CHECKING, Any, Literal, NotRequired, TypedDict

from ..core import transaction as txn
from ..core.mailbox import BridgeError, MailboxSession
from ..core.prewrite_refusals import PreWriteRefusal

if TYPE_CHECKING:
    from ..core.host import Part, Project

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_TOKEN16 = re.compile(r"[0-9a-f]{16}")
_PROJECT_WINDOW_VT_RVA = "0x60f6150"


class TrackRenameResult(TypedDict):
    track_identity: str
    before_name: str
    after_name: str
    status: Literal["applied", "no_change", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    result_unknown: NotRequired[bool]
    error: NotRequired[str]


class TrackSelectionResult(TypedDict):
    project_id: str
    requested_track_ids: list[str]
    effective_track_ids: NotRequired[list[str]]
    selected_track_ids: list[str] | None
    selection_complete: bool
    selection_source: NotRequired[str]
    result_unknown: NotRequired[bool]
    receipt_id: NotRequired[str]
    selection_receipt_preserved: NotRequired[bool]
    status: Literal["applied", "no_change", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


class PartSelectionResult(TypedDict):
    project_id: str
    requested_part_ids: list[str]
    selected_part_ids: list[str] | None
    selection_complete: bool
    selection_source: NotRequired[str]
    result_unknown: NotRequired[bool]
    status: Literal["applied", "no_change", "incomplete"]
    track_selection_preserved: NotRequired[bool]
    request_id: NotRequired[str | None]
    error: NotRequired[str]


class TrackRemoveResult(TypedDict):
    project_id: str
    removed_track_ids: list[str]
    status: Literal["applied", "incomplete"]
    request_id: NotRequired[str | None]
    reconcile_request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    receipt_id: NotRequired[str]
    result_unknown: NotRequired[bool]
    error: NotRequired[str]


class TrackFolderResult(TypedDict):
    project_id: str
    folder_track_id: str | None
    grouped_track_ids: list[str]
    status: Literal["applied", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


class ProjectSwitchResult(TypedDict):
    target_root: str
    status: Literal["applied", "no_change", "incomplete"]
    changed: bool
    request_id: NotRequired[str | None]
    error: NotRequired[str]


def _validate_track_name(name: str) -> bytes:
    if not isinstance(name, str) or not name.strip():
        raise ValueError("Track name must be a non-empty string.")
    if any(ord(c) < 32 or ord(c) == 127 for c in name):
        raise ValueError("Track name must not contain control characters.")
    if len(name.encode("utf-16-le")) // 2 > 255:
        raise ValueError("Track name exceeds Cubase's 255 UTF-16 code unit limit.")
    raw = name.encode("utf-8")
    if not 1 <= len(raw) <= 1020:
        raise ValueError("Track name UTF-8 length must be 1..1020 bytes.")
    return raw


def resolve_project_hwnd(
    session: MailboxSession,
    project: Project,
    *,
    current_track_refs: list[str] | None = None,
    target_track_refs: list[str] | None = None,
) -> str:
    """Resolve the active Project window's verified native HWND hex token without stealing focus."""
    reply = session.call("inspect_native_window_controllers")
    if reply.get("ok") is not True or not isinstance(reply.get("windows"), list):
        raise BridgeError(
            reply.get("error") or "Cubase could not list native window controllers.",
            request_id=reply.get("id"),
        )
    candidates: dict[str, str] = {}
    for win in reply["windows"]:
        if not isinstance(win, dict):
            continue
        if str(win.get("owner_vtable_rva") or "").lower() != _PROJECT_WINDOW_VT_RVA:
            continue
        pd = win.get("platform_descriptor") or {}
        if (not isinstance(pd, dict) or pd.get("available") is not True or pd.get("hwnd_binding_verified") is not True
                or pd.get("hwnd_process_id", project.pid) != project.pid or pd.get("hwnd_thread_id", project.thread) != project.thread):
            continue
        hwnd_hex = pd.get("hwnd_token")
        if not isinstance(hwnd_hex, str) or not _HANDLE.fullmatch(hwnd_hex):
            continue
        document = str(win.get("document_token") or "").lower().removeprefix("0x")
        candidates[hwnd_hex] = document
    exact_matches = [hwnd for hwnd, document in candidates.items() if document == project.root.lower()]
    if len(exact_matches) == 1:
        return exact_matches[0]
    unbound = [hwnd for hwnd, document in candidates.items() if document in ("", "0")]
    if len(unbound) == len(candidates) == 1:
        return unbound[0]
    if current_track_refs is not None and target_track_refs and not exact_matches:
        current = _sorted_hex_csv(current_track_refs)
        target = _sorted_hex_csv(target_track_refs)
        verified = []
        for hwnd in unbound:
            preview = session.call(
                f"preview_project_track_selection:{project.wire}:hwnd={hwnd}"
                f":current={current}:target={target}:side_effect_policy=keep_native_behavior"
            )
            token = preview.get("plan_token")
            if (preview.get("ok") is True and preview.get("read_only") is True and preview.get("bulk_selection_calls") == 0
                    and preview.get("pid") == project.pid and preview.get("thread") == project.thread
                    and isinstance(token, str) and _TOKEN16.fullmatch(token)
                    and preview.get("current_selected_track_refs") == (current.split(",") if current != "-" else [])
                    and preview.get("requested_track_refs") == target.split(",")):
                verified.append(hwnd)
        if len(verified) == 1:
            return verified[0]
    raise BridgeError("Could not uniquely resolve the active Project window HWND.")


def rename_root_track(
    session: MailboxSession,
    current_name: str,
    new_name: str,
    *,
    occurrence_index: int | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> TrackRenameResult:
    """Rename one root-level track by its exact current name and retain the native receipt."""
    before_bytes = _validate_track_name(current_name)
    after_bytes = _validate_track_name(new_name)

    snap = session.call("inspect_root_track_names")
    if snap.get("ok") is not True or not isinstance(snap.get("tracks"), list):
        raise BridgeError(snap.get("error") or "Cubase could not list root-level track names.", request_id=snap.get("id"))

    matches = [
        row
        for row in snap["tracks"]
        if isinstance(row, dict) and row.get("name") == current_name and isinstance(row.get("track_identity"), str)
    ]
    if not matches:
        ci = [
            row
            for row in snap["tracks"]
            if isinstance(row, dict)
            and isinstance(row.get("name"), str)
            and row["name"].casefold() == current_name.casefold()
            and isinstance(row.get("track_identity"), str)
        ]
        if len(ci) == 1:
            matches = ci
            current_name = ci[0]["name"]
            before_bytes = current_name.encode("utf-8")
    if not matches:
        raise BridgeError(
            f"No root-level track named {current_name!r} was found. "
            "Note: tracks nested inside folders cannot be renamed via rename_root_track."
        )
    if len(matches) > 1:
        if occurrence_index is not None and 0 <= occurrence_index < len(matches):
            chosen = matches[occurrence_index]
        else:
            raise BridgeError(
                f"Multiple root-level tracks share the name {current_name!r} ({len(matches)} found). "
                "Specify occurrence_index (0-based) or pass a track ID from project_overview."
            )
    else:
        chosen = matches[0]

    identity = chosen["track_identity"]
    if before_bytes == after_bytes:
        return {
            "track_identity": identity,
            "before_name": current_name,
            "after_name": new_name,
            "status": "no_change",
        }

    wire = f"rename_root_track:{identity}:{before_bytes.hex()}:{after_bytes.hex()}"
    result: TrackRenameResult = {
        "track_identity": identity,
        "before_name": current_name,
        "after_name": new_name,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    request_id = str(reply["id"])
    result["request_id"] = request_id
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("changed") is False:
        result["status"] = "no_change"
        return result
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        if reply.get("submitted") is True and reply.get("undo_available") is True:
            try:
                session.call("undo_root_track_rename", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify the track rename."
        return result

    try:
        kept = session.call("retain_root_track_rename", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Track renamed (request {request_id}), but receipt finalization failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Track renamed, but receipt was not released."
        return result
    result["after_name"] = reply.get("actual_name") or new_name
    result["status"] = "applied"
    return result


def rename_track_by_ref(
    session: MailboxSession, project: Project, ref: str, current_name: str, new_name: str,
    checkpoint: Callable[[], None] | None = None,
) -> TrackRenameResult:
    encoded = _validate_track_name(new_name).hex()
    if not _HANDLE.fullmatch(ref):
        raise ValueError("Use an exact track reference from the current project.")
    result: TrackRenameResult = {
        "track_identity": f"{project.id}.{ref}", "before_name": current_name,
        "after_name": new_name, "status": "incomplete",
    }
    try:
        reply, pre = txn.write_with_retain(session, f"rename_track_by_ref:{project.wire}:track_ref={ref}:new_name_utf8_hex={encoded}", lambda f: f"retain_track_rename_by_ref:{project.wire}:mutation_request_id={f('mutation_request_id')}", checkpoint)
    except BridgeError as error:
        result.update(request_id=str(error.request_id) if error.request_id is not None else None,
                      result_unknown=error.outcome == "unknown", error=str(error))
        return result
    request_id = str(reply["id"])
    result["request_id"] = request_id
    before, after = reply.get("before"), reply.get("after")
    verified_after = isinstance(after, dict) and after.get("track_ref") == ref and after.get("name") == new_name
    verified_before = isinstance(before, dict) and before.get("track_ref") == ref and isinstance(before.get("name"), str)
    if verified_before:
        result["before_name"] = before["name"]
    if reply.get("ok") is True and reply.get("no_op") is True and reply.get("submitted") is False and verified_after:
        result.update(status="no_change", before_name=new_name)
        return result
    if not (reply.get("ok") is True and reply.get("submitted") is True and reply.get("effect_verified") is True
            and reply.get("history_ownership") is True and reply.get("retain_available") is True
            and reply.get("mutation_request_id") == request_id and verified_before and verified_after):
        result["result_unknown"] = reply.get("result_unknown") is True or reply.get("submitted") is True
        result["error"] = reply.get("error") or "Cubase did not verify the scoped track rename."
        return result
    try:
        keep = txn.retain_now(session, pre, f"retain_track_rename_by_ref:{project.wire}:mutation_request_id={request_id}")
    except BridgeError as error:
        result["retain_request_id"] = str(error.request_id) if error.request_id is not None else None
        result["error"] = f"Rename verified, but Cubase has not confirmed receipt release. {error}"
        return result
    result["retain_request_id"] = str(keep["id"])
    if keep.get("ok") is True and keep.get("receipt_released") is True and keep.get("mutation_request_id") == request_id:
        result["status"] = "applied"
    else:
        result["error"] = keep.get("error") or "Rename verified, but Cubase has not confirmed receipt release."
    return result


def resolve_track_mixer_channel_id(session: MailboxSession, project: Project, track_ref: str) -> str | None:
    """Resolve an Audio or Instrument project track ref to its native mixer channel ID without guessing by name."""
    if not _HANDLE.fullmatch(track_ref):
        return None
    try:
        reply = session.call(f"inspect_project_track_mixer_identity:{project.wire}:track_ref={track_ref}")
    except BridgeError:
        return None
    if (
        reply.get("ok") is True
        and reply.get("read_only") is True
        and reply.get("join_is_native_identity") is True
        and reply.get("channel_handle_verified") is True
        and isinstance(reply.get("channel_track_id"), str)
    ):
        return f"{project.id}.{reply['channel_track_id']}"
    return None


def read_track_color(session: MailboxSession, project: Project, track_ref: str) -> int | None:
    """Read a track's Cubase color palette index (read-only; returns None if unavailable)."""
    if not _HANDLE.fullmatch(track_ref):
        return None
    try:
        reply = session.call(f"inspect_project_track_color:{project.wire}:track_ref={track_ref}")
    except BridgeError:
        return None
    if reply.get("ok") is True and reply.get("index_available") is True and type(reply.get("palette_index")) is int:
        return reply["palette_index"]
    return None


def _sorted_hex_csv(refs: list[str]) -> str:
    if not refs:
        return "-"
    ordered = sorted(set(refs), key=lambda r: int(r, 16))
    return ",".join(ordered)


def _selection_ids(project: Project, refs: Any) -> list[str] | None:
    """Native empty selection is []; missing or incomplete evidence is None."""
    if (not isinstance(refs, list) or any(not isinstance(ref, str) or not _HANDLE.fullmatch(ref) for ref in refs)
            or len(set(refs)) != len(refs)):
        return None
    return [f"{project.id}.{ref}" for ref in refs]


def _selection_error(result: dict, exc: BridgeError) -> None:
    result.update(error=str(exc), result_unknown=exc.outcome == "unknown")
    if exc.request_id is not None:
        result["request_id"] = str(exc.request_id)


def select_project_tracks(
    session: MailboxSession,
    project: Project,
    current_refs: list[str],
    target_refs: list[str],
    *,
    hwnd: str | None = None,
    checkpoint: Callable[[], None] | None = None,
    use_current: bool = False,
) -> TrackSelectionResult:
    """Replace the whole selection once. The host decides eligibility and Folder forwarding."""
    for r in (*current_refs, *target_refs):
        if not isinstance(r, str) or not _HANDLE.fullmatch(r):
            raise ValueError(f"Invalid track ref: {r!r}.")
    target_refs = list(dict.fromkeys(target_refs))
    result: TrackSelectionResult = {
        "project_id": project.id,
        "requested_track_ids": [f"{project.id}.{r}" for r in target_refs],
        "selected_track_ids": None, "selection_complete": False, "status": "incomplete",
    }
    win_hwnd = hwnd or resolve_project_hwnd(session, project, current_track_refs=current_refs, target_track_refs=target_refs)
    scope = (f"{project.wire}:hwnd={win_hwnd}:current={_sorted_hex_csv(current_refs)}"
             f":target={_sorted_hex_csv(target_refs)}")
    policy = ":side_effect_policy=keep_native_behavior"
    try:
        if use_current and project.supports("select_project_tracks_current"):
            command = f"select_project_tracks_current:{scope}{policy}"
        else:
            prev = session.call(f"preview_project_track_selection:{scope}{policy}")
            plan_token = prev.get("plan_token")
            if prev.get("ok") is not True or not isinstance(plan_token, str) or not _TOKEN16.fullmatch(plan_token):
                result.update(request_id=str(prev.get("id")), error=prev.get("error") or "Track selection preview failed.")
                return result
            command = f"set_project_track_selection:{scope}:expected_plan={plan_token}{policy}"
        reply = session.call(command, writes=True, checkpoint=checkpoint)
    except PreWriteRefusal as exc:
        reply = exc.reply
    except BridgeError as exc:
        _selection_error(result, exc)
        return result
    if reply.get("id") is not None:
        result["request_id"] = str(reply["id"])
    verified = reply.get("ok") is True and (reply.get("noop") is True
                                            or reply.get("formal_model_selection_effect_verified") is True)
    effective = _selection_ids(project, reply.get("effective_model_target_refs"))
    if effective is not None:
        result["effective_track_ids"] = effective
    if reply.get("observed_selection_complete") is True:
        selected = _selection_ids(project, reply.get("observed_selected_track_refs"))
        if selected is not None:
            result.update(selected_track_ids=selected, selection_complete=True, selection_source="native_observation")
    elif "observed_selection_complete" not in reply and verified and effective is not None:
        # Pre-D75: the guarded membership comparison proves exactly the effective set,
        # which may include tracks forwarded by Cubase when a Folder is selected.
        result.update(selected_track_ids=effective, selection_complete=True, selection_source="verified_effective_set")

    rec_id = str(reply.get("receipt_id") or "")
    preserved = reply.get("selection_receipt_preserved") is True
    if preserved:
        result["selection_receipt_preserved"] = True
        if _HANDLE.fullmatch(rec_id):
            result["receipt_id"] = rec_id
    if not verified:
        result["error"] = reply.get("error") or "Cubase did not verify the track selection change."
        return result
    if preserved:
        if not _HANDLE.fullmatch(rec_id):
            result["error"] = "The native Folder selection receipt ID was unavailable."
            return result
        try:
            kept = session.call(
                f"retain_project_track_selection:{project.wire}:receipt_id={rec_id}", writes=True)
        except (BridgeError, PreWriteRefusal) as exc:
            result.update(error=str(exc), result_unknown=getattr(exc, "outcome", None) == "unknown")
            if exc.request_id is not None:
                result["retain_request_id"] = str(exc.request_id)
            return result
        result["retain_request_id"] = str(kept["id"])
        if kept.get("ok") is not True or kept.get("receipt_released") is not True:
            result["error"] = kept.get("error") or "Track selection succeeded, but Folder receipt was not released."
            return result
        result["selection_receipt_preserved"] = False
    selected = result["selected_track_ids"]
    if selected is not None and set(selected) != set(effective if effective is not None else result["requested_track_ids"]):
        result["error"] = "Cubase reported a different track selection."
        return result
    result["status"] = "no_change" if reply.get("noop") is True else "applied"
    return result


def select_project_midi_parts(
    session: MailboxSession,
    project: Project,
    current_selected_refs: list[str],
    target_parts: list[Part],
    *,
    hwnd: str | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> PartSelectionResult:
    """Use the Project's MIDI Part selection store. Its observed membership can be partial on failure."""
    target_parts = list({p.ref: p for p in target_parts}.values())
    result: PartSelectionResult = {
        "project_id": project.id, "requested_part_ids": [p.id for p in target_parts],
        "selected_part_ids": None, "selection_complete": False, "status": "incomplete",
    }
    if set(current_selected_refs) == {p.ref for p in target_parts}:
        result.update(selected_part_ids=_selection_ids(project, current_selected_refs), selection_complete=True,
                      selection_source="current_part_selection", status="no_change")
        return result

    win_hwnd = hwnd or resolve_project_hwnd(session, project)
    exp_wire = ",".join(current_selected_refs) if current_selected_refs else "none"
    parts_wire = ";".join(f"{p.path},{p.ref}" for p in target_parts) if target_parts else "none"
    try:
        reply = session.call(
            f"set_project_midi_part_selection:{project.wire}:hwnd={win_hwnd}"
            f":expected_selected={exp_wire}:parts={parts_wire}",
            writes=True,
            checkpoint=checkpoint,
        )
    except PreWriteRefusal as exc:
        reply = exc.reply
    except BridgeError as exc:
        _selection_error(result, exc)
        return result
    if reply.get("id") is not None:
        result["request_id"] = str(reply["id"])
    if "selection_tree_and_history_preserved" in reply:
        result["track_selection_preserved"] = reply["selection_tree_and_history_preserved"] is True
    if reply.get("current_selected_set_complete") is True:
        selected = _selection_ids(project, reply.get("current_selected_part_ids"))
        if selected is not None:
            result.update(selected_part_ids=selected, selection_complete=True, selection_source="native_observation")
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        result["error"] = reply.get("error") or "Cubase did not verify MIDI part selection."
        return result
    if result["selection_complete"] and set(result["selected_part_ids"]) != set(result["requested_part_ids"]):
        result["error"] = "Cubase reported a different MIDI Part selection."
        return result
    result["status"] = "no_change" if reply.get("selection_mutation_calls") == 0 else "applied"
    return result


def remove_project_tracks(
    session: MailboxSession,
    project: Project,
    target_refs: list[str],
    *,
    content_policy: Literal["refuse_contents", "include_contents", "include_folder_contents"] = "refuse_contents",
    hwnd: str | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> TrackRemoveResult:
    """Preview, remove, and retain removal of currently-selected root MIDI/Folder tracks."""
    if not 1 <= len(target_refs) <= 64:
        raise ValueError("Provide 1..64 track refs to remove.")
    for r in target_refs:
        if not _HANDLE.fullmatch(r):
            raise ValueError(f"Invalid track ref: {r!r}.")
    win_hwnd = hwnd or resolve_project_hwnd(session, project, current_track_refs=target_refs, target_track_refs=target_refs)
    sel_wire = ",".join(target_refs)
    result: TrackRemoveResult = {
        "project_id": project.id,
        "removed_track_ids": [],
        "status": "incomplete",
    }
    # The native remove recomputes the preview fingerprint and refuses before any write
    # ("removal_preview_conflict_repreview_required", Interpret_called=false) when the project context moved
    # between preview and remove (seen live on 7583990f for a folder delete). One fresh preview is the
    # documented recovery; a second conflict is reported as-is.
    for attempt in range(2):
        prev = session.call(
            f"preview_remove_project_tracks:{project.wire}:hwnd={win_hwnd}:selected={sel_wire}"
            f":side_effect_policy=keep_native_behavior:content_policy={content_policy}"
        )
        plan_token = prev.get("plan_token")
        if prev.get("ok") is not True or prev.get("can_remove") is not True or not isinstance(plan_token, str) or not _TOKEN16.fullmatch(plan_token):
            result.update(
                request_id=str(prev.get("id")),
                error=prev.get("error")
                or "Track removal preview refused. Note: build 57f1 only supports removing root MIDI and Folder tracks.",
            )
            return result

        try:
            reply = session.call(
                f"remove_project_tracks:{project.wire}:hwnd={win_hwnd}:selected={sel_wire}"
                f":expected_plan={plan_token}:side_effect_policy=keep_native_behavior:content_policy={content_policy}",
                writes=True,
                checkpoint=checkpoint,
            )
        except BridgeError as exc:
            result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
            return result
        if (attempt == 0 and reply.get("ok") is False and reply.get("Interpret_called") is False
                and reply.get("error") == "removal_preview_conflict_repreview_required"):
            result["repreviewed_after"] = str(reply.get("id"))
            continue
        break
    req_id = str(reply["id"])
    result["request_id"] = req_id
    rec_id = reply.get("receipt_id")
    if not isinstance(rec_id, str) or not _HANDLE.fullmatch(rec_id):
        result["error"] = reply.get("error") or "Cubase did not return a valid track removal receipt."
        return result

    verified = reply.get("ok") is True and reply.get("effect_verified") is True
    if not verified and reply.get("reconcile_available") is True:
        result.update(receipt_id=rec_id, result_unknown=True)
        if (
            not project.supports("reconcile_track_removal")
            or reply.get("Interpret_called") is not True
            or reply.get("receipt_preserved") is not True
            or type(reply["id"]) is not int
            or int(rec_id, 16) != reply["id"]
        ):
            result["error"] = reply.get("error") or "Cubase did not qualify the original removal receipt for reconciliation."
            return result
        try:
            reconciled = session.call(
                f"reconcile_track_removal:{project.wire}:receipt_id={rec_id}", writes=True,
            )
        except BridgeError as exc:
            result.update(reconcile_request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
            return result
        result["reconcile_request_id"] = str(reconciled["id"])
        if not (
            reconciled.get("ok") is True
            and reconciled.get("receipt_id") == rec_id
            and reconciled.get("receipt_preserved") is True
            and reconciled.get("effect_verified") is True
            and reconciled.get("native_history_owned") is True
            and reconciled.get("Interpret_called") is False
            and reconciled.get("history_command_called") is False
            and reconciled.get("project_mutated") is False
        ):
            result["error"] = reconciled.get("error") or "Cubase could not verify the effect and ownership of the original removal."
            # Only the two "effect can never be proven" refusals for THIS receipt get the tree-proof release.
            if reconciled.get("receipt_id") == rec_id and reconciled.get("error") in _UNPROVABLE_REMOVAL_ERRORS:
                return _release_unverified_removal(session, project, rec_id, target_refs, result)
            return result
        result.pop("result_unknown")
    elif not verified:
        if reply.get("undo_available") is True:
            try:
                session.call(f"undo_track_removal:{project.wire}:receipt_id={rec_id}", writes=True)
            except BridgeError:
                pass
        elif reply.get("Interpret_called") is True and reply.get("receipt_preserved") is True:
            result.update(receipt_id=rec_id, result_unknown=True)
        result["error"] = reply.get("error") or "Cubase did not verify track removal."
        return result

    try:
        kept = session.call(f"retain_track_removal:{project.wire}:receipt_id={rec_id}", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Tracks removed (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Tracks removed, but receipt was not released."
        return result
    result.update(removed_track_ids=[f"{project.id}.{r}" for r in target_refs], status="applied")
    return result


def read_history_tops(session: MailboxSession) -> dict:
    """Current undo/redo top tokens of the active project's history (bridge op inspect_project_history_tops)."""
    reply = session.call("inspect_project_history_tops")
    if reply.get("ok") is not True:
        raise BridgeError(reply.get("error") or "Cubase could not read the project history tops.", request_id=reply.get("id"))
    return {"undo_entry": reply.get("undo_entry"), "redo_entry": reply.get("redo_entry"),
            "inhibited": reply.get("inhibited_or_active_group") is True}


def remove_tracks_any(
    session: MailboxSession,
    project: Project,
    target_refs: list[str],
    *,
    content_policy: Literal["refuse_contents", "include_contents", "include_folder_contents"] = "refuse_contents",
    hwnd: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Deploy 16: select exactly `target_refs` and run Cubase's Remove Selected Tracks in ONE native request.

    The bridge previews (read only), then selects, runs the stock command with its action-local No Dialog tag
    on the verified Project receiver, and proves the effect class-agnostically. Anything refused after selecting
    restores the previous selection natively. No receipt is kept; undo is the project history's own."""
    if not 1 <= len(target_refs) <= 64:
        raise ValueError("Provide 1..64 track refs to remove.")
    for r in target_refs:
        if not _HANDLE.fullmatch(r):
            raise ValueError(f"Invalid track ref: {r!r}.")
    sel_wire = ",".join(target_refs)
    out: dict[str, Any] = {"status": "refused", "submitted": False}
    for attempt in range(2):
        prev = session.call(
            f"preview_remove_tracks_any:{project.wire}:hwnd={hwnd}:selected={sel_wire}"
            f":side_effect_policy=keep_native_behavior:content_policy={content_policy}"
        )
        out["preview_request_id"] = str(prev.get("id"))
        token = prev.get("plan_token")
        if prev.get("ok") is not True or not isinstance(token, str) or not _TOKEN16.fullmatch(token):
            out["error"] = prev.get("error") or "Cubase refused the removal preview."
            return out
        out["preview"] = {k: prev.get(k) for k in ("removal_scope", "vanishable_container_refs", "current_selected_track_refs",
                                                     "undo_entry", "redo_entry")}
        try:
            reply = session.call(
                f"remove_tracks_any:{project.wire}:hwnd={hwnd}:selected={sel_wire}:expected_plan={token}"
                f":side_effect_policy=keep_native_behavior:content_policy={content_policy}",
                writes=True, checkpoint=checkpoint,
            )
        except BridgeError as exc:
            out.update(status="unknown" if exc.outcome == "unknown" else "refused", submitted=exc.outcome == "unknown",
                       request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
            return out
        out["request_id"] = str(reply.get("id"))
        if (attempt == 0 and reply.get("ok") is False and reply.get("Interpret_called") is False
                and reply.get("selection_setter_called") is False
                and reply.get("error") == "removal_preview_conflict_repreview_required"):
            out["repreviewed_after"] = out["request_id"]
            continue
        break
    out["native"] = {k: v for k, v in reply.items() if k not in ("id", "pid", "thread", "protocol")}
    if reply.get("Interpret_called") is not True:
        out.update(status="refused", submitted=bool(reply.get("selection_setter_called")),
                   selection_restored=reply.get("selection_restored"),
                   error=reply.get("error") or "Cubase refused the removal before running it.")
        return out
    out.update(submitted=True, status="applied" if reply.get("ok") is True and reply.get("effect_verified") is True else "unverified",
               removed_refs=[r for r in reply.get("removed_refs") or [] if isinstance(r, str)],
               vanished_container_refs=[r for r in reply.get("vanished_container_refs") or [] if isinstance(r, str)],
               undo_entry_before=reply.get("undo_entry_before"), undo_entry_after=reply.get("undo_entry_after"),
               redo_entry_after=reply.get("redo_entry_after"))
    if out["status"] != "applied":
        out["error"] = reply.get("error") or "Cubase ran the removal but could not verify it."
    return out


_UNPROVABLE_REMOVAL_ERRORS = frozenset({
    "deferred_removal_complete_stable_effect_unproven",
    "deferred_removal_original_history_boundary_unavailable",
})


def _release_unverified_removal(session: MailboxSession, project: Project, rec_id: str,
                                target_refs: list[str], result: dict) -> dict:
    """Deploy-7: settle a removal whose effect Cubase could not own (e.g. it auto-selected a track class the
    post-frame check refused, or later writes moved the history top). Builds d4ab4985+ release the receipt
    only on a selection-free tree proof (targets absent, every other track present) and never claim Undo.
    Older builds refuse (partial_removal_not_retainable); then the original incomplete result stands."""
    try:
        kept = session.call(f"retain_track_removal:{project.wire}:receipt_id={rec_id}", writes=True)
    except BridgeError as exc:
        result["release_error"] = str(exc)
        return result
    result["retain_request_id"] = str(kept["id"])
    if not (kept.get("ok") is True and kept.get("receipt_released") is True
            and kept.get("released_unverified_effect") is True and kept.get("targets_absent_verified") is True
            and kept.get("survivor_tracks_verified") is True and kept.get("native_history_owned") is False):
        result["release_error"] = kept.get("error") or "Cubase did not release the unverified removal receipt."
        return result
    result.pop("result_unknown", None)
    result.pop("error", None)
    result.update(
        status="applied",
        removed_track_ids=[f"{project.id}.{r}" for r in target_refs],
        receipt_released=True,
        undo_available=False,
        note=("Tracks are gone (independent track-tree check: targets absent, all other tracks present), but "
              "Cubase could not prove ownership of the history entry, so this removal cannot be undone by the "
              "tool. Use project_overview to confirm the remaining tracks."),
    )
    return result


def group_selected_tracks_to_folder(
    session: MailboxSession,
    project: Project,
    target_refs: list[str],
    *,
    hwnd: str | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> TrackFolderResult:
    """Move selected root MIDI/Instrument/Audio/Folder tracks into a new Folder track and immediately retain."""
    if not 1 <= len(target_refs) <= 64:
        raise ValueError("Provide 1..64 root track refs to group into a Folder.")
    win_hwnd = hwnd or resolve_project_hwnd(session, project)
    sel_wire = ",".join(target_refs)
    result: TrackFolderResult = {
        "project_id": project.id,
        "folder_track_id": None,
        "grouped_track_ids": [f"{project.id}.{r}" for r in target_refs],
        "status": "incomplete",
    }
    prev = session.call(
        f"preview_selected_tracks_new_folder:{project.wire}:hwnd={win_hwnd}:selected={sel_wire}"
        ":side_effect_policy=keep_native_behavior"
    )
    plan_token = prev.get("plan_token")
    if prev.get("ok") is not True or prev.get("can_create") is not True or not isinstance(plan_token, str) or not _TOKEN16.fullmatch(plan_token):
        result.update(request_id=str(prev.get("id")), error=prev.get("error") or "Folder grouping preview refused.")
        return result

    try:
        reply = session.call(
            f"create_selected_tracks_new_folder:{project.wire}:hwnd={win_hwnd}:selected={sel_wire}"
            f":expected_plan={plan_token}:side_effect_policy=keep_native_behavior",
            writes=True,
            checkpoint=checkpoint,
        )
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    req_id = str(reply["id"])
    result["request_id"] = req_id
    rec_id = reply.get("receipt_id")
    if reply.get("ok") is not True or reply.get("effect_verified") is not True or not isinstance(rec_id, str) or not rec_id:
        if reply.get("undo_available") is True and isinstance(rec_id, str) and rec_id:
            try:
                session.call(f"undo_track_folder_creation:{project.wire}:receipt_id={rec_id}", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify creating the Folder track."
        return result

    # CRITICAL: Immediately retain before any selection or history change (strict retain gate in 57f1!)
    try:
        kept = session.call(f"retain_track_folder_creation:{project.wire}:receipt_id={rec_id}", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Folder created (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Folder created, but receipt was not released."
        return result
    folder_ref = reply.get("new_folder_ref")
    result.update(
        folder_track_id=f"{project.id}.{folder_ref}" if isinstance(folder_ref, str) else None,
        status="applied",
    )
    return result


def activate_project(
    session: MailboxSession,
    pid: int,
    target_root: str,
    expected_active_root: str | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> ProjectSwitchResult:
    """Switch the active Cubase project background-safely via activate_native_project."""
    if not _HANDLE.fullmatch(target_root):
        raise ValueError(f"Invalid project root token: {target_root!r}.")
    exp = expected_active_root if expected_active_root else "none"
    wire = f"activate_native_project:expected_pid={pid}:target_root={target_root}:expected_active_root={exp}"
    result: ProjectSwitchResult = {"target_root": target_root, "status": "incomplete", "changed": False}
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    result["request_id"] = str(reply["id"])
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        result["error"] = reply.get("error") or "Cubase did not verify switching active project."
        return result
    changed = bool(reply.get("changed"))
    result.update(changed=changed, status="applied" if changed else "no_change")
    return result


# ---------------------------------------------------------------------------
# f994+ Native Track Color, Move-to-Folder, and Reorder Operations
# ---------------------------------------------------------------------------

def supports_track_color_edit(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in ("inspect_track_creation_palette", "set_project_track_color", "retain_track_color_edit", "undo_track_color_edit")
    )


def supports_track_move_reorder(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in ("move_tracks_to_folder", "reorder_project_tracks", "retain_project_track_move", "undo_project_track_move")
    )


def read_track_color_palette(session: MailboxSession, project: Project) -> dict:
    """Read the active project's native UColorSet palette indices and packed uint32 color values."""
    reply = session.call(f"inspect_track_creation_palette:{project.wire}")
    if reply.get("ok") is not True or reply.get("available") is not True or not isinstance(reply.get("choices"), list):
        raise BridgeError(
            reply.get("error") or "Cubase could not read the project track color palette (requires stopped transport).",
            request_id=reply.get("id"),
        )
    enriched_choices = []
    for item in reply["choices"]:
        if isinstance(item, dict):
            row = dict(item)
            raw_u32 = row.get("native_color_uint32")
            if isinstance(raw_u32, int):
                r = (raw_u32 >> 16) & 0xFF
                g = (raw_u32 >> 8) & 0xFF
                b = raw_u32 & 0xFF
                row["hex"] = f"#{r:02X}{g:02X}{b:02X}"
            enriched_choices.append(row)
        else:
            enriched_choices.append(item)
    return {
        "project_id": project.id,
        "palette_token": reply.get("palette_token"),
        "choice_count": len(enriched_choices),
        "choices": enriched_choices,
    }


def set_track_color(
    session: MailboxSession,
    project: Project,
    track_ref: str,
    palette_index: int,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Assign a project palette color through Cubase's native edit command."""
    if not _HANDLE.fullmatch(track_ref):
        raise ValueError(f"Invalid track ref: {track_ref!r}.")
    if type(palette_index) is not int or not 0 <= palette_index <= 511:
        raise ValueError("palette_index must be an integer in 0..511.")

    wire = f"set_project_track_color:{project.wire}:track_ref={track_ref}:palette_index={palette_index}"
    result: dict = {
        "project_id": project.id,
        "track_id": f"{project.id}.{track_ref}",
        "palette_index": palette_index,
        "status": "incomplete",
    }
    try:
        reply, pre = txn.write_with_retain(session, wire, lambda f: f"retain_track_color_edit:{project.wire}:mutation_request_id={f('mutation_request_id')}", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = str(reply["id"])
    result["request_id"] = req_id
    if reply.get("after") is not None:
        result["after"] = reply["after"]
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("effect_verified") is True:
        result["status"] = "no_change"
        return result

    mut_id = str(reply.get("mutation_request_id") or "")
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or reply.get("owned_history") is not True
        or mut_id != req_id
    ):
        if reply.get("submitted") is True and reply.get("owned_history") is True and mut_id:
            try:
                txn.undo_unless(session, reply, pre, f"undo_track_color_edit:{project.wire}:mutation_request_id={mut_id}")
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify setting the track color."
        return result

    try:
        kept = txn.retain_now(session, pre, f"retain_track_color_edit:{project.wire}:mutation_request_id={mut_id}")
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Track color updated (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Track color updated, but receipt was not released."
        return result
    result["status"] = "applied"
    return result


def _settle_track_move(
    session: MailboxSession,
    project: Project,
    wire: str,
    action_label: str,
    track_refs: list[str],
    checkpoint: Callable[[], None] | None,
) -> dict:
    result: dict = {
        "project_id": project.id,
        "action": action_label,
        "track_ids": [f"{project.id}.{r}" for r in track_refs],
        "status": "incomplete",
    }
    try:
        reply, pre = txn.write_with_retain(session, wire, lambda f: f"retain_project_track_move:{project.wire}:mutation_request_id={f('mutation_request_id')}", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = reply["id"]
    result["request_id"] = str(req_id)
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("changed") is False:
        result["status"] = "no_change"
        return result

    # NOTE: p0_track_move emits mutation_request_id as integer %llu!
    mut_id = reply.get("mutation_request_id")
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or str(mut_id) != str(req_id)
    ):
        if reply.get("submitted") is True and mut_id:
            try:
                txn.undo_unless(session, reply, pre, f"undo_project_track_move:{project.wire}:mutation_request_id={mut_id}")
            except BridgeError:
                pass
        result["error"] = reply.get("error") or f"Cubase did not verify track {action_label}."
        return result

    try:
        kept = txn.retain_now(session, pre, f"retain_project_track_move:{project.wire}:mutation_request_id={mut_id}")
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Track {action_label} succeeded (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or f"Track {action_label} succeeded, but receipt was not released."
        return result
    dest_ref = reply.get("destination_ref")
    result.update(
        destination_ref=dest_ref,
        staged_moves=reply.get("staged_moves"),
        status="applied",
    )
    return result


def move_tracks_to_folder(
    session: MailboxSession,
    project: Project,
    track_refs: list[str],
    folder_ref: str | None = None,
    *,
    before_ref: str | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Move 1..N MIDI/Audio/Instrument/Folder tracks into an existing Folder (or project root when folder_ref is None) (f994+)."""
    if not track_refs or len(set(track_refs)) != len(track_refs) or not all(_HANDLE.fullmatch(r) for r in track_refs):
        raise ValueError("Provide 1 or more distinct valid track refs.")
    if folder_ref is not None and not _HANDLE.fullmatch(folder_ref):
        raise ValueError(f"Invalid folder_ref: {folder_ref!r}.")
    if before_ref is not None and (not _HANDLE.fullmatch(before_ref) or before_ref in track_refs):
        raise ValueError("before_ref must be a valid track ref not in track_refs.")

    dest = folder_ref if folder_ref is not None else "0"
    wire = f"move_tracks_to_folder:{project.wire}:track_refs={'|'.join(track_refs)}:folder_ref={dest}"
    if before_ref is not None:
        wire += f":before_ref={before_ref}"
    return _settle_track_move(session, project, wire, "move_to_folder", track_refs, checkpoint)


def reorder_tracks(
    session: MailboxSession,
    project: Project,
    track_refs: list[str],
    *,
    before_ref: str | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Reorder 1..N sibling MIDI/Audio/Instrument/Folder tracks before before_ref (or to the end when omitted) (f994+)."""
    if not track_refs or len(set(track_refs)) != len(track_refs) or not all(_HANDLE.fullmatch(r) for r in track_refs):
        raise ValueError("Provide 1 or more distinct valid sibling track refs.")
    if before_ref is not None and (not _HANDLE.fullmatch(before_ref) or before_ref in track_refs):
        raise ValueError("before_ref must be a valid sibling track ref not in track_refs.")

    wire = f"reorder_project_tracks:{project.wire}:track_refs={'|'.join(track_refs)}"
    if before_ref is not None:
        wire += f":before_ref={before_ref}"
    return _settle_track_move(session, project, wire, "reorder", track_refs, checkpoint)
