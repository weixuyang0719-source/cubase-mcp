"""Save a new Cubase project version to a configured local output folder."""

from collections.abc import Callable
from hashlib import file_digest
import ntpath
from pathlib import Path, PureWindowsPath
import re
from time import monotonic, sleep
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict
from urllib.parse import quote

from .mailbox import BridgeError, MailboxSession
from .native_dialogs import file_dialog_controls, visible_dialog_windows, window_handle

if TYPE_CHECKING:
    from .host import Project


class ProjectSaveResult(TypedDict):
    project_id: str
    name: str
    status: Literal["saved", "not_submitted", "unconfirmed"]
    reopen_verified: Literal[False]
    file_bytes: NotRequired[int]
    sha256: NotRequired[str]
    dialog_request_id: NotRequired[str]
    submit_request_id: NotRequired[str]
    error: NotRequired[str]


_MENUS = (("文件", "另存为..."), ("File", "Save As..."))
_TITLES = ("另存为", "Save As")
_PROJECT_TITLE = re.compile(r"^Cubase(?: [A-Za-z0-9 ._-]+)? (?:工程|Project) - (.+)$")


def project_save_destination(root: Path | None, name: str, *, next_free: bool = False) -> Path:
    """root/name. An existing file is never overwritten: next_free=True takes '<stem> 2.cpr', '<stem> 3.cpr', ...
    (deploy 28, blind r35: same rule as exports); otherwise it is refused."""
    if root is None:
        raise ValueError("Configure a project output folder before saving a new project.")
    is_reserved = getattr(ntpath, "isreserved", None)
    if (not isinstance(name, str) or not name.lower().endswith(".cpr")
            or not name[:-4].strip() or name != name.strip() or name.startswith(".")
            or re.search(r'[\x00-\x1f<>:"/\\|?*]', name)
            or (is_reserved(name) if is_reserved is not None else PureWindowsPath(name).is_reserved())
            or name[:-4] != name[:-4].rstrip(". ")):
        raise ValueError(
            f"save_copy needs name=<new file name ending in .cpr> (a plain file name, no folders), got {name!r}; "
            f"e.g. name={(PureWindowsPath(str(name or 'Copy')).name.strip().removesuffix('.cpr') or 'Copy') + '.cpr'!r}. "
            "To save the open project in place use mode='headless_save' with no name.")
    try:
        directory = root.resolve(strict=True)
    except OSError as exc:
        raise ValueError("The project output folder is unavailable.") from exc
    if not directory.is_dir():
        raise ValueError("The project output location must be a folder.")
    destination = directory / name
    if next_free:
        n = 2
        while destination.exists() or destination.is_symlink():
            destination, n = directory / f"{name[:-4]} {n}.cpr", n + 1
    if destination.exists() or destination.is_symlink():
        raise ValueError(f"{name!r} already exists in the project output folder; save_copy never overwrites. "
                         f"Choose an unused name such as {name[:-4] + ' 2.cpr'!r}, or use mode='headless_save' "
                         "to update the open project in place.")
    return destination


def _active_single_document(read: Callable[[str], dict], project: "Project") -> None:
    gate = read("inspect_native_project_activation_gate")
    registry = gate.get("registry") or {}
    opened = registry.get("open_projects")
    if (gate.get("registry_stable") is not True or gate.get("broker_matches_active_root") is not True
            or gate.get("broker_project_root") != project.root or registry.get("active_project_root") != project.root
            or registry.get("busy") is not False or registry.get("blocked") is not False
            or not isinstance(opened, list) or len(opened) != 1
            or opened[0].get("active") is not True or opened[0].get("project_root_token") != project.root):
        raise BridgeError("Cubase could not bind Save As to one active project window.")
    pending = gate.get("ordinary_edit_blocking_receipt_count", gate.get("pending_receipt_count"))
    if type(pending) is not int or pending != 0:
        raise BridgeError("Cubase has an unfinished edit. Resolve its original request before saving.")


def _native_project_owner(read: Callable[[str], dict], project: "Project") -> str:
    owners = read("inspect_host_menu_owners")
    native = read("inspect_semantic_window_interfaces")
    if native.get("native_window_list_unchanged") is not True:
        raise BridgeError("Cubase project window ownership changed.")
    menus = {window_handle(row.get("ownerHWND")) for row in owners.get("owners", [])
             if row.get("pid") == project.pid and row.get("visible") is True and row.get("enabled") is True}
    windows = {window_handle(row.get("hwnd")) for row in native.get("windows", [])
               if row.get("owner_class_name") == "FocusControllerAwareTimeEditController"
               and row.get("hwnd_PID_thread_verified") is True and row.get("stable_formal_queries") is True}
    candidates = (menus & windows) - {None}
    if len(candidates) != 1:
        raise BridgeError("Cubase did not expose a visible and uniquely bound project window for Save As.")
    return candidates.pop()


def _menu_path(read: Callable[[str], dict], owner: str, scope: str) -> str:
    observed = read(f"inspect_host_menu:depth=2:limit=1200:{scope}")
    if observed.get("truncated") is not False or window_handle(observed.get("menu_owner")) != owner:
        raise BridgeError("Cubase did not expose the project window's File menu.")
    by_address = {tuple(row["path"]) + (row["index"],): row for row in observed.get("items", [])}
    paths = [(by_address.get(address[:1], {}).get("label"), row.get("label"))
             for address, row in by_address.items() if len(address) == 2 and row.get("is_popup") is False
             and type(row.get("fState")) is int and row["fState"] & 3 == 0]
    matches = [path for path in paths if path in _MENUS]
    if len(matches) != 1:
        raise BridgeError("Cubase did not expose one available Save As menu item.")
    return "|".join(quote(label, safe="") for label in matches[0])


def _is_save_dialog(row: dict, owner: str) -> bool:
    return (row.get("class") == "#32770" and row.get("enabled") is True and row.get("title") in _TITLES
            and window_handle(row.get("owner")) == owner)


def _is_effect_window(read: Callable[[str], dict], hwnd: str) -> bool:
    native = read("inspect_semantic_window_interfaces")
    return native.get("native_window_list_unchanged") is True and any(
        window_handle(row.get("hwnd")) == hwnd and row.get("owner_class_name") == "VstCtrlInternalEffect"
        and row.get("hwnd_PID_thread_verified") is True and row.get("stable_formal_queries") is True
        for row in native.get("windows", [])
    )


def project_file_fingerprint(path: Path, *, require_cpr_header: bool) -> tuple[int, str] | None:
    try:
        before = path.stat()
        with path.open("rb") as stream:
            if require_cpr_header:
                header = stream.read(24)
                if header[:4] == b"RIF2":
                    verified = header[12:20] == b"NUNDROOT" and int.from_bytes(header[4:12], "big") + 16 == before.st_size
                else:
                    big_endian = header[:4] == b"RIFX"
                    verified = (header[:4] in (b"RIFF", b"RIFX") and header[8:12] == b"NUND"
                                and int.from_bytes(header[4:8], "big" if big_endian else "little") + 8 == before.st_size)
                if not verified:
                    return None
                stream.seek(0)
            digest = file_digest(stream, "sha256").hexdigest()
        after = path.stat()
        if (before.st_ino, before.st_size, before.st_mtime_ns) == (after.st_ino, after.st_size, after.st_mtime_ns):
            return before.st_size, digest
    except OSError:
        pass
    return None


def save_project_copy(session: MailboxSession, project: "Project", destination: Path,
                      checkpoint: Callable[[], None] | None = None) -> ProjectSaveResult:
    from .host import checked

    def read(command: str) -> dict:
        return checked(session, command)

    result: ProjectSaveResult = {"project_id": project.id, "name": destination.name,
                                 "status": "not_submitted", "reopen_verified": False}
    _active_single_document(read, project)
    owner = _native_project_owner(read, project)
    before = visible_dialog_windows(read)
    if any(row.get("class") == "#32770" for row in before):
        raise BridgeError("Close the existing Cubase file dialog before saving a new version.")
    before_ids = {window_handle(row.get("handle")) for row in before}
    project_window = next((row for row in before if window_handle(row.get("handle")) == owner), {})
    project_title = _PROJECT_TITLE.fullmatch(project_window.get("title") or "")
    scope = f"expectedPID={project.pid}:ownerHWND={owner}"
    path = _menu_path(read, owner, scope)
    queued = checked(session, f"invoke_host_menu_path:{path}:intent=open_dialog:{scope}",
                     writes=True, checkpoint=checkpoint)
    result["dialog_request_id"] = str(queued["id"])
    if queued.get("queued") is not True or window_handle(queued.get("owner")) != owner:
        raise BridgeError("Cubase did not confirm that Save As was queued.", request_id=queued["id"])

    deadline = monotonic() + 30
    dialog = None
    modal_owner = owner
    incoming_filename = None
    read_timeout_seen = False
    try:
        while monotonic() < deadline:
            try:
                windows = visible_dialog_windows(read)
            except BridgeError as exc:
                if read_timeout_seen or "did not reply" not in str(exc):
                    raise
                read_timeout_seen = True
                continue
            matches = [row for row in windows if row.get("class") == "#32770" and row.get("title") in _TITLES
                       and row.get("enabled") is True and window_handle(row.get("handle")) not in before_ids]
            if len(matches) == 1:
                candidate_owner = window_handle(matches[0].get("owner"))
                if candidate_owner == owner:
                    dialog = matches[0]
                    break
                if (project_title and candidate_owner is not None and candidate_owner in before_ids
                        and _is_effect_window(read, candidate_owner)):
                    dialog, modal_owner = matches[0], candidate_owner
                    incoming_filename = f"{project_title[1]}.cpr"
                break
            if len(matches) > 1:
                break
            sleep(0.15)
    except BridgeError as exc:
        result["error"] = str(exc)
        return result
    hwnd = window_handle(dialog.get("handle")) if dialog else None
    if hwnd is None:
        result["error"] = "Cubase has not exposed one matching Save As dialog."
        return result
    return _submit_save_dialog(session, project, owner, hwnd, destination, result, checkpoint,
                               modal_owner=modal_owner, incoming_filename=incoming_filename)


def _submit_save_dialog(session: MailboxSession, project: "Project", owner: str, hwnd: str,
                        destination: Path, result: ProjectSaveResult,
                        checkpoint: Callable[[], None] | None = None, *, modal_owner: str | None = None,
                        incoming_filename: str | None = None) -> ProjectSaveResult:
    from .host import checked

    def read(command: str) -> dict:
        return checked(session, command)

    details = visible_dialog_windows(read, hwnd)
    if (len(details) != 1 or not _is_save_dialog(details[0], modal_owner or owner)
            or window_handle(details[0].get("handle")) != hwnd):
        result["error"] = "The Save As dialog no longer matches the original request."
        return result
    edit, button = file_dialog_controls(details[0], 1001)
    if incoming_filename is not None and edit.get("text") != incoming_filename:
        result["error"] = "The Save As dialog does not identify the active project."
        return result
    filename = str(destination)
    changed = checked(session, f"set_host_control_handle:{project.pid}:{hwnd}:{edit['handle']}:none:{quote(filename, safe='')}",
                      writes=True, checkpoint=checkpoint)
    if changed.get("readback_ok") is not True:
        raise BridgeError("Cubase did not read back the destination filename.", request_id=changed["id"])
    _active_single_document(read, project)
    # A user may have taken over the native picker while the document was being checked.
    current = visible_dialog_windows(read, hwnd)
    if (len(current) != 1 or not _is_save_dialog(current[0], modal_owner or owner)
            or window_handle(current[0].get("handle")) != hwnd):
        result["error"] = "The Save As dialog changed. No confirmation was sent."
        return result
    field, submit_button = file_dialog_controls(current[0], 1001)
    if (field["handle"] != edit["handle"] or submit_button["handle"] != button["handle"]
            or field.get("text") != filename):
        result["error"] = "The Save As destination changed. Left the dialog open."
        return result
    if destination.exists() or destination.is_symlink():
        result["error"] = "The destination appeared before submission. Choose another filename."
        return result
    wire = f"press_host_control_handle:{project.pid}:{hwnd}:{button['handle']}:async=1"
    try:
        submit = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        if exc.request_id is not None:
            result["submit_request_id"] = str(exc.request_id)
        result["status"] = "unconfirmed" if exc.outcome == "unknown" else "not_submitted"
        result["error"] = str(exc)
        return result
    result["submit_request_id"] = str(submit["id"])
    if submit.get("queued") is not True:
        result["status"] = "not_submitted" if submit.get("queued") is False else "unconfirmed"
        result["error"] = "Cubase did not confirm the save submission."
        return result

    result["status"] = "unconfirmed"
    deadline = monotonic() + 30
    finished_title = re.compile(rf"^Cubase(?: [A-Za-z0-9 ._-]+)? (?:工程|Project) - {re.escape(destination.stem)}$")
    try:
        while monotonic() < deadline:
            windows = visible_dialog_windows(read)
            visible = {window_handle(row.get("handle")): row for row in windows}
            current = visible.get(owner, {})
            if hwnd not in visible and finished_title.fullmatch(current.get("title") or ""):
                fingerprint = project_file_fingerprint(destination, require_cpr_header=True)
                if fingerprint is not None:
                    _active_single_document(read, project)
                    result.update(status="saved", file_bytes=fingerprint[0], sha256=fingerprint[1])
                    return result
            sleep(0.15)
    except BridgeError as exc:
        result["error"] = str(exc)
        return result
    result["error"] = "The save was queued. The new project file and window title could not both be verified."
    return result
