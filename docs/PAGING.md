# Large-Project Pagination & Scoped Reads

For projects containing hundreds or thousands of audio events and MIDI parts, `arrangement_read` and `audio_event_read` use scoped, paginated native reads to keep MCP responses compact and avoid blocking the Cubase UI thread.

---

## Verifying Bridge Capabilities

After building and installing the native bridge and upgrading the Python package, restart Cubase and reconnect your MCP client (active stdio processes retain previously imported Python modules).

1. Call `cubase_status` and confirm `build_id` matches your local `native/build/build.json`.
2. Inspect `arrangement_read` via `python scripts/catalog.py --tool arrangement_read` (`limit` defaults to `32`, minimum `1`, with no legacy `128` hard ceiling).
3. Check the reported native bridge capability flags:
   - `audio_geometry_page_v1`: Enables batched, paginated audio geometry reads.
   - `audio_geometry_detail_v1`: Enables scoped multi-event detail reads reusing validated paths within a batch.
   - `track_row_views_v1`: Enables lightweight read-only track row traversal.

Older native bridges automatically fall back to compatible read paths; ensure both the Python server and the native DLL are updated together to benefit from scoped reads.

---

## Paginating `arrangement_read`

The Python facade examples below map 1:1 to `arrangement_read` MCP tool arguments:

```python
studio.arrangement_read(limit=1)
studio.arrangement_read(offset=0, limit=128)
studio.arrangement_read(offset=128, limit=128)
studio.arrangement_read(tracks=["Drums"], limit=257)
```

Use `next_offset` from each response to iterate through subsequent pages without overflowing client display or context limits.

---

## Consistency & Concurrency Semantics

- **Deterministic Pagination**: When the project is idle, paginated traversal and full-range reads produce identical ordering, track assignment, start/end seconds, ticks, musical positions, and event mute states. (Note that object IDs regenerate across Cubase restarts; compare by object correspondence rather than raw ID strings.)
- **Event Mute vs. Track Mute**: Muting an audio event toggles `muted` on that event; muting or soloing a track leaves individual event `muted` flags unchanged.
- **Concurrent Edits**: Users may continue editing between paginated batches—each batch observes live host state independently. If an event is moved or inserted at the head of a page, stale positional selectors are rejected rather than silently binding to a different object. If end-bounds cannot be verified reliably, partial timing metadata is flagged so the caller can re-read the affected range.
- **Edit Geometry Integrity**: Operations that depend on neighbor/crossfade relationships (such as duplicating events, adjusting bounds, or undo) continue to run full neighbor checks.

---

## How Scoped Batched Reads Work

1. The Python client reuses the validated track row tree for the current request and groups up to **128 audio events per read-only bridge batch**.
2. Inside Cubase, the native bridge walks ordered paths using a shared parent iterator, performing two deep observations on each targeted event to verify parent track membership, event identity, edit history, and active project consistency.
3. Paginated summaries return only position and mute fields; detailed event reads (`audio_event_read`) validate gain, fades, and properties individually without substituting `0` for unavailable fields.

See also [Multi-Channel Mixdown & Interaction](INTERACTION.md), [Real-Time Audio Feedback](../extensions/codex-listen/README.md), and [Verification Matrix & Benchmarks](VALIDATION.md).
