"""Public tool results. Native diagnostic fields stay inside the host adapter."""

from typing import Literal, NotRequired, TypedDict

from .music import MusicalPosition, Tick


class ProjectIdentity(TypedDict):
    name: str | None
    id: str


class ProjectDocument(TypedDict):
    project_id: str
    status: Literal["saved", "unsaved"]
    path: str | None


class TrackSummary(ProjectIdentity):
    kind: str | None
    selected: bool | None
    parent_track_id: NotRequired[str]


class PartSummary(ProjectIdentity):
    track_id: str


class AudioItemSummary(PartSummary):
    kind: Literal["audio_event", "audio_part"]


class MeterChange(TypedDict):
    bar: int
    numerator: int
    denominator: int


class GridSummary(TypedDict):
    ticks_per_quarter: int
    meter_changes: list[MeterChange]


class ProjectContext(TypedDict):
    project: ProjectIdentity
    tracks: NotRequired[list[TrackSummary]]
    parts: NotRequired[list[PartSummary]]
    audio_items: NotRequired[list[AudioItemSummary]]
    audio_inventory_scope: NotRequired[Literal["direct_track_children"]]
    selected_part_ids: NotRequired[list[str] | None]
    track_tree_complete: NotRequired[bool]
    grid: NotRequired[GridSummary | None]


class NoteIdentity(TypedDict):
    id: str
    pitch: int
    velocity: int
    channel: int


class ExistingNote(NoteIdentity):
    start_tick: int | float
    duration_ticks: int | float
    project_start_tick: NotRequired[int | float]
    project_end_tick: NotRequired[int | float]


class PartBounds(TypedDict):
    project_start_tick: int | float
    project_end_tick: int | float
    content_origin_tick: int | float | None


class MidiPartRead(TypedDict):
    part_id: str
    part_name: str | None
    complete: Literal[True]
    timing_unit: Literal["part_local_native_tick"]
    part_bounds: NotRequired[PartBounds]
    selection_scope: NotRequired[Literal["editor_selection"]]


class NotesInPart(MidiPartRead):
    notes: list[ExistingNote]
    note_count: int


class ExistingControl(TypedDict):
    id: str
    controller: int
    value: int
    channel: int
    start_tick: Tick
    project_tick: NotRequired[Tick]
    shape: NotRequired[Literal["linear", "bezier_parameters", "hold"]]


class ControlsInPart(MidiPartRead):
    controls: list[ExistingControl]
    control_count: int


class AddedNote(NoteIdentity):
    start: MusicalPosition
    duration_ticks: Tick


class AwaitingFinalization(TypedDict):
    insert_request_id: str
    retain_request_id: str | None
    notes: list[AddedNote]


class NoteBatchRequests(TypedDict):
    insert_request_id: str
    retain_request_id: str


class ValueBatchRequests(TypedDict):
    edit_request_id: str
    retain_request_id: str


class AddNotesResult(TypedDict):
    part_id: str
    added: list[AddedNote]
    operation_count: int
    batches: list[NoteBatchRequests]
    status: Literal["applied", "incomplete"]
    error: NotRequired[str]
    failed_batch_outcome: NotRequired[Literal["not_submitted", "restored", "unknown", "applied_pending"]]
    request_id: NotRequired[str | None]
    pending_batch: NotRequired[AwaitingFinalization]


class MidiRequestStatus(TypedDict):
    request_id: str
    status: Literal["not_published", "refused", "applied", "finalized", "unknown"]
    operation: NotRequired[Literal["add_midi_notes", "edit_midi_notes", "edit_midi_controls",
                                   "midi_set_event_channels", "finalize_midi_edit"]]
    mutation_request_id: NotRequired[str]
