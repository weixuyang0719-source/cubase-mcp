"""Import one local WAV through Cubase's owned picker and native AudioEvent move."""

from __future__ import annotations

from collections.abc import Callable
import hashlib
from math import isclose, isfinite
from pathlib import Path
import re
from time import monotonic, sleep
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict
from urllib.parse import quote

from .contracts import AudioItemSummary
from .mailbox import BridgeError, MailboxSession
from .music import MusicalPosition, Position, ScoreGrid, Tick, resolve_tick
from .native_dialogs import file_dialog_controls, visible_dialog_windows, window_handle as _handle
from .project_time import project_tick_mapping_wire, verify_project_tick_mapping

if TYPE_CHECKING:
    from .host import Project


_AUDIO_TRACK = "MAudioTrackEvent"
_AUDIO_EVENT = "MAudioEvent"
_FILE_MENUS = (("文件", "导入", "音频文件..."), ("File", "Import", "Audio File..."))
_PICKER_NAMES = ("导入音频", "Import Audio")
_OPTIONS_NAMES = ("导入选项", "Import Options")
_OPTION_FIELDS = ("copy_to_pool", "conform_rate", "conform_format_size")
_WAIT_SECONDS = 40


class ImportAudioResult(TypedDict):
    track_id: str
    status: Literal["applied", "incomplete"]
    import_outcome: Literal["not_submitted", "unknown", "confirmed"]
    event: NotRequired[AudioItemSummary]
    requested_project_tick: Tick
    requested_project_seconds: NotRequired[float]
    project_start_seconds: NotRequired[float]
    project_end_seconds: NotRequired[float]
    placement_verified: bool
    track_selection_changed: NotRequired[bool]
    submit_request_id: NotRequired[str]
    accept_request_id: NotRequired[str]
    placement_request_id: NotRequired[str]
    retain_request_id: NotRequired[str]
    owned_entry: NotRequired[str]
    failed_request_id: NotRequired[str]
    error: NotRequired[str]


def import_local_wav(session: MailboxSession, project: Project, track: dict, source: Path,
                     position: MusicalPosition, grid: ScoreGrid | None = None,
                     checkpoint: Callable[[], None] | None = None) -> ImportAudioResult:
    """Import once, then independently reconcile the typed event and any owned move."""
    track_ref = _handle(track.get("event_ref"))
    if track_ref is None or not _is_audio_track(track):
        raise ValueError("Choose an existing Audio track from project_overview (or create one with tracks_create(kind='audio')).")
    tick = resolve_tick(position, grid)
    if source.suffix.lower() != ".wav":
        raise ValueError("Choose a local WAV file.")
    try:
        source = source.resolve(strict=True)
        stamp = _file_stamp(source)
        with source.open("rb") as stream:
            header = stream.read(12)
    except OSError as exc:
        raise ValueError("The selected WAV file is unavailable.") from exc
    if header[:4] not in (b"RIFF", b"RF64") or header[8:] != b"WAVE":
        raise ValueError("The selected file does not have a WAV header.")

    operation = _WavImport(session, project, track_ref, track["native_primary_ref"], source, stamp, tick, checkpoint)
    try:
        operation.run(position)
    except BridgeError as exc:
        operation.result["error"] = str(exc)
        if exc.request_id is not None:
            operation.result["failed_request_id"] = str(exc.request_id)
    return operation.result


_PATH_DEPTH = 64
_PATH_CHILDREN = 1 << 22


def _path(row: dict) -> tuple[int, ...]:
    value = row.get("event_path")
    # Native ceilings (bridge-collection-ceiling.hpp): kNestingDepth 64, kChildrenPerNode 2^22. The old 8 / 511 caps
    # refused a track holding more than 512 events (live d49 B7: 1,814 events on one track).
    if not isinstance(value, list) or len(value) > _PATH_DEPTH or any(type(i) is not int or not 0 <= i < _PATH_CHILDREN for i in value):
        raise BridgeError("Cubase returned an unqualified project event path.")
    return tuple(value)


def _is_audio_track(row: dict) -> bool:
    return (row.get("formal_track_compatible") is True and row.get("native_concrete_class_verified") is True
            and row.get("native_concrete_class") == _AUDIO_TRACK and _handle(row.get("native_primary_ref")) is not None)


def _is_audio_event(row: dict, owner: dict) -> bool:
    typed = row.get("typed_content_identity")
    return (row.get("formal_track_compatible") is False and row.get("native_concrete_class_verified") is True
            and row.get("native_concrete_class") == _AUDIO_EVENT and isinstance(typed, dict)
            and typed.get("kind") == "audio_event" and typed.get("generic_event_id") == row.get("event_ref")
            and typed.get("parent_event_ref") == row.get("parent_event_ref") == owner.get("event_ref")
            and len(_path(row)) == len(_path(owner)) + 1 and _path(row)[:-1] == _path(owner))


def _number(value: object) -> bool:
    return type(value) in (int, float) and isfinite(value)


def _same_seconds(left: float, right: float) -> bool:
    return isclose(left, right, rel_tol=0, abs_tol=1e-6)


def _file_stamp(path: Path) -> tuple[int, int, int, int]:
    st = path.stat()
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns


def _digest(path: Path) -> bytes:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").digest()


def _geometry_projection(session: MailboxSession, project: "Project",
                         keys: list[tuple[str, str, str]], *, placement: bool = False) -> dict[str, dict]:
    """A scoped, read-only snapshot. Never substitute this projection for an edit peer graph."""
    from . import batch_scope

    mode = "placement" if placement else "bounds"
    wire = ",".join(f"{path}@{track}@{ref}" for path, track, ref in keys)
    with batch_scope.fresh_reads():
        reply = session.call(f"inspect_audio_event_geometry:{project.wire}:{mode}={wire}", defer=False)
    rows = reply.get("requested_events")
    if (reply.get("ok") is not True or reply.get("read_only") is not True
            or reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or reply.get("active_root") != project.root or reply.get("projection") != mode
            or reply.get("history_unchanged") is not True or reply.get("serialization_called") is not False
            or reply.get("two_scoped_snapshots_stable") is not True or not isinstance(rows, list)
            or type(reply.get("observed_Audio_events")) is not int
            or len(keys) != len(rows) or reply.get("observed_Audio_events") != len(keys)):
        return {}
    by_id = {row["event_id"]: row for row in rows
             if isinstance(row, dict) and isinstance(row.get("event_id"), str)}
    if len(by_id) != len(keys):
        return {}
    for path, _, ref in keys:
        got = by_id.get(ref, {}).get("event_path")
        if (not isinstance(got, list) or any(type(i) is not int for i in got)
                or got != list(map(int, path.split(".")))):
            return {}
    return by_id


class _WavImport:
    def __init__(self, session: MailboxSession, project: Project, track_ref: str, primary: str, source: Path,
                 stamp: tuple[int, int, int, int], tick: Tick, checkpoint: Callable[[], None] | None):
        self.session = session
        self.project = project
        self.track_ref = track_ref
        self.track_primary_ref = primary
        self.source = source
        self.stamp = stamp
        self.tick = tick
        self.checkpoint = checkpoint
        self.result: ImportAudioResult = {"track_id": f"{project.id}.{track_ref}", "status": "incomplete",
                                          "import_outcome": "not_submitted", "requested_project_tick": tick,
                                          "placement_verified": False}

    def _call(self, command: str, *, writes: bool = False, cancellable: bool = False) -> dict:
        from .host import checked

        return checked(self.session, command, writes=writes, checkpoint=self.checkpoint if cancellable else None)

    def _seconds(self, position: MusicalPosition | None = None) -> float:
        command = project_tick_mapping_wire(self.project, (self.tick,))
        if isinstance(position, Position):
            from .host import project_reads

            grid, body = project_reads(self.session, self.project, "inspect_time_grid", command)
            try:
                unchanged = resolve_tick(position, ScoreGrid.from_native(grid)) == self.tick
            except ValueError:
                unchanged = False
            if not unchanged:
                raise BridgeError("The project grid changed during import. The WAV remains on its track.")
        else:
            body = self._call(command)
        return verify_project_tick_mapping(body, self.project, (self.tick,))[0]

    def _tree(self, *, selection: bool = False) -> tuple[dict, dict[str, dict], list[str]]:
        operation = "inspect_project_track_row_selection" if selection else "inspect_project_track_tree"
        body = self._call(f"{operation}:{self.project.wire}")
        children_complete = "formal_track_traversal_complete" if selection else "formal_track_children_traversal_complete"
        rows = body.get("tree" if selection else "nodes")
        if (body.get("active_root") != self.project.root or not isinstance(rows, list)
                or any(body.get(flag) is not True for flag in (children_complete, "active_root_unchanged",
                                                               "two_track_snapshots_stable", "history_unchanged"))):
            raise BridgeError("The active track tree changed or could not be verified.")
        nodes = {_handle(row.get("event_ref")): row for row in rows if isinstance(row, dict)}
        track = nodes.get(self.track_ref)
        if (None in nodes or len(nodes) != len(rows) or track is None or not _is_audio_track(track) or not _path(track)
                or track.get("native_primary_ref") != self.track_primary_ref):
            raise BridgeError("The specified Audio track could not be resolved in the active project.")
        selected = body.get("selected_track_refs", [])
        if selection and (body.get("selected_set_complete") is not True or not isinstance(selected, list)
                          or any(_handle(ref) != ref for ref in selected) or len(set(selected)) != len(selected)):
            raise BridgeError("Cubase could not verify the current Project track selection.")
        return track, nodes, selected

    def _selection_scope(self, owner: str, current: list[str]) -> str:
        selected = ",".join(sorted(current, key=lambda ref: int(ref, 16))) or "-"
        return (f"{self.project.wire}:hwnd={owner}:current={selected}:target={self.track_ref}:"
                "side_effect_policy=keep_native_behavior")

    def _select_track(self, owner: str, current: list[str], track: dict) -> None:
        if current != [self.track_ref]:
            applied = self._call(f"select_project_tracks_current:{self._selection_scope(owner, current)}",
                                 writes=True, cancellable=True)
            self.result["track_selection_changed"] = applied.get("bulk_selection_calls") == 1
            if (applied.get("formal_model_selection_effect_verified") is not True
                    or applied.get("selection_tree_and_history_preserved") is not True
                    or applied.get("before_selected_track_refs") != sorted(current, key=lambda ref: int(ref, 16))
                    or applied.get("effective_model_target_refs") != [self.track_ref]):
                raise BridgeError("The explicit Audio track could not be selected. Inspect the current Project selection.")
            receipt = applied.get("receipt_id")
            if receipt != "0":
                if _handle(receipt) is None or applied.get("restore_available") is not True:
                    raise BridgeError("The Audio track selection receipt is unconfirmed.")
                kept = self._call(f"retain_project_track_selection:{self.project.wire}:receipt_id={receipt}", writes=True)
                if kept.get("receipt_released") is not True or kept.get("history_command_called") is not False:
                    raise BridgeError("Cubase did not confirm release of the owned track selection receipt.")
        observed = self._call(f"inspect_current_audio_import_selection:{self._selection_scope(owner, [self.track_ref])}")
        if (observed.get("current_audio_selection_ready") is not True
                or observed.get("two_selection_boundaries_stable") is not True
                or observed.get("active_root") != self.project.root or observed.get("hwnd") != owner
                or observed.get("track_ref") != self.track_ref
                or observed.get("track_primary_ref") != track.get("native_primary_ref")):
            raise BridgeError("Cubase could not establish one stopped, current Audio track for the import.")

    def _menu_owner(self, current: list[str]) -> str:
        menus = self._call("inspect_host_menu_owners")
        windows = self._call("inspect_semantic_window_interfaces")
        if windows.get("native_window_list_unchanged") is not True:
            raise BridgeError("Cubase did not report stable Project window ownership.")
        projects = {_handle(row.get("hwnd")) for row in windows.get("windows", [])
                    if row.get("owner_class_name") == "FocusControllerAwareTimeEditController"
                    and row.get("hwnd_PID_thread_verified") is True and row.get("stable_formal_queries") is True}
        owners = {_handle(row.get("ownerHWND")) for row in menus.get("owners", [])
                  if row.get("pid") == self.project.pid and row.get("visible") is True and row.get("enabled") is True}
        matches = (projects & owners) - {None}
        if len(matches) > 1:
            qualified = set()
            for owner in sorted(matches):
                reply = self.session.call(f"preview_project_track_selection:{self._selection_scope(owner, current)}")
                if (reply.get("ok") is True and reply.get("read_only") is True and reply.get("bulk_selection_calls") == 0
                        and reply.get("selected_and_target_track_primary_row_join_verified") is True):
                    qualified.add(owner)
            matches = qualified
        if len(matches) != 1:
            raise BridgeError("Cubase did not expose one verified Project menu window for this import.")
        return matches.pop()

    def _dialogs(self, handle: str | None = None) -> list[dict]:
        return visible_dialog_windows(self._call, handle)

    def _open_picker(self, owner: str) -> tuple[dict, set[str | None]]:
        initial = self._dialogs()
        if any((_handle(row.get("owner")) == owner and row.get("class") == "#32770")
               or any(row.get("title", "").startswith(title) for title in _OPTIONS_NAMES) for row in initial):
            raise BridgeError("Close the existing Cubase file dialog before importing another WAV.")
        initial_handles = {_handle(row.get("handle")) for row in initial}
        scope = f"expectedPID={self.project.pid}:ownerHWND={owner}"
        menu = self._call(f"inspect_host_menu:depth=3:limit=1200:{scope}")
        if menu.get("truncated") is not False or _handle(menu.get("menu_owner")) != owner:
            raise BridgeError("The bound Cubase Project menu could not be read completely.")
        items = {tuple(row["path"]) + (row["index"],): row for row in menu.get("items", [])}
        paths = []
        for address, row in items.items():
            if (len(address) == 3 and row.get("is_popup") is False and type(row.get("fState")) is int
                    and not row["fState"] & 3):
                labels = tuple(items.get(address[:i], {}).get("label") for i in range(1, 4))
                if labels in _FILE_MENUS:
                    paths.append(labels)
        if len(paths) != 1:
            raise BridgeError("Cubase did not expose one available Audio File import menu item.")
        wire = "|".join(quote(label, safe="") for label in paths[0])
        queued = self._call(f"invoke_host_menu_path:{wire}:intent=open_dialog:{scope}", writes=True, cancellable=True)
        if queued.get("queued") is not True or _handle(queued.get("owner")) != owner:
            raise BridgeError("Cubase did not confirm the import picker request.", request_id=queued.get("id"))

        deadline = monotonic() + _WAIT_SECONDS
        while monotonic() < deadline:
            windows = self._dialogs()
            matches = [row for row in windows if _handle(row.get("handle")) not in initial_handles
                       and _handle(row.get("owner")) == owner
                       and row.get("class") == "#32770" and row.get("enabled") is True
                       and any(title in row.get("title", "") for title in _PICKER_NAMES)]
            if len(matches) == 1:
                return matches[0], initial_handles
            if len(matches) > 1:
                break
            sleep(0.25)
        raise BridgeError("Cubase did not expose a unique Audio Import file picker.")

    def _submit_file(self, picker: dict, owner: str) -> str:
        hwnd = _handle(picker.get("handle"))
        if hwnd is None:
            raise BridgeError("The Cubase file picker has no verified window handle.")
        edit, button = file_dialog_controls(picker, 1148)
        filename = str(self.source)
        setter = f"set_host_control_handle:{self.project.pid}:{hwnd}:{edit['handle']}:none:{quote(filename, safe='')}"
        self._call(setter, writes=True, cancellable=True)
        rows = self._dialogs(hwnd)
        if (len(rows) != 1 or _handle(rows[0].get("handle")) != hwnd or _handle(rows[0].get("owner")) != owner
                or rows[0].get("class") != "#32770"):
            raise BridgeError("The Cubase file picker changed before the file could be submitted.")
        fresh_edit, fresh_button = file_dialog_controls(rows[0], 1148)
        if fresh_edit["handle"] != edit["handle"] or fresh_edit.get("text") != filename or fresh_button["handle"] != button["handle"]:
            raise BridgeError("Cubase did not read back the exact selected WAV filename.")
        try:
            unchanged = _file_stamp(self.source) == self.stamp
        except OSError:
            unchanged = False
        if not unchanged:
            raise BridgeError("The WAV changed or became unavailable before submission.")
        wire = f"press_host_control_handle:{self.project.pid}:{hwnd}:{button['handle']}:async=1"
        try:
            submitted = self.session.call(wire, writes=True, checkpoint=self.checkpoint)
        except BridgeError as exc:
            if exc.request_id is not None:
                self.result["submit_request_id"] = str(exc.request_id)
            if exc.outcome == "unknown":
                self.result["import_outcome"] = "unknown"
            raise
        self.result["submit_request_id"] = str(submitted["id"])
        if submitted.get("queued") is not False:
            self.result["import_outcome"] = "unknown"
        if submitted.get("ok") is not True or submitted.get("queued") is not True:
            raise BridgeError("The WAV submission was refused or unconfirmed. Inspect the active import dialog.",
                              request_id=submitted["id"])
        return hwnd

    def _accept_options(self, dialog: dict) -> None:
        hwnd = _handle(dialog.get("handle"))
        if hwnd is None:
            raise BridgeError("Cubase did not identify the Import Options window.")
        scope = f"expected_pid={self.project.pid}:expected_active_root={self.project.root}:hwnd={hwnd}"
        requested = ":".join(f"{name}=1" for name in _OPTION_FIELDS)
        read = self._call(f"set_semantic_audio_import_options_values:{scope}:{requested}:restore=1", writes=True)
        before = read.get("before")
        if (read.get("before_values_known") is not True or not isinstance(before, dict)
                or any(type(before.get(name)) is not int or before[name] not in (0, 1) for name in _OPTION_FIELDS)
                or read.get("final") != before):
            raise BridgeError("Cubase did not verify its current Import Options settings.", request_id=read.get("id"))
        values = ":".join(f"{name}={before[name]}" for name in _OPTION_FIELDS)
        try:
            applied = self._call(f"accept_semantic_audio_import_options_dialog:{scope}:{values}", writes=True)
        except BridgeError as exc:
            if exc.request_id is not None:
                self.result["accept_request_id"] = str(exc.request_id)
            raise
        self.result["accept_request_id"] = str(applied["id"])
        if applied.get("request_sequence_completed") is not True:
            raise BridgeError("Cubase did not confirm the Import Options request sequence.", request_id=applied["id"])

    def _new_event(self, picker: str, before_ids: set[str], initial_handles: set[str | None]) -> dict:
        accepted = False
        deadline = monotonic() + _WAIT_SECONDS
        while monotonic() < deadline:
            dialogs = [row for row in self._dialogs() if _handle(row.get("handle")) not in initial_handles]
            # Cubase's self-drawn Import Options is an unowned top-level HWND.
            # Bind the new title to this filename, then use the typed native modal guard.
            options = [row for row in dialogs if any(row.get("title", "").startswith(title) for title in _OPTIONS_NAMES)]
            if len(options) > 1:
                raise BridgeError("Cubase exposed multiple Import Options dialogs.")
            if options and not accepted:
                title = options[0]["title"].partition(":")[2].strip()
                if title not in (self.source.stem, self.source.name) or options[0].get("enabled") is not True:
                    raise BridgeError("Cubase's new Import Options dialog could not be bound to the selected WAV.")
                self._accept_options(options[0])
                accepted = True
            elif not options and not any(_handle(row.get("handle")) == picker for row in dialogs):
                track, nodes, _ = self._tree()
                new = [row for ref, row in nodes.items() if ref not in before_ids
                       and row.get("parent_event_ref") == self.track_ref]
                if new:
                    if len(new) == 1 and _is_audio_event(new[0], track):
                        return new[0]
                    raise BridgeError("The new Audio event could not be uniquely matched to the target track.")
            sleep(0.25)
        raise BridgeError("Cubase has not confirmed a newly imported WAV. Inspect the import dialog and target track.")

    def _identity(self, event: dict) -> str:
        path = ".".join(map(str, _path(event)))
        return f"{self.project.wire}:event_path={path}:event_id={event['event_ref']}"

    def _prove_source(self, event: dict) -> str:
        reply = self._call(f"inspect_audio_event_source_files:{self._identity(event)}")
        source_files = reply.get("source_files")
        clip = _handle(source_files.get("source_clip")) if isinstance(source_files, dict) else None
        files = source_files.get("files") if isinstance(source_files, dict) else None
        if (reply.get("event_id") != event["event_ref"] or clip is None
                or any(reply.get(flag) is not True for flag in ("live_event_source_file_path_join",
                        "two_source_file_frames_identical", "target_audio_frame_unchanged", "project_history_unchanged"))
                or source_files.get("complete") is not True or not isinstance(files, list) or len(files) != 1):
            raise BridgeError("Cubase did not prove which WAV the new Audio event uses.")
        try:
            imported = Path(files[0]["absolute_path"])
            original_unchanged = _file_stamp(self.source) == self.stamp
            matches = (imported.is_absolute() and imported.suffix.lower() == ".wav"
                       and (imported.samefile(self.source) or _digest(imported) == _digest(self.source)))
        except (OSError, TypeError, KeyError):
            matches = original_unchanged = False
        if not original_unchanged or not matches:
            raise BridgeError("The new Audio event source does not match the selected WAV.")
        return clip

    def _geometry(self, event: dict, clip: str) -> dict:
        if "audio_geometry_page_v1" in (getattr(self.project, "capabilities", ()) or ()):
            key = (".".join(map(str, _path(event))), self.track_ref, event["event_ref"])
            row = _geometry_projection(self.session, self.project, [key], placement=True).get(event["event_ref"])
        else:
            reply = self._call(f"inspect_audio_event_geometry:{self._identity(event)}")
            row = reply.get("event") if reply.get("two_complete_snapshots_stable") is True else None
        if (not isinstance(row, dict)
                or row.get("complete_known_payload") is not True or row.get("event_id") != event["event_ref"]
                or row.get("event_path") != event["event_path"] or row.get("source_clip") != clip
                or any(not _number(row.get(key)) for key in ("project_start_seconds", "project_end_seconds",
                                                            "native_length_raw", "native_offset_raw"))
                or row["project_end_seconds"] <= row["project_start_seconds"]
                or not isinstance(row.get("state_token"), str) or not re.fullmatch(r"[0-9a-f]{64}", row["state_token"])):
            raise BridgeError("Cubase could not verify the imported Audio event's geometry.")
        return row

    def _place(self, event: dict, clip: str, seconds: float) -> None:
        before = self._geometry(event, clip)
        if _same_seconds(before["project_start_seconds"], seconds):
            self._bounds(before)
            return
        wire = f"edit_audio_event_geometry:{self._identity(event)}:action=move:position={seconds:.17g}:token={before['state_token']}"
        try:
            moved = self._call(wire, writes=True, cancellable=True)
        except BridgeError as exc:
            if exc.request_id is not None:
                self.result["placement_request_id"] = str(exc.request_id)
            raise
        request_id = moved["id"]
        self.result["placement_request_id"] = str(request_id)
        entry, accepted = _handle(moved.get("owned_entry")), moved.get("accepted_parent_boundary_seconds")
        if (entry is None or moved.get("geometry_request_id") != request_id or moved.get("submit_count") != 1
                or moved.get("unowned_submission") is not False
                or any(moved.get(key) is not True for key in ("submitted", "effect_verified", "history_ownership",
                                                              "complete_after_frame", "undo_available"))):
            raise BridgeError("The Audio event was imported. Ownership of its position edit is unconfirmed.", request_id=request_id)
        self.result["owned_entry"] = entry
        track, nodes, _ = self._tree()
        relocated = nodes.get(event["event_ref"])
        if relocated is None or not _is_audio_event(relocated, track):
            raise BridgeError("The imported Audio event could not be located after moving it.", request_id=request_id)
        after = self._geometry(relocated, clip)
        self._bounds(after)
        if (not _number(accepted) or moved.get("requested_seconds") != seconds or not _same_seconds(accepted, seconds)
                or after["project_start_seconds"] != accepted
                or any(before[key] != after[key] for key in ("native_length_raw", "native_offset_raw"))):
            self.result["placement_verified"] = False
            raise BridgeError("Cubase did not verify the requested position and preserved audio range.", request_id=request_id)
        wire = (f"retain_audio_event_geometry_owned:{self.project.wire}:expected_entry={entry}:"
                f"expected_request_id={request_id}")
        try:
            kept = self._call(wire, writes=True)
        except BridgeError as exc:
            if exc.request_id is not None:
                self.result["retain_request_id"] = str(exc.request_id)
            raise
        self.result["retain_request_id"] = str(kept["id"])
        if kept.get("receipt_released") is not True or kept.get("history_command_called") is not False:
            raise BridgeError("Cubase verified the WAV position. Finalizing the position edit is unconfirmed.",
                              request_id=kept["id"])

    def _bounds(self, geometry: dict) -> None:
        self.result["project_start_seconds"] = geometry["project_start_seconds"]
        self.result["project_end_seconds"] = geometry["project_end_seconds"]
        self.result["placement_verified"] = True

    def run(self, position: MusicalPosition) -> None:
        seconds = self._seconds()
        self.result["requested_project_seconds"] = seconds
        track, _, current = self._tree(selection=True)
        owner = self._menu_owner(current)
        self._select_track(owner, current, track)
        picker, initial_handles = self._open_picker(owner)
        _, baseline, selected = self._tree(selection=True)
        if selected != [self.track_ref]:
            raise BridgeError("The selected Audio track changed before submitting the WAV.")
        picker_handle = self._submit_file(picker, owner)
        event = self._new_event(picker_handle, set(baseline), initial_handles)
        self.result["event"] = {"id": f"{self.project.id}.{event['event_ref']}", "name": event.get("name"),
                                "track_id": self.result["track_id"], "kind": "audio_event"}
        clip = self._prove_source(event)
        self.result["import_outcome"] = "confirmed"
        if self._seconds(position) != seconds:
            raise BridgeError("The project's time mapping changed during import. The WAV remains on its track.")
        self._place(event, clip, seconds)
        self.result["status"] = "applied"
