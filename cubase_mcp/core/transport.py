"""Inspect and control Cubase's active transport."""

from collections.abc import Callable
from math import isfinite
from time import monotonic, sleep
from typing import Literal, NotRequired, TypedDict

from . import batch_scope
from .mailbox import BridgeError, MailboxSession


TransportAction = Literal["status", "play", "stop", "return_to_zero"]


class TransportResult(TypedDict):
    action: TransportAction
    status: Literal["observed", "unchanged", "applied", "unconfirmed"]
    playing: bool
    recording: bool
    position_seconds: float
    request_id: NotRequired[str]
    reason: NotRequired[str]


def _state(frame: dict) -> dict:
    playing, recording = frame.get("playing"), frame.get("recording")
    position = frame.get("position_seconds")
    if (type(playing) is not bool or type(recording) is not bool or type(position) not in (int, float)
            or not isfinite(position) or frame.get("position_unit") != "seconds"):
        raise BridgeError("Cubase did not report a complete transport state.", request_id=frame.get("id"))
    return {"playing": playing, "recording": recording, "position_seconds": float(position)}


def _read(session: MailboxSession, *, frame: dict | None = None) -> dict:
    if frame is None:
        # Playback, recording and manual transport commands can change between
        # two reads without an MCP write. This also covers delayed marker/step reads.
        batch_scope.forget("transport_status")
        frame = session.call("transport_status")
    if frame.get("ok") is not True or frame.get("read_only") is not True:
        raise BridgeError(frame.get("error") or "Cubase did not report transport status.", request_id=frame.get("id"))
    return _state(frame)


def _matches(action: TransportAction, frame: dict) -> bool:
    if action == "play":
        return frame["playing"]
    if action == "stop":
        return not frame["playing"] and not frame["recording"]  # Stop also disengages an armed Record
    # return_to_zero: at zero when stopped; while playing Cubase keeps playing from zero (allow the reply's latency)
    return frame["position_seconds"] == 0.0 or (frame["playing"] and 0.0 <= frame["position_seconds"] < 0.5)


def transport(session: MailboxSession, action: TransportAction,
              checkpoint: Callable[[], None] | None = None,
              *, expected_root: str | None = None) -> TransportResult:
    before = _read(session)
    if action == "status":
        return {"action": action, "status": "observed", **before}
    # Pass 2 (owner): stop/play/return-to-zero work while recording or playing, as Cubase's own buttons do.
    if _matches(action, before):
        return {"action": action, "status": "unchanged", **before}

    frame = session.call(f"transport_{action}", writes=True, checkpoint=checkpoint)
    request_id = frame["id"]
    if frame.get("accepted") is not True and before["recording"] and action == "stop":
        # Pass 2 (live build 33): the bridge's transport_stop refuses while Record is engaged
        # (recording_active_transport_probe_refused); Cubase's own Stop command ends the recording, so use it.
        command = session.call("dispatch_command:Transport|Stop", writes=True, checkpoint=checkpoint)
        if command.get("ok") is True:
            request_id = command["id"]
            frame = {"accepted": True, "completed": False, "same_project": True}  # the gate read confirms it
    if frame.get("accepted") is not True:
        raise BridgeError(frame.get("error") or "Cubase refused the transport action.", request_id=request_id)
    if frame.get("completed") is True and frame.get("same_project") is True:
        after = _state(frame)
        if _matches(action, after):
            return {"action": action, "status": "applied", "request_id": str(request_id), **after}
    try:
        deadline = monotonic() + 0.9
        for attempt in range(6):
            if checkpoint is not None:
                checkpoint()
            after = _read(session)
            if _matches(action, after):
                if expected_root and frame.get("same_project") is True:
                    batch_scope.forget("inspect_native_project_activation_gate")
                    gate = session.call("inspect_native_project_activation_gate")
                    if (gate.get("ok") is True and gate.get("registry_stable") is True
                            and gate.get("broker_matches_active_root") is True
                            and gate.get("broker_project_root") == expected_root):
                        return {"action": action, "status": "applied", "request_id": str(request_id), **after}
                break
            if monotonic() >= deadline or attempt == 5:
                break
            sleep(0.06)
    except BridgeError as exc:
        raise BridgeError("Cubase accepted the transport action. Its resulting state is unknown.",
                          outcome="unknown", request_id=request_id) from exc
    return {"action": action, "status": "unconfirmed", "request_id": str(request_id), **after,
            "reason": "Cubase accepted the command. The original transport transition could not be verified."}
