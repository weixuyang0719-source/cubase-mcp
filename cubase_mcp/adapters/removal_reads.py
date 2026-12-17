"""One-shot, read-only packets for tracks and mixer controls. No state survives a packet."""
from __future__ import annotations

from ..core import instruments, plugins, routing, transaction
from ..core.mailbox import BridgeError
from ..core.mixer import read_mixer_state
from . import automation_ops as lanes
from .track_ops import resolve_track_mixer_channel_id

MIXER = "inspect_mixer_channel_state"
KEYS = ("volume", "pan", "mute")


def enabled(session):
    return transaction.READ_BATCH and "read_batch" in (getattr(session, "capabilities", None) or ())


def _check_host(reply, project):
    if reply.get("host_fault") is True or reply.get("error") in (
            "host_fault_state_unknown", "item_raised_a_structured_exception_host_fault",
            "bridge_tainted_by_host_fault_writes_refused_until_cubase_restarts"):
        raise BridgeError("Cubase reported a host fault during the track read.", request_id=reply.get("id"),
                          outcome="unknown")
    for field, expected in (("pid", project.pid), ("thread", project.thread), ("active_root", project.root)):
        if field in reply and reply[field] != expected:
            raise BridgeError("The active Cubase project changed during the track read.", request_id=reply.get("id"))


class _Packet:
    """Dispatch through the normal parsers. Consume each exact answer at most once."""
    def __init__(self, session, project, answers, elapsed_us):
        self.session = session
        self.project = project
        self.answers = answers
        self.elapsed_us = elapsed_us
        self.fallback_error = None

    def call(self, command, **kwargs):
        if kwargs.get("writes") or not transaction.read_batchable(command):
            raise ValueError("Removal read packets only accept registered read operations.")
        answer = self.answers.pop(command, None)
        if answer is None:
            try:
                answer = self.session.call(command, defer=False, **kwargs)
                _check_host(answer, self.project)
            except BridgeError as exc:
                self.fallback_error = exc
                raise
        return answer


def check_fallback(view):
    # read_grid_and_tempo treats a missing map as optional. A changed host is not optional.
    if isinstance(view, _Packet) and view.fallback_error is not None:
        raise view.fallback_error


def _lane_key_mismatch(wire, item):
    return (wire.startswith(lanes._P0_INSPECT + ":") and "parameter_key" in item
            and item["parameter_key"] != wire.rpartition(":parameter_key=")[2])


def _incomplete(wire, item):
    if (item.get("ok") is not True or item.get("reply_truncated")
            or item.get("executed") in (False, "unknown")):
        return True
    if wire.startswith("inspect_mixer_scopes:"):
        return item.get("truncated") is not False
    if wire.startswith("inspect_project_track_mixer_identity:"):
        return (item.get("join_is_native_identity") is not True or item.get("channel_handle_verified") is not True
                or not isinstance(item.get("channel_track_id"), str))
    if wire.startswith(lanes._P0_INSPECT + ":"):
        return (_lane_key_mismatch(wire, item) or type(item.get("lane_present")) is not bool
                or item["lane_present"] and (item.get("points_complete") is not True
                                              or not isinstance(item.get("points"), list)))
    return False


def packet(session, project, commands):
    """Fetch a vector of read-only replies. Only retry missing or incomplete answers.

    Resolve transport errors *before* calling optional slot/routing parsers: their
    normal handling of unavailable data must never swallow a host/identity fault.
    """
    wires = list(dict.fromkeys(commands))
    if not enabled(session) or not wires:
        return session
    if not all(map(transaction.read_batchable, wires)):
        raise ValueError("Removal read packets only accept registered read operations.")
    answers, elapsed = {}, 0
    if len(wires) > 1:
        reply = session.call(transaction.encode_read_batch(wires), defer=False)
        _check_host(reply, project)
        items = reply.get("items")
        if isinstance(items, list):
            for item in items:
                if isinstance(item, dict):
                    _check_host(item, project)
            # Never zip a partial vector to possibly unrelated targets.
            if (reply.get("read_batch") is True and reply.get("read_only") is True
                    and len(items) == reply.get("count", len(wires)) == reply.get("run", len(wires)) == len(wires)):
                for wire, item in zip(wires, items):
                    if isinstance(item, dict) and not _incomplete(wire, item):
                        answers[wire] = item
            times = reply.get("items_us")
            if isinstance(times, list):
                elapsed = sum(t for t in times if type(t) is int and t >= 0)
    for wire in wires:
        if wire not in answers:
            item = session.call(wire, defer=False)
            _check_host(item, project)
            if _lane_key_mismatch(wire, item):
                raise BridgeError("Cubase returned a different automation parameter.", request_id=item.get("id"))
            if item.get("reply_truncated") or item.get("truncated") is True:
                raise BridgeError("Cubase returned a truncated track read.", request_id=item.get("id"))
            answers[wire] = item
    history = answers.get("inspect_project_history_tops", {})
    if history.get("root", project.root) != project.root:
        raise BridgeError("The active project changed during the history read.", request_id=history.get("id"))
    return _Packet(session, project, answers, elapsed)


def instrument_windows(session, project, rows, wires):
    # One genuine read, then size only this enumeration from its own host cost.
    # A pair of heavy instrument pages can pin the UI before feedback even starts.
    return windows(session, project, rows, wires, initial_width=1)


def windows(session, project, rows, wires, *, initial_width=2):
    """Return to Cubase between packets. Slow channels shrink the next window, never split a write."""
    offset, width = 0, initial_width
    while offset < len(rows):
        chunk = rows[offset:offset + width]
        view = packet(session, project, [cmd for row in chunk for cmd in wires(row)])
        if initial_width == 1 and isinstance(view, _Packet) and len(view.answers) == 1:
            cost = next(iter(view.answers.values())).get("main_thread_us")
            if type(cost) is int and cost > 0:
                view.elapsed_us = cost
        yield view, chunk
        offset += len(chunk)
        if isinstance(view, _Packet) and view.elapsed_us:
            # Per-packet feedback is local to this stage. No timing cutoff or track-count limit.
            width = min(4, max(1, 32_000 * len(chunk) // view.elapsed_us))


def channel_ids(session, project, refs):
    result = {}

    def wires(ref):
        return [f"inspect_project_track_mixer_identity:{project.wire}:track_ref={ref}"]

    for view, chunk in windows(session, project, refs, wires):
        for ref in chunk:
            cid = resolve_track_mixer_channel_id(view, project, ref)
            if cid:
                result[ref] = cid
    return result


def channel_lane_reads(session, project, targets):
    """MixConsole lane conflicts, one verified parser per target in short read-only packets."""
    if len(targets) < 2 or not enabled(session):
        for target in targets:
            yield session, target
        return

    def wires(target):
        channel_id, _, key = target
        native, _ = plugins._channel_address(project, channel_id)
        return [f"{lanes._P0_INSPECT}:{lanes._scope_wire(project, native, key)}"]

    for view, chunk in windows(session, project, targets, wires):
        for target in chunk:
            yield view, target
        check_fallback(view)


def output_window(session, project, rows):
    if not enabled(session):
        yield session, rows
        return

    def wires(row):
        target = routing._route(project, row["id"], "output", None)
        return [f"inspect_mixer_routing_destinations:{target.wire(project)}"]

    yield from windows(session, project, rows, wires)


def _content_wires(project, channel):
    native, serial = plugins._channel_address(project, channel["id"])
    yield plugins._selectors_wire(serial, range(plugins._INSERT_SLOTS))
    if channel["role"] == "Synth":
        yield f"inspect_instrument_load:{serial}"
    if channel["role"] in ("Synth", "AudioChannel"):
        for key in KEYS:
            yield f"{lanes._P0_INSPECT}:{lanes._scope_wire(project, native, key)}"


def _instrument(view, project, channel):
    native, serial = plugins._channel_address(project, channel["id"])
    rows, _, _ = instruments._instrument_rows(view.call(f"inspect_instrument_load:{serial}"), project, native)
    if type(rows[0].get("serial")) is not int or rows[0]["serial"] != serial:
        raise BridgeError("The instrument channel changed during the slot read.")
    return instruments._slot(channel, rows[0])


def _points(view, project, channel):
    if channel["role"] not in ("Synth", "AudioChannel"):
        return "not_readable", False
    native, _ = plugins._channel_address(project, channel["id"])
    count, unreadable, incomplete = 0, False, False
    for key in KEYS:
        # No point formatting or shape conversion is needed for a count. Count the
        # same complete, verified point array the automation reader would return.
        wire = f"{lanes._P0_INSPECT}:{lanes._scope_wire(project, native, key)}"
        lane = view.call(wire)
        if lane.get("ok") is not True:
            unreadable = True
        elif lane.get("parameter_key", key) != key or _incomplete(wire, lane):
            incomplete = True
        elif lane["lane_present"]:
            count += len(lane["points"])
    # Preserve positive evidence on other lanes even if one lane is unresolved.
    if unreadable or incomplete:
        return count or "not_readable", True
    return count, False


def contents(session, project, channels):
    """Bracket all slot selectors with the opening mixer and one fresh closing census.

    The removal report needs slot names and lane counts. Plug-in parameter-controller
    identities are only used by the separate plug-in editing APIs.
    """
    inserts, synths, automation, incomplete = {}, {}, {}, []
    for view, chunk in windows(session, project, channels, lambda ch: _content_wires(project, ch)):
        for channel in chunk:
            cid = channel["id"]
            uncertain = False
            try:
                slots = plugins._read_channel_inserts(view, project, channel, identities=False)
                inserts[cid] = [s for s in slots["slots"] if s["state"] == "occupied"]
                uncertain = not slots["complete"] and channel["role"] in ("AudioChannel", "Synth")
            except BridgeError:
                uncertain = channel["role"] in ("AudioChannel", "Synth")
            if channel["role"] == "Synth":
                slot = _instrument(view, project, channel)
                if slot["state"] == "loaded":
                    synths[cid] = slot
                elif slot["state"] == "unknown":
                    uncertain = True
            automation[cid], partial = _points(view, project, channel)
            if uncertain or partial:
                incomplete.append(cid)
    closing = {c["id"]: c for c in read_mixer_state(session, project)["channels"]}
    for channel in channels:
        current = closing.get(channel["id"])
        if not current or (current["role"], current["name"]) != (channel["role"], channel["name"]):
            raise BridgeError("The target mixer channel changed during the track read.")
    return inserts, synths, automation, incomplete
