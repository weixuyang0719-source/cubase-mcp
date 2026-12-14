"""Interpret one archived native response against its original recorded request."""

from collections.abc import Callable
from dataclasses import dataclass
from math import isclose
import re
from typing import Literal


INSERT = "insert_into_existing_midi_part"
EDIT = "edit_midi_part_content"
EDIT_CHANNELS = "edit_exclusive_midi_event_channels"
RETAIN_CHANNELS = "retain_exclusive_midi_event_channels"
UNDO_CHANNELS = "undo_exclusive_midi_event_channels"
RETAIN_INSERT = "retain_existing_midi_part_insert"
RETAIN_EDIT = "retain_midi_notes_batch_native_planned"

Outcome = Literal["not_published", "refused", "applied", "finalized", "unknown"]
ValueProof = Literal["matched", "mismatch", "unverified"]
_VALUE_ACTION = {"note_values": "transform_notes", "control_values": "process_cc_values"}
_VALUE_GUARDS = ("scope_guard_verified", "scope_boundary_guard_present", "scope_boundary_after_verified",
                 "submitted", "precommit_unchanged", "history_ownership", "effect_verified",
                 "independent_fresh_readback", "undo_available")


@dataclass(frozen=True)
class OriginalRequest:
    request_id: int
    pid: int
    thread: int
    operation: str
    project_root: str
    part_id: str
    publication: Literal["not_published", "published", "uncertain"]


def exact_tick(observed: object, expected: float) -> bool:
    return type(observed) in (int, float) and isclose(observed, expected, rel_tol=0, abs_tol=1e-6)


def inserted_notes_match(plan: list[dict], reply: dict) -> bool:
    observation = reply.get("musical_observation")
    rows = observation.get("events") if isinstance(observation, dict) else None
    if not isinstance(rows, list) or len(rows) != len(plan):
        return False
    ids = set()
    for row, note in zip(rows, plan):
        if not isinstance(row, dict):
            return False
        event_id = row.get("event_id")
        if (not isinstance(event_id, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", event_id)
                or event_id in ids
                or any(type(row.get(key)) is not int or row[key] != note[key]
                       for key in ("pitch", "velocity", "channel"))
                or not exact_tick(row.get("stored_start_native"), note["start_tick"])
                or not exact_tick(row.get("stored_length_native"), note["duration_ticks"])):
            return False
        ids.add(event_id)
    return True


def value_edit_scope_matches(reply: dict, project_root: str, part_id: str, action: str, target_count: int,
                             part_path: list[int] | None = None) -> bool:
    """Verify the owned native value-edit receipt before accepting its rows or considering Undo."""
    if (action not in _VALUE_ACTION.values() or type(target_count) is not int or target_count < 1
            or reply.get("ok") is not True or reply.get("semantic_action") != action
            or reply.get("scope_project_root") != project_root or reply.get("scope_part_id") != part_id
            or reply.get("recovery_only_receipt") is not False or any(reply.get(k) is not True for k in _VALUE_GUARDS)
            or type(reply.get("submit_count")) is not int or reply["submit_count"] != 1):
        return False
    targets = reply.get("targets")
    if type(targets) is not int or not 1 <= targets <= target_count:
        return False
    if action == "process_cc_values":
        return (type(reply.get("requested_target_count")) is int and reply["requested_target_count"] == target_count
                and type(reply.get("changed_target_count")) is int and reply["changed_target_count"] == targets)
    part = reply.get("part_resolution")
    return (isinstance(part_path, list) and bool(part_path) and all(type(i) is int and i >= 0 for i in part_path)
            and isinstance(part, dict) and part.get("object_id") == part_id and part.get("index_path") == part_path
            and all(type(i) is int for i in part["index_path"]) and targets == target_count
            and reply.get("time_transform_requested") is not True)


def _index_rows(rows: object, id_key: str) -> dict[str, dict] | None:
    if not isinstance(rows, list):
        return None
    indexed = {}
    for row in rows:
        if not isinstance(row, dict):
            return None
        key = row.get(id_key)
        if not isinstance(key, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", key) or key in indexed:
            return None
        indexed[key] = row
    return indexed


def _midi(value: object, maximum: int = 127) -> bool:
    return type(value) is int and 0 <= value <= maximum


def supports_fixed_cc(controller: object) -> bool:
    """Numeric 7-bit CC scope of the pinned native value processor."""
    return (_midi(controller, 95) and controller > 0 and controller not in (6, 32, 38)
            and not 64 <= controller <= 69)


def verify_value_edit(plan: dict, reply: dict) -> ValueProof:
    """Compare a qualified receipt to its original musical plan. No host calls or Undo.

    A mismatch has complete consistent values for the exact requested objects.
    Missing, contradictory or foreign object evidence is unverified.
    """
    kind = plan.get("kind")
    if not isinstance(kind, str) or kind not in _VALUE_ACTION or reply.get("semantic_action") != _VALUE_ACTION[kind]:
        return "unverified"
    expected = _index_rows(plan.get("changes"), "id")
    before = _index_rows(reply.get("before"), "event_id")
    after = _index_rows(reply.get("after"), "event_id")
    if (not expected or before is None or after is None or before.keys() != after.keys()
            or type(reply.get("targets")) is not int or reply["targets"] != len(before) or not before):
        return "unverified"
    # A value edit preserves event timing; actual replies also expose these scalar fields.
    for event_id, row in before.items():
        if any(row.get(field) != after[event_id].get(field)
               for field in ("start", "duration", "ordinary_midi1_channel", "release_velocity")):
            return "unverified"

    matches = True
    if kind == "note_values":
        if expected.keys() != before.keys():
            return "unverified"
        for event_id, change in expected.items():
            for key, rows in (("before", before), ("after", after)):
                pair = change.get(key)
                observed = [rows[event_id].get("pitch"), rows[event_id].get("velocity")]
                if not isinstance(pair, list) or len(pair) != 2 or not all(_midi(v) for v in (*pair, *observed)):
                    return "unverified"
                if pair != observed:
                    matches = False
    else:
        native_plan = _index_rows(reply.get("CC_value_plan"), "event_id")
        if (native_plan is None or native_plan.keys() != expected.keys()
                or reply.get("CC_processing_mode") != "fixed" or reply.get("resolution") != "raw_7bit_events"
                or reply.get("timestamps_order_and_shapes_preserved_by_guard") is not True):
            return "unverified"
        changed_ids = set()
        fixed_value = next(iter(expected.values())).get("after")
        for event_id, change in expected.items():
            row = native_plan[event_id]
            controller, channel = change.get("controller"), change.get("channel")
            old, new = row.get("before_value"), row.get("desired_value")
            if (not supports_fixed_cc(controller) or not _midi(channel, 15) or not _midi(row.get("controller"))
                    or not _midi(row.get("ordinary_midi1_channel"), 15) or row["controller"] != controller
                    or row["ordinary_midi1_channel"] != channel or row.get("changed") is not (old != new)
                    or not all(_midi(v) for v in (old, new, change.get("before"), change.get("after")))
                    or change["after"] != fixed_value):
                return "unverified"
            if old != new:
                changed_ids.add(event_id)
                for values, target in ((before, old), (after, new)):
                    actual = values.get(event_id, {})
                    if (actual.get("kind") != "controller" or not _midi(actual.get("value")) or actual["value"] != target
                            or not _midi(actual.get("controller")) or actual["controller"] != controller
                            or not _midi(actual.get("ordinary_midi1_channel"), 15) or actual["ordinary_midi1_channel"] != channel):
                        return "unverified"
            if (change["before"], change["after"]) != (old, new):
                matches = False
        if changed_ids != before.keys():
            return "unverified"
    return "matched" if matches else "mismatch"


def retention_verified(operation: str, reply: dict) -> bool:
    if reply.get("ok") is not True:
        return False
    if reply.get("routed_to") == "retain_midi_part_events":
        # build 52.1: the legacy retain was routed to the engine retain; its reply is {ok, retained, routed_to}
        return reply.get("retained") is True and reply.get("project_touched") is not True
    if operation == RETAIN_INSERT:
        return (reply.get("retained_effect_verified") is True and reply.get("owned_receipt_released") is True
                and reply.get("history_undo_executed") is not True)
    return (operation in (RETAIN_EDIT, RETAIN_CHANNELS) and reply.get("receipt_released") is True
            and reply.get("project_content_changed") is False and reply.get("history_command_called") is False)


def verified_channel_edit(reply: dict, project_root: str, part_id: str, plan: dict) -> bool:
    """Match the qualified, single-member Note/CC channel edit to its original plan."""
    changes = _index_rows(plan.get("changes"), "id")
    resolution = reply.get("part_resolution")
    if (not changes or reply.get("ok") is not True
            or reply.get("semantic_action") != "midi_event_channels"
            or reply.get("shared_content_policy") != "exclusive_part"
            or reply.get("formal_backing_token") != plan.get("backing_token")
            or reply.get("scope_project_root") != project_root
            or reply.get("scope_part_id") != part_id
            or type(reply.get("cohort_size")) is not int or reply["cohort_size"] != 1
            or type(reply.get("submit_count")) is not int or reply["submit_count"] != 1
            or any(type(reply.get(key)) is not int or reply[key] != len(changes)
                   for key in ("targets", "queued_commands", "distinct_child_targets", "requested_fields"))
            or type(reply.get("ordinary_midi1_channel_base")) is not int or reply["ordinary_midi1_channel_base"] != 0
            or reply.get("native_positions_lengths_and_CCshape_guarded") is not True
            or reply.get("ordinary_copies_and_mutes_guarded") is not True
            or reply.get("implicit_selection_used") is not False or reply.get("time_edit_requested") is not False
            or reply.get("recovery_only_receipt") is not False
            or any(reply.get(flag) is not True for flag in _VALUE_GUARDS)
            or not isinstance(resolution, dict) or resolution.get("object_id") != part_id
            or resolution.get("index_path") != plan.get("part_path")):
        return False

    for key in ("before", "after"):
        observed = _index_rows(reply.get(key), "event_id")
        if observed is None or observed.keys() != changes.keys():
            return False
        for event_id, row in observed.items():
            change = changes[event_id]
            if (type(row.get("kind")) is not int or row["kind"] != change.get("kind")
                    or row.get("field") != 4 or row.get("value_known") is not True
                    or not _midi(row.get("value"), 15) or row["value"] != change.get(key)):
                return False
    return True


def classify_archived_result(request: OriginalRequest, reply: dict | None, *,
                             effect_matches: Callable[[dict], bool] | None = None,
                             expected_plan: dict | None = None) -> Outcome:
    """Return what this request proves at execution time, independent of later project changes.

    The caller binds operation and target to the original request before publishing it.
    Only a recorded failure before publication warrants ``not_published``. A prepared
    intent left by a crash is ``uncertain``. For a musical edit, pass the same check of
    requested versus observed values used by its normal executor.
    """
    if request.operation not in (INSERT, EDIT, EDIT_CHANNELS, RETAIN_INSERT, RETAIN_EDIT, RETAIN_CHANNELS):
        return "unknown"
    if reply is None or not reply:
        return "not_published" if request.publication == "not_published" else "unknown"
    if not isinstance(reply, dict) or request.publication not in ("published", "uncertain"):
        return "unknown"
    identity = {"id": request.request_id, "pid": request.pid, "thread": request.thread, "protocol": 1}
    if any(type(value) is not int or value <= 0 or type(reply.get(key)) is not int or reply[key] != value
           for key, value in identity.items()):
        return "unknown"
    if not request.project_root or not request.part_id:
        return "unknown"
    for key, expected in (("project_root_token", request.project_root), ("scope_project_root", request.project_root),
                          ("part_id", request.part_id), ("scope_part_id", request.part_id)):
        if key in reply and reply[key] != expected:
            return "unknown"

    if reply.get("ok") is False:
        submitted, executed = reply.get("submitted"), reply.get("executed")
        if (submitted is False or executed is False) and submitted is not True and executed is not True:
            if reply.get("submit_count", 0) == 0 and reply.get("effect_verified") is not True:
                return "refused"
        return "unknown"
    if reply.get("ok") is not True:
        return "unknown"

    # Retain responses carry no target or receipt. The exact request id and host
    # above bind these flags to the journaled finalizer; no next operation is implied.
    if request.operation in (RETAIN_INSERT, RETAIN_EDIT, RETAIN_CHANNELS):
        return "finalized" if retention_verified(request.operation, reply) else "unknown"

    if request.operation == EDIT_CHANNELS:
        if (isinstance(expected_plan, dict) and expected_plan.get("kind") == "midi_event_channels"
                and verified_channel_edit(reply, request.project_root, request.part_id, expected_plan)):
            return "applied"
        return "unknown"

    if request.operation == EDIT:
        if not isinstance(expected_plan, dict):
            return "unknown"
        kind = expected_plan.get("kind")
        action = _VALUE_ACTION.get(kind) if isinstance(kind, str) else None
        changes = expected_plan.get("changes")
        if (action and isinstance(changes, list)
                and value_edit_scope_matches(reply, request.project_root, request.part_id, action, len(changes),
                                             expected_plan.get("part_path"))
                and verify_value_edit(expected_plan, reply) == "matched"):
            return "applied"
        return "unknown"

    flags = ("submitted", "history_ownership", "effect_verified", "independent_fresh_readback", "undo_available")
    if (type(reply.get("submit_count")) is not int or reply["submit_count"] != 1
            or any(reply.get(flag) is not True for flag in flags)):
        return "unknown"
    scoped = (reply.get("project_root_token") == request.project_root and reply.get("part_id") == request.part_id
              and reply.get("receipt_process_id") == request.pid
              and type(reply.get("receipt_id")) is int and reply["receipt_id"] > 0)
    if scoped and effect_matches is not None:
        try:
            if effect_matches(reply) is True:
                return "applied"
        except (KeyError, IndexError, TypeError, ValueError):
            # The archived payload lacks the original executor's required evidence.
            return "unknown"
    return "unknown"


_RETAIN_OF = {INSERT: RETAIN_INSERT, EDIT: RETAIN_EDIT, EDIT_CHANNELS: RETAIN_CHANNELS}


def transaction_item(reply: dict | None, index: int) -> dict | None:
    """Item `index` (1-based) of a `transaction:` reply, carrying the transaction's identity (id/pid/thread/protocol)."""
    items = reply.get("items") if isinstance(reply, dict) and reply.get("transaction") is True else None
    if not isinstance(items, list) or not 1 <= index <= len(items) or not isinstance(items[index - 1], dict):
        return None
    return {**items[index - 1], **{k: reply[k] for k in ("id", "pid", "thread", "protocol") if k in reply}}


def classify_recorded_response(request: OriginalRequest, expected: dict, reply: dict | None, *,
                               item_index: int | None = None, retain_index: int | None = None) -> Outcome:
    effect = None
    if expected.get("kind") == "note_insert":
        effect = lambda observed: inserted_notes_match(expected["events"], observed)
    if item_index is None:
        return classify_archived_result(request, reply, effect_matches=effect, expected_plan=expected)
    # Pass 4: the write ran as item `item_index` of a transaction keyed by the transaction's request id.
    if not reply:
        return classify_archived_result(request, reply)
    if reply.get("transaction") is not True or reply.get("id") != request.request_id:
        return "unknown"
    state = reply.get("state")
    if reply.get("host_fault") is not None or (isinstance(state, str) and state not in ("committed", "rolled_back")):
        return "unknown"  # the transaction's own outcome is not proven
    if reply.get("rolled_back") is True or state == "rolled_back":
        return "refused"  # nothing of the transaction stayed
    item = transaction_item(reply, item_index)
    if item is None:
        run = reply.get("run")
        return "refused" if type(run) is int and run < item_index and reply.get("rolled_back") is False else "unknown"
    outcome = classify_archived_result(request, item, effect_matches=effect, expected_plan=expected)
    if outcome != "applied":
        return outcome
    if reply.get("transaction_receipt") or reply.get("receipt_mode") == "transaction":
        return "finalized"  # one receipt for the whole transaction, released with it
    retained = transaction_item(reply, retain_index) if retain_index else None
    retain_op = _RETAIN_OF.get(request.operation)
    if retained is not None and retain_op and retention_verified(retain_op, retained):
        return "finalized"
    return outcome
