"""Bridge capability for unbounded MIDI requests (build 50).

Build 50 advertises the read-only operation `query_midi_requests_unbounded`: the native insert check of 32 events
is gone, inserts / note and family value edits / deletes take any number of items (bridge ceiling 1,048,576 items,
64 MiB wire), and `edit_linked_midi_event_times` with `policy=refuse_shared_contents` takes any number of CC rows
in one request (one host edit, one History entry). Older bridges keep the client's historical batch sizes.

Live d50: a list-taking read with ~4,000 values (inspect_midi_native_coordinates) crashed Cubase 15 with a native
stack-buffer overrun although its parser accepts kRequestItems. Until the native fix (build 52), an operation gets more
items per request than its historical batch only up to the size PROVEN live on build 50 (coordinator rule).
"""

from __future__ import annotations

UNBOUNDED_OP = "query_midi_requests_unbounded"
UNBOUNDED_ITEMS = 1 << 20          # native kRequestItems
UNBOUNDED_WIRE_BYTES = 32 << 20    # half the native 64 MiB wire ceiling
# Items per request proven live on build 50 (d50: 2,000-CC insert; 2,000-row CC move). Extend only from live evidence.
PROVEN_ITEMS = {
    "insert_into_existing_midi_part": 2000,
    "edit_linked_midi_event_times": 2000,
}


def unbounded(project: object) -> bool:
    """True when the bridge of this project advertises unbounded MIDI requests."""
    supports = getattr(project, "supports", None)
    try:
        return callable(supports) and supports(UNBOUNDED_OP) is True
    except Exception:  # noqa: BLE001 - a test double without capability data means "not advertised"
        return False


def batch_cap(project: object, legacy: int, op: str | None = None) -> int:
    """Items per request for `op`: its historical batch, raised to the live-proven size on an unbounded bridge."""
    if op is not None and op in PROVEN_ITEMS and unbounded(project):
        return max(legacy, PROVEN_ITEMS[op])
    return legacy


# ---- build 52.1 (9fb8660ef72a6f94; build 52 dc9046b7a318d2cb was superseded, never deployed): the d50 stack overrun is fixed (vector rows, stack-bound gate R1-R3) and the MIDI
# engine (read_midi_parts / edit_midi_part_events) has Part bounds, shared_copy, family value rows and no per-request
# row cap below the 2^20 ceiling. Build 51 advertised the same engine ops but still had `rows[64]` on the coordinate
# path and was never deployed: its ids are excluded by name. 10,000 is the size the build-52 contract test feeds to
# every list op (coordinates, engine rows, insert rows, plug-in ids).
BUILD51_IDS = frozenset({"3f9f9e66ab6b7ec1", "920c138d1c31efd8"})
ENGINE52_OPS = ("read_midi_parts", "edit_midi_part_events", "retain_midi_part_events", "undo_midi_part_events")
ENGINE_ROWS = 10_000
COORDINATE_VALUES = 10_000
LEGACY_COORDINATE_VALUES = 64     # build <= 51: never more (the d50 crash)


def engine52(project: object) -> bool:
    """Build 52 or later: the engine ops are advertised and the build is not one of the build-51 candidates."""
    supports = getattr(project, "supports", None)
    try:
        if not callable(supports) or not all(supports(op) is True for op in ENGINE52_OPS):
            return False
    except Exception:  # noqa: BLE001 - a double without capability data
        return False
    return getattr(project, "build_id", None) not in BUILD51_IDS


# ---- build 53 (aa607faa9cb895a2, d53 FIX-RESPONSE): read stretch around the engine edit (A1), coordinate fast path
# (A5), point ops on the dynamic wire (B7, 64 MiB / 2^20 items), gain/channel writers at plug-in speed (B6), tick
# point times (B8), stepped plug-in values (step_index / option_text), family inserts on the engine (A4). No new op
# names: the build is told apart from the earlier engine builds by id.
PRE53_ENGINE_IDS = BUILD51_IDS | frozenset({"dc9046b7a318d2cb", "9fb8660ef72a6f94"})


def engine53(project: object) -> bool:
    """Build 53 or later (engine ops advertised, not a build 51 / 52 / 52.1 id)."""
    return engine52(project) and getattr(project, "build_id", None) not in PRE53_ENGINE_IDS


def coordinate_chunk(project: object) -> int:
    """Values per inspect_midi_native_coordinates / inspect_project_native_coordinates query.
    Live d52 (build 52.1): the crash is fixed (4,000 values: complete reply, Cubase alive) but the query costs ~5.5 ms
    per value on the main thread (65 -> 0.36 s, 4,000 -> 22.1 s UI stall; native must_optimize). Lifting the chunk
    would freeze Cubase for > 10 s, so builds before 53 keep 64 values per query (~0.36 s each). Build 53 (A5):
    one verified query, then the qualified tempo map per value - the chunk is lifted."""
    return COORDINATE_VALUES if engine53(project) else LEGACY_COORDINATE_VALUES

