"""Connect a mixer send to an input owned by an existing insert effect."""

from __future__ import annotations

from collections.abc import Callable
from contextlib import contextmanager
from math import isfinite
import re
from typing import TYPE_CHECKING, Literal, NamedTuple, NotRequired, TypedDict

from . import transaction as _txn
from .mailbox import BridgeError, MailboxSession
from .mixer import _volume_db, parse_mixer_state
from .mixer_write import _f32, _same_raw, _volume_display_matches, _volume_not_sent
from .plugins import _handle, _plugin_address
from .routing import Destination, _observe, _route, set_routing_destination
from .transport import transport

if TYPE_CHECKING:
    from .host import Project


class PluginSidechain(TypedDict):
    plugin_id: str
    input_numbers: list[int]
    enabled: bool | None
    processing_enabled: bool | None


class SourceSend(TypedDict):
    enabled: bool
    level_db: float | Literal["negative_infinity"]
    pre_post_display: str


class SendFrame(NamedTuple):
    state: SourceSend
    raw_gain: float
    raw_position: float
    automation_write: bool | None


class SidechainResult(TypedDict):
    status: Literal["connected", "unchanged", "incomplete"]
    plugin_id: str
    input_number: int
    route_id: str
    verified_steps: list[str]
    request_ids: dict[str, str]
    original_destination: NotRequired[Destination]
    destination: NotRequired[Destination]
    original_send: NotRequired[SourceSend]
    send: NotRequired[SourceSend]
    receiver: NotRequired[PluginSidechain]
    failed_step: NotRequired[str]
    failed_outcome: NotRequired[str]
    error: NotRequired[str]


class _SnapshotReleaseError(BridgeError):
    pass


def _release_receiver(session, project, lease):
    try:
        reply = session.call(f"release_plugin_sidechain_snapshot:{project.wire}:snapshot={lease}")
    except BridgeError as exc:
        raise _SnapshotReleaseError(str(exc), outcome=exc.outcome, request_id=exc.request_id) from exc
    if (reply.get("ok") is not True or reply.get("snapshot_released") is not True
            or reply.get("project_edit_called") is not False):
        raise _SnapshotReleaseError("Cubase could not confirm release of the receiver observation.",
                                    outcome="unknown", request_id=reply.get("id"))


def _activation(session, snapshot, effect):
    reply = session.call(f"inspect_plugin_sidechain_activation:receiver_snapshot={snapshot}")
    if (reply.get("ok") is not True or reply.get("read_only_project") is not True
            or reply.get("two_snapshots_equal") is not True or reply.get("formal_boolean_interface_verified") is not True
            or reply.get("processing_effect") != effect or type(reply.get("enabled")) is not bool
            or type(reply.get("processing_enabled_flag")) is not bool):
        raise BridgeError("Cubase could not verify both receiver activation flags.")
    return reply["enabled"], reply["processing_enabled_flag"]


@contextmanager
def _receiver(session, project, plugin_id):
    track, slot, node, controller = _plugin_address(project, plugin_id)
    reply = session.call(f"inspect_plugin_sidechain_endpoints:{project.wire}:track_id={track}:slot={slot}")
    lease = reply.get("snapshot")
    if (reply.get("ok") is not True or reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or reply.get("expected_pid") != project.pid or reply.get("active_root") != project.root or not _handle(lease)):
        raise BridgeError("Cubase could not acquire sidechain inputs for the active project.")
    original_error = None
    try:
        if (reply.get("track_id") != track or reply.get("insert_slot") != slot
                or reply.get("plugin_instance") != node or reply.get("controller_identity") != controller
                or reply.get("snapshot_retains_instance_and_controller") is not True
                or reply.get("read_only_project") is not True or reply.get("two_full_snapshots_equal") is not True
                or not _handle(reply.get("processing_effect"))):
            raise BridgeError("The receiver insert changed. Read its current plugin ID.")
        endpoints = reply.get("endpoints")
        if not isinstance(endpoints, list) or len(endpoints) != reply.get("sidechain_count"):
            raise BridgeError("Cubase returned incomplete sidechain inputs.")
        ports = {}
        for index, endpoint in enumerate(endpoints):
            if (not isinstance(endpoint, dict) or type(endpoint.get("host_sidechain_ordinal")) is not int
                    or endpoint["host_sidechain_ordinal"] != index or endpoint.get("owner_join_is_native") is not True
                    or type(endpoint.get("native_destination_id")) is not int or not _handle(endpoint.get("native_port"))):
                raise BridgeError("Cubase could not bind the sidechain input to its receiver.")
            if endpoint["native_destination_id"] != 0:
                ports[index + 1] = (endpoint["native_destination_id"], endpoint["native_port"])
        yield lease, reply["processing_effect"], ports
    except BaseException as exc:
        original_error = exc
        raise
    finally:
        try:
            _release_receiver(session, project, lease)
        except _SnapshotReleaseError as exc:
            if original_error is None:
                raise
            original_error.add_note(f"Receiver observation cleanup was unconfirmed. Request {exc.request_id}.")


def read_plugin_sidechain(session: MailboxSession, project: Project, plugin_id: str) -> PluginSidechain:
    """Return the receiver-owned input numbers and the insert's two activation flags."""
    with _receiver(session, project, plugin_id) as (snapshot, effect, ports):
        enabled, processing = _activation(session, snapshot, effect) if ports else (None, None)
        return PluginSidechain(plugin_id=plugin_id, input_numbers=list(ports), enabled=enabled, processing_enabled=processing)


def read_send_controls(session, project, route) -> SendFrame:
    frame = session.call("inspect_mixer_channel_state")
    state = parse_mixer_state(frame, project)
    channels = [c for c in frame["channels"] if c["track_id"] == route.track]
    if len(channels) != 1:
        raise BridgeError("The source channel is no longer visible in the mixer.")
    channel = next(c for c in state["channels"] if c["id"] == route.channel_id)
    slots = [s for s in channels[0].get("sends", {}).get("slots", []) if s.get("slot") == route.slot]
    if len(slots) != 1:
        raise BridgeError("Cubase could not locate the requested send on the source channel.")
    cells = {}
    for field, key in (("enabled", "on"), ("level_db", "volume"), ("pre_post_display", "prePost")):
        matches = [c for c in slots[0].get("controls", []) if c.get("key") == f"Sends[{route.slot}]:{key}"
                   and c.get("available") is True and c.get("display_whole") is True]
        if len(matches) != 1 or type(matches[0].get("raw")) not in (float, int) or not isfinite(matches[0]["raw"]):
            raise BridgeError("Cubase did not return the source send's switch, gain and pre/post control.")
        cells[field] = matches[0]
    on, level, position = cells["enabled"], cells["level_db"], cells["pre_post_display"]
    # This bound key is the audio send fader, including sends on instruments.
    db = _volume_db(level, "AudioChannel")
    if on["raw"] not in (0, 1) or db is None or not isinstance(position.get("display"), str):
        raise BridgeError("Cubase returned unknown send units or switch state.")
    return SendFrame(SourceSend(enabled=bool(on["raw"]), level_db=db, pre_post_display=position["display"]),
                     level["raw"], position["raw"], channel["automation_write"])


def require_send_switch_transport(session: MailboxSession) -> None:
    """Pass 2 (owner: no limit beyond Cubase's own): the send switch is changed in any transport state; Cubase's
    own answer (the native reply and the read-back) decides."""
    return None


def set_send_control(session, project, route, before: SendFrame, field: Literal["level_db", "enabled"],
                     value: bool | float, checkpoint=None) -> tuple[str, SendFrame]:
    """Change one source send control against its observed value and reread its sibling controls."""
    prefix = f"expected_pid={project.pid}:expected_active_root={project.root}:track_id={route.track}"
    if field == "level_db" and type(value) in (float, int) and -60 <= value <= 6:
        wire = f"set_mixer_volume_db:{prefix}:expected_raw={_f32(before.raw_gain)!r}:db={float(value)!r}:send_slot={route.slot}"
    elif field == "enabled" and type(value) is bool:
        wire = (f"set_mixer_field_raw:{prefix}:field=send_on:send_slot={route.slot}:"
                f"expected_raw={float(before.state['enabled'])!r}:value={float(value)!r}")
    else:
        raise ValueError("Use a boolean send switch or a native send gain from −60 to +6 dB.")
    # Pass 4: the write and its read-back travel in one transaction when the bridge has transactions (MixConsole
    # controls are outside the shared edit aggregate: on_error=keep, the reply reports exactly what stayed).
    reply = _txn.queued_write(session, wire, checkpoint, keep=True)
    try:
        after, read_error = read_send_controls(session, project, route), None
    except BridgeError as exc:
        after, read_error = None, exc
    request_id = reply["id"]
    if _txn.outcome_unknown(reply):
        raise BridgeError(_txn.unknown_text(reply), outcome="unknown", request_id=request_id)
    if reply.get("ok") is not True:
        reason = reply.get("error") or "unconfirmed send control"
        refused = (reply.get("mutation_submitted") is False or str(reason).endswith("_no_setter")
                   or _txn.rolled_back(reply)
                   or (field == "level_db" and _volume_not_sent(reply, project)))
        outcome = "not_submitted" if refused or reason == "mixer_field_stopped_transport_required" else "unknown"
        raise BridgeError(str(reason), outcome=outcome, request_id=request_id)
    if read_error is not None:
        raise BridgeError(f"The send control was submitted. {read_error}", outcome="unknown",
                          request_id=request_id) from read_error
    same = (reply.get("same_parameter_and_project_verified") is True and before.raw_position == after.raw_position
            and before.state["pre_post_display"] == after.state["pre_post_display"])
    if field == "level_db":
        db = after.state["level_db"]
        accepted = (reply.get("track_id") == route.track and reply.get("key") == f"Sends[{route.slot}]:volume"
                    and reply.get("rolled_back") is False and _same_raw(reply.get("before_raw"), before.raw_gain)
                    and _same_raw(reply.get("after_raw"), after.raw_gain) and reply.get("requested_db") == value
                    and _volume_display_matches(reply, value, db)
                    and before.state["enabled"] == after.state["enabled"])
    else:
        accepted = (reply.get("mutation_submitted") is True and reply.get("setter_calls") == 1
                    and reply.get("native_compare_and_set") is True and reply.get("journal_complete") is True
                    and _same_raw(reply.get("before_raw"), float(before.state["enabled"]))
                    and _same_raw(reply.get("requested_raw"), float(value)) and _same_raw(reply.get("after_raw"), float(value))
                    and after.state["enabled"] is value and _same_raw(after.raw_gain, before.raw_gain))
    if not same or not accepted:
        raise BridgeError("The source send control or its other settings could not be verified.", outcome="unknown", request_id=request_id)
    return str(request_id), after


class _ReceiverRouting:
    """Use the ordinary routing parser and CAS with the bridge's receiver-scoped commands."""

    def __init__(self, session, snapshot, input_number, native_id):
        self.session, self.snapshot = session, snapshot
        self.ordinal, self.native_id = input_number - 1, native_id

    def call(self, wire, **kwargs):
        scope = f"receiver_snapshot={self.snapshot}"
        if wire.startswith("prepare_mixer_routing_destinations:"):
            reply = self.session.call(f"prepare_plugin_sidechain_sender:{scope}:receiver_owned_load_receipt=none:sender={wire}", **kwargs)
            if reply.get("ok") is True and reply.get("sidechain_owner_guard_verified") is not True:
                raise BridgeError("The menu did not confirm the original sidechain receiver.")
            return reply
        if wire.startswith("assign_mixer_routing_destination:"):
            reply = self.session.call(f"assign_plugin_sidechain_send:{scope}:receiver_bus={self.ordinal}"
                                      f":receiver_owned_load_receipt=none:sender={wire}", **kwargs)
            if reply.get("ok") is True and (reply.get("sidechain_owner_guard_verified") is not True
                    or reply.get("sidechain_receiver_snapshot") != self.snapshot or reply.get("sidechain_ordinal") != self.ordinal
                    or reply.get("sidechain_destination_id") != self.native_id):
                return reply | {"ok": False, "error": "The assignment did not confirm the original receiver input."}
            return reply
        return self.session.call(wire, **kwargs)


def connect_sidechain(session: MailboxSession, project: Project, plugin_id: str, input_number: int,
                      route_id: str, expected_destination_id: str, level_db: float | None = None,
                      checkpoint: Callable[[], None] | None = None) -> SidechainResult:
    """Enable a receiver and its source send. Omit level_db to retain its current gain."""
    match = re.fullmatch(r"([^/]+)/send/([1-8])", route_id)
    if not match or type(input_number) is not int or input_number < 1:
        raise ValueError("Choose a send route ID and a receiver input number from the read tools.")
    if level_db is not None and (type(level_db) not in (int, float) or not -60 <= level_db <= 6):
        raise ValueError("The native send fader accepts −60 through +6 dB.")
    route = _route(project, match[1], "send", int(match[2]))
    target = PluginSidechain(plugin_id=plugin_id, input_numbers=[], enabled=None, processing_enabled=None)
    result = SidechainResult(status="incomplete", plugin_id=plugin_id, input_number=input_number, route_id=route.id,
                             verified_steps=[], request_ids={})
    stage = "inspect"

    def publish(wire):
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
        result["request_ids"][stage] = str(reply["id"])
        if reply.get("ok") is not True:
            reason = reply.get("error") or "unverified write"
            outcome = "not_submitted" if str(reason).endswith("_no_setter") or reply.get("mutation_submitted") is False else "unknown"
            raise BridgeError(f"Cubase could not confirm {stage}: {reason}", outcome=outcome, request_id=reply["id"])
        return reply

    try:
        with _receiver(session, project, plugin_id) as (snapshot, effect, ports):
            if input_number not in ports:
                raise BridgeError("The selected input is unavailable on this effect.")
            native_id, port = ports[input_number]
            guarded = _ReceiverRouting(session, snapshot, input_number, native_id)
            before = _observe(session, project, route)
            if not before.state["current"] or before.state["current"]["id"] != expected_destination_id:
                raise BridgeError("The source send destination changed. Read mixer_routing again.")
            result["original_destination"] = before.state["current"]
            baseline = read_send_controls(session, project, route)
            original, _, _, automation = baseline
            result["original_send"] = baseline.state
            if not original["enabled"]:
                require_send_switch_transport(session)
            enabled, processing = _activation(session, snapshot, effect)
            target.update(input_numbers=list(ports), enabled=enabled, processing_enabled=processing)
            result["receiver"] = target
            if enabled != processing:
                raise BridgeError("The receiver's activation and processing flags disagree.")
            stage = "receiver_activation"
            if not enabled:
                reply = publish(f"set_plugin_sidechain_activation:receiver_snapshot={snapshot}:expected=0:target=1:receiver_owned_load_receipt=none")
                if (reply.get("setter_called") is not True or reply.get("submitted") is not True
                        or reply.get("actual_enabled") is not True or reply.get("known_MIDI_unchanged") is not True
                        or reply.get("owner_history_unchanged") is not True or reply.get("after_journal_durable") is not True
                        or _activation(session, snapshot, effect) != (True, True)):
                    raise BridgeError("The receiver activation was not verified.", outcome="unknown")
                target.update(enabled=True, processing_enabled=True)
            result["verified_steps"].append(stage)
            stage = "send_destination"
            if before.current != native_id:
                prepared = _observe(guarded, project, route, True, checkpoint)
                choices = [choice for choice, (destination, _) in prepared.targets.items() if destination == native_id]
                if len(choices) != 1:
                    raise BridgeError("Cubase did not offer one selectable destination for this receiver input.")
                assigned = set_routing_destination(guarded, project, route.id, expected_destination_id, choices[0], checkpoint)
                if assigned["request_id"]:
                    result["request_ids"][stage] = assigned["request_id"]
                if assigned["status"] not in ("applied", "no_change"):
                    raise BridgeError(assigned["error"] or "The send destination was not confirmed.", outcome=assigned["status"])
            routed = _observe(session, project, route)
            if routed.current != native_id or not routed.state["current"]:
                raise BridgeError("The sender no longer points to the requested sidechain input.", outcome="unknown")
            result["destination"] = routed.state["current"]
            result["verified_steps"].append(stage)
            controls = read_send_controls(session, project, route)
            if controls[:3] != baseline[:3]:
                raise BridgeError("The send controls changed during routing. Read them before continuing.")
            stage = "send_level"
            db = controls.state["level_db"]
            if level_db is not None and db != level_db:
                result["request_ids"][stage], controls = set_send_control(session, project, route, controls, "level_db", level_db, checkpoint)
            result["verified_steps"].append(stage)
            stage = "send_enable"
            if not controls.state["enabled"]:
                result["request_ids"][stage], controls = set_send_control(session, project, route, controls, "enabled", True, checkpoint)
            result["send"] = controls.state
            result["verified_steps"].append(stage)
            stage = "verify_connection"
            with _receiver(session, project, plugin_id) as (fresh, effect_now, current_ports):
                if (effect_now != effect or current_ports.get(input_number) != (native_id, port)
                        or _activation(session, fresh, effect_now) != (True, True)
                        or _observe(session, project, route).current != native_id):
                    raise BridgeError("The sender and requested receiver input could not be confirmed together.", outcome="unknown")
    except BridgeError as exc:
        if isinstance(exc, _SnapshotReleaseError):
            stage = "release_receiver_observation"
        if exc.request_id and stage not in result["request_ids"] and exc.outcome == "unknown":
            result["request_ids"][stage] = str(exc.request_id)
        outcome = exc.outcome
        if exc.request_id is None and stage in result["request_ids"] and stage not in result["verified_steps"]:
            outcome = "unknown"
        result.update(failed_step=stage, failed_outcome=outcome, error=str(exc))
        return result
    result["status"] = "connected" if result["request_ids"] else "unchanged"
    return result
