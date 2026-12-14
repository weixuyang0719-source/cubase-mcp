"""Read and edit the controls shared by ordinary and sidechain mixer sends."""

from collections.abc import Callable
from math import isfinite
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from .mailbox import BridgeError, MailboxSession
from .routing import Destination, _observe, _route
from .sidechain import SourceSend, read_send_controls, require_send_switch_transport, set_send_control

if TYPE_CHECKING:
    from .host import Project


class MixerSend(TypedDict):
    route_id: str
    destination: Destination | None
    controls: SourceSend


class MixerSendEdit(TypedDict):
    status: Literal["applied", "unchanged", "incomplete"]
    route_id: str
    before: SourceSend
    observed: SourceSend
    request_ids: list[str]
    failed_request_id: NotRequired[str]
    outcome: NotRequired[str]
    error: NotRequired[str]


def mixer_send(session: MailboxSession, project: "Project", channel_id: str, send_number: int) -> MixerSend:
    route = _route(project, channel_id, "send", send_number)
    state = _observe(session, project, route).state
    return MixerSend(route_id=route.id, destination=state["current"],
                     controls=read_send_controls(session, project, route).state)


def edit_mixer_send(session: MailboxSession, project: "Project", channel_id: str, send_number: int,
                    enabled: bool | None = None, level_db: float | None = None,
                    checkpoint: Callable[[], None] | None = None) -> MixerSendEdit:
    if enabled is not None and type(enabled) is not bool:
        raise ValueError("Use a boolean for the send switch.")
    if level_db is not None and (type(level_db) not in (int, float) or not isfinite(level_db)
                                 or not -60 <= level_db <= 6):
        raise ValueError("The native send fader accepts −60 through +6 dB.")
    if enabled is None and level_db is None:
        raise ValueError("Provide a send level, switch state, or both.")
    route = _route(project, channel_id, "send", send_number)
    frame = read_send_controls(session, project, route)
    if enabled is not None and frame.state["enabled"] != enabled:
        require_send_switch_transport(session)
    result: MixerSendEdit = {"status": "unchanged", "route_id": route.id, "before": frame.state,
                             "observed": frame.state, "request_ids": []}
    edits = (("enabled", enabled), ("level_db", level_db)) if enabled is False else (
        ("level_db", level_db), ("enabled", enabled))
    for field, value in edits:
        current = frame.state[field]
        if value is None or current == value:
            continue
        try:
            request_id, frame = set_send_control(session, project, route, frame, field, value, checkpoint)
        except BridgeError as exc:
            result.update(status="incomplete", outcome=exc.outcome, error=str(exc))
            if exc.request_id is not None:
                result["failed_request_id"] = str(exc.request_id)
            return result
        result["request_ids"].append(request_id)
        result.update(status="applied", observed=frame.state)
    return result
