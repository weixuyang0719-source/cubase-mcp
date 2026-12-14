"""Update explicit existing MIDI Notes through the scoped native transform."""

from __future__ import annotations

from collections.abc import Callable
from itertools import batched
import re
from typing import TYPE_CHECKING, Literal, NotRequired, Self, TypedDict

from pydantic import BaseModel, ConfigDict, Field, model_validator

from .contracts import ValueBatchRequests
from .mailbox import BridgeError, MailboxSession
from .midi_values import apply_value_batch, read_event_payload, retain_midi_batch
from .midi_caps import batch_cap

if TYPE_CHECKING:
    from .host import Part


_EVENT_ID = r"[1-9a-f][0-9a-f]{0,15}"


class NoteEdit(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True, json_schema_extra={
        "anyOf": [{"required": [field], "properties": {field: {"type": "integer"}}}
                  for field in ("pitch", "velocity")],
    })

    id: str = Field(pattern=f"^{_EVENT_ID}$", description="Note ID from read_midi_notes.")
    expected_pitch: int = Field(ge=0, le=127, description="Current note pitch from read_midi_notes.")
    expected_velocity: int = Field(ge=0, le=127, description="Current note velocity from read_midi_notes.")
    pitch: int | None = Field(default=None, ge=0, le=127, description="New MIDI note number.")
    velocity: int | None = Field(default=None, ge=1, le=127, description="New note-on velocity.")

    @model_validator(mode="after")
    def require_update(self) -> Self:
        if self.pitch is None and self.velocity is None:
            raise ValueError("Specify a new pitch or velocity for each note.")
        return self

    @property
    def before(self) -> tuple[int, int]:
        return self.expected_pitch, self.expected_velocity

    @property
    def after(self) -> tuple[int, int]:
        pitch = self.expected_pitch if self.pitch is None else self.pitch
        velocity = self.expected_velocity if self.velocity is None else self.velocity
        return pitch, velocity


class ChangedNote(TypedDict):
    id: str
    before_pitch: int
    before_velocity: int
    pitch: int
    velocity: int


class PendingNoteEdit(TypedDict):
    edit_request_id: str
    retain_request_id: str | None
    notes: list[ChangedNote]


class EditNotesResult(TypedDict):
    part_id: str
    changed: list[ChangedNote]
    unchanged_ids: list[str]
    operation_count: int
    batches: list[ValueBatchRequests]
    status: Literal["applied", "no_change", "incomplete"]
    error: NotRequired[str]
    failed_batch_outcome: NotRequired[str]
    request_id: NotRequired[str | None]
    pending_batch: NotRequired[PendingNoteEdit]


def _values(rows: object, pitch: str, velocity: str) -> dict[str, tuple[int, int]] | None:
    if not isinstance(rows, list):
        return None
    result = {}
    for row in rows:
        if not isinstance(row, dict):
            return None
        note_id, p, v = row.get("event_id"), row.get(pitch), row.get(velocity)
        if (not isinstance(note_id, str) or not re.fullmatch(_EVENT_ID, note_id) or note_id in result
                or type(p) is not int or not 0 <= p <= 127 or type(v) is not int or not 0 <= v <= 127):
            return None
        result[note_id] = (p, v)
    return result


def _read_values(session: MailboxSession, part: Part) -> dict[str, tuple[int, int]]:
    reply = read_event_payload(session, part, fast_kinds=("note",))
    events = reply["payload"]["events"]
    values = _values([row for row in events if row.get("kind") == 1], "note_pitch", "note_velocity_projection")
    if values is None or reply.get("note_count") != len(values):
        raise BridgeError("Cubase returned incomplete note IDs or values.", request_id=reply.get("id"))
    return values


def edit_note_values(session: MailboxSession, part: Part, edits: list[NoteEdit],
                     checkpoint: Callable[[], None] | None = None) -> EditNotesResult:
    """Keep exact value edits in groups supported by one native history entry each."""
    if not edits or len({edit.id for edit in edits}) != len(edits):
        raise ValueError("Provide at least one edit and use each note ID only once.")

    current = _read_values(session, part)
    for edit in edits:
        if current.get(edit.id) != edit.before:
            raise BridgeError(f"Note {edit.id} no longer matches the expected pitch and velocity. Refresh read_midi_notes.")

    # The scoped native command accepts one pair of deltas per history entry.
    groups: dict[tuple[int, int], list[NoteEdit]] = {}
    unchanged = []
    for edit in edits:
        if edit.after == edit.before:
            unchanged.append(edit.id)
        else:
            pitch, velocity = edit.after
            delta = (pitch - edit.expected_pitch, velocity - edit.expected_velocity)
            groups.setdefault(delta, []).append(edit)

    if groups:
        from . import midi_fast  # build 51: one edit_midi_part_events request (num/vel rows)
        todo = [e for g in groups.values() for e in g]
        fast = midi_fast.note_values(session, part, [(e.id, e.after[0], e.after[1], e.before) for e in todo], checkpoint)
        if fast is not None:
            fast["unchanged_ids"] = unchanged
            return fast  # type: ignore[return-value]
    changed: dict[str, ChangedNote] = {}
    result: EditNotesResult = {
        "part_id": part.id, "changed": [], "unchanged_ids": unchanged, "operation_count": 0, "batches": [],
        "status": "applied" if groups else "no_change",
    }
    for (transpose, velocity_delta), group in groups.items():
        for batch in batched(group, batch_cap(part.project, 64)):
            try:
                notes, requests = _edit_group(session, part, batch, transpose, velocity_delta, checkpoint)
            except BridgeError as exc:
                result.update(status="incomplete", error=str(exc), failed_batch_outcome=exc.outcome,
                              request_id=str(exc.request_id) if exc.request_id is not None else None)
                if exc.pending_batch is not None:
                    result["pending_batch"] = exc.pending_batch
                break
            changed.update((note["id"], note) for note in notes)
            result["batches"].append(requests)
            result["operation_count"] += 1
        if result["status"] == "incomplete":
            break
    result["changed"] = [changed[edit.id] for edit in edits if edit.id in changed]
    return result


def _edit_group(session: MailboxSession, part: Part, edits: tuple[NoteEdit, ...], transpose: int,
                velocity_delta: int, checkpoint: Callable[[], None] | None
                ) -> tuple[list[ChangedNote], ValueBatchRequests]:
    plan = {"kind": "note_values", "part_path": part.node["event_path"],
            "changes": [{"id": edit.id, "before": list(edit.before), "after": list(edit.after)}
                        for edit in edits]}
    reply = apply_value_batch(
        session, part, "transform_notes", f"transpose_semitones={transpose}:velocity_delta={velocity_delta}",
        plan, checkpoint,
    )
    request_id = reply["id"]

    notes = [ChangedNote(id=edit.id, before_pitch=edit.expected_pitch, before_velocity=edit.expected_velocity,
                         pitch=edit.after[0], velocity=edit.after[1]) for edit in edits]
    retain_request = retain_midi_batch(session, request_id, notes, "notes", part=part)
    return notes, {"edit_request_id": str(request_id), "retain_request_id": retain_request}
