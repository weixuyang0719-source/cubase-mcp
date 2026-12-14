"""Read the current Piano editor Part and its formal event selection."""

from __future__ import annotations

from collections.abc import Sequence
from dataclasses import dataclass
import re
from typing import TYPE_CHECKING, Literal

from .mailbox import BridgeError

if TYPE_CHECKING:
    from .host import Part, Project
    from .mailbox import MailboxSession


_PIANO_VIEW_CLASS = "5f192b0"
_PART_CONTEXT_CLASS = "61d4d78"
_ANCHOR_ONLY_ERRORS = {"fresh_whole_part_read_incomplete", "fresh_child_primary_qi_incomplete"}
SelectionStatus = Literal["complete", "unavailable", "ambiguous", "failed"]
SelectionDomain = Literal["notes", "controllers", "events"]


@dataclass(frozen=True)
class EditorSelection:
    status: SelectionStatus
    part: Part | None = None
    event_ids: tuple[str, ...] | None = None
    view_token: str | None = None
    reason: str | None = None


@dataclass(frozen=True)
class _Binding:
    part: Part
    view: str
    unit: str
    context: str
    index: int


def read_editor_selection(session: MailboxSession, project: Project,
                          parts: Sequence[Part], domain: SelectionDomain = "notes") -> EditorSelection:
    """Read typed event IDs in the current member of one qualified Piano view."""
    by_primary: dict[str, Part] = {}
    for part in parts:
        primary = _handle(part.node.get("native_primary_ref"))
        if part.project != project or primary is None or not _handle(part.ref) or not _valid_path(part):
            continue
        if primary in by_primary:
            return EditorSelection("ambiguous", reason="Multiple MIDI parts share the same observed editor identity.")
        by_primary[primary] = part
    if not by_primary:
        return EditorSelection("unavailable", reason="No MIDI part could be bound to the active project editor.")

    try:
        discovery = _discover(session, project, list(by_primary.values())[:2])
        units = discovery.get("units")
        if discovery.get("ok") is not True or not isinstance(units, list):
            return EditorSelection("failed", reason=_reason(discovery, "Cubase could not inspect the current editors."))
        bindings = _bindings(units, by_primary)
        if not bindings:
            return EditorSelection("unavailable", reason="No current Piano editor view is bound to a MIDI part in this project.")
        if len(bindings) != 1:
            return EditorSelection("ambiguous", reason="More than one current Piano editor view is bound to this project.")

        binding = bindings[0]
        selector = f"part_path={binding.part.path}:view={binding.view}:scope=part"
        reply = _read(session, project, f"inspect_editor_event_selection:{selector}:domain={domain}")
        if reply.get("ok") is not True:
            return EditorSelection("failed", reason=_reason(reply, "Cubase could not read the current event selection."))
        event_ids = _selected_event_ids(reply, binding, domain)
        if event_ids is None:
            return EditorSelection("failed", reason="Cubase did not verify a complete selection for the same current part.")
        if not reply["rows"]:
            # An empty event list has no typed row carrying the Part identity.
            context = _read(session, project, f"inspect_editor_active_part_context:{selector}")
            if not _matches_empty_part(context, binding):
                return EditorSelection("failed", reason="The empty editor part could not be independently identified.")
        return EditorSelection("complete", binding.part, event_ids, binding.view)
    except (BridgeError, OSError) as error:
        return EditorSelection("failed", reason=str(error))


def _handle(value: object) -> str | None:
    if isinstance(value, str) and re.fullmatch(r"[0-9a-fA-F]{1,16}", value):
        return value.lower().lstrip("0") or None
    return None


def _valid_path(part: Part) -> bool:
    path = part.node.get("event_path")
    return isinstance(path, list) and 1 <= len(path) <= 64 and all(type(i) is int and 0 <= i < (1 << 22) for i in path)


def _read(session: MailboxSession, project: Project, operation: str) -> dict:
    reply = session.call(operation)
    if (not isinstance(reply, dict) or reply.get("protocol") != 1
            or reply.get("pid") != project.pid or reply.get("thread") != project.thread):
        raise BridgeError("Cubase returned an editor response for a different host session.")
    return reply


def _reason(reply: dict, fallback: str) -> str:
    error = reply.get("error")
    return f"{fallback} ({error})" if isinstance(error, str) and error else fallback


def _discover(session: MailboxSession, project: Project, anchors: Sequence[Part]) -> dict:
    # The discovery call scans its anchor's native event graph. An alternate Part
    # can provide the same editor census if that one graph exceeds bridge limits.
    for anchor in anchors:
        reply = _read(session, project, f"inspect_editor_owned_selection_views:part_path={anchor.path}")
        if reply.get("ok") is True:
            if _handle(reply.get("part_id")) != _handle(anchor.ref):
                raise BridgeError("The MIDI part used to identify the editor changed during discovery.")
            return reply
        if reply.get("error") not in _ANCHOR_ONLY_ERRORS:
            return reply
    return reply


def _bindings(units: list, by_primary: dict[str, Part]) -> list[_Binding]:
    bindings = []
    for unit in units:
        if not isinstance(unit, dict) or not all(unit.get(flag) is True for flag in (
                "current_owned_unit", "exact_unit_profile_read", "stable_unit_owned_graph")):
            continue
        unit_token = _handle(unit.get("unit_token"))
        contexts, views, index = unit.get("contexts"), unit.get("owned_child_views"), unit.get("current_context_index")
        if (unit_token is None or not isinstance(contexts, list) or not isinstance(views, list)
                or type(index) is not int or not 0 <= index < len(contexts)):
            continue
        current = contexts[index]
        if (not isinstance(current, dict) or current.get("current_context_index_member") is not True
                or current.get("held28_read") is not True or current.get("vtable_rva") != _PART_CONTEXT_CLASS):
            continue
        if sum(isinstance(row, dict) and row.get("current_context_index_member") is True for row in contexts) != 1:
            continue
        context_token = _handle(current.get("context_token"))
        part = by_primary.get(_handle(current.get("held28_token")))
        if context_token is None or part is None:
            continue
        for view in views:
            if isinstance(view, dict) and view.get("view_vtable_rva") == _PIANO_VIEW_CLASS:
                token = _handle(view.get("view_token"))
                if token is not None:
                    bindings.append(_Binding(part, token, unit_token, context_token, index))
    return bindings


def _selected_event_ids(reply: dict, binding: _Binding, domain: SelectionDomain) -> tuple[str, ...] | None:
    rows = reply.get("rows")
    full_payload = reply.get("full_member_payload_proof")
    # For all event lanes the typed MIDI reader independently verifies the
    # payload. The editor reader only establishes the selection and identities.
    payload_qualified = (type(full_payload) is bool and (full_payload or domain == "events")
                         and reply.get("unknown_payload_unassessed") is (not full_payload))
    if (reply.get("read_only") is not True or reply.get("scope") != "part" or reply.get("selection_domain") != domain
            or _handle(reply.get("view_token")) != binding.view or _handle(reply.get("store_token")) is None
            or reply.get("requested_part_is_current_index_member") is not True
            or reply.get("current_context_index") != binding.index
            or reply.get("native_context_traversal_complete") is not True
            or not payload_qualified
            or reply.get("selection_unknown_count") != 0 or not isinstance(rows, list)
            or reply.get("scope_count") != len(rows) or reply.get("selection_known_count") != len(rows)):
        return None
    family = 2 if domain == "notes" else 3
    allowed_families = (2, 3, 4, 5, 6, 7, 8) if domain == "events" else (2, 3, 4, 5, 6)
    events: list[str] = []
    seen = set()
    selected_count = 0
    part_ref = _handle(binding.part.ref)
    for row in rows:
        if not isinstance(row, dict):
            return None
        event = _handle(row.get("event_id"))
        if (event is None or event in seen or _handle(row.get("part_id")) != part_ref
                or row.get("family") not in allowed_families
                or row.get("selected_known") is not True or type(row.get("selected")) is not bool):
            return None
        seen.add(event)
        if row["selected"]:
            selected_count += 1
            if domain == "events" or row["family"] == family:
                events.append(event)
    return tuple(events) if reply.get("selected_known_count") == selected_count else None


def _matches_empty_part(reply: dict, binding: _Binding) -> bool:
    return (reply.get("ok") is True and reply.get("read_only") is True
            and reply.get("native_current_part_identity_verified") is True
            and reply.get("requested_part_is_current") is True
            and _handle(reply.get("view_token")) == binding.view
            and _handle(reply.get("unit_token")) == binding.unit
            and _handle(reply.get("native_current_part_context_token")) == binding.context
            and _handle(reply.get("native_current_part_id")) == _handle(binding.part.ref)
            and reply.get("native_current_part_path") == binding.part.node["event_path"]
            and reply.get("current_context_index") == binding.index)
