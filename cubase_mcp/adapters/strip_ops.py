"""Background-safe Cubase Channel Strip inspection, empty-slot module loading, and batch parameter editing."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
import math
import struct
import time
from typing import TYPE_CHECKING, Any, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession
from ..core.plugins import _channel_address

if TYPE_CHECKING:
    from ..core.host import Project

_STRIP_SLOT_COUNT = 6
_NATIVE_PARAM_PAGE = 4  # strip_standard_read_request.inc caps limit at 4


@dataclass(frozen=True)
class StripParamChange:
    parameter_id: int
    value: float
    mode: Literal["normalized", "plain"] = "normalized"


class StripParameter(TypedDict):
    parameter_id: int
    title: str | None
    units: str | None
    normalized: float | None
    step_count: int | None
    can_automate: bool | None


class StripModuleOption(TypedDict):
    item_id: int
    label: str | None
    class_id: str | None


class StripModule(TypedDict):
    slot_index: int
    status: str
    module_name: str | None
    class_id: str | None
    child_count: int
    parameter_count: NotRequired[int]
    parameters: NotRequired[list[StripParameter]]
    available_options: NotRequired[list[StripModuleOption]]


class ChannelStripState(TypedDict):
    channel_id: str
    modules: list[StripModule]


class StripLoadResult(TypedDict):
    channel_id: str
    slot_index: int
    native_item_id: int
    status: Literal["applied", "incomplete"]
    module_name: NotRequired[str | None]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


class StripParamGroupResult(TypedDict):
    channel_id: str
    slot_index: int
    status: Literal["applied", "no_change", "incomplete", "partial", "refused"]
    changed_parameter_ids: list[int]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


def _f64_bits_hex(val: float) -> str:
    if not math.isfinite(val):
        raise ValueError(f"Expected finite float, got {val!r}.")
    clean = 0.0 if val == 0.0 else float(val)
    return f"{struct.unpack('<Q', struct.pack('<d', clean))[0]:016x}"


def read_strip_module_options(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    slot_index: int,
    *,
    prepare: bool = True,
) -> list[StripModuleOption]:
    """List available Cubase Channel Strip modules for a slot (0..5)."""
    if type(slot_index) is not int or not 0 <= slot_index < _STRIP_SLOT_COUNT:
        raise ValueError("Channel Strip slot_index must be 0..5.")
    native, _ = _channel_address(project, channel_id)
    options: list[StripModuleOption] = []
    offset = 0
    while True:
        prep = 1 if (prepare and offset == 0) else 0
        # NOTE: Must NOT pass child= or param= (C++ parser appends :child=0:param=0 internally).
        wire = f"inspect_strip_module_options:{native}:section=Strips:slot={slot_index}:prepare={prep}:offset={offset}:limit=8"
        reply = session.call(wire)
        if reply.get("ok") is not True:
            break
        rows = reply.get("options") or []
        if not rows:
            break
        for row in rows:
            if not isinstance(row, dict) or type(row.get("item_id")) is not int:
                continue
            options.append(
                StripModuleOption(
                    item_id=row["item_id"],
                    label=row.get("label") if isinstance(row.get("label"), str) else None,
                    class_id=row.get("class_id") if isinstance(row.get("class_id"), str) else None,
                )
            )
        if not reply.get("has_more") or offset >= 128:
            break
        offset += len(rows)
    return options


def read_channel_strip(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    *,
    slot_index: int | None = None,
    include_parameters: bool = False,
    include_options: bool = False,
    param_query: str = "",
    max_parameters: int = 32,
) -> ChannelStripState:
    """Inspect a mixer channel's built-in Channel Strip modules (slots 0..5), optional parameters, and loadable options."""
    native, _ = _channel_address(project, channel_id)
    if slot_index is not None and (type(slot_index) is not int or not 0 <= slot_index < _STRIP_SLOT_COUNT):
        raise ValueError("Channel Strip slot_index must be 0..5.")
    slots = [slot_index] if slot_index is not None else list(range(_STRIP_SLOT_COUNT))
    needle = param_query.strip().casefold()

    modules: list[StripModule] = []
    wires = [f"inspect_strip_module_selection:{native}:section=Strips:slot={idx}" for idx in slots]
    selections: list[dict] | None = None
    if len(wires) > 1 and "transaction" in _caps(session):
        # d40: every slot in one read-only transaction (one exchange instead of six)
        from ..core.transaction import read_items
        _, items = read_items(session, wires)  # build 44: read_batch when advertised, else the transaction
        if items is not None:
            selections = [x if isinstance(x, dict) else {} for x in items]
    for n, idx in enumerate(slots):
        sel = selections[n] if selections is not None else session.call(wires[n])
        if sel.get("ok") is not True:
            modules.append(
                StripModule(
                    slot_index=idx,
                    status="unavailable",
                    module_name=None,
                    class_id=None,
                    child_count=0,
                )
            )
            continue
        child_count = int(sel.get("child_count") or 0)
        cid_raw = sel.get("selected_class_id") if isinstance(sel.get("selected_class_id"), str) else None
        mod_name = sel.get("actual_name") if isinstance(sel.get("actual_name"), str) else None
        if mod_name is None and cid_raw and cid_raw.upper() == "297BA567D83144E1AE921DEF07B41156":
            mod_name = "Channel EQ (4-Band)"
        mod = StripModule(
            slot_index=idx,
            status=str(sel.get("status") or ("occupied" if child_count > 0 else "empty")),
            module_name=mod_name,
            class_id=cid_raw,
            child_count=child_count,
        )
        if include_parameters and child_count > 0:
            params, total = _read_strip_slot_params(session, native, idx, needle=needle, limit=max_parameters)
            mod["parameter_count"] = total
            mod["parameters"] = params
        if include_options:
            mod["available_options"] = read_strip_module_options(session, project, channel_id, idx, prepare=True)
        modules.append(mod)
    return ChannelStripState(channel_id=channel_id, modules=modules)


def load_empty_strip_slot(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    slot_index: int,
    native_item_id: int,
    checkpoint: Callable[[], None] | None = None,
) -> StripLoadResult:
    """Load a Channel Strip module into an EMPTY slot (0..5) and IMMEDIATELY retain the receipt to avoid deadlock."""
    if type(slot_index) is not int or not 0 <= slot_index < _STRIP_SLOT_COUNT:
        raise ValueError("Channel Strip slot_index must be 0..5.")
    if type(native_item_id) is not int or not 1 <= native_item_id <= 2_147_483_647:
        raise ValueError("native_item_id must be an integer in 1..2147483647.")
    native, _ = _channel_address(project, channel_id)

    # Refuse occupied slots upfront because replace_nonempty_strip_module has NO retain in 57f1!
    sel = session.call(f"inspect_strip_module_selection:{native}:section=Strips:slot={slot_index}")
    if sel.get("ok") is True and int(sel.get("child_count") or 0) > 0:
        raise BridgeError(
            f"Channel Strip slot {slot_index} is already occupied ({sel.get('actual_name')!r}). "
            "Bridge build 57f1 only supports retained loading into EMPTY strip slots (replace_nonempty_strip_module lacks retain)."
        )

    result: StripLoadResult = {
        "channel_id": channel_id,
        "slot_index": slot_index,
        "native_item_id": native_item_id,
        "status": "incomplete",
    }
    load_wire = f"load_empty_strip_module:{native}:section=Strips:slot={slot_index}:native_item_id={native_item_id}"
    try:
        reply = session.call(load_wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    req_id = str(reply["id"])
    result["request_id"] = req_id
    if (
        reply.get("ok") is not True
        or reply.get("formal_selection_submitted") is not True
        or reply.get("owned_after_observed") is not True
    ):
        if reply.get("restore_available") is True:
            try:
                session.call(f"restore_empty_strip_module:{native}:section=Strips:slot={slot_index}", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify loading the Channel Strip module."
        return result

    # CRITICAL: Immediately call verify_and_retain_strip_module BEFORE any parameter edits!
    try:
        kept = session.call(f"verify_and_retain_strip_module:{native}:section=Strips:slot={slot_index}", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Strip module loaded (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Strip module loaded, but Cubase did not release the receipt."
        return result

    after_sel = session.call(f"inspect_strip_module_selection:{native}:section=Strips:slot={slot_index}")
    result["module_name"] = after_sel.get("actual_name") if isinstance(after_sel.get("actual_name"), str) else None
    result["status"] = "applied"
    return result


# Cubase applies a strip parameter write to the module's processor (and so to its serialized component state) on
# a later audio block, not inside the write call. The native multi-parameter group compares that serialized state
# between steps, so a 2nd step can see the 1st step's late update and stop half applied with its receipts kept
# (live on 7583990f, round 5). Requests are therefore validated as a whole (read-only), then written one parameter
# per native group with a settle pause, and every step's receipts are released (keep) or recovered before the next.
_SETTLE_S = 0.15
_NOOP_EPS = 1e-6  # float32-stored values (e.g. 5/7 as 0.71428573) are the same setting
_EQ_ALIAS_IDS = frozenset({3, *range(23, 43)})  # built-in EQ: bypass, bands 1-4 on/type/gain/freq/q


def _changes_wire(changes: list[StripParamChange]) -> str:
    return ",".join(f"{c.parameter_id}.{'n' if c.mode == 'normalized' else 'p'}.{_f64_bits_hex(c.value)}" for c in changes)


def _plan_rows(plan: dict) -> dict[int, dict]:
    rows = plan.get("parameters")
    return {r["parameter_id"]: r for r in rows if isinstance(r, dict) and type(r.get("parameter_id")) is int} if isinstance(rows, list) else {}


def _is_noop(row: dict | None) -> bool:
    if not row:
        return False
    if row.get("no_op") is True:
        return True
    before, planned = row.get("before_normalized"), row.get("planned_normalized")
    return type(before) in (int, float) and type(planned) in (int, float) and abs(planned - before) <= _NOOP_EPS


def _gate_strip_receipt(session: MailboxSession) -> str | None:
    try:
        gate = session.call("inspect_native_project_activation_gate")
    except BridgeError:
        return None
    for row in gate.get("pending_receipts") or []:
        if isinstance(row, dict) and row.get("kind") == "strip_same_instance_processing_state" and row.get("receipt_id"):
            return str(row["receipt_id"])
    return None


def _keep_group(session: MailboxSession, pid: int, receipt: str, tries: int = 4,
                fallback_sha: str | None = None) -> tuple[dict | None, str | None]:
    """Release a sealed group's receipts, keeping the state the keep plan observed (Cubase may still be updating the
    serialized state after the write). Retries while Cubase is still settling. The kept reply carries `kept_sha`."""
    error = None
    for attempt in range(tries):
        if attempt:
            time.sleep(_SETTLE_S)
        plan = session.call(f"plan_strip_parameter_group_keep:receipt={receipt}:pid={pid}")
        token, sha = plan.get("plan_token"), plan.get("current_component_sha256")
        if not (isinstance(sha, str) and len(sha) == 64):
            sha = fallback_sha
        if plan.get("ok") is not True or not isinstance(token, str) or not isinstance(sha, str) or len(sha) != 64:
            error = plan.get("error") or "keep plan failed"
            continue
        kept = session.call(f"apply_strip_parameter_group_keep:plan={token}:pid={pid}:sha={sha}"
                            ":policy=retain_observed_current_implicit_state", writes=True)
        if kept.get("ok") is True and kept.get("group_whole_receipts_released") is True:
            return {**kept, "kept_sha": sha}, None
        error = kept.get("error") or "keep did not release the receipts"
        if kept.get("receipt_retained") is False:
            break
    return None, error


def _seal(session: MailboxSession, receipt: str, tries: int = 4) -> bool:
    for attempt in range(tries):
        if attempt:
            time.sleep(_SETTLE_S)
        if session.call(f"seal_strip_processing_state:receipt={receipt}", writes=True).get("ok") is True:
            return True
    return False


def _recover_group(session: MailboxSession, pid: int, native: str, slot: int, receipt: str,
                   change: StripParamChange, row: dict | None, written: bool) -> dict:
    """Release the receipts of a single-parameter group that stopped after its write. Returns recovery facts."""
    out: dict[str, Any] = {"receipt": receipt, "receipts_released": False}
    time.sleep(_SETTLE_S)
    # 1) Seal works whenever the controlled values equal what the group recorded (stop before/after the write).
    if _seal(session, receipt):
        kept, err = _keep_group(session, pid, receipt)
        out.update(method="seal_keep", receipts_released=kept is not None, keep_request_id=str(kept["id"]) if kept else None)
        if err:
            out["error"] = err
        return out
    # 2) The group recorded the pre-write values but the parameter changed: put it back through the independent
    #    built-in EQ alias (own receipt), seal+keep the group, then restore the alias (re-applies the new value).
    before = (row or {}).get("before_normalized")
    if not written or change.parameter_id not in _EQ_ALIAS_IDS or type(before) not in (int, float):
        out["error"] = "the group's receipt could not be sealed and no independent write path exists for this module"
        return out
    target = f"{native}:section=Strips:slot={slot}:child=0"
    alias = session.call(f"set_strip_eq_alias_parameter:{target}:param={change.parameter_id}:bits={_f64_bits_hex(float(before))}",
                         writes=True)
    if alias.get("ok") is not True:
        out["error"] = f"EQ alias revert refused: {alias.get('error')}"
        return out
    time.sleep(_SETTLE_S)
    if _seal(session, receipt):
        kept, err = _keep_group(session, pid, receipt)
        out.update(receipts_released=kept is not None, keep_request_id=str(kept["id"]) if kept else None)
        if err:
            out["error"] = err
    else:
        out["error"] = "group receipt could not be sealed after the EQ alias revert"
    back = session.call(f"restore_strip_eq_alias_parameter_edit:{target}", writes=True)
    out.update(method="eq_alias_revert_seal_keep_restore", alias_request_id=str(alias["id"]), alias_restore_request_id=str(back.get("id")))
    if back.get("ok") is not True:
        out["receipts_released"] = False
        out["error"] = f"EQ alias receipt not restored: {back.get('error')}"
    return out


def _write_one(session: MailboxSession, project: Project, native: str, slot: int, change: StripParamChange,
               row: dict | None, plan: dict | None, checkpoint: Callable[[], None] | None) -> dict:
    """Plan (unless a plan for exactly this change is given), apply, and settle one parameter."""
    step: dict[str, Any] = {"parameter_id": change.parameter_id, "status": "incomplete"}
    applied: dict = {}
    for attempt in range(4):
        if plan is None:
            plan = session.call(f"plan_strip_parameter_group:{native}:section=Strips:slot={slot}:child=0:changes={_changes_wire([change])}")
            row = _plan_rows(plan).get(change.parameter_id, row)
        if plan.get("ok") is not True or not isinstance(plan.get("plan_token"), str):
            step["error"] = plan.get("error") or "plan failed"
            return step
        if plan.get("no_op") is True or _is_noop(row):
            step["status"] = "no_change"
            return step
        try:
            applied = session.call(f"apply_strip_parameter_group:plan={plan['plan_token']}:pid={project.pid}",
                                   writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            step.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
            receipt = _gate_strip_receipt(session) if exc.outcome == "unknown" else None
            if receipt:
                step["recovery"] = _recover_group(session, project.pid, native, slot, receipt, change, row, True)
            return step
        step["request_id"] = str(applied["id"])
        err = str(applied.get("error") or "")
        if applied.get("ok") is not True and not applied.get("submitted") and applied.get("receipt_retained") is not True:
            if "zero_writes" in err and attempt < 3:  # state still settling; nothing was written, plan again
                time.sleep(_SETTLE_S)
                plan = None
                continue
            step["error"] = err or "Cubase refused the write"
            return step
        break
    receipt = str(applied.get("receipt") or "") or None
    if applied.get("ok") is True and applied.get("completed_all_parameters") is True and receipt:
        sealed = applied.get("expected_current_sha256")
        kept, err = _keep_group(session, project.pid, receipt, fallback_sha=sealed if isinstance(sealed, str) else None)
        if kept is None:
            step["error"] = f"written but its receipts were not released: {err}"
            return step
        step.update(status="applied", retain_request_id=str(kept["id"]))
        step["implicit_component_change_after_write"] = kept["kept_sha"] != sealed
        return step
    step["error"] = err or "Cubase did not verify the write"
    receipt = receipt if applied.get("receipt_retained") is True else _gate_strip_receipt(session)
    if receipt:
        rec = step["recovery"] = _recover_group(session, project.pid, native, slot, receipt, change, row,
                                                applied.get("submitted") is not False)
        if rec.get("receipts_released"):
            # The stop was Cubase settling, not a refusal: if the parameter now holds the requested value it is applied.
            check = _plan_rows(session.call(f"plan_strip_parameter_group:{native}:section=Strips:slot={slot}:child=0"
                                            f":changes={_changes_wire([change])}")).get(change.parameter_id)
            rec["value_now"] = (check or {}).get("before_normalized")
            if _is_noop(check):
                step.update(status="applied", recovered_after=step.pop("error"))
    return step


def eq_alias_baseline_restored(reply: dict) -> bool:
    """d55 blind g11: a failed EQ alias write (e.g. strip_eq_alias_sdk_cross_readback_failed) that the bridge itself
    put back: exact baseline restored, controller value unchanged, no receipt or recovery left. Provably unchanged."""
    return (isinstance(reply, dict) and reply.get("ok") is False and reply.get("exact_controlled_baseline_restored") is True
            and reply.get("changed_controller_value") is False and reply.get("owner_receipt_retained") is not True
            and reply.get("partial_recovery_required") is not True and not reply.get("retained")
            and not reply.get("retain_kept"))


_REACTIVATION_KEYS = (
    "reactivated_module", "may_glitch", "reactivation_route", "reactivation_error",
    "resync_state_drained", "resync_state_changed", "resync_wait_ms", "resync_adapter_tracks_drain",
)


def eq_alias_route(project: Project) -> bool:
    """Build 51+: the built-in EQ alias write re-activates the module in place (audible, no project switch)."""
    return project.supports("set_strip_eq_alias_parameter") and project.supports("read_midi_parts")


def _write_eq_alias(session: MailboxSession, project: Project, native: str, slot: int, change: StripParamChange,
                    row: dict | None, checkpoint: Callable[[], None] | None) -> dict:
    """d54.1 (g10): write one built-in Channel Strip EQ parameter in the project through the native EQ alias, which
    re-activates the module so the value is audible (build 51, strip-eq-reactivate.inc). Replaces the old project
    activation cycle (which switched projects and could create a temporary project). `:retain=force` retires the
    alias receipt the way the group route's keep does (the value stays; it is not a History entry)."""
    step: dict[str, Any] = {"parameter_id": change.parameter_id, "status": "incomplete", "route": "strip_eq_alias_reactivate"}
    target = (row or {}).get("planned_normalized")
    if type(target) not in (int, float):
        step["error"] = "the plan gave no normalized target for this EQ parameter"
        return step
    wire = (f"set_strip_eq_alias_parameter:{native}:section=Strips:slot={slot}:child=0:param={change.parameter_id}"
            f":bits={_f64_bits_hex(float(target))}:retain=force")
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        step.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return step
    step["request_id"] = str(reply.get("id"))
    if reply.get("error") == "strip_no_change_requested":
        step["status"] = "no_change"
        return step
    if eq_alias_baseline_restored(reply):
        step.update(status="refused", error=reply.get("error") or "Cubase refused the EQ write", written=True,
                    restored=True, sent_normalized=target, before_normalized=reply.get("before_normalized"))
        return step
    if reply.get("ok") is not True:
        step["error"] = reply.get("error") or "Cubase refused the EQ write"
        if reply.get("owner_receipt_retained") is True:
            # a failed write whose exact restore did not run: put the value back now (own restore op)
            back = session.call(f"restore_strip_eq_alias_parameter_edit:{native}:section=Strips:slot={slot}:child=0",
                                writes=True)
            step["recovery"] = {"method": "eq_alias_restore", "request_id": str(back.get("id")),
                                "receipts_released": back.get("ok") is True}
        return step
    step["status"] = "applied"
    step["reactivation"] = {k: reply.get(k) for k in _REACTIVATION_KEYS if k in reply}
    if "strip_eq_alias" not in (reply.get("retained") or []):
        step["receipt_kept"] = reply.get("retain_kept") or reply.get("retain_note") or True
    return step


def _reactivation_summary(steps: list[dict]) -> dict | None:
    rows = [s["reactivation"] for s in steps if isinstance(s.get("reactivation"), dict)]
    if not rows:
        return None
    errors = sorted({str(r.get("reactivation_error")) for r in rows if r.get("reactivation_error")})
    routes = sorted({str(r.get("reactivation_route")) for r in rows if r.get("reactivation_route")})
    out: dict[str, Any] = {"route": routes[0] if len(routes) == 1 else (routes or "strip_slot_power_off_on"),
                           "writes": len(rows),
                           "reactivated_module": all(r.get("reactivated_module") is True for r in rows),
                           "may_glitch": any(r.get("may_glitch") is True for r in rows)}
    if errors:
        out["reactivation_error"] = errors[0] if len(errors) == 1 else errors
    return out


_STRIP_PLAN_MAX = 16  # the native plan op takes up to 16 changes; more are planned and written in chunks of 16


def edit_strip_parameters(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    slot_index: int,
    changes: list[StripParamChange],
    checkpoint: Callable[[], None] | None = None,
    *,
    eq_alias: bool = False,
) -> StripParamGroupResult:
    """Validate Channel Strip parameter changes, then write, verify and keep them one at a time. More than 16 are
    sent as chunks of 16 (the writes are one at a time anyway); the first failing chunk stops and names what stayed."""
    if type(slot_index) is not int or not 0 <= slot_index < _STRIP_SLOT_COUNT:
        raise ValueError("Channel Strip slot_index must be 0..5.")
    if not changes:
        raise ValueError("Provide at least one Channel Strip parameter change.")
    if len({c.parameter_id for c in changes}) != len(changes):
        raise ValueError("Each Channel Strip parameter_id may appear at most once per call.")
    if len(changes) <= _STRIP_PLAN_MAX:
        return _edit_strip_parameters_chunk(session, project, channel_id, slot_index, changes, checkpoint,
                                            eq_alias=eq_alias)
    merged: dict[str, Any] = {"channel_id": channel_id, "slot_index": slot_index, "status": "no_change",
                              "changed_parameter_ids": [], "chunks": 0}
    for first in range(0, len(changes), _STRIP_PLAN_MAX):
        part = _edit_strip_parameters_chunk(session, project, channel_id, slot_index,
                                            changes[first:first + _STRIP_PLAN_MAX], checkpoint, eq_alias=eq_alias)
        merged["chunks"] += 1
        if part.get("eq_reactivation"):
            merged.setdefault("eq_reactivation_parts", []).append(part["eq_reactivation"])
        merged["changed_parameter_ids"] += part.get("changed_parameter_ids") or []
        for key in ("request_id", "retain_request_id", "recovery", "refused_parameter_ids"):
            if part.get(key) is not None:
                merged[key] = part[key]
        for key in ("skipped_no_op_parameter_ids", "steps", "restored_parameter_ids"):
            if part.get(key):
                merged.setdefault(key, []).extend(part[key])
        if part.get("readback_matches_request") is not None:
            merged["readback_matches_request"] = merged.get("readback_matches_request", True) and part["readback_matches_request"]
        if part.get("readback_mismatch"):
            merged.setdefault("readback_mismatch", {}).update(part["readback_mismatch"])
        if part.get("status") == "incomplete":
            left = [c.parameter_id for c in changes[first + _STRIP_PLAN_MAX:]]
            merged["status"] = "incomplete"
            merged["error"] = (part.get("error") or "A chunk failed.") + (
                f" Later parameters not attempted: {left}." if left else "")
            return merged  # type: ignore[return-value]
    if merged.get("eq_reactivation_parts"):
        parts = merged["eq_reactivation_parts"]
        errs = sorted({str(p.get("reactivation_error")) for p in parts if p.get("reactivation_error")})
        routes = sorted({str(p.get("route")) for p in parts if p.get("route")})
        rollup: dict[str, Any] = {
            "route": routes[0] if len(routes) == 1 else (routes or "channel_eq_processor_set_state_resync"),
            "writes": sum(int(p.get("writes") or 0) for p in parts),
            "reactivated_module": all(p.get("reactivated_module") is True for p in parts),
            "may_glitch": any(p.get("may_glitch") is True for p in parts),
        }
        if errs:
            rollup["reactivation_error"] = errs[0] if len(errs) == 1 else errs
        merged["eq_reactivation"] = rollup
    refused = merged.get("restored_parameter_ids") or []
    merged["status"] = ("partial" if refused and merged["changed_parameter_ids"] else "refused" if refused
                        else "applied" if merged["changed_parameter_ids"] else "no_change")
    if refused:
        merged.update(applied_count=len(merged["changed_parameter_ids"]), refused_count=len(refused), recoverable=True)
    return merged  # type: ignore[return-value]


def _edit_strip_parameters_chunk(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    slot_index: int,
    changes: list[StripParamChange],
    checkpoint: Callable[[], None] | None = None,
    *,
    eq_alias: bool = False,
) -> StripParamGroupResult:
    for c in changes:
        if type(c.parameter_id) is not int or c.parameter_id < 0:
            raise ValueError(f"Invalid parameter_id: {c.parameter_id!r}.")
        if c.mode == "normalized" and (not math.isfinite(c.value) or not 0.0 <= c.value <= 1.0):
            raise ValueError(f"Normalized value for parameter {c.parameter_id} must be in 0.0..1.0.")
    native, _ = _channel_address(project, channel_id)
    plan_prefix = f"plan_strip_parameter_group:{native}:section=Strips:slot={slot_index}:child=0:changes="
    result: StripParamGroupResult = {"channel_id": channel_id, "slot_index": slot_index, "status": "incomplete",
                                     "changed_parameter_ids": []}
    out: dict[str, Any] = result  # type: ignore[assignment]

    # 1) Read-only plan of the whole request: every parameter is checked before anything is written.
    plan = session.call(plan_prefix + _changes_wire(changes))
    if plan.get("ok") is not True:
        bad = None
        if len(changes) > 1 and "pending" not in str(plan.get("error")):
            refused = [c for c in changes if session.call(plan_prefix + _changes_wire([c])).get("ok") is not True]
            bad = refused[0] if 0 < len(refused) < len(changes) else None
        who = f"Parameter {bad.parameter_id} (value {bad.value}, {bad.mode})" if bad else "The request"
        hint = ("An earlier edit's receipt is still pending: check cubase_status().pending_receipts."
                if "pending" in str(plan.get("error")) else "Check the ids and ranges with channel_strip_read(channel, "
                f"slot_index={slot_index}, include_parameters=True).")
        # Blind r25: ids that do not exist in this module come back as a cryptic plan refusal; name them and list
        # the module's real parameters so the caller can retry correctly.
        try:
            params, _ = _read_strip_slot_params(session, native, slot_index, needle="", limit=64)
        except Exception:  # noqa: BLE001 - a diagnostic read only; the plan refusal below still applies
            params = []
        known = {p.get("parameter_id"): p for p in params if isinstance(p, dict)}
        editable = {pid: p.get("title") for pid, p in known.items() if p.get("can_automate") is True}
        # Measured r25 (EQ module, slot 2): id 0 is 'Reset', a non-automatable action control, so the plan refuses it.
        bad_ids = [c.parameter_id for c in changes if editable and c.parameter_id not in editable]
        if bad_ids:
            what = "; ".join(f"{pid} ({known[pid].get('title')!r}, a non-automatable control)" if pid in known
                             else f"{pid} (no such parameter)" for pid in bad_ids)
            valid = ", ".join(f"{pid}={title}" for pid, title in list(editable.items())[:24])
            result.update(request_id=str(plan.get("id")), refused_parameter_ids=bad_ids,
                          error=f"Nothing was written. Not editable in Channel Strip slot {slot_index}: {what}. "
                                f"Editable parameters: {valid}.")
            return result
        result.update(request_id=str(plan.get("id")),
                      error=f"Nothing was written. {who} was refused: {plan.get('error') or 'plan failed'}. {hint}")
        return result
    rows = _plan_rows(plan)
    todo = [c for c in changes if not _is_noop(rows.get(c.parameter_id))]
    skipped = [c.parameter_id for c in changes if c not in todo]
    if skipped:
        out["skipped_no_op_parameter_ids"] = skipped
    if plan.get("no_op") is True or not todo:
        result["status"] = "no_change"
        return result

    # 2) One verified native group per parameter; earlier parameters stay applied if a later one fails.
    steps: list[dict[str, Any]] = []
    if len(changes) > 1:
        out.update(write_mode="one_parameter_at_a_time", steps=steps)
    for i, c in enumerate(todo):
        if i:
            time.sleep(_SETTLE_S)
        reuse = plan if len(changes) == 1 else None
        if eq_alias and c.parameter_id in _EQ_ALIAS_IDS:
            step = _write_eq_alias(session, project, native, slot_index, c, rows.get(c.parameter_id), checkpoint)
        else:
            step = _write_one(session, project, native, slot_index, c, rows.get(c.parameter_id), reuse, checkpoint)
        steps.append(step)
        summary = _reactivation_summary(steps)
        if summary:
            out["eq_reactivation"] = summary
        for key in ("request_id", "retain_request_id"):
            if step.get(key):
                out[key] = step[key]
        if step["status"] == "applied":
            result["changed_parameter_ids"].append(c.parameter_id)
            if step.get("receipt_kept"):
                out["eq_receipt_kept"] = step["receipt_kept"]
            out["implicit_component_change_after_write"] = bool(
                out.get("implicit_component_change_after_write") or step.get("implicit_component_change_after_write"))
            continue
        if step["status"] == "no_change":
            out.setdefault("skipped_no_op_parameter_ids", []).append(c.parameter_id)
            continue
        if step["status"] == "refused" and step.get("restored") is True:
            # put back by the bridge (unchanged): report it and go on with the remaining parameters
            out.setdefault("restored_parameter_ids", []).append(c.parameter_id)
            out["steps"] = steps
            continue
        rec = step.get("recovery") or {}
        if rec:
            out["recovery"] = rec
        done, left = result["changed_parameter_ids"], [x.parameter_id for x in todo[i + 1:]]
        tail = ("Its receipts were released, so new edits are not blocked." if rec.get("receipts_released") else
                "Cubase still holds a strip receipt, so further edits are blocked: check cubase_status().pending_receipts; "
                "if it stays non-zero, save if needed, call project_close(quit_cubase=true) and cubase_launch, then retry."
                if rec else "Nothing was written for it.")
        result["error"] = (f"Parameter {c.parameter_id} failed: {step.get('error')}. Applied and kept: {done or 'none'}; "
                           f"not attempted: {left or 'none'}. {tail}")
        if len(changes) == 1:
            out.pop("steps", None)
        return result

    refused = out.get("restored_parameter_ids") or []
    result["status"] = ("partial" if refused and result["changed_parameter_ids"] else "refused" if refused
                        else "applied" if result["changed_parameter_ids"] else "no_change")
    if refused:
        out.update(applied_count=len(result["changed_parameter_ids"]), refused_count=len(refused), recoverable=True,
                   note=f"Parameter(s) {refused} were refused by Cubase and are unchanged (put back by the bridge); "
                        "the others were applied.")
    _verify_values(session, plan_prefix, [c for c in todo if c.parameter_id in result["changed_parameter_ids"]], out)
    return result


def _verify_values(session: MailboxSession, plan_prefix: str, changes: list[StripParamChange], out: dict) -> None:
    """Read-only re-plan of the same values: each parameter must now be a no-op (current == requested)."""
    if not changes:
        return
    rows = _plan_rows(session.call(plan_prefix + _changes_wire(changes)))
    if not rows:
        return
    out["readback_matches_request"] = all(_is_noop(rows.get(c.parameter_id)) for c in changes)
    if not out["readback_matches_request"]:
        out["readback_mismatch"] = {str(c.parameter_id): rows.get(c.parameter_id, {}).get("before_normalized")
                                    for c in changes if not _is_noop(rows.get(c.parameter_id))}


def supports_strip_slot_clear(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in ("clear_strip_module", "retain_strip_module_clear", "undo_strip_module_clear")
    )


def clear_strip_slot(
    session: MailboxSession,
    project: Project,
    channel_id: str,
    slot_index: int,
    *,
    allow_foreground_ui: bool = False,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Clear a Channel Strip slot (0..5) and retain the clear receipt.

    Qualified native slots are cleared with Cubase's discard prompt suppressed.
    `allow_foreground_ui=True` permits the dialog-capable route on other builds or slots.
    """
    if type(slot_index) is not int or not 0 <= slot_index < _STRIP_SLOT_COUNT:
        raise ValueError("Channel Strip slot_index must be 0..5.")
    native, _ = _channel_address(project, channel_id)
    scope = f"{project.wire}:track_id={native}:section=Strips:slot={slot_index}"
    wire = f"clear_strip_module:{scope}" + (":allow_foreground_ui=1" if allow_foreground_ui else "")

    result: dict = {"channel_id": channel_id, "slot_index": slot_index, "status": "incomplete"}
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    result["request_id"] = str(reply["id"])
    result["after"] = reply.get("after")
    result["requires_foreground_ui"] = bool(reply.get("requires_foreground_ui"))
    for key in ("submitted", "effect_verified", "discard_prompt_suppressed", "receipt_pending", "result_unknown"):
        if key in reply:
            result[key] = reply[key]
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("effect_verified") is True:
        result["status"] = "already_empty"
        return result
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        result["error"] = reply.get("error") or "Cubase did not verify clearing the Channel Strip slot."
        return result

    if reply.get("receipt_pending") is True:
        try:
            kept = session.call(f"retain_strip_module_clear:{scope}", writes=True)
        except BridgeError as exc:
            result.update(retain_request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
            return result
        result["retain_request_id"] = str(kept["id"])
        if kept.get("ok") is not True or kept.get("receipt_released") is not True:
            result["error"] = kept.get("error") or "Strip slot cleared, but receipt was not released."
            return result
        result["receipt_pending"] = False
    result["status"] = "cleared"
    return result


def _read_strip_slot_params(
    session: MailboxSession,
    native: str,
    slot: int,
    *,
    needle: str,
    limit: int,
) -> tuple[list[StripParameter], int]:
    collected: list[StripParameter] = []
    offset = 0
    total = 0
    while True:
        reply = session.call(
            f"inspect_strip_standard_parameters:{native}:section=Strips:slot={slot}:child=0:offset={offset}:limit={_NATIVE_PARAM_PAGE}"
        )
        if reply.get("ok") is not True:
            break
        total = int(reply.get("reported_parameter_count") or 0)
        rows = reply.get("parameters") or []
        if not rows:
            break
        for row in rows:
            if not isinstance(row, dict):
                continue
            pid = row.get("parameter_id", row.get("id"))
            if type(pid) is not int:
                continue
            title = row.get("title") if isinstance(row.get("title"), str) else None
            units = row.get("units") if isinstance(row.get("units"), str) else None
            if needle:
                haystack = f"{title or ''} {units or ''} {pid}".casefold()
                from ..core.param_words import term_in
                if not all(term in haystack or term_in(term, haystack) for term in needle.split()):
                    continue
            norm = row.get("normalized")
            current = row.get("current")
            if type(norm) not in (int, float) and isinstance(current, dict):
                norm = current.get("normalized")
            flags = row.get("flags")
            can_automate = row.get("can_automate")
            if type(can_automate) is not bool and type(flags) is int:
                can_automate = bool(flags & 1)  # VST3 ParameterInfo::kCanAutomate
            collected.append(
                StripParameter(
                    parameter_id=pid,
                    title=title,
                    units=units,
                    normalized=float(norm) if type(norm) in (int, float) and math.isfinite(norm) else None,
                    step_count=row.get("step_count") if type(row.get("step_count")) is int else None,
                    can_automate=can_automate if type(can_automate) is bool else None,
                )
            )
            if len(collected) >= limit:
                return collected, total
        if not reply.get("has_more"):
            break
        offset += len(rows)
        if offset >= total or offset >= 256:
            break
    return collected, total


def _caps(session: object) -> frozenset:
    """The bridge's capabilities (empty for a test double without a real list)."""
    caps = getattr(session, "capabilities", None)
    return frozenset(caps) if isinstance(caps, (set, frozenset, list, tuple)) else frozenset()
