"""Undo one finalized MIDI batch whose exact entry still tops Cubase history."""

from collections.abc import Callable
import re
from typing import TYPE_CHECKING, Literal, TypedDict

from .mailbox import BridgeError, MailboxSession, NativeMailbox
from .midi_values import read_event_payload
from .recovery import EDIT_CHANNELS, RETAIN_CHANNELS, RETAIN_EDIT, RETAIN_INSERT, classify_archived_result, classify_recorded_response

if TYPE_CHECKING:
    from .host import Project


class MidiUndoResult(TypedDict):
    status: Literal["applied", "unconfirmed"]
    request_id: str
    mutation_request_id: str
    restoration_verified: bool


_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_PATH = re.compile(r"[0-9]+(?:\.[0-9]+)*")


def _expected_restoration(expected: dict, original: dict) -> dict:
    if expected["kind"] == "note_insert":
        return {note["event_id"]: None for note in original["musical_observation"]["events"]}
    if expected["kind"] == "note_values":
        return {row["id"]: {"kind": 1, "note_pitch": row["before"][0],
                            "note_velocity_projection": row["before"][1]} for row in expected["changes"]}
    if expected["kind"] == "midi_event_channels":
        return {row["id"]: {"kind": row["kind"], "channel_zero_based": row["before"]}
                for row in expected["changes"]}
    return {row["id"]: {"kind": 2, "CC_number": row["controller"],
                        "channel_zero_based": row["channel"], "CC_value_integer_projection": row["before"]}
            for row in expected["changes"]}


def _owners_match(owner: dict, root: str, prefix: str, pid: int, request_id: str) -> bool:
    label = owner.get("label")
    return (owner.get("project_root") == root
            and all(isinstance(owner.get(field), str) and _HANDLE.fullmatch(owner[field])
                    for field in ("history", "entry"))
            and isinstance(label, str)
            and re.fullmatch(rf"{re.escape(prefix)} {pid} {request_id} [1-9][0-9]*", label) is not None)


def undo_midi_batch(mailbox: NativeMailbox, session: MailboxSession, project: "Project",
                   retain_request_id: str, checkpoint: Callable[[], None] | None = None) -> MidiUndoResult:
    from .host import Part

    finalized, retained = mailbox.request_evidence(retain_request_id)
    if finalized is not None and finalized.item_index is not None:
        # Pass 4: the write and its retain ran in ONE transaction (one History entry, no per-batch owner label).
        raise BridgeError(f"This MIDI batch ran inside transaction {retain_request_id} as one Cubase History entry; "
                          "undo it with undo_edit (Cubase's own Undo of that entry).")
    if finalized is None or finalized.request.operation not in (RETAIN_INSERT, RETAIN_EDIT, RETAIN_CHANNELS) or retained is None:
        raise BridgeError("Provide the retain_request_id of a finalized MIDI batch with a native ownership record.")
    if (classify_archived_result(finalized.request, retained) != "finalized"
            or (finalized.request.pid, finalized.request.thread, finalized.request.project_root)
            != (project.pid, project.thread, project.root)):
        raise BridgeError("This MIDI batch was not finalized in the current project session.")
    mutation_id = (finalized.expected or {}).get("mutation_request_id")
    owner = retained.get("undo_owner")
    prefix = ("Codex existing Part insert" if finalized.request.operation == RETAIN_INSERT
              else "Codex native-planned Note batch")
    if (not isinstance(mutation_id, str) or not isinstance(owner, dict)
            or not _owners_match(owner, project.root, prefix, project.pid, mutation_id)):
        raise BridgeError("Cubase did not provide an exact native history owner for this MIDI batch.")

    original, response = mailbox.request_evidence(mutation_id)
    if (original is None or response is None or original.expected is None
            or (finalized.request.operation == RETAIN_CHANNELS) != (original.request.operation == EDIT_CHANNELS)
            or (original.request.pid, original.request.thread, original.request.project_root, original.request.part_id)
            != (project.pid, project.thread, project.root, finalized.request.part_id)
            or classify_recorded_response(original.request, original.expected, response) != "applied"):
        raise BridgeError("The original MIDI change has no verified effect record to restore.")
    expected = _expected_restoration(original.expected, response)

    history = session.call(f"inspect_project_repeat_parts:{project.wire}")
    frame = history.get("frame")
    if (any(history.get(flag) is not True for flag in (
            "ok", "read_only", "history_known", "history_snapshot_unchanged", "active_root_unchanged",
            "complete_native_Part_payload_snapshot_unchanged"))
            or history.get("history_token") != owner["history"] or history.get("undo_entry_token") != owner["entry"]
            or not isinstance(frame, dict) or frame.get("complete") is not True):
        raise BridgeError("This MIDI batch is no longer the current verified Undo entry. Cubase history was left intact.")
    parts, fingerprint = frame.get("parts"), history.get("Part_frame_fingerprint")
    if (not isinstance(parts, list) or len(parts) != frame.get("part_count") or not parts
            or not isinstance(fingerprint, str) or not re.fullmatch(r"[0-9a-f]{1,16}", fingerprint)):
        raise BridgeError("Cubase could not verify the current MIDI frame for Undo.")
    target = next((row for row in parts if isinstance(row, dict)
                   and row.get("part_id") == original.request.part_id), None)
    path = target.get("part_path") if target else None
    if not isinstance(path, str) or not _PATH.fullmatch(path):
        raise BridgeError("The original MIDI part no longer has a verified identity.")

    wire = (f"undo_observed_project_part_history:{project.wire}:expected_history={owner['history']}"
            f":expected_entry={owner['entry']}:expected_frame={fingerprint}:expected_part_count={len(parts)}"
            f":expected_label_hex={owner['label'].encode('ascii').hex()}")
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    if reply.get("Undo_called") is not True:
        raise BridgeError(reply.get("error") or "Cubase did not execute this Undo.", request_id=reply.get("id"))
    result: MidiUndoResult = {"status": "unconfirmed", "request_id": str(reply["id"]),
                              "mutation_request_id": mutation_id, "restoration_verified": False}
    if any(reply.get(flag) is not True for flag in (
            "ok", "undo_label_verified", "native_Undo_result", "observed_entry_state2",
            "active_root_unchanged", "native_redo_is_observed_entry")):
        return result
    part = Part({"event_ref": original.request.part_id, "event_path": [int(i) for i in path.split(".")]}, project)
    try:
        observed = read_event_payload(session, part)["payload"]["events"]
    except BridgeError:
        return result
    by_id = {row.get("event_id"): row for row in observed}
    if len(by_id) == len(observed) and all(
        key not in by_id if fields is None else key in by_id and
        all(type(by_id[key].get(field)) is int and by_id[key][field] == value for field, value in fields.items())
        for key, fields in expected.items()
    ):
        result.update(status="applied", restoration_verified=True)
    return result
