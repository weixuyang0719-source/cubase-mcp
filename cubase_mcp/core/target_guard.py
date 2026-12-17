"""Expected-target guard of plug-in writes (bridge capability ``plugin_target_identity_v1``, native D151).

A plugin_id names one loaded instance: ``<channel>.<kind>.<slot>.<node>.<controller>``. Insert writes used to address
only channel and slot on the wire, so the instance could be replaced between the client's last identity read and the
write. When the bridge advertises the capability, the write itself carries the project root, node and controller the
plugin_id names, and the bridge compares them with the target it has just acquired, in the same GUI dispatch that
writes. A difference is answered before any setter (nothing submitted).

Rules this module encodes for every sender:

* The guard is sent only when the bridge advertises the capability. An older bridge keeps the previous wire and the
  previous client-side identity read; an older client keeps working against a new bridge (the guard is optional).
* A guard refusal is final for that request. It is never retried without the guard and never re-sent to whatever
  now sits in the slot; the caller gets "the plugin instance changed", exactly as from the client-side check.
* The tokens are identities of live objects, not lifecycle tokens: an instance destroyed and another created at the
  same addresses in the same slot cannot be told apart by them. Nothing here claims otherwise.

Wire forms (native/plugin-target-guard.hpp is the authority):
    set_plugin_parameter:<native>:<slot>:<id>:<bits>:<guard>
    set_plugin_parameters:<native>:<slot>:<entries>:<guard>
    resolve_plugin_parameter_display:<head>:...:<guard>          (inspect_plugin_parameter_values takes it too)
    ensure_plugin_parameter_automation_lane:<project.wire>:create_if_missing=1:node=<n>:controller=<c>:<binding wire>
with <guard> = expected_pid=<pid>:expected_root=<root>:node=<node>:controller=<controller>.
"""
from __future__ import annotations

import re
from typing import TYPE_CHECKING, Any

from .mailbox import BridgeError

if TYPE_CHECKING:
    from .host import Project

FLAG = "plugin_target_identity_v1"

PROJECT_CHANGED = "plugin_target_project_changed"
INSTANCE_CHANGED = "plugin_target_instance_changed"
MALFORMED = "plugin_target_guard_malformed"
NOT_ATTEMPTED = "not_attempted_plugin_target_changed"
# Codes the bridge answers before any setter / create call when the guard does not hold.
REFUSAL_CODES = frozenset({PROJECT_CHANGED, INSTANCE_CHANGED, MALFORMED})

_TOKEN = re.compile(r"[1-9a-f][0-9a-f]{0,15}")

# The same sentence the client-side identity read raises, so callers see one behaviour on old and new bridges.
INSTANCE_MESSAGE = "The plugin instance changed. Refresh plugins_read_slots."
PROJECT_MESSAGE = "The active project changed. Nothing was written. Refresh plugins_read_slots in the intended project."


def supported(project: "Project | Any") -> bool:
    """True when this bridge checks the guard natively (strictly advertised; never inferred from a build id)."""
    caps = getattr(project, "capabilities", None)
    return isinstance(caps, frozenset) and FLAG in caps


def _tokens_ok(project: "Project | Any", node: object, controller: object) -> bool:
    pid, root = getattr(project, "pid", None), getattr(project, "root", None)
    return (type(pid) is int and 0 < pid <= 0xFFFF_FFFF and isinstance(root, str) and _TOKEN.fullmatch(root) is not None
            and isinstance(node, str) and _TOKEN.fullmatch(node) is not None
            and isinstance(controller, str) and _TOKEN.fullmatch(controller) is not None)


def suffix(project: "Project | Any", node: str, controller: str) -> str | None:
    """The canonical guard text, or None when the bridge does not take it (the caller keeps its previous path).

    Tokens that are not canonical are a caller bug with an advertised capability: refuse here rather than send a
    request without the protection the caller asked for."""
    if not supported(project):
        return None
    if not _tokens_ok(project, node, controller):
        raise BridgeError("Nothing was written: this plugin_id does not carry a usable instance identity. "
                          "Refresh plugins_read_slots.", outcome="not_submitted")
    return f"expected_pid={project.pid}:expected_root={project.root}:node={node}:controller={controller}"


def node_controller_prefix(project: "Project | Any", node: str, controller: str) -> str | None:
    """``node=<n>:controller=<c>`` for operations whose own head already carries pid and root."""
    if suffix(project, node, controller) is None:
        return None
    return f"node={node}:controller={controller}"


def refusal_code(value: Any) -> str | None:
    """The guard refusal code of a native reply dict (or of an exception that carries one), else None."""
    if isinstance(value, dict):
        code = value.get("error")
    else:
        code = getattr(value, "code", None)
        if not isinstance(code, str):
            reply = getattr(value, "reply", None)
            code = reply.get("error") if isinstance(reply, dict) else None
    return code if isinstance(code, str) and code in REFUSAL_CODES else None


def evidence(reply: Any) -> dict:
    """The bridge's own expected/observed tokens of a refusal, kept verbatim for the caller's report."""
    guard = reply.get("target_guard") if isinstance(reply, dict) else None
    return dict(guard) if isinstance(guard, dict) else {}


def refusal_error(code: str, reply: Any = None, *, request_id: Any = None) -> BridgeError:
    """BridgeError for a guard refusal: not submitted, with the native evidence attached (never retried by us)."""
    if request_id is None and isinstance(reply, dict):
        request_id = reply.get("id")
    if code == PROJECT_CHANGED:
        from . import host as _host
        _host.forget_active_project()  # the remembered project is not the active one; the next call re-reads it
        message = PROJECT_MESSAGE
    elif code == MALFORMED:
        message = "Nothing was written: the bridge rejected the instance identity of this plugin_id. Refresh plugins_read_slots."
    else:
        message = INSTANCE_MESSAGE
    error = BridgeError(message, outcome="not_submitted", request_id=request_id)
    error.code = code  # type: ignore[attr-defined]
    error.target_guard = evidence(reply)  # type: ignore[attr-defined]
    error.target_changed = True  # type: ignore[attr-defined]
    return error


def raise_if_refused(reply: Any) -> None:
    code = refusal_code(reply)
    if code is not None:
        raise refusal_error(code, reply)
