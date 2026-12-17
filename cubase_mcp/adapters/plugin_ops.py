"""Direct VST3 insert parameter writes, clear insert slot, and searchable multi-page parameter reads."""

from __future__ import annotations

from collections.abc import Callable, Sequence
from dataclasses import dataclass
import math
import re
import struct
import time
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession, ModalDialogUp
from ..core import target_guard
from . import load_progress
from ..core.batch_scope import fresh_reads
from ..core.plugins import (PluginParameter, PluginParameters, _channel_address, _parameter_address, _parameter_page,
                            _slot_selectors, read_plugin_parameter_pages, read_plugin_parameters)

_SLOT_INSTANCE_TOKEN = re.compile(r"0|[1-9a-f][0-9a-f]{0,15}")

if TYPE_CHECKING:
    from ..core.host import Project


@dataclass(frozen=True)
class PluginParamWrite:
    parameter_id: int
    normalized: float


class PluginParamChange(TypedDict):
    parameter_id: int
    requested_normalized: float
    before_normalized: float | None
    after_normalized: float | None
    changed: bool | None
    confirmed: bool
    request_id: str
    display_after: NotRequired[str]


class SetPluginParamsResult(TypedDict):
    plugin_id: str
    status: Literal["applied", "no_change", "incomplete"]
    changes: list[PluginParamChange]
    unchanged_parameter_ids: list[int]
    error: NotRequired[str]
    request_id: NotRequired[str | None]
    result_unknown: NotRequired[bool]
    unconfirmed_parameter_ids: NotRequired[list[int]]
    note: NotRequired[str]
    _after_by_id: NotRequired[dict[int, tuple[str | None, float | None]]]
    _details_by_id: NotRequired[dict[int, dict]]


class ClearInsertResult(TypedDict):
    channel_id: str
    slot_index: int
    status: Literal["cleared", "already_empty", "incomplete"]
    original_class_id: NotRequired[str | None]
    request_id: NotRequired[str | None]
    error: NotRequired[str]


class SearchPluginParamsResult(TypedDict):
    plugin_id: str
    total_plugin_parameters: int
    matched_count: int
    offset: int
    next_offset: int | None
    parameters: list[PluginParameter]
    name_match: NotRequired[dict]


_PARAMETER_NOT_WRITTEN = frozenset({
    "instrument_parameter_identity_or_value_unverified",  # bridge could not read the parameter before any write
})

_INSTANCE_REFUSAL_ERRORS = frozenset({
    "no_plugin_in_that_slot",
    "controller_unavailable",
    "stale_session_track_id",
    "instrument_parameter_instance_changed_refresh_slots",
    "exact_Mixer_Instrument_channel_unavailable",
    "instrument_slot_empty",
    "plugin_instance_changed",
})


def value_not_accepted(reply: dict) -> bool:
    """A parameter write the plugin ignored and the bridge verifiably restored (value equals the value before)."""
    before, after = reply.get("before_normalized"), reply.get("after_controller")
    return (reply.get("ok") is False and reply.get("restored") is True and reply.get("result_unknown") is False
            and reply.get("changed") is False and type(before) in (int, float) and before == after)


DEFERRED_APPLY_WAIT_S = 3.0
DEFERRED_RESTORE_WAIT_S = 3.0
DEFERRED_POLL_S = 0.1
_monotonic = time.monotonic
_sleep = time.sleep


def observed_normalized(value: object) -> float | None:
    if type(value) not in (int, float) or not 0.0 <= value <= 1.0:
        return None
    return float(value)


def settle_deferred_instrument_parameter(session: MailboxSession, project: "Project", pending: dict) -> dict:
    """Finish a deferred-readback Instrument parameter edit (e.g. DUNE 3) with the GUI thread free between checks.

    The plug-in's controller only shows a value after the host has delivered the edit to its processor, which can
    happen only after the edit request returned. Poll `check` until the requested value reads back steadily. Deploy 33
    (build 32: never revert silently): if it never does, the write is KEPT - the receipt is released and the reply is
    marked unconfirmed (write_kept) with what was read. Returns the final native reply."""
    base = f"settle_instrument_parameter:{project.wire}:receipt={pending['receipt_id']}"

    last_read = observed_normalized(pending.get("after_controller"))
    deadline = _monotonic() + DEFERRED_APPLY_WAIT_S
    while _monotonic() < deadline:
        _sleep(DEFERRED_POLL_S)
        reply = session.call(f"{base}:action=check")
        if reply.get("deferred_pending") is not True:
            if reply.get("receipt_pending") is True or (reply.get("submitted") is False
                    and reply.get("receipt_released") is not True):
                raise BridgeError("No confirmation for the pending parameter edit.", outcome="unknown",
                                  request_id=reply.get("id"))
            return reply
        if reply.get("error") == "instrument_parameter_receipt_instance_unverified":
            break
        value = observed_normalized(reply.get("after_controller"))
        if reply.get("same_instance_verified") is True and value is not None:
            last_read = value

    released = session.call(f"{base}:action=release_unknown", writes=True)
    if (released.get("deferred_pending") or released.get("receipt_pending")
            or (released.get("ok") is False and released.get("receipt_released") is not True
                and released.get("receipt_pending") is not False)):
        raise BridgeError("Release of the pending parameter edit was not confirmed.", outcome="unknown",
                          request_id=released.get("id"))
    # Releasing the receipt takes no new sample. Keep the last same-instance observation.
    return {**pending, **released, "ok": False, "unconfirmed": True, "write_kept": True, "restored": False,
            "after_controller": last_read, "result_unknown": True, "release_request_id": released.get("id"),
            "error": "deferred_instrument_parameter_unconfirmed_write_kept"}


_UNCONFIRMED_ERRORS = frozenset({
    "plugin_parameter_readback_not_verified", "instrument_parameter_independent_readback_mismatch",
    "deferred_instrument_parameter_unconfirmed_write_kept",
})


def write_unconfirmed(reply: dict) -> bool:
    """Build 32: a write Cubase sent but whose readback did not confirm it in time; it is KEPT (never reverted)."""
    if reply.get("restored") is True or value_not_accepted(reply):
        return False
    return reply.get("unconfirmed") is True or (reply.get("ok") is False and reply.get("error") in _UNCONFIRMED_ERRORS)


def _settled_note(reply: dict, requested: float) -> str:
    """When the plugin's own readback moved to a different value before the restore, say which one."""
    before, settled = reply.get("before_normalized"), reply.get("settled_controller_normalized")
    if (type(settled) not in (int, float) or not math.isfinite(settled) or settled == before
            or abs(settled - requested) <= 1e-6):
        return ""
    return (f"While the change was applied it read back {settled:g} instead of {requested:g} (the plugin rounds "
            "this parameter), so the bridge restored it; retry with that exact value. ")


# Measured deploy 21: a page costs about the same at 64 or 256 rows (Retrologue ~0.8 s, a 2,000-parameter insert ~0.2 s),
# so the first page is a full one and the common case (low ids) needs one request.
_FIRST_PAGE = 256


_PUBLISHED_CACHE: dict[str, dict[int, PluginParameter]] = {}


def _remember_published(plugin_id: str, known: dict[int, PluginParameter]) -> None:
    merged = {**_PUBLISHED_CACHE.pop(plugin_id, {}), **known}
    _PUBLISHED_CACHE[plugin_id] = merged
    while len(_PUBLISHED_CACHE) > 32:
        forget_published(next(iter(_PUBLISHED_CACHE)))


def _instrument_id(plugin_id: str) -> bool:
    return isinstance(plugin_id, str) and ".instrument." in plugin_id and ".strip." not in plugin_id


def forget_published(plugin_id: str | None = None, *, prefix: str | None = None) -> None:
    if plugin_id is not None:
        _PUBLISHED_CACHE.pop(plugin_id, None)
    elif prefix is not None:
        for key in [k for k in _PUBLISHED_CACHE if k.startswith(prefix)]:
            _PUBLISHED_CACHE.pop(key, None)
    else:
        _PUBLISHED_CACHE.clear()


@fresh_reads()
def _published_parameters(session: MailboxSession, project: "Project", plugin_id: str,
                          wanted: list[int] | None = None) -> dict[int, PluginParameter] | None:
    """Parameters the plugin publishes, keyed by id; None when the list cannot be read (preflight is skipped).

    With `wanted`, paging stops as soon as every wanted id has been seen and none of them is read-only (the verdict
    of parameter_ids_error cannot change after that); a missing or read-only id still reads the whole list so the
    message can name the full count. The first page is small so the common case (low ids) is one short request."""
    want = set(wanted or ())
    # The same node/controller can change parameter names anywhere in its
    # listing on program change. Never resolve names from cached pages, even
    # inside an outer batch. Numeric instrument IDs retain the fast preflight.
    cached = _PUBLISHED_CACHE.get(plugin_id) if want and _instrument_id(plugin_id) else None
    if want and cached and want <= cached.keys() and not any(cached[pid].get("read_only") for pid in want):
        # Performance (deploy 23): the plugin_id carries the node and controller.
        # Reusing indices only skips this best-effort preflight page (~0.8 s on an
        # instrument); the native write still validates each parameter id, and the automation-row lookup checks that
        # every row it reads by index is the requested parameter_id (else it falls back to the full listing).
        # Instruments only: their write wire carries the node and controller identity, so a swapped instrument is
        # refused natively. An Insert write addresses the slot alone, so the preflight page stays its identity check.
        return cached
    try:
        known: dict[int, PluginParameter] = {}
        offset: int | None = 0
        queue = []
        count = None
        for _ in range(256):
            if not queue and not want and offset and type(count) is int and offset + 256 < count:
                # A full name lookup needs all pages anyway. Short packets
                # amortize exchanges without prefetching past an ID lookup.
                offsets = list(range(offset, min(count, offset + 4 * 256), 256))
                queue = _parameter_pages(session, project, plugin_id, offsets)
            page = queue.pop(0) if queue else read_plugin_parameters(
                session, project, plugin_id, offset, _FIRST_PAGE if offset == 0 else 256)
            if count is not None and page.get("parameter_count") != count:
                forget_published(plugin_id)
                return None
            count = page.get("parameter_count")
            rows = {row["parameter_id"]: row for row in page["parameters"]}
            if known.keys() & rows.keys():
                # A repeated ID across pages means the listing is inconsistent.
                forget_published(plugin_id)
                return None
            known.update(rows)
            offset = page["next_offset"]
            if offset is None or (want and want <= known.keys() and not any(known[pid].get("read_only") for pid in want)):
                if offset is None:
                    # A complete listing supersedes old metadata, including
                    # parameters that disappeared after a program change.
                    forget_published(plugin_id)
                _remember_published(plugin_id, known)
                return known
        return None
    except Exception:  # noqa: BLE001 - preflight is best effort; the native write still validates each parameter
        return None


def parameter_ids_error(requested: list[int], known: dict[int, PluginParameter] | None) -> str | None:
    """Message when a requested id is not published or is read-only; None when fine or the list is unknown."""
    if not known:
        return None
    missing = [pid for pid in requested if pid not in known]
    locked = [pid for pid in requested if pid in known and known[pid].get("read_only")]
    if not missing and not locked:
        return None
    parts = []
    if missing:
        parts.append(f"this plugin has no parameter with id {missing}")
    if locked:
        parts.append(f"parameter id {locked} is read-only")
    return (
        "Nothing was written: " + "; ".join(parts) + f". The plugin publishes {len(known)} parameters; parameter ids "
        "are not row numbers and differ between plugins. Pass the parameter's name instead, or call "
        "plugin_parameters_read(plugin_id=..., query=...) and use the parameter_id values it returns."
    )


def _missing_parameter_slice(result: SetPluginParamsResult, remaining, sent: int, exc, *, pending=None):
    """Never classify a later failure as 'nothing written' for preceding slices."""
    missing = [item.parameter_id for item in remaining[:sent]]
    not_sent = [item.parameter_id for item in remaining[sent:]]
    unknown = list(dict.fromkeys([*result.get("unconfirmed_parameter_ids", ()), *missing]))
    result.update(status="incomplete", error=str(exc), result_unknown=bool(unknown),
                  not_attempted_parameter_ids=not_sent,
                  request_id=str(exc.request_id) if exc.request_id is not None else None,
                  request_outcome=exc.outcome)
    if unknown:
        result.update(unconfirmed_parameter_ids=unknown, automatic_retry_allowed=False, retryable=False)
    if getattr(exc, "pending_batch", None):
        result.update(pending_batch=exc.pending_batch, automatic_retry_allowed=False, retryable=False)
    if getattr(exc, "target_changed", False):
        # D151: the bridge found another instance (or project) where this plugin_id pointed and stopped before its
        # setter. What was written before stays as reported; the rest was never sent and is not sent anywhere else.
        result.update(target_changed=True, automatic_retry_allowed=False, retryable=False)
        if getattr(exc, "target_guard", None):
            result.update(target_guard=exc.target_guard)
    if pending is not None:
        result.update(receipt_id=pending.get("receipt_id"), receipt_pending=True,
                      edit_request_id=str(pending.get("id")), automatic_retry_allowed=False, retryable=False)
    if result.get("changes"):
        result.update(written=True, retryable=False)
    if isinstance(exc, ModalDialogUp):
        result.update(busy=True, reason="modal_dialog_open", dialogs=exc.names,
                      automatic_retry_allowed=False, retryable=False)
    return result


def set_plugin_parameters(
    session: MailboxSession,
    project: Project,
    plugin_id: str,
    writes: list[PluginParamWrite],
    checkpoint: Callable[[], None] | None = None,
    *,
    published: dict[int, PluginParameter] | None = None,
) -> SetPluginParamsResult:
    """Set VST3 effect or instrument parameters via IEditController and IComponentHandler.

    `published`: the preflight listing the caller already read (same plugin, same tool call)."""
    if not writes:
        raise ValueError("Provide at least one plugin parameter write.")
    native, section, slot, node, controller = _parameter_address(project, plugin_id)
    if section == "Strips":
        # The direct writer addresses Insert slots; a Channel Strip id would land on the Insert in the same slot number.
        raise ValueError("Nothing was written: this is a Channel Strip module id. Set its parameters with "
                         f"channel_strip_edit(channel=..., slot_index={slot}, action='set_parameters', "
                         "parameters=[{parameter_id, value}]).")
    instrument = section == "Instrument"
    if instrument and not project.supports("set_instrument_parameter"):
        raise BridgeError("The loaded Cubase bridge does not support writing Instrument parameters.")
    if len({w.parameter_id for w in writes}) != len(writes):
        raise ValueError("Each parameter_id may appear at most once per call.")
    for item in writes:
        if type(item.parameter_id) is not int or not 0 <= item.parameter_id <= 0xFFFF_FFFF:
            raise ValueError(f"Invalid parameter_id: {item.parameter_id!r}.")
        if type(item.normalized) not in (int, float) or not math.isfinite(item.normalized) or not 0.0 <= item.normalized <= 1.0:
            raise ValueError(f"Normalized parameter value must be in 0.0..1.0, got {item.normalized!r}.")

    # Deploy 33: no full parameter listing before the write (Cubase refuses an unknown/read-only id itself, before
    # writing it); a listing the caller already holds is still used to catch a bad id before the first write.
    # D151: a bridge that advertises plugin_target_identity_v1 takes the expected root/node/controller on the Insert
    # write itself and compares them with the instance it has just acquired, in the dispatch that writes (no window
    # between an identity read and the write, and one request fewer). The guard then rides on EVERY Insert write of
    # this call; a refusal is final (never re-sent without it, see core/target_guard.py).
    # Older bridge: Insert writes address the slot alone on the native wire, so one fresh 1-row metadata identity
    # check precedes the write (a short window remains between that read and the write; only the bridge can close it).
    guard = None if instrument else target_guard.suffix(project, node, controller)
    if not instrument and guard is None:
        with fresh_reads():
            _, ctx = _parameter_page(session, project, native, slot, 0, 1, section="Inserts")
        if ctx["node_identity_token"] != node or ctx["controller_identity_token"] != controller:
            raise BridgeError("The plugin instance changed. Refresh plugins_read_slots.")
    if published:
        problem = parameter_ids_error([w.parameter_id for w in writes], published)
        if problem:
            raise ValueError(problem)

    result: SetPluginParamsResult = {
        "plugin_id": plugin_id,
        "status": "no_change",
        "changes": [],
        "unchanged_parameter_ids": [],
    }
    caps = getattr(project, "capabilities", None)
    use_native_batch = isinstance(caps, frozenset) and "set_plugin_parameters" in caps

    def _send(wire: str) -> dict:
        """One write exchange. With the guard on the wire, a refusal by it (answered before any setter) becomes
        BridgeError(not_submitted, target_changed) on every path - also when the mailbox words it as a pre-write
        refusal - so the handlers below report 'nothing sent' for this request and never send it again unguarded."""
        try:
            reply = session.call(wire, writes=True, checkpoint=checkpoint)
        except ValueError as exc:
            code = target_guard.refusal_code(exc) if guard is not None else None
            if code is None:
                raise
            raise target_guard.refusal_error(code, getattr(exc, "reply", None),
                                             request_id=getattr(exc, "request_id", None)) from exc
        if guard is not None and not isinstance(reply.get("results"), list):
            code = target_guard.refusal_code(reply)
            if code is not None and reply.get("write_attempted") is not True:
                raise target_guard.refusal_error(code, reply)
        return reply

    def _nothing_done() -> bool:
        return not (result["changes"] or result["unchanged_parameter_ids"] or result.get("unconfirmed_parameter_ids"))

    def _apply_one_reply(item: PluginParamWrite, reply: dict, *,
                         display_after: str | None = None,
                         normalized_after: float | None = None) -> tuple[bool, bool]:
        """Process one single-parameter reply into `result`. Returns (handled_ok, should_return_now)."""
        normalized_after = observed_normalized(normalized_after)
        if normalized_after is not None:
            result.setdefault("_after_by_id", {})[item.parameter_id] = (display_after, normalized_after)
        if reply.get("ok") is False and reply.get("error") == "no_change_requested":
            result["unchanged_parameter_ids"].append(item.parameter_id)
            return True, False
        if reply.get("ok") is False and reply.get("error") in _PARAMETER_NOT_WRITTEN:
            forget_published(plugin_id)
            done = [c["parameter_id"] for c in result["changes"]]
            left = [w.parameter_id for w in writes if w.parameter_id not in done and w.parameter_id != item.parameter_id
                    and w.parameter_id not in result["unchanged_parameter_ids"]]
            message = (
                f"Parameter {item.parameter_id} was not written ({reply.get('error')}): this plugin does not publish a "
                f"readable, writable parameter with that id. Previously attempted: {done}; not attempted: {left}. "
                "List valid ids with plugin_parameters_read(plugin_id=...), then resend only the remaining ones."
            )
            if not done:
                raise ValueError(message + " Nothing was written.")
            result.update(status="incomplete", error=message, request_id=str(reply["id"]), result_unknown=bool(result.get("unconfirmed_parameter_ids")),
                          refused_parameter_id=item.parameter_id, not_attempted_parameter_ids=left)  # type: ignore[typeddict-unknown-key]
            return False, True
        if value_not_accepted(reply):
            done = [c["parameter_id"] for c in result["changes"]]
            left = [w.parameter_id for w in writes if w.parameter_id not in done and w.parameter_id != item.parameter_id
                    and w.parameter_id not in result["unchanged_parameter_ids"]]
            if reply.get("readback_mode") == "deferred_processor_readback":
                message = (
                    f"Parameter {item.parameter_id} was not changed: this plug-in only applies this parameter inside its "
                    f"audio engine, and the new value ({item.normalized:g}) never showed up while Cubase was stopped, so "
                    f"the bridge put the original value ({reply.get('before_normalized'):g}) back and verified it "
                    f"(request {reply['id']}). " + _settled_note(reply, item.normalized) + "This is a known limit for some plug-ins (e.g. DUNE 3, HALion slot "
                    f"Volume/Pan); retrying will not help and each attempt takes several seconds. Previously attempted: "
                    f"{done}; not attempted (stopped after this one): {left}. Instead shape the sound with a preset "
                    "(instrument_preset_load), the channel's mixer_edit (volume/pan), or insert effects, and tell the user."
                )
            else:
                message = (
                    f"The plugin did not accept normalized {item.normalized:g} for parameter {item.parameter_id}: it "
                    f"stayed at {reply.get('before_normalized'):g} and is unchanged ({reply.get('error')}, request "
                    f"{reply['id']}). " + _settled_note(reply, item.normalized)
                    + "Either this parameter is locked by the plugin's current mode/preset, or this plugin does not "
                    "take parameter writes from the host on this path. Already applied: "
                    f"{done}; not attempted: {left}. Try one other parameter of this plugin: if that is refused too, "
                    "stop writing its parameters and shape the sound with a preset (instrument_preset_load), "
                    "mixer_edit or insert effects instead, and tell the user."
                )
            if not done:
                raise ValueError(message + " Nothing was changed.")
            result.update(status="incomplete", error=message, request_id=str(reply["id"]), result_unknown=bool(result.get("unconfirmed_parameter_ids")),
                          refused_parameter_id=item.parameter_id, not_attempted_parameter_ids=left)  # type: ignore[typeddict-unknown-key]
            return False, True
        before = observed_normalized(reply.get("before_normalized"))
        observed = observed_normalized(reply.get("after_controller"))
        if observed is None:
            observed = observed_normalized(reply.get("final_controller_normalized"))
        batch_changed = (reply.get("ok") is True and observed is not None and normalized_after is not None
                         and abs(observed - normalized_after) > 1e-6)
        missing_insert_read = not instrument and reply.get("ok") is True and normalized_after is None and observed is None
        if write_unconfirmed(reply) or batch_changed or missing_insert_read:
            # Prefer the later batch read if present. The request is never evidence of the result.
            after = normalized_after if normalized_after is not None else observed
            chg = PluginParamChange(
                parameter_id=item.parameter_id, requested_normalized=float(item.normalized),
                before_normalized=before, after_normalized=after, confirmed=False,
                changed=abs(after - before) > 1e-7 if before is not None and after is not None else None,
                request_id=str(reply["id"]),
            )
            if display_after is not None and normalized_after is not None:
                chg["display_after"] = display_after
            result["changes"].append(chg)
            result.setdefault("unconfirmed_parameter_ids", []).append(item.parameter_id)
            result.update(
                status="incomplete", result_unknown=True,
                note="The plug-in did not confirm the requested value. After values are controller observations. "
                     "Read the parameter again to check its current value.",
            )
            return True, False
        if reply.get("ok") is not True or reply.get("changed") is not True:
            err_code = str(reply.get("error") or "")
            if (not result["changes"] and not result["unchanged_parameter_ids"]
                    and reply.get("submitted") is not True
                    and err_code in _INSTANCE_REFUSAL_ERRORS):
                raise BridgeError(f"Cubase refused parameter set ({err_code}). Nothing was written.",
                                  outcome="not_submitted", request_id=reply.get("id"))
            result.update(
                status="incomplete",
                error=reply.get("error") or f"Cubase did not confirm setting parameter {item.parameter_id}.",
                request_id=str(reply["id"]),
                result_unknown=bool(result.get("unconfirmed_parameter_ids")) or reply.get("result_unknown") is True,
            )
            return False, True
        after = normalized_after if normalized_after is not None else observed
        if instrument and (
            reply.get("section") != "Instrument" or reply.get("param_id") != item.parameter_id
            or any(reply.get(flag) is not True for flag in (
                "controller_sync_verified", "host_notification_attempted", "same_instance_verified",
            ))
            or before is None or observed is None
        ):
            result.update(status="incomplete", request_id=str(reply["id"]), result_unknown=True,
                          error="Cubase did not provide verified Instrument parameter readback. Read the parameter before retrying.")
            return False, True
        chg = PluginParamChange(
            parameter_id=item.parameter_id,
            requested_normalized=float(item.normalized),
            before_normalized=before,
            after_normalized=after,
            changed=True,
            confirmed=True,
            request_id=str(reply["id"]),
        )
        if isinstance(display_after, str):
            chg["display_after"] = display_after
        result["changes"].append(chg)
        if not result.get("unconfirmed_parameter_ids"):
            result["status"] = "applied"
        return True, False

    remaining = list(writes)
    if use_native_batch:
        # Yield the Cubase UI between requests. Estimate the next instrument slice
        # from the host callback, excluding mailbox pickup and reply serialization.
        slice_size = 1 if instrument and len(writes) > 8 else len(writes)
        while remaining:
            if checkpoint is not None:
                checkpoint()
            chunk = remaining[:slice_size]
            entries_str = ",".join(f"{w.parameter_id}={struct.pack('>f', float(w.normalized)).hex()}" for w in chunk)
            if instrument:
                batch_wire = (
                    f"set_plugin_parameters:instrument:{project.wire}:track_id={native}:node={node}:controller={controller}"
                    f":{entries_str}"
                )
            else:
                batch_wire = f"set_plugin_parameters:{native}:{slot}:{entries_str}"
                if guard is not None:
                    batch_wire += f":{guard}"
            try:
                batch_reply = _send(batch_wire)
            except (BridgeError, ModalDialogUp) as exc:
                if (len(remaining) == len(writes) and exc.outcome == "not_submitted"
                        and not exc.pending_batch):
                    raise
                sent = 0 if exc.outcome == "not_submitted" and not exc.pending_batch else len(chunk)
                return _missing_parameter_slice(result, remaining, sent, exc)
            rows = batch_reply.get("results")
            if not isinstance(rows, list) or len(rows) != len(chunk):
                err_code = str(batch_reply.get("error") or "")
                if len(remaining) == len(writes) and batch_reply.get("write_attempted") is not True and err_code in _INSTANCE_REFUSAL_ERRORS:
                    raise BridgeError(f"Cubase refused batch parameter set ({err_code}). Nothing was written.",
                                      outcome="not_submitted", request_id=batch_reply.get("id"))
                if batch_reply.get("write_attempted") is False:
                    break  # the current slice has not run
                return _missing_parameter_slice(result, remaining, len(chunk), BridgeError(
                    err_code or "Cubase did not return per-entry batch results.",
                    request_id=batch_reply.get("id"), outcome="unknown"))

            req_id = batch_reply.get("id")
            advance = len(chunk)
            settle_tail = False
            first_failure = None
            for idx, (item, entry) in enumerate(zip(chunk, rows, strict=True)):
                if (not isinstance(entry, dict) or not isinstance(entry.get("set"), dict)
                        or entry.get("param_id", item.parameter_id) != item.parameter_id):
                    return _missing_parameter_slice(result, remaining[idx:], len(chunk)-idx, BridgeError(
                        "Cubase returned an unexpected parameter batch row.", request_id=req_id, outcome="unknown"))
                sub = dict(entry["set"])
                sub.setdefault("id", req_id)
                if (entry.get("outcome") in ("refused_target_changed", "not_attempted")
                        and sub.get("ok") is False and sub.get("submitted") is False):
                    # D151: the bridge met another instance at this entry, stopped before its setter and ran none of
                    # the entries after it (each answers not_attempted). Entries before it keep their own result.
                    tail = rows[idx + 1:]
                    if not all(isinstance(r, dict) and r.get("outcome") == "not_attempted"
                               and isinstance(r.get("set"), dict) and r["set"].get("submitted") is False for r in tail):
                        return _missing_parameter_slice(result, remaining[idx:], len(chunk) - idx, BridgeError(
                            "Cubase returned an unexpected parameter batch row.", request_id=req_id, outcome="unknown"))
                    if not (instrument and _nothing_done() and entry.get("outcome") == "refused_target_changed"
                            and sub.get("error") in _INSTANCE_REFUSAL_ERRORS):
                        code = target_guard.refusal_code(sub) or target_guard.INSTANCE_CHANGED
                        lost = target_guard.refusal_error(code, sub, request_id=req_id)
                        if _nothing_done():
                            raise lost
                        out = _missing_parameter_slice(result, remaining[idx:], 0, lost)
                        out["native_error"] = sub.get("error")  # type: ignore[typeddict-unknown-key]
                        return out
                    # Instrument with nothing done yet: the existing refusal below words it (nothing was written).
                from ..core.param_display import write_details, write_text
                disp = write_text(entry.get("display_after"), entry.get("units"))
                details = write_details(entry)
                norm_a = observed_normalized(entry.get("normalized_after"))
                pending = instrument and (entry.get("outcome") == "deferred_pending" or
                                          (sub.get("deferred_pending") is True and type(sub.get("receipt_id")) is int))
                if pending:
                    try:
                        sub = settle_deferred_instrument_parameter(session, project, sub)
                    except (BridgeError, ModalDialogUp) as exc:
                        # Treat only explicitly skipped tail rows as not submitted.
                        tail = rows[idx + 1:]
                        skipped = all(isinstance(r, dict) and isinstance(r.get("set"), dict)
                                      and r["set"].get("submitted") is False for r in tail)
                        return _missing_parameter_slice(result, remaining[idx:], 1 if skipped else len(chunk)-idx,
                                                        exc, pending=sub)
                    settled = observed_normalized(sub.get("after_controller"))
                    if norm_a is None or settled is None or abs(norm_a - settled) > 1e-7:
                        disp = None
                        for key in ("plain_after","display_status","normalized_only"):
                            details.pop(key, None)
                    norm_a = settled
                if details:
                    result.setdefault("_details_by_id", {})[item.parameter_id] = details
                n_changes = len(result["changes"])
                try:
                    _, stop = _apply_one_reply(item, sub, display_after=disp, normalized_after=norm_a)
                    if len(result["changes"]) > n_changes:
                        result["changes"][-1].update(details)
                except ValueError as exc:
                    if len(chunk) == 1:
                        raise
                    result.update(status="incomplete", error=str(exc).removesuffix(" Nothing was written."))
                    stop = True
                if stop and first_failure is None:
                    first_failure = {key: result[key] for key in (
                        "status", "error", "request_id", "result_unknown", "refused_parameter_id"
                    ) if key in result}
                if pending:
                    # The native batch's pending receipt blocks later instrument
                    # gestures. Retry only rows the bridge explicitly never submitted.
                    tail = rows[idx + 1:]
                    if all(isinstance(row, dict) and isinstance(row.get("set"), dict)
                           and row["set"].get("submitted") is False
                           and row["set"].get("error") == "instrument_parameter_edit_conflicts_with_pending_edits"
                           for row in tail):
                        advance = idx + 1
                        settle_tail = True
                        break
            if first_failure is not None:
                result.update(first_failure)
                if result.get("unconfirmed_parameter_ids"):
                    result["result_unknown"] = True
                result["not_attempted_parameter_ids"] = [w.parameter_id for w in remaining[advance:]]
                return result
            remaining = remaining[advance:]
            if result.get("result_unknown") and (settle_tail or any(
                    (row.get("set") or {}).get("result_unknown") is True for row in rows)):
                result.update(not_attempted_parameter_ids=[w.parameter_id for w in remaining],
                              automatic_retry_allowed=False, retryable=False)
                return result
            if settle_tail:
                break
            if instrument and remaining:
                elapsed = batch_reply.get("main_thread_us")
                if type(elapsed) in (int, float) and math.isfinite(elapsed) and elapsed > 0:
                    fixed = batch_reply.get("batch_bind_us")
                    if type(fixed) not in (float, int) or not 0 <= fixed < elapsed:
                        fixed = 0
                    # A large project's first graph lookup is paid once per dispatch.
                    # Bound subsequent work even if that lookup exceeds the target.
                    proposed = int(max(16_000, 65_000 - fixed) * len(chunk) / max(1,elapsed - fixed))
                    slice_size = max(1, min(proposed, len(chunk) * 2, 8))
                else:
                    slice_size = 1

    for offset, item in enumerate(remaining):
        if checkpoint is not None:
            checkpoint()
        # plugin_surface.inc parses 1..8 hex digits as IEEE-754 float32 bits.
        bits_hex = struct.pack(">f", float(item.normalized)).hex()
        if instrument:
            wire = (
                f"set_instrument_parameter:{project.wire}:track_id={native}:node={node}:controller={controller}"
                f":param={item.parameter_id}:value={bits_hex}"
            )
        else:
            wire = f"set_plugin_parameter:{native}:{slot}:{item.parameter_id}:{bits_hex}"
            if guard is not None:
                wire += f":{guard}"
        try:
            reply = _send(wire)
            if instrument and reply.get("deferred_pending") is True and type(reply.get("receipt_id")) is int:
                try:
                    reply = settle_deferred_instrument_parameter(session, project, reply)
                except (BridgeError, ModalDialogUp) as exc:
                    return _missing_parameter_slice(result, remaining[offset:], 1, exc, pending=reply)
        except ValueError as exc:  # PreWriteRefusal: Cubase refused this id before writing it
            done = [c["parameter_id"] for c in result["changes"]]
            if not done:
                raise
            forget_published(plugin_id)
            left = [w.parameter_id for w in writes if w.parameter_id not in done and w.parameter_id != item.parameter_id
                    and w.parameter_id not in result["unchanged_parameter_ids"]]
            result.update(status="incomplete", error=f"Parameter {item.parameter_id} was not written: {exc} Previously "
                          f"attempted: {done}; not attempted: {left}.", refused_parameter_id=item.parameter_id,  # type: ignore[typeddict-unknown-key]
                          not_attempted_parameter_ids=left, result_unknown=bool(result.get("unconfirmed_parameter_ids")))  # type: ignore[typeddict-unknown-key]
            return result
        except (BridgeError, ModalDialogUp) as exc:
            if isinstance(exc, ModalDialogUp) and not (result["changes"] or result["unchanged_parameter_ids"]):
                raise
            if getattr(exc, "target_changed", False) and _nothing_done():
                raise  # D151: guard refusal before anything was written - the same error as the client-side check
            sent = 0 if exc.outcome == "not_submitted" and not exc.pending_batch else 1
            return _missing_parameter_slice(result, remaining[offset:], sent, exc)
        _, stop = _apply_one_reply(item, reply)
        if stop or reply.get("result_unknown") or reply.get("receipt_pending") or reply.get("deferred_pending"):
            result.setdefault("not_attempted_parameter_ids", [w.parameter_id for w in remaining[offset+1:]])
            return result
    return result


def clear_insert_wire(project: Project, channel_id: str, slot_index: int) -> str:
    native, _ = _channel_address(project, channel_id)
    if type(slot_index) is not int or not 0 <= slot_index <= 15:
        raise ValueError("slot_index must be an integer from 0 to 15.")
    return f"clear_insert_plugin:{project.wire}:track_id={native}:slot={slot_index}"


def clear_insert_slot(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    slot_index: int,
    checkpoint: Callable[[], None] | None = None,
) -> ClearInsertResult:
    """Clear an insert effect slot (0..15) on a mixer channel without requiring a prior load receipt."""
    wire = clear_insert_wire(project, channel_id, slot_index)
    result: ClearInsertResult = {
        "channel_id": channel_id,
        "slot_index": slot_index,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"])
    if reply.get("ok") is True and reply.get("already_empty") is True:
        result["status"] = "already_empty"
        return result
    if reply.get("ok") is True and reply.get("empty_verified") is True and reply.get("effect_verified") is True:
        result.update(status="cleared", original_class_id=reply.get("original_CID"))
        return result
    result["error"] = reply.get("error") or "Cubase did not verify clearing the insert slot."
    return result


def _parameter_pages(session: MailboxSession, project: "Project", plugin_id: str, offsets: list[int]) -> list[PluginParameters]:
    """256-row pages at `offsets`: one read_batch exchange when the bridge offers it, else page by page."""
    if len(offsets) > 1 and "read_batch" in set(getattr(session, "capabilities", None) or ()):
        return read_plugin_parameter_pages(session, project, plugin_id, offsets, 256)
    return [read_plugin_parameters(session, project, plugin_id, o, 256) for o in offsets]


@fresh_reads()
def search_plugin_parameters(
    session: MailboxSession,
    project: Project,
    plugin_id: str,
    *,
    query: str = "",
    automatable_only: bool = False,
    include_hidden: bool = False,
    offset: int = 0,
    limit: int = 40,
    title_sample: list[str] | None = None,
) -> SearchPluginParamsResult:
    """Read and filter a plugin's SDK parameters across all pages in one MCP tool call."""
    if offset < 0 or not 1 <= limit <= 200:
        raise ValueError("Use offset >= 0 and 1 <= limit <= 200.")
    needle = query.strip().casefold()
    from ..core.param_display import unit_names as _unit_names
    units_map = _unit_names(session, project, plugin_id)

    def _annotate_unit(p: PluginParameter) -> PluginParameter:
        uid = p.get("unit_id")
        if type(uid) is int and uid in units_map:
            p["unit_name"] = units_map[uid]
        return p

    # Fast path when no filtering is active and hidden params are requested.
    if not needle and not automatable_only and include_hidden:
        page = read_plugin_parameters(session, project, plugin_id, offset, limit)
        params_out = [_annotate_unit(p) for p in page["parameters"]]
        return SearchPluginParamsResult(
            plugin_id=plugin_id,
            total_plugin_parameters=page["parameter_count"],
            matched_count=page["parameter_count"],
            offset=offset,
            next_offset=page["next_offset"],
            parameters=params_out,
        )

    all_matched: list[PluginParameter] = []
    partial: list[tuple[int, PluginParameter]] = []   # d54.1 d7: rows matching some of the words
    terms = needle.split()
    total = None
    seen_ids = set()
    stopped_early = False
    # d53c (live, HALion 7 with 9,793 parameters): a bindings page costs ~70 ms in Cubase whatever its size and holds at
    # most 256 rows, so pages are full (was 128: 77 pages, 8.4 s) and, after the first, go 16 per exchange (read_batch).
    queue: list[PluginParameters] = [read_plugin_parameters(session, project, plugin_id, 0, 256)]
    while queue:
        page = queue.pop(0)
        if total is not None and page["parameter_count"] != total:
            forget_published(plugin_id)
            raise BridgeError("The plugin parameter count changed during the search. Read the parameters again.")
        total = page["parameter_count"]
        for param in page["parameters"]:
            # Validate the complete page before filtering, including hidden rows.
            if param["parameter_id"] in seen_ids:
                forget_published(plugin_id)
                raise BridgeError("Cubase returned a repeated parameter ID across pages. Read the parameters again.")
            seen_ids.add(param["parameter_id"])
            _annotate_unit(param)
            if not include_hidden and param["hidden"]:
                continue
            # The empty-result HALion hint uses the first six visible titles.
            # Take them from this exact read, before filtering, even across pages.
            if title_sample is not None and len(title_sample) < 6:
                title_sample.append(str(param.get("title") or ""))
            if automatable_only and not param["can_automate"]:
                continue
            if needle:
                hits = _query_hits(terms, f"{param.get('unit_name') or ''} {param['title'] or ''} {param['units'] or ''} {param['parameter_id']}")
                if hits < len(terms):
                    if hits:
                        partial.append((hits, param))
                    continue
            all_matched.append(param)
        if page["next_offset"] is None:
            break
        if not needle and not automatable_only and len(all_matched) > offset + limit:
            # Deploy 33 sweep (live x1: 17 pages for 8 rows of a 2,083-parameter plug-in): an unfiltered listing
            # stops once the requested rows and one more are known; the match count is then a lower bound.
            stopped_early = True
            break
        if not queue:
            start = page["next_offset"]
            if not needle and not automatable_only:  # only the pages that can still be needed for this slice
                wanted = max(1, -(-(offset + limit + 1 - len(all_matched)) // 256))
            else:
                wanted = 16
            # A single read_batch is synchronous on the GUI thread. Yield to
            # Cubase between short groups, retaining all rows and identity checks.
            if ".instrument." in plugin_id:
                wanted = min(wanted, 2)
            offsets = list(range(start, total, 256))[:wanted]
            queue = _parameter_pages(session, project, plugin_id, offsets)

    query_match = None
    if needle and not all_matched and partial:
        # d54.1 d7 ('Amp Envelope' on Vital, whose names are 'Envelope 1 ...'): no row has every word; the rows with
        # the most words are listed and the answer says so.
        best = max(h for h, _ in partial)
        all_matched = [p for h, p in sorted(partial, key=lambda x: -x[0]) if h == best]
        query_match = (f"no parameter matched every word of {query.strip()!r}; listing the {len(all_matched)} that "
                       f"match {best} of {len(terms)} words")
    exact = [p for p in all_matched if needle and " ".join(str(p["title"] or "").split()).casefold() == " ".join(needle.split())]
    if exact:  # deploy 28: a query that IS a parameter's name lists that parameter first and says so
        all_matched = exact + [p for p in all_matched if p not in exact]
    sliced = all_matched[offset : offset + limit]
    result = SearchPluginParamsResult(
        plugin_id=plugin_id,
        total_plugin_parameters=total,
        matched_count=len(all_matched),
        offset=offset,
        next_offset=offset + limit if offset + limit < len(all_matched) else None,
        parameters=sliced,
    )
    if len(exact) == 1:
        result["name_match"] = {"name": exact[0]["title"], "parameter_id": exact[0]["parameter_id"]}
    title_counts: dict[str, int] = {}
    for p in sliced:
        t_key = " ".join(str(p.get("title") or "").split()).casefold()
        if t_key:
            title_counts[t_key] = title_counts.get(t_key, 0) + 1
    dup_titles = sorted(k for k, c in title_counts.items() if c > 1)
    if dup_titles:
        result["duplicate_titles_note"] = (  # type: ignore[typeddict-unknown-key]
            f"Multiple parameters share a title ({', '.join(dup_titles[:4])}); distinguish them by unit_name/unit_id/index "
            "and pass numeric parameter_id to plugin_parameters_set."
        )
    if query_match:
        result["query_match"] = query_match  # type: ignore[typeddict-unknown-key]
    if total > 32 and units_map:
        raw_sections = list(dict.fromkeys(v for v in units_map.values() if isinstance(v, str) and v.strip()))
        midi_ch = [s for s in raw_sections if re.fullmatch(r"MIDI Controller > Ch\.\s*\d+", s)]
        sections = [s for s in raw_sections if s not in midi_ch]
        if len(midi_ch) > 1:
            sections.append(f"MIDI Controller > Ch. 1..{len(midi_ch)}")
        elif midi_ch:
            sections.extend(midi_ch)
        if sections:
            result["sections"] = sections[:24]  # type: ignore[typeddict-unknown-key]
            if len(sections) > 24:
                result["sections_truncated"] = len(sections) - 24  # type: ignore[typeddict-unknown-key]
    if stopped_early:
        result["matched_count_is_lower_bound"] = True  # type: ignore[typeddict-unknown-key]
        # d54.1 d7: 'matched_count: 256' read as a silent cap. Say what this listing is and how to get the rest.
        sec_hint = " (or a section name from 'sections')" if result.get("sections") else ""
        result["note"] = (f"Unfiltered listing of {total} parameters: rows {offset}..{offset + len(sliced) - 1} shown "  # type: ignore[typeddict-unknown-key]
                          f"(matched_count counts only the pages read so far). Page on with offset={result['next_offset']}, "
                          f"or pass query='words'{sec_hint} (e.g. 'attack', 'filter cutoff') to search all of them at once.")
    elif result["next_offset"] is not None:
        result["note"] = (f"{len(all_matched)} matched; rows {offset}..{offset + len(sliced) - 1} shown. "  # type: ignore[typeddict-unknown-key]
                          f"Next page: offset={result['next_offset']} (limit up to 200).")
    return result


def _singular(word: str) -> str:
    if len(word) > 4 and word.endswith("ies"):
        return word[:-3] + "y"
    if len(word) > 3 and word.endswith("es") and word[-3] in "sxz":
        return word[:-2]
    if len(word) > 3 and word.endswith("s") and not word.endswith("ss"):
        return word[:-1]
    return word


from ..core.param_words import term_in  # noqa: E402


def _query_hits(terms: list[str], text: str) -> int:
    """How many query words occur in a parameter's text: case-, plural- and spacing-tolerant ('envelopes' finds
    'Envelope 1', 'sidechain' finds 'Side Chain Input', 'side-chain' finds 'Sidechain')."""
    low = text.casefold()
    squashed = "".join(ch for ch in low if ch.isalnum())
    hits = 0
    for term in terms:
        t = "".join(ch for ch in term if ch.isalnum()) or term
        one = _singular(t)
        if term in low or t in squashed or one in squashed or term_in(term, text):   # d55: 'frequency' finds 'Freq'
            hits += 1
    return hits


# ---------------------------------------------------------------------------
# f994+ Insert Bypass, VST3 Power, Insert/Strip Presets, Silent Load, Instrument Clear
# ---------------------------------------------------------------------------

def supports_insert_bypass(project: Project) -> bool:
    return _supports_slot_bypass(project, "insert")


def _supports_slot_bypass(project: Project, family: str) -> bool:
    return all(
        project.supports(op)
        for op in (f"inspect_{family}_slot_controls", f"set_{family}_slot_bypass",
                   f"retain_{family}_slot_bypass", f"undo_{family}_slot_bypass")
    )


def supports_insert_power(project: Project) -> bool:
    return _supports_slot_power(project, "insert")


def _supports_slot_power(project: Project, family: str) -> bool:
    return all(
        project.supports(f"{action}_{family}_slot_power")
        for action in ("inspect", "set", "retain", "undo")
    )


def supports_insert_preset_state(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in ("insert_plugin_preset_state", "retain_insert_plugin_preset_state", "undo_insert_plugin_preset_state")
    )


def supports_background_plugin_load(project: Project, kind: Literal["effect", "instrument"]) -> bool:
    operation = "insert_plugin_suppress_editor_window" if kind == "effect" else "load_instrument_suppress_editor_window"
    return all(project.supports(op) for op in (operation, "retain_scoped_plugin_load", "undo_scoped_plugin_load"))


def supports_instrument_slot_clear(project: Project) -> bool:
    return project.supports("clear_instrument_slot") and project.supports("reconcile_instrument_slot_clear")


SCOPED_CLEAR = "clear_scoped_plugin_slot"


def supports_scoped_clear(project: Project) -> bool:
    return project.supports(SCOPED_CLEAR)


def clear_scoped_plugin_slot(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    class_id: str,
    *,
    slot_index: int | None = None,
    track_ref: str | None = None,
    checkpoint: Callable[[], None] | None = None,
    expected_instance: str | None = None,
) -> dict:
    """Deploy 25: empty an Insert slot (slot_index) or an Instrument track's Synth slot (track_ref) through the slot
    selector's own "No connection" entry, without Cubase's discard prompt. class_id must be the plug-in now in the slot.
    No receipt: the clear is final, and it is not a Cubase history step (measured b1/b2).

    expected_instance (D151): the node token of the plugin_id the caller was asked to remove. Pass it only when the
    request named one instance by plugin_id; removal by channel name or slot means "what is there now" and omits it.
    On a bridge with plugin_target_identity_v1 the clear is then refused before anything is removed when the slot
    holds another device (also a same-class one): status "refused", target_changed, error
    plugin_target_instance_changed. An older bridge cannot check it natively and the field is not sent (the class
    check remains, as before)."""
    from ..core.prewrite_refusals import PreWriteRefusal

    native, _ = _channel_address(project, channel_id)
    cid = class_id.upper() if isinstance(class_id, str) else ""
    if not re.fullmatch(r"[0-9A-F]{32}", cid) or not cid.strip("0"):
        raise ValueError("A 32-hex class id of the plug-in currently in the slot is required.")
    if track_ref is not None:
        section, where = "Synth", f"track_ref={track_ref}"
    else:
        if type(slot_index) is not int or not 0 <= slot_index <= 15:
            raise ValueError("slot_index must be an integer from 0 to 15.")
        section, where = "Inserts", f"slot={slot_index}"
    wire = f"{SCOPED_CLEAR}:{project.wire}:track_id={native}:section={section}:{where}:cid={cid}:discard_state=1"
    guarded = False
    if expected_instance is not None:
        if not isinstance(expected_instance, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", expected_instance):
            raise ValueError("expected_instance must be the node token of a current plugin_id.")
        if target_guard.supported(project):
            wire += f":expected_instance={expected_instance}"
            guarded = True
    out: dict = {"channel_id": channel_id, "section": section, "slot_index": slot_index, "status": "incomplete"}
    if expected_instance is not None:
        out["instance_checked_by_bridge"] = guarded
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except PreWriteRefusal as exc:
        reply = dict(exc.reply, id=exc.request_id)
    except BridgeError as exc:
        out.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc),
                   result_unknown=exc.outcome == "unknown")
        return out
    out["request_id"] = str(reply.get("id"))
    if reply.get("ok") is True and reply.get("already_empty") is True:
        out["status"] = "already_empty"
        return out
    if reply.get("ok") is True and reply.get("effect_verified") is True:
        out.update(status="cleared", removed_class_id=reply.get("removed_class_id") or cid,
                   discard_question_skipped=reply.get("discard_question_skipped") is True)
        return out
    out["error"] = reply.get("error") or "Cubase did not verify clearing the slot."
    if reply.get("submitted") is not True:
        out["status"] = "refused"
        if guarded and target_guard.refusal_code(reply) is not None:
            # D151: another device sits where the named instance was. Nothing was removed; not retried without the
            # instance, and not redirected to what is there now (that would be the caller's explicit choice).
            out.update(target_changed=True, retryable=False, automatic_retry_allowed=False)
            if target_guard.evidence(reply):
                out["target_guard"] = target_guard.evidence(reply)
    else:
        out["result_unknown"] = reply.get("result_unknown") is True
    return out


def supports_insert_slot_move(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in (
            "inspect_insert_slot_controls",
            "move_insert_slot_to_empty",
            "reorder_insert_slot",
            "retain_insert_slot_move",
            "undo_insert_slot_move",
            "reconcile_insert_slot_move",
        )
    )


def _slot_control_scope(project: Project, channel_id: str, slot_index: int, section: Literal["Inserts", "Strips"]) -> str:
    if section not in ("Inserts", "Strips"):
        raise ValueError("section must be 'Inserts' or 'Strips'.")
    limit = 5 if section == "Strips" else 15
    if type(slot_index) is not int or not 0 <= slot_index <= limit:
        raise ValueError(f"slot_index must be 0..{limit}.")
    native, _ = _channel_address(project, channel_id)
    section_field = ":section=Strips" if section == "Strips" else ""
    return f"{project.wire}:track_id={native}{section_field}:slot={slot_index}"


def inspect_slot_controls(
    session: MailboxSession, project: Project, channel_id: str, slot_index: int, *,
    section: Literal["Inserts", "Strips"] = "Inserts",
) -> dict:
    """Read the stock bypass and host On values of an occupied slot and identify its instance."""
    family = "strip" if section == "Strips" else "insert"
    operation = f"inspect_{family}_slot_controls"
    scope = _slot_control_scope(project, channel_id, slot_index, section)
    reply = session.call(f"{operation}:{scope}")
    after = reply.get("after")
    strip_scope_matches = reply.get("section") == "Strips" and reply.get("slot_index") == slot_index
    if reply.get("ok") is not True or not isinstance(after, dict) or (section == "Strips" and not strip_scope_matches):
        err = reply.get("error")
        raise BridgeError(err or f"Cubase could not verify {section} slot controls.", request_id=reply.get("id"))
    return {**after, "channel_id": channel_id, "slot_index": slot_index, "section": section}


def inspect_insert_controls(session: MailboxSession, project: Project, channel_id: str, slot_index: int) -> dict:
    return inspect_slot_controls(session, project, channel_id, slot_index)


def set_slot_bypass(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    slot_index: int,
    bypassed: bool,
    checkpoint: Callable[[], None] | None = None,
    *,
    section: Literal["Inserts", "Strips"] = "Inserts",
) -> dict:
    """Set host bypass on an occupied slot and retain the receipt."""
    if type(bypassed) is not bool:
        raise ValueError("bypassed must be true or false.")
    family = "strip" if section == "Strips" else "insert"
    before = inspect_slot_controls(session, project, channel_id, slot_index, section=section)
    scope = _slot_control_scope(project, channel_id, slot_index, section)
    cid = before.get("plugin_class_id")
    inst = before.get("plugin_instance")
    if section == "Strips" and (type(before.get("bypassed")) is not bool or type(before.get("host_on")) is not bool
                               or not isinstance(cid, str) or not re.fullmatch(r"[0-9a-fA-F]{32}", cid)
                               or not isinstance(inst, str) or inst == "0" or not _SLOT_INSTANCE_TOKEN.fullmatch(inst)):
        raise BridgeError("Cubase did not return the qualified Strip plugin identity and host bypass state.")
    exp_b = 1 if before["bypassed"] else 0
    des_b = 1 if bypassed else 0

    wire = (
        f"set_{family}_slot_bypass:{scope}"
        f":expected_cid={cid}:expected_instance={inst}:expected_bypass={exp_b}:bypass={des_b}"
    )
    result: dict = {"channel_id": channel_id, "section": section, "slot_index": slot_index,
                    "bypassed": bypassed, "status": "incomplete"}
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"])
    after = reply.get("after")
    result["after"] = after
    if section == "Strips" and (reply.get("section") != section or reply.get("slot_index") != slot_index):
        result.update(error="Cubase did not confirm the submitted Strip slot identity.", result_unknown=True)
        return result
    receipt_id = reply.get("receipt_id") or 0
    if section == "Strips":
        result.update(receipt_id=receipt_id, result_unknown=bool(reply.get("result_unknown")))
    state_verified = reply.get("effect_verified") is True
    if section == "Strips":
        state_verified = (
            state_verified and isinstance(after, dict) and after.get("bypassed") is bypassed
            and after.get("plugin_class_id") == cid and after.get("plugin_instance") == inst
            and after.get("host_on") is before["host_on"]
        )
    if reply.get("ok") is True and reply.get("submitted") is False and receipt_id == 0:
        if section == "Inserts" or state_verified:
            result["status"] = "no_change"
            return result

    if reply.get("ok") is not True or not state_verified or not receipt_id:
        if receipt_id:
            try:
                undone = session.call(
                    f"undo_{family}_slot_bypass:{scope}:receipt={receipt_id}",
                    writes=True,
                )
                if section == "Strips":
                    result["undo_request_id"] = str(undone["id"])
                    result["receipt_released"] = undone.get("receipt_released") is True
            except BridgeError:
                pass
        err = reply.get("error")
        result["error"] = err or f"Cubase did not verify {section} slot bypass."
        return result

    kept = session.call(f"retain_{family}_slot_bypass:{scope}:receipt={receipt_id}", writes=True)
    result["retain_request_id"] = str(kept["id"])
    if (kept.get("ok") is not True or kept.get("receipt_released") is not True
            or (section == "Strips" and (kept.get("section") != section or kept.get("slot_index") != slot_index))):
        result["error"] = kept.get("error") or f"Cubase could not settle the {section} bypass receipt."
        return result
    result["status"] = "applied"
    if section == "Strips":
        result["receipt_released"] = True
    return result


def set_insert_bypass(
    session: MailboxSession, project: Project, channel_id: str, slot_index: int, bypassed: bool,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    return set_slot_bypass(session, project, channel_id, slot_index, bypassed, checkpoint)


_POWER_FIELDS = ("power", "slot_power", "source_power", "device_power", "adapter_active", "component_active_flag")


def _strip_power_scope_matches(reply: dict, slot_index: int) -> bool:
    return reply.get("section") == "Strips" and type(reply.get("slot_index")) is int and reply["slot_index"] == slot_index


def _strip_power_matches(after: object, before: dict, power: bool) -> bool:
    return (
        isinstance(after, dict) and type(power) is bool
        and all(after.get(field) is power for field in _POWER_FIELDS)
        and after.get("plugin_class_id") == before["plugin_class_id"]
        and after.get("plugin_instance") == before["plugin_instance"]
        and after.get("bypassed") is before["bypassed"]
    )


def inspect_slot_power(
    session: MailboxSession, project: Project, channel_id: str, slot_index: int, *,
    section: Literal["Inserts", "Strips"] = "Inserts",
) -> dict:
    """Read power and activation values for an occupied slot."""
    scope = _slot_control_scope(project, channel_id, slot_index, section)
    operation = "inspect_strip_slot_power" if section == "Strips" else "inspect_insert_slot_power"
    reply = session.call(f"{operation}:{scope}")
    after = reply.get("after")
    if reply.get("ok") is not True or not isinstance(after, dict):
        raise BridgeError(reply.get("error") or f"Cubase could not inspect {section} slot power.", request_id=reply.get("id"))
    if section == "Strips":
        cid, instance = after.get("plugin_class_id"), after.get("plugin_instance")
        if (
            not _strip_power_scope_matches(reply, slot_index)
            or not isinstance(cid, str) or not re.fullmatch(r"[0-9A-Fa-f]{32}", cid) or not cid.strip("0")
            or not isinstance(instance, str) or instance == "0" or not _SLOT_INSTANCE_TOKEN.fullmatch(instance)
            or type(after.get("bypassed")) is not bool
            or not _strip_power_matches(after, after, after.get("power"))
        ):
            raise BridgeError("Cubase did not verify the Strip slot identity and activation state.", request_id=reply.get("id"))
        return {**after, "channel_id": channel_id, "slot_index": slot_index, "section": section}
    return {"channel_id": channel_id, "slot_index": slot_index, **after}


def inspect_insert_power(session: MailboxSession, project: Project, channel_id: str, slot_index: int) -> dict:
    return inspect_slot_power(session, project, channel_id, slot_index)


def _settle_strip_power(
    session: MailboxSession, scope: str, before: dict, submitted: dict, result: dict,
) -> dict:
    slot_index, power = result["slot_index"], result["power"]
    receipt_id = submitted.get("receipt_id")
    result.update(receipt_id=receipt_id, receipt_released=False,
                  result_unknown=submitted.get("result_unknown") is True)
    if not _strip_power_scope_matches(submitted, slot_index):
        result.update(error="Cubase did not confirm the submitted Strip slot identity.", result_unknown=True)
        return result

    verified = (
        submitted.get("ok") is True and submitted.get("effect_verified") is True
        and submitted.get("result_unknown") is False
        and _strip_power_matches(submitted.get("after"), before, power)
    )
    if (verified and submitted.get("submitted") is False and power is before["power"]
            and type(receipt_id) is int and receipt_id == 0):
        result["status"] = "no_change"
        return result

    if (submitted.get("submitted") is not True or type(receipt_id) is not int
            or receipt_id <= 0 or receipt_id != submitted["id"]):
        result["error"] = submitted.get("error") or "Cubase did not return the original Strip power receipt."
        result["result_unknown"] |= submitted.get("submitted") is not False
        return result

    action = "retain" if verified else "undo"
    request_key = f"{action}_request_id"
    try:
        settled = session.call(f"{action}_strip_slot_power:{scope}:receipt={receipt_id}", writes=True)
    except BridgeError as exc:
        result.update(error=str(exc), result_unknown=True)
        result[request_key] = str(exc.request_id) if exc.request_id is not None else None
        return result

    result[request_key] = str(settled["id"])
    target_power = power if verified else before["power"]
    settlement_verified = (
        _strip_power_scope_matches(settled, slot_index)
        and settled.get("ok") is True and settled.get("receipt_released") is True
        and settled.get("effect_verified") is True and settled.get("result_unknown") is False
        and _strip_power_matches(settled.get("after"), before, target_power)
    )
    result.update(receipt_released=settlement_verified, result_unknown=not settlement_verified)
    if settlement_verified:
        if verified:
            result.update(status="applied", after=settled["after"])
        else:
            result.update(rollback_after=settled["after"],
                          error=submitted.get("error") or "Cubase restored the original Strip power after an unverified edit.")
    else:
        result["error"] = settled.get("error") or "Cubase did not verify settlement of the Strip power receipt."
    return result


def set_slot_power(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    slot_index: int,
    power: bool,
    checkpoint: Callable[[], None] | None = None,
    *,
    section: Literal["Inserts", "Strips"] = "Inserts",
) -> dict:
    """Set processor power on a qualified occupied slot and settle its receipt."""
    if type(power) is not bool:
        raise ValueError("power must be true or false.")
    scope = _slot_control_scope(project, channel_id, slot_index, section)
    family = "strip" if section == "Strips" else "insert"
    before = inspect_slot_power(session, project, channel_id, slot_index, section=section)
    cid = before["plugin_class_id"]
    inst = before["plugin_instance"]
    exp_p = 1 if before["power"] else 0
    des_p = 1 if power else 0

    wire = (
        f"set_{family}_slot_power:{scope}"
        f":expected_cid={cid}:expected_instance={inst}:expected_power={exp_p}:power={des_p}"
    )
    result: dict = {"channel_id": channel_id, "slot_index": slot_index, "power": power, "status": "incomplete"}
    if section == "Strips":
        result["section"] = section
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        if section == "Strips":
            result["result_unknown"] = exc.outcome == "unknown"
        return result

    result["request_id"] = str(reply["id"])
    result["after"] = reply.get("after")
    if section == "Strips":
        return _settle_strip_power(session, scope, before, reply, result)

    receipt_id = reply.get("receipt_id") or 0
    if reply.get("ok") is True and reply.get("submitted") is False and receipt_id == 0:
        result["status"] = "no_change"
        return result

    if reply.get("ok") is not True or reply.get("effect_verified") is not True or not receipt_id:
        if receipt_id:
            try:
                session.call(f"undo_insert_slot_power:{scope}:receipt={receipt_id}", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify insert slot power."
        return result

    kept = session.call(f"retain_insert_slot_power:{scope}:receipt={receipt_id}", writes=True)
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Insert power applied, but receipt was not released."
        return result
    result["status"] = "applied"
    return result


def set_insert_power(
    session: MailboxSession, project: Project, channel_id: str, slot_index: int, power: bool,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    return set_slot_power(session, project, channel_id, slot_index, power, checkpoint)


def inspect_slot_preset_state(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    section: Literal["Inserts", "Strips"],
    slot_index: int,
) -> dict:
    """Inspect serialized VST3 component/controller state hashes on an occupied Insert (0..15) or Strip (0..5) slot (f994+)."""
    max_slot = 15 if section == "Inserts" else 5
    if type(slot_index) is not int or not 0 <= slot_index <= max_slot:
        raise ValueError(f"slot_index for {section} must be 0..{max_slot}.")
    native, _ = _channel_address(project, channel_id)
    wire = (
        f"insert_plugin_preset_state:action=inspect:{project.wire}"
        f":track_id={native}:section={section}:slot={slot_index}"
    )
    reply = session.call(wire)
    after = reply.get("after")
    if reply.get("ok") is not True or not isinstance(after, dict):
        err = reply.get("error")
        raise BridgeError(err if err else "Cubase could not inspect plugin preset state.", request_id=reply.get("id"))
    return {"channel_id": channel_id, "section": section, "slot_index": slot_index, **after}


def apply_slot_preset(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    section: Literal["Inserts", "Strips"],
    slot_index: int,
    preset_path: str,
    archive_root,
    checkpoint: Callable[[], None] | None = None,
    *,
    expected_insert: tuple[str, str, str] | None = None,
) -> dict:
    """Apply a local .vstpreset file onto an occupied Insert/Strip slot (capture -> apply_dirty -> retain) (f994+)."""
    from hashlib import sha256
    from pathlib import Path
    import uuid

    p = Path(preset_path).resolve()
    if not p.is_file() or p.suffix.lower() != ".vstpreset":
        raise ValueError(f"Preset path must be an existing .vstpreset file: {p}")
    from .slot_preset_receipt import component_digest, execute
    data = p.read_bytes()
    file_sha, comp_sha = sha256(data).hexdigest(), component_digest(data)
    del data
    path_hex = str(p).encode("utf-8").hex()

    before = inspect_slot_preset_state(session, project, channel_id, section, slot_index)
    native, _ = _channel_address(project, channel_id)
    cid = before["plugin_class_id"]
    inst = before["plugin_instance"]
    if expected_insert is not None:
        # Compound load. Reuse this same observation for the native capture CAS.
        # The VST3 page node and preset instance are the standard plugin identity.
        plugin_id, expected_cid, expected_file = expected_insert
        bound, area, position, node, _ = _parameter_address(project, plugin_id)
        if (area != "Inserts" or area != section or bound != native or position != slot_index
                or node != inst or expected_cid != cid.upper() or expected_file != file_sha):
            raise ValueError("The insert or source preset changed. No preset submitted.")

    arch_dir = Path(archive_root) / f"slot-{uuid.uuid4().hex[:12]}"
    arch_dir.mkdir(parents=True, exist_ok=True)
    archive_hex = str(arch_dir.resolve()).encode("utf-8").hex()

    scope = f"{project.wire}:track_id={native}:section={section}:slot={slot_index}"
    cap = session.call(
        f"insert_plugin_preset_state:action=capture:{scope}:expected_cid={cid}:expected_instance={inst}:archive_hex={archive_hex}",
        writes=True,
        checkpoint=checkpoint,
    )
    receipt_id = cap.get("receipt_id") or 0
    if cap.get("ok") is not True or not receipt_id:
        err = cap.get("error")
        raise BridgeError(err if err else "Failed to capture original plugin preset state.", request_id=cap.get("id"))

    result: dict = {
        "channel_id": channel_id,
        "section": section,
        "slot_index": slot_index,
        "preset_path": str(p),
        "file_sha256": file_sha,
        "status": "incomplete",
    }
    result["file_component_sha256"] = comp_sha
    wire = (f"insert_plugin_preset_state:action=apply_dirty:{scope}:receipt={receipt_id}"
            f":path_hex={path_hex}:file_sha256={file_sha}")
    return execute(session, scope, cap, before, result, wire, checkpoint,
                   lambda: inspect_slot_preset_state(session, project, channel_id, section, slot_index),
                   preserve_dispatch=expected_insert is not None)


def load_plugin_suppress_editor(
    session: MailboxSession,
    project: Project,
    kind: Literal["effect", "instrument"],
    channel_id: str,
    class_id: str,
    *,
    slot_index: int | None = None,
    track_ref: str | None = None,
    require_empty: bool = False,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    return _scoped_load(session, project, channel_id, kind, class_id, slot_index=slot_index, track_ref=track_ref,
                        checkpoint=checkpoint, require_empty=require_empty)


# d54.1 blind d7 (stopped the run): the bridge re-checks the slot, pending edits, recording and the desktop's foreground
# window right before Submit (p0_background_plugin_load_native.inc 552..564) and refuses when any moved in those few
# ms - before Submit and before its Record exists, so nothing changed in Cubase. One more attempt is the right answer.
MOVED_BEFORE_SUBMIT = "SetFx_slot_transport_or_foreground_changed_before_submit"


def _load_once_more_if_moved(session: MailboxSession, wire: str, checkpoint, result: dict) -> dict:
    from ..core.prewrite_refusals import PreWriteRefusal
    for attempt in (1, 2):
        try:
            reply = session.call(wire, writes=True, checkpoint=checkpoint)
        except PreWriteRefusal as exc:
            if exc.code != MOVED_BEFORE_SUBMIT or attempt == 2:
                raise
            result["retried_after"] = {"refusal": exc.code, "request_id": str(exc.request_id), "written": False}
            continue
        if reply.get("ok") is False and reply.get("error") == MOVED_BEFORE_SUBMIT and attempt == 1:
            result["retried_after"] = {"refusal": MOVED_BEFORE_SUBMIT, "request_id": str(reply.get("id")), "written": False}
            continue
        return reply
    raise AssertionError("unreachable")


def _scoped_load(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    kind: str,
    class_id: str,
    *,
    slot_index: int | None = None,
    track_ref: str | None = None,
    checkpoint: Callable[[], None] | None = None,
    require_empty: bool = False,
) -> dict:
    """Load a VST3 effect or instrument with host editor auto-open suppressed. Build 33: an OCCUPIED slot is replaced
    in place through the same SetFx entry the slot menu uses. The history entry is host-dependent."""
    native, _ = _channel_address(project, channel_id)
    if require_empty and (kind != "effect" or not project.supports("empty_insert_load_v1")):
        raise ValueError("An atomic, editor-suppressed empty-slot load needs the newer bridge. Use an existing fx_plugin_id.")
    if kind == "effect":
        if type(slot_index) is not int or not 0 <= slot_index <= 15:
            raise ValueError("slot_index must be 0..15 for effect loading.")
        load_wire = (
            f"insert_plugin_suppress_editor_window:{project.wire}:track_id={native}"
            f":slot={slot_index}:cid={class_id}:suppress_editor_window=1"
        )
        if require_empty:
            load_wire += ":require_empty=1"
        retain_prefix = f"retain_scoped_plugin_load:{project.wire}:track_id={native}:section=Inserts:slot={slot_index}"
        undo_prefix = f"undo_scoped_plugin_load:{project.wire}:track_id={native}:section=Inserts:slot={slot_index}"
    else:
        if not track_ref:
            raise ValueError("track_ref is required for silent instrument loading.")
        load_wire = (
            f"load_instrument_suppress_editor_window:{project.wire}:track_id={native}"
            f":track_ref={track_ref}:cid={class_id}:suppress_editor_window=1"
        )
        retain_prefix = f"retain_scoped_plugin_load:{project.wire}:track_id={native}:section=Synth:track_ref={track_ref}"
        undo_prefix = f"undo_scoped_plugin_load:{project.wire}:track_id={native}:section=Synth:track_ref={track_ref}"

    result: dict = {
        "kind": kind,
        "channel_id": channel_id,
        "slot_index": slot_index,
        "class_id": class_id,
        "host_auto_open_suppressed": False,
        "status": "incomplete",
    }
    try:
        reply = _load_once_more_if_moved(session, load_wire, checkpoint, result)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        if require_empty:
            result.update(outcome=exc.outcome, result_unknown=exc.outcome == "unknown")
        return result

    result["request_id"] = str(reply["id"])
    if require_empty:
        if reply.get("result_unknown"):
            result.update(result_unknown=True, outcome="unknown", automatic_retry_allowed=False)
        if reply.get("receipt_id"):
            result["receipt_id"] = str(reply["receipt_id"])
        elif reply.get("submitted") is False and not reply.get("result_unknown"):
            result["outcome"] = "not_submitted"
    after = reply.get("after")
    result["after"] = after
    if isinstance(reply.get("replaced"), dict):
        result["replaced"] = reply["replaced"]
        result["replace_undo"] = reply.get("replace_undo") or "unknown"
        result["replace_undo_verified"] = False
    suppressed = reply.get("host_auto_open_suppressed") is True
    editor_closed = isinstance(after, dict) and after.get("editor_open") is False
    result["host_auto_open_suppressed"] = suppressed and editor_closed
    receipt_id = reply.get("receipt_id") or 0
    # The bridge flags any change of the desktop's foreground window during the load, because a plug-in that pops
    # its editor steals focus. When the user is simply working in another window at that moment, the same flag
    # trips although the load is fine. Keep the load when everything else the guard protects is verified: the
    # plug-in is in the slot, its editor is closed, auto-open was suppressed and host preferences are unchanged.
    focus_only = (
        reply.get("ok") is False and reply.get("error") == "foreground_changed_during_SetFx"
        and reply.get("effect_verified") is True and reply.get("result_unknown") is False
        and reply.get("host_preferences_unchanged_observed") is True and bool(receipt_id) and suppressed and editor_closed
    )
    if focus_only:
        result["note"] = ("Another window took keyboard focus while the plug-in loaded (for example the user "
                          "switched windows). The plug-in editor stayed closed and the load was verified, so it was kept.")
    if not focus_only and (reply.get("ok") is not True or reply.get("effect_verified") is not True
                           or not receipt_id or not suppressed or not editor_closed):
        if receipt_id:
            try:
                restored = session.call(f"{undo_prefix}:receipt={receipt_id}", writes=True)
                if restored.get("ok") is True:
                    from ..core import own_receipts
                    own_receipts.done(receipt_id)
                result["restore_request_id"] = str(restored["id"])
                result["receipt_released"] = restored.get("receipt_released") is True
                if restored.get("ok") is not True:
                    result["restore_error"] = restored.get("error") or "Cubase did not confirm restoring the original slot."
            except ModalDialogUp as exc:
                if not require_empty:
                    raise
                result.update(busy=True, reason="modal_dialog_open", receipt_pending=True, receipt_released=False,
                              error=str(exc), restore_request_id=str(exc.request_id))
                return result
            except BridgeError as exc:
                result["restore_request_id"] = str(exc.request_id) if exc.request_id is not None else None
                result["restore_error"] = str(exc)
        err = reply.get("error")
        result["requires_foreground_ui"] = reply.get("requires_foreground_ui")
        result["error"] = err or "Cubase did not verify the background plugin load and closed editor state."
        return result

    from ..core import own_receipts  # d55: a receipt left pending here is retained before any project change
    result.update(plugin_loaded=True, automatic_retry_allowed=False)
    own_receipts.note(receipt_id, "scoped_suppress_editor_load", f"{retain_prefix}:receipt={receipt_id}")
    try:
        kept = session.call(f"{retain_prefix}:receipt={receipt_id}", writes=True)
        if kept.get("ok") is True and kept.get("receipt_released") is True:
            own_receipts.done(receipt_id)
    except ModalDialogUp as exc:
        result.update(receipt_id=receipt_id, receipt_released=False, retain_request_id=str(exc.request_id),
                      error="Plugin loaded. Receipt release was blocked by a dialog.")
        return load_progress.blocked(result, exc)
    except BridgeError as exc:
        result["retain_request_id"] = str(exc.request_id) if exc.request_id is not None else None
        result["error"] = f"Plugin loaded, but receipt release was unconfirmed: {exc}"
        return result
    result["retain_request_id"] = str(kept["id"])
    result["receipt_released"] = kept.get("receipt_released") is True
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Plugin loaded, but receipt was not released."
        return result
    if isinstance(after, dict) and "slot_power_on" in after:
        # Bridges from the twelfth deploy switch the slot on inside the load and read activation back.
        power = {
            "slot_power_on": after.get("slot_power_on"),
            "processor_active": after.get("processor_active"),
            "activation": after.get("activation"),
            "switched_on_by": "native_load" if reply.get("slot_power_on_submitted") is True else None,
        }
    else:
        # Older bridges leave the slot "on" parameter at 0 after SetFx: the plug-in is loaded but
        # deactivated (an Instrument is silent, an Insert does not process). Switch it on here.
        try:
            power = ensure_slot_power_on(session, project, channel_id, kind, slot_index, checkpoint=checkpoint)
        except ModalDialogUp as exc:
            result["error"] = "Plugin loaded. Slot activation is unconfirmed."
            return load_progress.blocked(result, exc)
    result["power"] = power
    result.update(slot_power_summary(kind, power))
    if power.get("slot_power_on") is False or power.get("processor_active") is False:
        result["error"] = power.get("error") or (
            "The plug-in loaded but its slot is still switched off, so it will not "
            + ("sound." if kind == "instrument" else "process audio.")
        )
        return result
    result["status"] = "applied"
    if result.get("replaced"):
        prev = result["replaced"]
        label = prev.get("name") or prev.get("plugin_name") or prev.get("class_id") or "the previous plug-in"
        result["note"] = (f"Replaced {label} in that slot. Check the actual MixConsole history entry before undo. "
                          "Undo may revert an unrelated mixer edit.")
    return result


SLOT_POWER_NOTE = (
    "Cubase keeps a loaded plug-in deactivated while its slot is switched off: an instrument renders "
    "silence and an insert does not process. processing_active=true means the slot is switched on "
    "(activation_verified=true when the device activation was also read back); null means unreadable."
)


def slot_power_key(kind: Literal["effect", "instrument"], slot_index: int | None) -> str:
    """Scoped channel-parameter key of the slot's own On switch (APluginSlot "on")."""
    if kind == "instrument":
        return "Slot:on"
    if type(slot_index) is not int or not 0 <= slot_index <= 15:
        raise ValueError("slot_index must be 0..15 for an insert slot.")
    return f"Inserts[{slot_index}]:on"


def read_slot_power(
    session: MailboxSession, project: Project, channel_id: str, kind: Literal["effect", "instrument"], slot_index: int | None = None
) -> bool | None:
    """Read-only: True/False for the slot On switch, None when the bridge cannot read it."""
    if not project.supports("set_channel_parameter"):
        return None
    native, _ = _channel_address(project, channel_id)
    try:
        reply = session.call(f"set_channel_parameter:{native}|g:0:{slot_power_key(kind, slot_index)}")
    except BridgeError:
        return None
    raw = reply.get("raw") if reply.get("ok") is True and reply.get("read_only") is True else None
    return True if raw == 1 else False if raw == 0 else None


def ensure_slot_power_on(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    kind: Literal["effect", "instrument"],
    slot_index: int | None = None,
    *,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Switch a loaded slot on through the host's own verified parameter path when it reads off."""
    before = read_slot_power(session, project, channel_id, kind, slot_index)
    out: dict = {"slot_power_on": before, "processor_active": None, "activation": None, "switched_on_by": None}
    if before is not False:
        return out
    native, _ = _channel_address(project, channel_id)
    try:
        reply = session.call(
            f"set_channel_parameter:{native}|r:1:{slot_power_key(kind, slot_index)}", writes=True, checkpoint=checkpoint
        )
    except BridgeError as exc:
        out.update(power_on_request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return out
    out["power_on_request_id"] = str(reply.get("id"))
    switched = reply.get("ok") is True and reply.get("after_raw") == 1
    out["slot_power_on"] = True if switched else read_slot_power(session, project, channel_id, kind, slot_index)
    if out["slot_power_on"] is True:
        out["switched_on_by"] = "compensating_parameter_write"
    else:
        out["error"] = reply.get("error") or "Cubase did not confirm switching the slot on."
    return out


def slot_power_summary(kind: Literal["effect", "instrument"], power: dict) -> dict:
    """processing_active: True only when the slot is on and activation is not known to be off."""
    on, active = power.get("slot_power_on"), power.get("processor_active")
    processing = False if on is False or active is False else True if on is True else None
    out = {"processing_active": processing, "activation_verified": active is True, "processing_note": SLOT_POWER_NOTE}
    if kind == "instrument":
        out["sound_note"] = (
            "The instrument plays its own default program; MIDI on this Instrument track now reaches it. "
            "Use instrument_preset_load to choose another sound."
            if processing else "The instrument is not confirmed active, so it may not sound."
        )
    return out


def clear_instrument_slot_native(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    *,
    allow_foreground_ui: bool = False,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Clear an Instrument Track's Synth slot (f994+). Empty slot is background-safe; occupied requires allow_foreground_ui=True."""
    native, _ = _channel_address(project, channel_id)
    wire = f"clear_instrument_slot:{project.wire}:track_id={native}"
    if allow_foreground_ui:
        wire += ":allow_foreground_ui=1"
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    out: dict = {
        "channel_id": channel_id,
        "request_id": str(reply["id"]),
        "after": reply.get("after"),
        "requires_foreground_ui": bool(reply.get("requires_foreground_ui")),
    }
    if reply.get("ok") is True and reply.get("already_empty") is True:
        out["status"] = "already_empty"
        return out
    if reply.get("ok") is True and reply.get("effect_verified") is True:
        out["status"] = "cleared"
        return out
    out["status"] = "incomplete"
    out["result_unknown"] = bool(reply.get("result_unknown"))
    if reply.get("reconcile_operation"):
        out["reconcile_operation"] = reply["reconcile_operation"]
    out["error"] = reply.get("error") or "Cubase did not verify clearing the instrument slot."
    return out


def _capture_16_slot_instances(session: MailboxSession, project: Project, channel_id: str, serial: int) -> list[str]:
    """Capture the 16-slot canonical lowercase-hex instance frame ('0' for empty) via selector + slot controls."""
    selectors = _slot_selectors(session, serial, range(16))
    if len(selectors) != 16:
        raise BridgeError("Cubase did not return a complete 16-slot insert selector frame for this channel.")
    instances: list[str] = []
    seen: set[str] = set()
    for idx in range(16):
        row = selectors[idx]
        if row["raw"] == 0:
            instances.append("0")
            continue
        ctrl = inspect_insert_controls(session, project, channel_id, idx)
        tok = ctrl.get("plugin_instance")
        if not isinstance(tok, str) or tok == "0" or _SLOT_INSTANCE_TOKEN.fullmatch(tok) is None:
            raise BridgeError(f"Insert slot {idx} returned an unqualified plugin_instance token: {tok!r}.")
        if tok in seen:
            raise BridgeError(f"Duplicate plugin_instance token {tok!r} observed on channel insert rack.")
        seen.add(tok)
        instances.append(tok)
    return instances


def move_insert_slot(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    from_slot: int,
    to_slot: int,
    mode: Literal["move", "move_to_empty", "reorder"],
    *,
    expected_instances: Sequence[str] | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Losslessly move (to empty slot) or reorder (stock shift into occupied slot) a same-channel Insert (7659+ Ticket 2R).
    Passing mode='move' auto-selects 'move_to_empty' if to_slot is empty or 'reorder' if to_slot is occupied."""
    if type(from_slot) is not int or not 0 <= from_slot <= 15:
        raise ValueError("from_slot must be an integer 0..15.")
    if type(to_slot) is not int or not 0 <= to_slot <= 15:
        raise ValueError("to_slot must be an integer 0..15.")
    if from_slot == to_slot:
        raise ValueError("from_slot and to_slot must be different.")
    if mode not in ("move", "move_to_empty", "reorder"):
        raise ValueError("mode must be 'move', 'move_to_empty', or 'reorder'.")

    native, serial = _channel_address(project, channel_id)
    if expected_instances is not None:
        frame = list(expected_instances)
        if len(frame) != 16 or any(not isinstance(t, str) or _SLOT_INSTANCE_TOKEN.fullmatch(t) is None for t in frame):
            raise ValueError("expected_instances must contain 16 canonical lowercase-hex tokens ('0' for empty).")
        non_zero = [t for t in frame if t != "0"]
        if len(non_zero) != len(set(non_zero)):
            raise ValueError("Occupied expected_instances tokens must be unique.")
    else:
        frame = _capture_16_slot_instances(session, project, channel_id, serial)

    if frame[from_slot] == "0":
        raise ValueError(f"Source insert slot {from_slot} is empty.")
    effective_mode: Literal["move_to_empty", "reorder"]
    # Pass 4 (blind g6): the destination decides what Cubase does - an empty slot takes the plug-in (move), an occupied
    # one makes Cubase shift the plug-ins in between (reorder). The requested mode is reported, never refused.
    effective_mode = "move_to_empty" if frame[to_slot] == "0" else "reorder"
    if effective_mode == "reorder":
        if "0" not in frame:
            raise ValueError("All 16 insert slots are occupied; Ticket 2R requires at least one empty slot for safe recovery.")

    if effective_mode == "reorder":
        desired = list_move_frame(frame, from_slot, to_slot)
        native_ok = all(native_reorder_frame(frame, from_slot, to_slot, anchored) == desired for anchored in (False, True))
        if not native_ok:
            # d54.1 g10: Cubase's own reorder pushes the plug-ins toward the nearest empty slot to the RIGHT of the
            # target (0 -> 1 of [A, B] gave [-, A, B]: no change in order), unless the target row is anchored. One rule
            # in both directions instead: the plug-in lands in to_slot and the ones in between shift toward from_slot,
            # done as lossless moves into empty slots (each verified by Cubase).
            return _reorder_by_empty_moves(session, project, channel_id, frame, desired, from_slot, to_slot, mode,
                                           checkpoint)

    op_name = "move_insert_slot_to_empty" if effective_mode == "move_to_empty" else "reorder_insert_slot"
    scope = (
        f"{project.wire}:track_id={native}:from_slot={from_slot}:to_slot={to_slot}"
        f":expected_instances={','.join(frame)}"
    )
    result: dict = {
        "channel_id": channel_id,
        "mode": effective_mode,
        **({"requested_mode": mode} if mode not in ("move", effective_mode) else {}),
        "from_slot": from_slot,
        "to_slot": to_slot,
        "status": "incomplete",
        "native_history_owned": False,
        "native_mixconsole_undo_called": False,
    }
    try:
        reply = session.call(f"{op_name}:{scope}", writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"])
    result["disposition"] = reply.get("disposition")
    result["after_instances"] = reply.get("after_instances")
    result["after_device_ptrs"] = reply.get("after_device_ptrs")
    result["mixconsole_history_appended"] = bool(reply.get("mixconsole_history_appended"))
    receipt_id = reply.get("receipt_id") or 0

    if reply.get("receipt_released") is True and reply.get("disposition") == "unchanged":
        result["status"] = "no_change"
        return result

    if reply.get("ok") is not True or reply.get("effect_verified") is not True or not receipt_id:
        result["result_unknown"] = bool(reply.get("result_unknown"))
        for key in ("retain_operation", "undo_operation", "reconcile_operation"):
            if reply.get(key):
                result[key] = reply[key]
        result["error"] = reply.get("error") or f"Cubase did not verify {op_name} ({from_slot} -> {to_slot})."
        return result

    retain_wire = reply.get("retain_operation") or f"retain_insert_slot_move:{scope}:receipt={receipt_id}"
    try:
        kept = session.call(retain_wire, writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            reconcile_operation=reply.get("reconcile_operation"),
            error=f"Insert slot moved (request {result['request_id']}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["reconcile_operation"] = kept.get("reconcile_operation") or reply.get("reconcile_operation")
        result["error"] = kept.get("error") or "Insert slot moved, but receipt was not released."
        return result
    result["status"] = "applied"
    result.update(describe_slot_move(frame, result.get("after_instances"), from_slot, to_slot))
    return result


def list_move_frame(frame: Sequence[str], from_slot: int, to_slot: int) -> list[str]:
    """The 16-slot frame after moving the plug-in in from_slot to to_slot like a list item: the plug-ins between the
    two slots shift one slot toward from_slot; every other slot (and every empty slot outside the span) stays."""
    after = list(frame)
    step = 1 if from_slot < to_slot else -1
    for i in range(from_slot, to_slot, step):
        after[i] = after[i + step]
    after[to_slot] = frame[from_slot]
    return after


def native_reorder_frame(frame: Sequence[str], from_slot: int, to_slot: int, anchored: bool) -> list[str] | None:
    """Python copy of the bridge's reorder prediction (p0_insert_move_wire.hpp project(), occupied target)."""
    after = list(frame)
    after[from_slot] = "0"
    if "0" not in frame:
        return None
    hole = from_slot
    if not anchored:
        hole = to_slot
        while hole < 16 and after[hole] != "0":
            hole += 1
        if hole == 16:
            hole = to_slot - 1
            while hole >= 0 and after[hole] != "0":
                hole -= 1
            if hole < 0:
                return None
    dx = 1 if hole < to_slot else -1
    i = hole
    while i != to_slot:
        after[i] = after[i + dx]
        i += dx
    after[to_slot] = frame[from_slot]
    return after


def empty_slot_moves(before: Sequence[str], desired: Sequence[str]) -> list[tuple[int, int]] | None:
    """Python copy of the bridge's permutation planner (p0_insert_move_permutation.hpp plan()): moves into empty
    slots that turn `before` into `desired`. None when no plan exists (no empty slot, different plug-ins)."""
    if sorted(before) != sorted(desired):
        return None
    current, steps = list(before), []
    if current == list(desired):
        return steps
    if "0" not in current:
        return None
    while current != list(desired):
        to = next((i for i in range(16) if current[i] == "0" and desired[i] != "0"), None)
        if to is not None:
            frm = current.index(desired[to])
        else:
            frm = next(i for i in range(16) if current[i] != desired[i])
            to = current.index("0")
        steps.append((frm, to))
        current[to], current[frm] = current[frm], "0"
        if len(steps) > 32:
            return None
    return steps


def _reorder_by_empty_moves(session: MailboxSession, project: Project, channel_id: str, frame: list[str],
                            desired: list[str], from_slot: int, to_slot: int, mode: str,
                            checkpoint: Callable[[], None] | None) -> dict:
    moves = empty_slot_moves(frame, desired)
    steps: list[tuple[str, int, int]] | None = [("move_to_empty", a, b) for a, b in moves] if moves is not None else None
    route = "moves_into_empty_slots"
    if from_slot < to_slot:
        # Live 54.1: each native op costs ~2.3 s with its retain. A downward list move is also the chain of one-slot
        # UPWARD reorders of the plug-ins below it (each one Cubase does exactly as a list move): to - from ops
        # instead of the empty-slot plan's (usually one or two more).
        chain = [("reorder", k, k - 1) for k in range(from_slot + 1, to_slot + 1)]
        cur, chain_ok = list(frame), True
        for _, a, b in chain:
            want = list_move_frame(cur, a, b)
            chain_ok = chain_ok and all(native_reorder_frame(cur, a, b, anch) == want for anch in (False, True))
            cur = want
        if chain_ok and cur == desired and (steps is None or len(chain) <= len(steps)):
            steps, route = chain, "one_slot_upward_reorders"
    result: dict = {"channel_id": channel_id, "mode": "reorder", "route": route,
                    **({"requested_mode": mode} if mode not in ("move", "reorder") else {}),
                    "from_slot": from_slot, "to_slot": to_slot, "status": "incomplete", "steps": []}
    if steps is None:
        result["error"] = "Nothing was written: no lossless sequence of moves exists for this reorder (no empty slot)."
        return result
    current = list(frame)
    for kind, frm, to in steps:
        step = move_insert_slot(session, project, channel_id, frm, to, kind, expected_instances=current,
                                checkpoint=checkpoint)
        result["steps"].append({k: step.get(k) for k in ("from_slot", "to_slot", "status", "request_id", "error")
                                if step.get(k) is not None})
        after = step.get("after_instances")
        if step.get("status") != "applied" or not isinstance(after, list):
            done = len(result["steps"]) - 1
            result["error"] = (f"Step {frm} -> {to} failed after {done} verified move(s): {step.get('error')}. "
                               "Every completed step is a verified move; plugins_read_slots shows the order now.")
            result["after_instances"] = current
            return result
        current = list(after)
    result["after_instances"] = current
    result["status"] = "applied" if current == desired else "incomplete"
    if current != desired:
        result["error"] = "The moves were verified one by one, but the final order differs from the requested one."
    result.update(describe_slot_move(frame, current, from_slot, to_slot))
    return result


def describe_slot_move(before: Sequence[str], after: object, from_slot: int, to_slot: int) -> dict:
    """Blind d2-b31: say whether a move onto an occupied slot swapped the two plug-ins or shifted the ones between,
    from the 16-slot instance frames before and after (no extra read)."""
    if not isinstance(after, list) or len(after) != len(before):
        return {}
    where_after = {tok: i for i, tok in enumerate(after) if tok != "0"}
    moved = {i: where_after.get(tok) for i, tok in enumerate(before) if tok != "0" and where_after.get(tok) != i}
    if not moved:
        return {}
    slots = {str(a): b for a, b in sorted(moved.items())}
    if set(moved) == {from_slot, to_slot} and moved.get(to_slot) == from_slot:
        how = (f"swap: the plug-in from slot {from_slot} is now in slot {to_slot} and the one that was in slot {to_slot} "
               f"is now in slot {from_slot}")
    elif len(moved) == 1:
        how = f"move: slot {from_slot} -> slot {to_slot}; no other plug-in moved"
    else:
        others = ", ".join(f"{a}->{b}" for a, b in sorted(moved.items()) if a != from_slot)
        how = (f"shift: the plug-in from slot {from_slot} is now in slot {moved.get(from_slot)}; the plug-ins in between "
               f"moved one slot ({others})")
    return {"slots_moved": slots, "how": how,
            "note": "plugin_ids of moved plug-ins are translated automatically; plugins_read_slots shows the new ids."}


def undo_insert_slot_move(
    session: MailboxSession,
    project: Project,
    undo_operation_wire: str,
    *,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Apply lossless compensating inverse empty-slot moves for an active Ticket 2R receipt (never calls MixConsole Undo)."""
    if not isinstance(undo_operation_wire, str) or not undo_operation_wire.startswith("undo_insert_slot_move:"):
        raise ValueError("Pass the exact undo_operation wire string returned by move_insert_slot_to_empty/reorder_insert_slot.")
    reply = session.call(undo_operation_wire, writes=True, checkpoint=checkpoint)
    ok = reply.get("ok") is True and reply.get("effect_verified") is True and reply.get("receipt_released") is True
    return {
        "status": "compensated" if ok else "incomplete",
        "request_id": str(reply["id"]),
        "recovery_kind": reply.get("recovery_kind"),
        "disposition": reply.get("disposition"),
        "planned_compensation_steps": reply.get("planned_compensation_steps"),
        "verified_compensation_steps": reply.get("verified_compensation_steps"),
        "mixconsole_history_appended": bool(reply.get("mixconsole_history_appended")),
        "native_history_owned": bool(reply.get("native_history_owned")),
        "native_mixconsole_undo_called": bool(reply.get("native_mixconsole_undo_called")),
        "after_instances": reply.get("after_instances"),
        "reconcile_operation": reply.get("reconcile_operation"),
        "error": reply.get("error"),
    }
