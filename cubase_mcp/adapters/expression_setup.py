"""Cubase Expression Map Setup window only. No dialog answers, keystrokes or slot selection."""
from __future__ import annotations

from time import monotonic, sleep
import unicodedata
from urllib.parse import quote

from ..core import batch_scope
from ..core.host import active_project, checked
from ..core.mailbox import BridgeError, ModalDialogUp
from ..core.native_dialogs import window_handle
from ..core.prewrite_refusals import PreWriteRefusal
from .track_ops import resolve_project_hwnd

# Match the complete menu leaf or window title; never use a fuzzy "Expression"
# hit (Note Expression MIDI Setup and several Inspector commands are unrelated).
_TITLES = {
    "Expression Map Setup", "Expression Maps Setup", "Expression-Map-Einstellungen",
    "Expression Map Einstellungen", "Expression-Map-Konfiguration",
    "Configuration des Expression Maps", "Configuración de Expression Map",
    "Configurazione delle Expression Map", "エクスプレッションマップ設定",
    "エクスプレッションマップの設定",
    *(phrase for term in ("表达映射", "表情映射", "表情映射图", "表達映射")
      for phrase in (term + "设置", "设置" + term, term + "設定", "設定" + term)),
}
_WAIT = 2.5


def _label(value) -> str:
    if not isinstance(value, str):
        return ""
    return " ".join(unicodedata.normalize("NFKC", value).split()).rstrip(". ").casefold()


_LABELS = frozenset(_label(title) for title in _TITLES)


def _observe(lane, identity=None):
    """Use the dedicated UI lane. The main mailbox can be busy in a modal dialog."""
    reply = lane.call("ui_windows")
    actual = (reply.get("pid"), reply.get("thread"))
    if (reply.get("ok") is not True or reply.get("read_only") is not True
            or not all(type(i) is int and i > 0 for i in actual)
            or reply.get("truncated") is not False or not isinstance(reply.get("windows"), list)):
        raise BridgeError(reply.get("error") or "Could not obtain a complete Cubase window list.")
    if identity is not None and actual != identity:
        raise BridgeError("Cubase changed during the window request. Check setup status again.")
    matches = []
    for row in reply["windows"]:
        if (not isinstance(row, dict) or row.get("visible") is not True or row.get("thread") != actual[1]
                or row.get("ui_thread") is not True or _label(row.get("title")) not in _LABELS):
            continue
        handle = window_handle(row.get("handle"))
        if not handle:
            raise BridgeError("Cubase reported an invalid Expression Map Setup window handle.")
        matches.append({"handle": handle, "title": row["title"], "enabled": row.get("enabled"),
                        "minimized": row.get("iconic"), "custom_drawn": row.get("custom_drawn_body")})
    if len(matches) > 1:
        raise BridgeError("More than one Expression Map Setup window matched. No window was selected.")
    return actual, matches[0] if matches else None


def _path(frame: dict, owner: str) -> tuple[str, str]:
    if (frame.get("truncated") is not False or window_handle(frame.get("menu_owner")) != owner
            or not isinstance(frame.get("items"), list)):
        raise BridgeError("The native Project menu changed or is incomplete.")
    roots = {row["index"]: row["label"] for row in frame["items"]
             if isinstance(row, dict) and row.get("path") == [] and type(row.get("index")) is int
             and row.get("is_popup") is True and _label(row.get("label")) == "midi"}
    matches = []
    for row in frame["items"]:
        if not isinstance(row, dict) or row.get("is_popup") is not False:
            continue
        path = row.get("path")
        if (isinstance(path, list) and len(path) == 1 and type(path[0]) is int and path[0] in roots
                and _label(row.get("label")) in _LABELS):
            # Keep the exact observed text for Cubase's own fresh path resolver.
            matches.append((roots[path[0]], row["label"]))
    if len(matches) != 1:
        raise BridgeError("No unique MIDI > Expression Map Setup menu entry. Open it from the MIDI menu or Inspector.")
    return matches[0]


def setup(studio, *, open_window: bool, checkpoint=None) -> dict:
    """Observe the setup window, or explicitly ask Cubase to open it once.

    The receipt concerns visibility only. No map or track assignment is inferred.
    The active slot would change on click, so even a successful open stops here.
    """
    out = {"scope": "expression_map_setup_window", "slots_read": False, "slots_modified": False,
           "dispatched": False, "opened": False, "is_open": None, "effect_verified": False}
    if type(open_window) is not bool:
        raise ValueError("open_window must be a boolean.")
    attempted = False
    try:
        lane = studio._ui_lane(1.5)
        identity, window = _observe(lane)
        out["pid"] = identity[0]
        if window is not None:
            return {**out, "status": "already_open" if open_window else "observed", "window": window,
                    "is_open": True, "effect_verified": True}
        if not open_window:
            return {**out, "status": "observed", "is_open": False, "match": "no_known_visible_title"}
        with batch_scope.fresh_reads(), studio.mailbox.session() as session:
            project = active_project(session)
            if identity != (project.pid, project.thread):
                raise BridgeError("Window and project observations came from different Cubase instances.")
            out["project_id"] = project.id
            owner = window_handle(resolve_project_hwnd(session, project))
            if not owner:
                raise BridgeError("Cubase did not identify the project menu window.")
            scope = f"expectedPID={project.pid}:ownerHWND={owner}"
            # Sound Slots is reached via a direct MIDI-menu item, no submenus.
            labels = _path(checked(session, f"inspect_host_menu:depth=1:limit=1200:{scope}"), owner)
            wire = "|".join(quote(item, safe="") for item in labels)
            out["menu"] = list(labels)
            if checkpoint:
                checkpoint()
            attempted = True
            reply = session.call(f"invoke_host_menu_path:{wire}:intent=open_dialog:{scope}",
                                 writes=True, defer=False)
            if reply.get("id") is not None:
                out["request_id"] = str(reply["id"])
            if reply.get("queued") is False:
                return {**out, "status": "not_submitted",
                        "error": reply.get("error") or "Cubase did not queue the setup command."}
            if (reply.get("ok") is not True or reply.get("queued") is not True or
                    window_handle(reply.get("owner")) != owner or reply.get("path") != list(labels)):
                return {**out, "status": "incomplete", "dispatched": None, "result_unknown": True,
                        "error": "Menu dispatch could not be verified. Observe setup status before another open."}
            out["dispatched"] = True
        # The native menu reply confirms posting only. Release the main mailbox
        # before polling. Never resend the request or activate a window on timeout.
        deadline = monotonic() + _WAIT
        while True:
            _, window = _observe(lane, identity)
            if window:
                return {**out, "status": "opened", "opened": True, "is_open": True,
                        "window": window, "effect_verified": True}
            if monotonic() >= deadline:
                return {**out, "status": "incomplete", "is_open": False, "match": "no_known_visible_title",
                        "error": "The menu request was dispatched. No setup title was observed yet. Check setup status."}
            sleep(.075)
    except (PreWriteRefusal, ModalDialogUp) as exc:
        if isinstance(exc, ModalDialogUp):
            out.update(busy=True, reason="modal_dialog_open", dialogs=exc.names)
        return {**out, "status": "not_submitted", "error": str(exc),
                "request_id": str(exc.request_id) if exc.request_id is not None else None}
    except (BridgeError, OSError) as exc:
        if attempted and not out["dispatched"] and getattr(exc, "outcome", None) != "not_submitted":
            out.update(dispatched=None, result_unknown=True)
        if not out.get("request_id") and getattr(exc, "request_id", None):
            out["request_id"] = str(exc.request_id)
        return {**out, "status": "incomplete" if not open_window or out["dispatched"] is not False
                else "not_submitted", "error": str(exc)}
