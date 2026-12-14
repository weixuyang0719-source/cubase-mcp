"""Read-only observation of short native progress windows after a load dispatch."""
from __future__ import annotations

from pathlib import Path
from time import monotonic, sleep

from ..core.mailbox import BridgeError, ModalDialogUp
from ..core.ui_lane import UiLane


_LOADING = {"正在加载mixconsole", "加载mixconsole", "loadingmixconsole",
            "正在加载插件", "正在加载乐器", "loadingplug-in", "loadingplugin",
            "loadinginstrument", "loadingvstinstrument", "loadingvstplug-in"}
_OPEN = {"读取工程文件", "正在读取工程文件", "readingprojectfile", "readingproject",
         "正在加载工程", "loadingproject"}


def is_progress(row, *, opening=False):
    # Exact titles only. A filename, generic Progress, Add Track or a dialog
    # with editable fields cannot be inferred to belong to this operation.
    title = "".join(str(row.get("title", "")).casefold().split()).rstrip(".…")
    if title not in _LOADING and not (opening and title in _OPEN):
        return False
    if not str(row.get("class", "")).startswith("SteinbergWindowClass"):
        return False
    if any(e.get("visible", True) for e in row.get("edits") or []):
        return False
    buttons = [b for b in row.get("buttons") or [] if b.get("visible", True)]
    return len(buttons) <= 1 and all(str(b.get("text", "")).replace("&", "").strip().casefold()
                                     in {"中断", "取消", "cancel", "abort"} for b in buttons)


def wait_after_load(lane, *, opening=False, seconds=3.0, poll=.1, checkpoint=None):
    """Wait only while every blocking window is known progress. No answer or UI action."""
    from . import ui_ops
    deadline = monotonic() + seconds
    while True:
        found = ui_ops._lifecycle_windows(ui_ops.windows(lane))
        if not found:
            return None
        other = next((w for w in found if not is_progress(w, opening=opening)), None)
        if other is not None:
            return dict(reason="modal_dialog_open", stopped_on=ui_ops._window_summary(other),
                        error="Cubase has an open dialog. Leave it to the user.")
        remaining = deadline - monotonic()
        if remaining <= 0:
            return dict(reason="loading_progress", stopped_on=ui_ops._window_summary(found[0]),
                        error="Cubase is still loading. Check the current state before continuing.")
        if checkpoint is not None:
            checkpoint()
        sleep(min(poll, remaining))


def blocked(result, exception=None, *, verified=True, **details):
    """Preserve the actual load receipt independently of optional metadata reads."""
    if exception is not None:
        loading = bool(exception.dialogs) and all(is_progress(w) for w in exception.dialogs)
        details.update(reason="loading_progress" if loading else "modal_dialog_open", dialogs=exception.names,
                       read_request_id=str(exception.request_id), error=str(exception))
        if isinstance(exception.__cause__, (BridgeError, OSError, ValueError)):
            details["window_check_error"] = str(exception.__cause__)
    message = "The plug-in was loaded." if verified else "The load was dispatched. Its result is unconfirmed."
    result.update(plugin_loaded=True if verified else None, automatic_retry_allowed=False, busy=True,
                  reason=details["reason"], slot_readback={"status": "pending", **details},
                  next_step=f"{message} After the window closes, use plugins_read_slots. "
                            "Do not load it a second time.")
    return result


def check_plugin_window(session, project, result, checkpoint=None):
    """Only a verified load enters this wait. No additional poll on the clear path."""
    if result.get("status") != "applied":
        return False
    result["plugin_loaded"] = True
    if "ui_windows" not in getattr(project, "capabilities", ()) or not isinstance(getattr(session, "request", None), Path):
        return False
    try:
        info = wait_after_load(UiLane(session.request.parent, 1.5), checkpoint=checkpoint)
    except BridgeError as exc:
        result["window_check_error"] = str(exc)
        return False
    if info:
        blocked(result, **info)
        return True
    return False


def read_metadata(session, read, *args, **kwargs):
    """Retry only a pure metadata read refused before dispatch, never the load or a setter."""
    try:
        return read(session, *args, **kwargs)
    except ModalDialogUp as exc:
        if (not exc.dialogs or not all(is_progress(w) for w in exc.dialogs)
                or not isinstance(getattr(session, "request", None), Path)):
            raise
        try:
            blocked_by = wait_after_load(UiLane(session.request.parent, 1.5))
        except (BridgeError, OSError, ValueError) as check_error:
            raise exc from check_error
        if blocked_by:
            raise ModalDialogUp(exc.request_id, {"modal_windows": [blocked_by["stopped_on"]]}) from exc
    return read(session, *args, **kwargs)
