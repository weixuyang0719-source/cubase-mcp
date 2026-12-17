"""Apply and independently observe scoped Cubase mixer control changes."""

from collections.abc import Callable
from dataclasses import dataclass
from math import isfinite
import re
import struct
from typing import Annotated, Literal, NotRequired, TYPE_CHECKING, TypedDict

from pydantic import BaseModel, ConfigDict, Field

from . import transaction as txn
from .mailbox import BridgeError, MailboxSession
from .mixer import MixerChannel, parse_mixer_state, controls_wire

if TYPE_CHECKING:
    from .host import Project


class _Edit(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, allow_inf_nan=False)
    channel_id: str = Field(description="Current channel ID from mixer_state.")


class MixerVolumeEdit(_Edit):
    field: Literal["volume_db"]
    expected: float | Literal["negative_infinity"]
    value: Annotated[float, Field(ge=-60, le=6, description="Desired fader level in dB.")]


class MixerPanEdit(_Edit):
    field: Literal["pan_normalized"]
    expected: Annotated[float, Field(ge=0, le=1)]
    value: Annotated[float, Field(ge=0, le=1, description="Normalized panner X. Center is 0.5.")]


class MixerMuteEdit(_Edit):
    field: Literal["mute"]
    expected: bool
    value: bool


class _GuardedMute(MixerMuteEdit):
    """The context is bound by the client to the original census, never supplied by the caller."""
    solo_context: str = Field(pattern=r"^[0-9a-f]{16}$")


class _RawFaderRestore(MixerVolumeEdit):
    value: float | Literal["negative_infinity"]
    raw_value: float = Field(ge=0, le=1)


class MixerSoloEdit(_Edit):
    field: Literal["solo"]
    expected: bool
    value: bool
    linked_effects: Literal["mute", "mute_and_solo"] = Field(description="Peer switches Cubase may change as part of this Solo transition.")


MixerEdit = Annotated[MixerVolumeEdit | MixerPanEdit | MixerMuteEdit | MixerSoloEdit, Field(discriminator="field")]
MixerValue = bool | float | Literal["negative_infinity"]


class MixerField(TypedDict):
    channel_id: str
    field: str


class LinkedChange(MixerField):
    before: bool
    after: bool


class AppliedMixerEdit(MixerField):
    before: MixerValue
    after: MixerValue
    request_id: str
    linked_changes: list[LinkedChange]
    requested_db: NotRequired[float]


class MixerEditResult(TypedDict):
    status: Literal["applied", "no_change", "incomplete"]
    changed: list[AppliedMixerEdit]
    unchanged: list[MixerField]
    failed_edit_index: NotRequired[int]
    failed_outcome: NotRequired[Literal["not_submitted", "unknown", "restored"]]
    error: NotRequired[str]
    request_id: NotRequired[str | None]
    observed_value: NotRequired[MixerValue | None]
    failed_edit: NotRequired[dict]
    not_attempted: NotRequired[list[MixerField]]
    unexpected_changes: NotRequired[list[dict]]
    collaboration: NotRequired[dict]
    changed_channel_set: NotRequired[dict]


_VOLUME_NOT_SENT = frozenset({
    "volume_intent_not_available", "volume_intent_request_changed", "volume_intent_context_changed",
    "volume_intent_transport_unavailable", "mixer_volume_write_ahead_not_durable",
    "mixer_volume_expected_raw_or_display_changed",
})


def _volume_not_sent(reply: dict, project: "Project") -> bool:
    """Only the matching bridge can attest a refusal before the native setter."""
    reason = reply.get("error")
    if (not isinstance(reason, str) or reason not in _VOLUME_NOT_SENT
            or reply.get("ok") is not False or reply.get("mutation_submitted") is True
            or reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or txn.outcome_unknown(reply) or reply.get("result_unknown")
            or reply.get("executed") is True):
        return False
    if reason in ("volume_intent_context_changed", "volume_intent_transport_unavailable"):
        from . import cooperation
        turn = cooperation.current()
        if turn is not None:
            turn.takeover = turn.takeover or reason
            turn.refresh = True
    return True


_PREWRITE_ERRORS = {
    "mixer_field_stopped_transport_required", "mixer_field_session_changed", "mixer_field_active_project_changed",
    "mixer_field_project_or_channel_unavailable", "mixer_field_parameter_unavailable", "mixer_volume_session_changed",
    "mixer_volume_active_project_changed", "mixer_volume_project_or_channel_unavailable", "mixer_volume_parameter_unavailable",
    "journal_unavailable",
}


@dataclass
class _Frame:
    raw: dict
    channels: dict[str, MixerChannel]
    native_rows: dict[str, dict]


def _frame(session: MailboxSession, project: "Project", raw: dict | None = None) -> _Frame:
    """The complete mixer frame; `raw` reuses an inspect_mixer_channel_state reply the caller just read (performance:
    every native read blocks Cubase's UI thread, so the same frame is not read twice in a row)."""
    if raw is None:
        raw = session.call(controls_wire(project))
    state = parse_mixer_state(raw, project)
    if not state["complete"]:
        raise BridgeError("Cubase did not return the complete mixer channel list.")
    return _Frame(raw, {r["id"]: r for r in state["channels"]},
                  {f"{project.id}.{r['track_id']}": r for r in raw["channels"]})


def _f32(value: float) -> float:
    return struct.unpack("f", struct.pack("f", value))[0]


def _finite(value: object) -> bool:
    return type(value) in (float, int) and isfinite(value)


def _same_raw(actual: object, expected: float) -> bool:
    return _finite(actual) and abs(actual) <= 3.4028235e38 and _f32(actual) == _f32(expected)


def _cell_raw(frame: _Frame, edit: MixerEdit) -> float:
    row = frame.native_rows[edit.channel_id]
    return next(c["raw"] for c in row["controls"] if c["field"] == edit.field)


def _matches(value: MixerValue | None, expected: MixerValue, field: str) -> bool:
    if field == "pan_normalized":
        return _same_raw(value, expected)
    return value == expected


def _prepare(frame: _Frame, edit: MixerEdit, project: "Project") -> str | None:
    channel = frame.channels.get(edit.channel_id)
    if channel is None or channel[edit.field] is None:
        raise BridgeError("This mixer channel or control is unavailable. Refresh mixer_state.")
    if not _matches(channel[edit.field], edit.expected, edit.field):
        raise BridgeError("The mixer control no longer matches its expected value. Refresh mixer_state.")
    if isinstance(edit, _RawFaderRestore):
        if _same_raw(_cell_raw(frame, edit), edit.raw_value):
            return None
    elif _matches(channel[edit.field], edit.value, edit.field):
        return None
    # Owner rule (pass 2): Cubase lets a person move a control while Write is on; so does this (no refusal).
    native_id = frame.native_rows[edit.channel_id]["track_id"]
    target = f"expected_pid={project.pid}:expected_active_root={project.root}:track_id={native_id}"
    raw = _f32(_cell_raw(frame, edit))
    if isinstance(edit, _RawFaderRestore):
        if frame.raw.get("native_fader_raw_cas") is not True:
            raise BridgeError("The bridge does not support exact fader restoration.")
        return (f"set_mixer_field_raw:{target}:field=volume_raw:send_slot=0:"
                f"expected_raw={raw!r}:value={_f32(edit.raw_value)!r}")
    if edit.field == "volume_db":
        return f"set_mixer_volume_db:{target}:expected_raw={raw!r}:db={edit.value!r}"
    if edit.field == "solo":
        token = frame.raw.get("native_solo_frame_token")
        if (frame.raw.get("native_solo_frame_complete") is not True or not isinstance(token, str)
                or not re.fullmatch(r"[0-9a-f]{1,16}", token) or not int(token, 16)):
            raise BridgeError("Cubase could not verify the current Solo and linked-channel switches.")
        policy = "allow_native_linked_mute_changes" if edit.linked_effects == "mute" else "allow_native_linked_solo_and_mute_changes"
        return (f"set_mixer_solo_transition:{target}:expected_frame={token}:expected_raw={raw!r}:"
                f"value={float(edit.value)!r}:effect_policy={policy}")
    field = "pan" if edit.field == "pan_normalized" else "mute"
    guard = ""
    if isinstance(edit, _GuardedMute):
        if frame.raw.get("native_mute_solo_context") != edit.solo_context:
            raise BridgeError("The Solo context changed before a temporary Mute.")
        guard = f":expected_solo={edit.solo_context}"
    return f"set_mixer_field_raw:{target}:field={field}:send_slot=0:expected_raw={raw!r}:value={_f32(edit.value)!r}{guard}"


def _volume_display_matches(reply: dict, requested: float, observed: object) -> bool:
    accepted = reply.get("accepted_db")
    if not _finite(accepted) or not _finite(observed) or abs(accepted - observed) > 1e-13:
        return False
    if "display_step_db" not in reply:
        # Legacy hosts used a fixed tolerance. Their two readings must still agree.
        return abs(accepted - requested) <= .011
    step = reply["display_step_db"]
    if not _finite(step) or not 0 < step <= 1:
        return False
    from math import log10
    if abs(log10(step) - round(log10(step))) > 1e-12:
        return False
    return abs(accepted - requested) <= step / 2 + 1e-13


def _fader_evidence(edit: MixerEdit, reply: dict | None, before: _Frame, project: "Project") -> dict:
    """Keep the attempted value separate from a later read of the restored fader."""
    if (edit.field != "volume_db" or not reply or reply.get("pid") != project.pid
            or reply.get("thread") != project.thread or reply.get("key") != "volume"
            or reply.get("track_id") != before.native_rows[edit.channel_id]["track_id"]
            or reply.get("same_parameter_and_project_verified") is not True):
        return {}
    return {k: reply[k] for k in ("observed_db_before_restore", "display_step_db", "observed_display",
                                  "final_display", "rolled_back") if k in reply}


def _reads_as_requested(edit: MixerEdit, observed: MixerValue | None, reply: dict | None) -> bool:
    """Explain a partial result without upgrading a failed identity or transaction check."""
    if observed is None:
        return False
    if isinstance(edit, _RawFaderRestore):
        return (observed == edit.value and reply is not None and _same_raw(reply.get("after_raw"), edit.raw_value))
    if edit.field == "volume_db" and reply is not None and reply.get("requested_db") == edit.value:
        return _volume_display_matches(reply, edit.value, observed)
    return _matches(observed, edit.value, edit.field)


def _accepted(reply: dict, edit: MixerEdit, before: _Frame, after: _Frame) -> bool:
    if reply.get("ok") is not True or not _same_raw(reply.get("after_raw"), _cell_raw(after, edit)):
        return False
    observed = after.channels[edit.channel_id][edit.field]
    if isinstance(edit, _GuardedMute) and reply.get("verified_solo_context") != edit.solo_context:
        return False
    if edit.field == "volume_db" and not isinstance(edit, _RawFaderRestore):
        return (reply.get("track_id") == before.native_rows[edit.channel_id]["track_id"] and reply.get("key") == "volume"
                and reply.get("same_parameter_and_project_verified") is True and reply.get("rolled_back") is False
                and _same_raw(reply.get("before_raw"), _cell_raw(before, edit))
                and reply.get("requested_db") == edit.value and _volume_display_matches(reply, edit.value, observed))
    if (reply.get("native_compare_and_set") is not True or reply.get("mutation_submitted") is not True
            or type(reply.get("setter_calls")) is not int or reply["setter_calls"] != 1
            or reply.get("journal_complete") is not True or not _matches(observed, edit.value, edit.field)):
        return False
    if edit.field == "solo":
        return reply.get("native_callback_complete_frame_guard") is True and reply.get("native_Solo_transition_verified") is True
    requested = edit.raw_value if isinstance(edit, _RawFaderRestore) else edit.value
    return (reply.get("same_parameter_and_project_verified") is True and _same_raw(reply.get("requested_raw"), requested)
            and _same_raw(reply.get("after_raw"), requested)
            and _same_raw(reply.get("before_raw"), _cell_raw(before, edit)))


_AUTOMATED_FIELDS = ("volume_db", "pan_normalized", "mute")


def _linked(edit: MixerEdit, project: "Project", reply: dict, before: _Frame, after: _Frame) -> list[LinkedChange] | None:
    if before.channels.keys() != after.channels.keys():
        return None
    observed = {}
    for channel_id, row in before.channels.items():
        for field in row:
            if (channel_id, field) == (edit.channel_id, edit.field) or field in ("id", "name", "role"):
                continue
            current = after.channels[channel_id][field]
            if row[field] != current:
                observed[channel_id, field] = (row[field], current)
    expected = {}
    if edit.field == "solo":
        effects = reply.get("linked_channel_changes")
        if not isinstance(effects, list):
            return None
        for effect in effects:
            if not isinstance(effect, dict):
                return None
            field = effect.get("field")
            target = (f"{project.id}.{effect.get('track_id')}", field)
            if field not in ("mute", "solo") or (field == "solo" and edit.linked_effects != "mute_and_solo") or target in expected:
                return None
            cells = [effect.get(key) for key in ("before", "after")]
            if not all(isinstance(c, dict) and c.get("available") is True and c.get("field") == field
                       and c.get("key") == field and _finite(c.get("raw")) and c["raw"] in (0, 1) for c in cells):
                return None
            expected[target] = tuple(bool(c["raw"]) for c in cells)
    # Blind r26: during playback, channels with automation Read on follow their lanes, so their volume/pan/mute move
    # between the before and after reads. Those cells are not effects of this edit (unless declared as one above).
    floating = {cid for cid in before.channels
                if before.channels[cid].get("automation_read") is True or after.channels[cid].get("automation_read") is True}
    # Blind r27: the edited channel's OTHER automated controls float too (e.g. its pan lane while its volume is set).
    observed = {key: value for key, value in observed.items()
                if key in expected or not (key[0] in floating and key[1] in _AUTOMATED_FIELDS)}
    if expected != observed:
        return None
    return [LinkedChange(channel_id=channel_id, field=field, before=old, after=new)
            for (channel_id, field), (old, new) in expected.items()]


def _unexpected_changes(edited: set[tuple[str, str]], before: _Frame, after: _Frame) -> dict | None:
    """Cells that changed between two complete frames other than the edited ones (None: the channel set changed).
    Same rule as _linked: automated volume/pan/mute of Read-on channels float during playback."""
    if before.channels.keys() != after.channels.keys():
        return None
    floating = {cid for cid in before.channels
                if before.channels[cid].get("automation_read") is True or after.channels[cid].get("automation_read") is True}
    observed = {}
    for channel_id, row in before.channels.items():
        for field in row:
            if (channel_id, field) in edited or field in ("id", "name", "role"):
                continue
            current = after.channels[channel_id][field]
            if row[field] != current and not (channel_id in floating and field in _AUTOMATED_FIELDS):
                observed[channel_id, field] = (row[field], current)
    return observed


def _outside(result: MixerEditResult, before: _Frame, after: _Frame, edited: set[tuple[str, str]]) -> bool:
    """A concurrent change is not a failed target. Retain every independently verified write."""
    unexpected = _unexpected_changes(edited, before, after)
    if unexpected is None:
        result["changed_channel_set"] = {"removed": sorted(before.channels.keys() - after.channels.keys()),
                                         "added": sorted(after.channels.keys() - before.channels.keys())}
    elif unexpected:
        result["unexpected_changes"] = [
            {"channel_id": cid, "field": field, "before": old, "after": new}
            for (cid, field), (old, new) in unexpected.items()]
    else:
        return False
    result.update(status="incomplete", failed_outcome="unknown",
                  error="The mixer changed outside the effects Cubase could verify.",
                  collaboration={"pause": True, "reasons": ["mixer_context_changed"]})
    return True


def _sent_refused(reply: dict, project: "Project") -> str | None:
    reason = str(reply.get("error", ""))
    if reason in _VOLUME_NOT_SENT:
        return reason if _volume_not_sent(reply, project) else None
    owner_matches = reply.get("pid") == project.pid and reply.get("thread") == project.thread
    if (owner_matches and reply.get("ok") is False and reply.get("mutation_submitted") is not True
            and (reply.get("mutation_submitted") is False or reason.endswith("_no_setter") or reason in _PREWRITE_ERRORS)):
        return reason
    return None


def _queued_ok(reply: dict, index: int, project: "Project", sent: list, row: tuple) -> bool:
    if _sent_refused(reply, project) is not None:
        return False
    sent.append(row)
    return True


def _edit_mixer_batched(session: MailboxSession, project: "Project", edits: list[MixerEdit], before: _Frame,
                        checkpoint: Callable[[], None] | None, result: MixerEditResult,
                        observe: Callable[[_Frame], None] | None) -> MixerEditResult:
    """Several volume/pan/mute edits: send them one by one (each a native compare-and-set that verifies its own
    parameter), then confirm ALL of them with ONE independent complete mixer read instead of one read per edit.
    The check is as strict as the per-edit path: every edited cell must read back as requested with the reply's
    before/after raw values, and no other cell of any channel may change (Read-on automated cells excepted)."""
    sent: list[tuple[int, MixerEdit, dict, MixerValue]] = []
    stop: tuple[int, BridgeError, object] | None = None
    # Pass 3: with transactions every write (each after the previous one: a refusal stops the rest, as one by one)
    # and the confirming mixer read travel in ONE exchange; without them this is the same loop as before.
    queued: list[tuple[int, MixerEdit, dict, MixerValue]] = []
    previous = None
    for index, edit in enumerate(edits):
        try:
            operation = _prepare(before, edit, project)
        except BridgeError as exc:
            stop = (index, exc, None)
            break
        if operation is None:
            result["unchanged"].append(MixerField(channel_id=edit.channel_id, field=edit.field))
            continue
        value = before.channels[edit.channel_id][edit.field]
        try:
            previous = txn.queued_write(session, operation, checkpoint, after=previous, keep=True)
        except BridgeError as exc:
            stop = (index, exc, exc.request_id)
            break
        queued.append((index, edit, previous, value))
        if not isinstance(previous, txn.LazyReply):  # no transactions: decide on this reply now, as before
            if not _queued_ok(previous, index, project, sent, (index, edit, previous, value)):
                stop = (index, BridgeError("Cubase refused the mixer change before setting the control: "
                                           f"{_sent_refused(previous, project)}."), previous.get("id"))
                break
    raw_after = None
    if queued and isinstance(queued[0][2], txn.LazyReply):
        raw_after = session.call(controls_wire(project))  # queued behind the writes: same exchange
        for index, edit, reply, value in queued:
            try:
                if reply.get("deferred_not_run") is True:
                    break  # an earlier change was refused: this one was never sent
                if not _queued_ok(reply, index, project, sent, (index, edit, reply, value)):
                    raise BridgeError(f"Cubase refused the mixer change before setting the control: "
                                      f"{_sent_refused(reply, project)}.")
            except BridgeError as exc:
                stop = (index, exc, reply.get("id") if isinstance(reply, dict) else None)
                break
    after = ((_frame(session, project, raw_after) if raw_after is not None else _frame(session, project))
             if sent or stop else before)
    if observe is not None:
        observe(after)
    failure: tuple[int, MixerEdit, BridgeError, object, MixerValue | None] | None = None
    for index, edit, reply, value in sent:
        target = after.channels.get(edit.channel_id, {}).get(edit.field)
        owner_matches = reply.get("pid") == project.pid and reply.get("thread") == project.thread
        if owner_matches and target is not None and _accepted(reply, edit, before, after):
            result["changed"].append(AppliedMixerEdit(channel_id=edit.channel_id, field=edit.field, before=value,
                                                     after=target, request_id=str(reply["id"]), linked_changes=[],
                                                     **({"requested_db": edit.value} if edit.field == "volume_db" and target != edit.value else {})))
            result["status"] = "applied"
        elif failure is None:
            restored = (owner_matches and edit.field == "volume_db" and reply.get("rolled_back") is True
                        and reply.get("same_parameter_and_project_verified") is True and target == value
                        and reply.get("track_id") == before.native_rows[edit.channel_id]["track_id"] and reply.get("key") == "volume"
                        and _same_raw(reply.get("before_raw"), _cell_raw(before, edit))
                        and _same_raw(_cell_raw(after, edit), _cell_raw(before, edit)))
            failure = (index, edit, BridgeError("The independent mixer read did not confirm the requested change.",
                                                outcome="restored" if restored else "unknown"), reply["id"], target)
    if sent or stop:
        _outside(result, before, after, {(e.channel_id, e.field) for _, e, _, _ in sent})
    if failure is None and stop is not None:
        index, exc, request_id = stop
        stopped = edits[index]
        failure = (index, stopped, exc, request_id, after.channels.get(stopped.channel_id, {}).get(stopped.field))
    if failure is None:
        return result
    index, edit, exc, request_id, observed = failure
    failed_reply = next((r for i, _, r, _ in sent if i == index), None)
    result.update(status="incomplete", failed_edit_index=index, error=str(exc), failed_outcome=exc.outcome,
                  request_id=str(request_id or exc.request_id) if request_id or exc.request_id else None)
    result["failed_edit"] = {"channel_id": edit.channel_id, "field": edit.field, "requested": edit.value,
                             "observed": observed,
                             **_fader_evidence(edit, failed_reply, before, project),
                             "reads_back_as_requested": _reads_as_requested(edit, observed, failed_reply)}
    last = stop[0] if stop is not None else len(edits) - 1
    result["not_attempted"] = [MixerField(channel_id=e.channel_id, field=e.field) for e in edits[last + 1:]]
    return result


def edit_mixer(session: MailboxSession, project: "Project", edits: list[MixerEdit],
               checkpoint: Callable[[], None] | None = None, *, before_raw: dict | None = None,
               observe: Callable[[_Frame], None] | None = None) -> MixerEditResult:
    if not edits or len({(edit.channel_id, edit.field) for edit in edits}) != len(edits):
        raise ValueError("Provide one edit per channel and field and at least one edit.")
    result: MixerEditResult = {"status": "no_change", "changed": [], "unchanged": []}
    before = _frame(session, project, before_raw) if before_raw is not None else _frame(session, project)
    for edit in edits:
        _prepare(before, edit, project)
    if len(edits) > 1 and all(edit.field != "solo" for edit in edits):
        return _edit_mixer_batched(session, project, edits, before, checkpoint, result, observe)
    for index, edit in enumerate(edits):
        request_id = None
        reply = None
        awaiting_readback = False
        try:
            operation = _prepare(before, edit, project)
            value = before.channels[edit.channel_id][edit.field]
            if operation is None:
                result["unchanged"].append(MixerField(channel_id=edit.channel_id, field=edit.field))
                continue
            reply = session.call(operation, writes=True, checkpoint=checkpoint)
            request_id = reply["id"]
            reason = str(reply.get("error", ""))
            owner_matches = reply.get("pid") == project.pid and reply.get("thread") == project.thread
            if _sent_refused(reply, project) is not None:
                if reason in _VOLUME_NOT_SENT:
                    result["automatic_retry_allowed"] = False
                raise BridgeError(f"Cubase refused the mixer change before setting the control: {reason}.")
            awaiting_readback = True
            after = _frame(session, project)
            if observe is not None:
                observe(after)
            target = after.channels.get(edit.channel_id, {}).get(edit.field)
            result["observed_value"] = target
            if not owner_matches or target is None or not _accepted(reply, edit, before, after):
                _outside(result, before, after, {(edit.channel_id, edit.field)})
                restored = (owner_matches and edit.field == "volume_db" and reply.get("rolled_back") is True
                            and reply.get("same_parameter_and_project_verified") is True and target == value
                            and reply.get("track_id") == before.native_rows[edit.channel_id]["track_id"] and reply.get("key") == "volume"
                            and _same_raw(reply.get("before_raw"), _cell_raw(before, edit))
                            and _same_raw(_cell_raw(after, edit), _cell_raw(before, edit)))
                raise BridgeError("The independent mixer read did not confirm the requested change.",
                                  outcome="restored" if restored else "unknown")
            links = _linked(edit, project, reply, before, after)
            if links is None:
                if _outside(result, before, after, {(edit.channel_id, edit.field)}) and edit.field != "solo":
                    result["changed"].append(AppliedMixerEdit(
                        channel_id=edit.channel_id, field=edit.field, before=value, after=target,
                        request_id=str(request_id), linked_changes=[],
                        **({"requested_db": edit.value} if edit.field == "volume_db" and target != edit.value else {})))
                    result.pop("observed_value")
                    result["not_attempted"] = [MixerField(channel_id=e.channel_id, field=e.field) for e in edits[index + 1:]]
                    return result
                raise BridgeError("The mixer changed outside the effects Cubase could verify.", outcome="unknown")
            result["changed"].append(AppliedMixerEdit(channel_id=edit.channel_id, field=edit.field, before=value,
                                                     after=target, request_id=str(request_id), linked_changes=links,
                                                     **({"requested_db": edit.value} if edit.field == "volume_db" and target != edit.value else {})))
            result.pop("observed_value")
            result["status"] = "applied"
            before = after
        except BridgeError as exc:
            outcome = "unknown" if awaiting_readback and exc.outcome == "not_submitted" else exc.outcome
            result.update(status="incomplete", failed_edit_index=index, error=str(exc),
                          failed_outcome=outcome, request_id=str(request_id or exc.request_id) if request_id or exc.request_id else None)
            # Say exactly what is in effect: the earlier edits in 'changed', whether the failed one reads back at its
            # requested value, and the edits that were never sent.
            observed = result.get("observed_value")
            result["failed_edit"] = {"channel_id": edit.channel_id, "field": edit.field, "requested": edit.value,
                                     "observed": observed,
                                     **_fader_evidence(edit, reply, before, project),
                                     "reads_back_as_requested": _reads_as_requested(edit, observed, reply)}
            result["not_attempted"] = [MixerField(channel_id=e.channel_id, field=e.field) for e in edits[index + 1:]]
            return result
    return result
