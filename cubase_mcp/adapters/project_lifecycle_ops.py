"""Headless native project Save, Save Copy, and Open (.cpr) adapters (Ticket 5, cfbb+ bridge).

Wraps:
- `save_native_project`: in-place stock CPR write (refuses unnamed projects; zero Save dialog).
- `save_project_copy`: Back-up-Project FFile rebind -> CPR write -> restore + dirty flag preservation.
- `open_native_project`: direct open with `activate=1` (skips "Do you want to activate?" alert).
"""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
from typing import TYPE_CHECKING, Any

from ..core.host import HEX_HANDLE
from ..core.mailbox import BridgeError, MailboxSession

if TYPE_CHECKING:
    from ..core.host import Project


def supports_headless_project_save(project: Project) -> bool:
    return project.supports("save_native_project")


def supports_headless_project_save_copy(project: Project) -> bool:
    return project.supports("save_project_copy")


def supports_headless_project_open(capabilities: frozenset[str] | set[str]) -> bool:
    return "open_native_project" in capabilities


def _validate_literal_cpr_path(path: str) -> str:
    if not isinstance(path, str) or not path.strip():
        raise ValueError("Provide an absolute Windows .cpr file path.")
    cleaned = path.strip()
    if "/" in cleaned:
        cleaned = cleaned.replace("/", "\\")
    if cleaned.startswith("\\\\?\\") or cleaned.startswith("\\\\.\\"):
        raise ValueError("Device/extended Windows prefixes (\\\\?\\, \\\\.\\) are not supported.")
    if not cleaned.lower().endswith(".cpr"):
        raise ValueError("Project path must end with .cpr.")
    p = Path(cleaned)
    if not p.is_absolute():
        raise ValueError("Provide an absolute .cpr path.")
    if any(part in ("..", ".") for part in p.parts):
        raise ValueError("Relative path segments (. or ..) are not allowed.")
    return cleaned


def _utf8_hex(text: str) -> str:
    return text.encode("utf-8").hex()


def save_project_inplace_native(
    session: MailboxSession,
    project: Project,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Save the active named .cpr project in place without opening any Save dialog (Ticket 5)."""
    reply = session.call(f"save_native_project:{project.wire}", writes=True, checkpoint=checkpoint)
    ok = reply.get("ok") is True and reply.get("binding_stable") is True and reply.get("write_observed") is True
    return {
        "status": "saved" if ok else "incomplete",
        "project_id": project.id,
        "path": reply.get("path"),
        "before": reply.get("before"),
        "after": reply.get("after"),
        "sha_changed": bool(reply.get("sha_changed")),
        "write_observed": bool(reply.get("write_observed")),
        "binding_stable": bool(reply.get("binding_stable")),
        "dirty_before": reply.get("dirty_before"),
        "dirty_after": reply.get("dirty_after"),
        "dialog_path_used": bool(reply.get("dialog_path_used")),
        "request_id": str(reply["id"]),
        "error": reply.get("error"),
    }


def save_project_copy_native(
    session: MailboxSession,
    project: Project,
    target_path: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Save a .cpr copy without changing source project binding or source .cpr bytes (Ticket 5, refuses overwrite)."""
    cleaned = _validate_literal_cpr_path(target_path)
    wire = f"save_project_copy:{project.wire}:target_path_hex={_utf8_hex(cleaned)}:overwrite=refuse"
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    ok = (
        reply.get("ok") is True
        and reply.get("source_binding_restored") is True
        and reply.get("source_cpr_unchanged") is True
    )
    return {
        "status": "saved_copy" if ok else "incomplete",
        "project_id": project.id,
        "source_path": reply.get("source_path"),
        "target_path": reply.get("target_path") or cleaned,
        "source_before": reply.get("source_before"),
        "source_after": reply.get("source_after"),
        "copy": reply.get("copy"),
        "source_binding_restored": bool(reply.get("source_binding_restored")),
        "source_cpr_unchanged": bool(reply.get("source_cpr_unchanged")),
        "dirty_before": reply.get("dirty_before"),
        "dirty_reasserted": bool(reply.get("dirty_reasserted")),
        "dirty_preserved": bool(reply.get("dirty_preserved")),
        "partial_target_left": bool(reply.get("partial_target_left")),
        "dialog_path_used": bool(reply.get("dialog_path_used")),
        "request_id": str(reply["id"]),
        "error": reply.get("error"),
    }


def open_project_native(
    session: MailboxSession,
    pid: int,
    capabilities: frozenset[str] | set[str],
    expected_active_root: str | None,
    cpr_path: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Open and activate an existing .cpr project directly (skips activation prompt; works from Hub or active project)."""
    if type(pid) is not int or pid <= 0:
        raise ValueError("Invalid Cubase pid.")
    if expected_active_root is None:
        root_token = "none"
    else:
        if not isinstance(expected_active_root, str) or HEX_HANDLE.fullmatch(expected_active_root) is None:
            raise ValueError(f"Invalid expected_active_root token: {expected_active_root!r}.")
        root_token = expected_active_root
    cleaned = _validate_literal_cpr_path(cpr_path)
    wire = (
        f"open_native_project:expected_pid={pid}:expected_active_root={root_token}"
        f":path_hex={_utf8_hex(cleaned)}:activation=activate"
    )
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    ok = reply.get("ok") is True and reply.get("active") is True
    native_called = reply.get("native_called")
    open_dispatched = None
    if ok or native_called is True or isinstance(native_called, str) and native_called:
        open_dispatched = True
    elif native_called is False or reply.get("submitted") is False:
        open_dispatched = False
    return {
        "status": "opened" if ok else "incomplete",
        "open_dispatched": open_dispatched,
        "path": reply.get("path") or cleaned,
        "project_root_token": reply.get("project_root_token"),
        # Deploy 29 D5: the id every project-scoped tool takes, next to the path.
        "project_id": (f"{reply['pid']}.{reply['thread']}.{reply['project_root_token']}"
                       if ok and reply.get("project_root_token") and reply.get("pid") and reply.get("thread") else None),
        "active": bool(reply.get("active")),
        "previous_active_root": reply.get("previous_active_root"),
        "active_root_after": reply.get("active_root_after"),
        "open_project_count_before": reply.get("open_project_count_before"),
        "open_project_count_after": reply.get("open_project_count_after"),
        "activation_question_skipped": bool(reply.get("activation_question_skipped")),
        "source_cpr_unchanged": bool(reply.get("source_cpr_unchanged")),
        "dialog_path_used": bool(reply.get("dialog_path_used")),
        "request_id": str(reply["id"]),
        "error": reply.get("error"),
    }
