"""Observe and change ordinary mixer input, output and send destinations."""

from collections.abc import Callable
from dataclasses import dataclass, field
from hashlib import sha256
import re
from typing import Literal, NotRequired, TYPE_CHECKING, TypedDict

from .mailbox import BridgeError, MailboxSession

if TYPE_CHECKING:
    from .host import Project


RouteKind = Literal["input", "output", "send"]
MenuState = Literal["unavailable", "unprepared", "incomplete", "complete"]


class Destination(TypedDict):
    id: str
    name: str


class RoutingChoice(TypedDict):
    id: str
    destination_id: str
    name: str
    groups: list[str]


class RoutingState(TypedDict):
    channel_id: str
    route_id: str
    route: RouteKind
    send_number: int | None
    current: Destination | None
    menu: MenuState
    choices: list[RoutingChoice]
    menu_prepared: NotRequired[bool]
    menu_request_id: NotRequired[str]
    preparation_error: NotRequired[str]


class RoutingResult(TypedDict):
    status: Literal["applied", "no_change", "not_submitted", "unknown"]
    route_id: str
    before: Destination | None
    current: Destination | None
    request_id: str | None
    error: str | None


@dataclass
class _Route:
    channel_id: str
    kind: RouteKind
    number: int | None
    track: str
    slot: int

    @property
    def id(self) -> str:
        return f"{self.channel_id}/{self.kind}" + (f"/{self.number}" if self.number else "")

    def wire(self, project: "Project") -> str:
        return (f"expected_pid={project.pid}:expected_active_root={project.root}:track_id={self.track}"
                f":route={self.kind}:slot={self.slot}")


def _route(project: "Project", channel_id: str, kind: RouteKind, number: int | None) -> _Route:
    prefix = f"{project.id}."
    track = channel_id.removeprefix(prefix)
    match = re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}-([1-9][0-9]{0,9})", track)
    if not channel_id.startswith(prefix) or not match or int(match[1]) > 0xffffffff:
        raise BridgeError("Use a channel ID from this project's mixer_state.")
    if kind not in ("input", "output", "send"):
        raise BridgeError("Use input, output or send for the mixer route.")
    if kind == "send" and (type(number) is not int or not 1 <= number <= 8):
        raise BridgeError("Use the visible send number, from 1 to 8.")
    if kind != "send" and number is not None:
        raise BridgeError("Only send routes have a send number.")
    return _Route(channel_id, kind, number, track, number - 1 if number else 0)


@dataclass
class _Observation:
    state: RoutingState
    key: str = ""
    current: int | None = None
    tree: str = ""
    # Choice ID -> integer destination and exact native menu path.
    targets: dict[str, tuple[int, str]] = field(default_factory=dict)
    full_tree: bool = False


def _integer(value: object) -> bool:
    return type(value) is int and -2**31 <= value < 2**31


def _observe(session: MailboxSession, project: "Project", route: _Route,
             prepare: bool = False, checkpoint: Callable[[], None] | None = None) -> _Observation:
    action = "prepare" if prepare else "inspect"
    frame = session.call(f"{action}_mixer_routing_destinations:{route.wire(project)}",
                         writes=prepare, checkpoint=checkpoint)
    if (frame.get("ok") is not True or frame.get("pid") != project.pid or frame.get("thread") != project.thread
            or frame.get("build_id", project.build_id) != project.build_id
            or frame.get("active_root") != project.root or frame.get("track_id") != route.track
            or frame.get("route") != route.kind or type(frame.get("slot")) is not int or frame["slot"] != route.slot
            or frame.get("read_only") is not (not prepare) or frame.get("UI_cache_preparation_requested") is not prepare
            or frame.get("routing_setter_called") is not False or frame.get("project_writes") != 0
            or frame.get("same_project_and_history_verified") is not True
            or prepare and (frame.get("menu_preparation_called") is not True
                            or frame.get("controlled_project_state_unchanged") is not True
                            or frame.get("known_MIDI_payload_snapshot_unchanged") is not True)):
        detail = frame.get("preparation_error") or frame.get("error") or "route identity or postconditions changed"
        raise BridgeError(f"Cubase could not verify this routing observation: {detail}.",
                          outcome="unknown" if prepare and frame.get("menu_preparation_called") is not False else "not_submitted",
                          request_id=frame.get("id"))
    state = RoutingState(channel_id=route.channel_id, route_id=route.id, route=route.kind, send_number=route.number,
                         current=None, menu="unavailable", choices=[], menu_prepared=prepare)
    if frame.get("id") is not None:
        state["menu_request_id"] = str(frame["id"])
    rows = frame.get("parameters")
    if not isinstance(rows, list) or any(not isinstance(row, dict) for row in rows):
        raise BridgeError("Cubase returned an unreadable destination list.")
    typed = [row for row in rows if row.get("typed_binding_role_verified") is True]
    if len(typed) != 1:
        return _Observation(state)
    row = typed[0]
    key, current, name = row.get("key"), row.get("native_current_id"), row.get("current_display")
    valid_key = (isinstance(key, str) and
                 (key.startswith(f"Sends[{route.slot}]:") if route.kind == "send" else key == route.kind + "Bus"))
    if (not valid_key or row.get("formal_provider_acquired") is not True or row.get("binding_and_cache_stable") is not True
            or not _integer(current) or not isinstance(name, str)):
        return _Observation(state)
    scope = f"{route.id}/{key}/"
    state["current"] = Destination(id=scope + str(current), name=name)
    state["menu"] = "unprepared" if row.get("cache_prepared") is False else "incomplete"
    observed = _Observation(state, key, current)
    tree, options = row.get("option_tree_token"), row.get("options")
    if (row.get("cache_available") is not True or row.get("native_ID_mode") is not True
            or not isinstance(tree, str) or not re.fullmatch("[0-9a-f]{16}", tree) or not isinstance(options, list)):
        return observed
    names = {}
    selectable = []
    observed.tree = tree
    observed.full_tree = row.get("cache_truncated") is False
    complete = frame.get("enumeration_complete") is True and observed.full_tree
    for opt in options:
        path = opt.get("path") if isinstance(opt, dict) else None
        if (not isinstance(path, list) or not 1 <= len(path) <= 64
                or any(type(index) is not int or not 0 <= index < 65536 for index in path)
                or tuple(path) in names):
            observed.targets.clear()
            return observed
        name = opt.get("display_name")
        names[tuple(path)] = name
        if opt.get("native_menu_predicates_verified") is not True:
            complete = False
            continue
        if opt.get("selectable") is not True:
            continue
        native_id = opt.get("native_id")
        if not _integer(native_id) or not isinstance(name, str):
            complete = False
            continue
        selectable.append((path, native_id, name))
    for path, native_id, name in selectable:
        destination = scope + str(native_id)
        native_path = ".".join(map(str, path))
        choice = sha256(f"{destination}/{tree}/{native_path}".encode()).hexdigest()
        observed.targets[choice] = (native_id, native_path)
        groups = [group for i in range(1, len(path)) if isinstance(group := names.get(tuple(path[:i])), str)]
        state["choices"].append(RoutingChoice(id=choice, destination_id=destination, name=name, groups=groups))
    state["menu"] = "complete" if complete else "incomplete"
    return observed


def read_routing(session: MailboxSession, project: "Project", channel_id: str, route: RouteKind,
                 send_number: int | None = None, prepare_choices: bool = False,
                 checkpoint: Callable[[], None] | None = None) -> RoutingState:
    """Read the current route. Preparing choices rebuilds Cubase's transient destination menu."""
    return _observe(session, project, _route(project, channel_id, route, send_number), prepare_choices, checkpoint).state


def set_routing_destination(session: MailboxSession, project: "Project", route_id: str, expected_destination_id: str,
                            choice_id: str, checkpoint: Callable[[], None] | None = None) -> RoutingResult:
    """Assign one returned choice against the observed current destination and reread that route."""
    result = RoutingResult(status="not_submitted", route_id=route_id, before=None, current=None, request_id=None, error=None)
    try:
        parts = route_id.split("/")
        if len(parts) == 2 and parts[1] in ("input", "output"):
            route = _route(project, parts[0], parts[1], None)
        elif len(parts) == 3 and parts[1] == "send" and re.fullmatch("[1-8]", parts[2]):
            route = _route(project, parts[0], "send", int(parts[2]))
        else:
            raise BridgeError("Use a route ID from a routing observation.")
        before = _observe(session, project, route)
        current = before.state["current"]
        result["before"] = result["current"] = current
        if current is None or current["id"] != expected_destination_id:
            raise BridgeError("The route's current destination differs from the expected destination. Read its choices again.")
        if not before.targets or choice_id not in before.targets:
            raise BridgeError("The chosen destination is absent from the current menu. Read or prepare its choices again.")
        target, path = before.targets[choice_id]
        if target == before.current:
            result["status"] = "no_change"
            return result
        if not before.full_tree or sum(v[0] == before.current for v in before.targets.values()) != 1:
            raise BridgeError("Cubase did not return an untruncated menu with a unique selectable original destination.")
        wire = (f"assign_mixer_routing_destination:{route.wire(project)}:expected_id={before.current}"
                f":target_id={target}:expected_tree={before.tree}:option_path={path}")
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result["error"] = str(exc)
        if exc.outcome != "unknown":
            return result
        result["status"] = "unknown"
        result["request_id"] = str(exc.request_id) if exc.request_id is not None else None
        reply = {}
    else:
        result["request_id"] = str(reply["id"]) if type(reply.get("id")) is int else None
        reason = reply.get("error")
        if (reply.get("ok") is False and reply.get("submitted") is not True and isinstance(reason, str)
                and (reason.endswith("_no_setter") or reason == "finish_pending_receipts_before_routing_assignment")):
            result["error"] = reason
            result["current"] = None  # A concurrent edit may have caused the native refusal.
            return result
        result["status"] = "unknown"
    result["current"] = None
    try:
        after = _observe(session, project, route)
        result["current"] = after.state["current"]
    except BridgeError as exc:
        result["error"] = f"The assignment outcome is unknown. Independent routing read failed: {exc}"
        return result
    before_row, after_row = reply.get("before"), reply.get("after")
    if (reply.get("ok") is True and reply.get("submitted") is True and reply.get("formal_integer_setter_called") is True
            and reply.get("owner_history_unchanged") is True and reply.get("known_MIDI_unchanged") is True
            and reply.get("pid") == project.pid and reply.get("thread") == project.thread and result["request_id"]
            and all(_integer(reply.get(k)) for k in ("expected_before_ID", "requested_ID", "actual_accepted_ID"))
            and reply["expected_before_ID"] == before.current and reply["requested_ID"] == reply["actual_accepted_ID"] == target
            and isinstance(before_row, dict) and isinstance(after_row, dict) and before_row.get("option_tree_token") == before.tree
            and before_row.get("key") == after_row.get("key") == after.key == before.key
            and before_row.get("native_current_id") == before.current and after_row.get("native_current_id") == after.current == target):
        result["status"] = "applied"
    elif not result["error"]:
        result["error"] = reply.get("error") or "The assignment and independent routing read did not confirm the same destination."
    return result
