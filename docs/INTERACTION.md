# Multi-Channel Mixdown & Large-Project Interaction

This guide covers multi-channel stem export (`audio_export_render`) and how Cubase MCP minimizes UI blocking during heavy read/write workloads on large projects.

---

## Multi-Channel Stem Mixdown (`audio_export_render`)

`audio_export_render` exports individual channels, selections, or buses directly through Cubase's native channel export path—deduplicating channels and rendering sequentially without mutating track mute/solo states or clicking export dialog checkboxes.

```python
# Export named channels over an explicit musical range
audio_export_render(action="mixdown_start", channels=["Kick", "Snare"], start="1:1", end="9:1")

# Export tracks currently selected in the Cubase Project window
audio_export_render(action="mixdown_start", channels="selected", file_stem="Selection")

# Export all eligible channels (note: buses/outputs include downstream sums)
audio_export_render(action="mixdown_start", channels="all", file_stem="All")
```

### Channel Resolution & Job Lifecycle
- `channels` accepts track/channel names, track IDs, mixer channel IDs, `"selected"`, or `"all"`. To bounce a single bus, pass `channel="Drum Bus"`.
- Multiple MIDI tracks routed to the same instrument output are consolidated into that output channel. Existing mute, solo, and routing states are respected.
- Inspect `results`, `completed_count`, `verified_count`, and `target_paths`. When an export job runs asynchronously, poll using `mixdown_poll` with the returned `job_id`. If interrupted, verify completed files first and resume using `remaining_args`.
- If a modal dialog, project switch, or ambiguous receipt occurs, check live host state before starting another render. Always audition exported files when audio fidelity matters.

---

## Large-Project Responsiveness & Benchmarking

Cubase MCP separates **tool round-trip duration**, **Cubase UI/mouse stall time**, and **synchronous host rendering time** so interactive editing remains predictable as project size grows.

### Recommended Controlled Benchmark Protocol

| Step | What to Measure |
| --- | --- |
| Build a ~50-track project with folders, 4 MIDI parts, and 32 audio events; save a second copy with ~1,200 audio events using identical plugins, audio buffer size, and playback state | Isolate the impact of unrelated event count on latency and UI responsiveness |
| Run initial plugin load, preset switch on the same instance, read-by-ID, and read-by-name (repeat 3x) | Separate cold vs. warm runs; log elapsed time, longest UI freeze, plugin name, and foreground/background state |
| Modify an unrelated audio track's events and re-read overview/arrangement | Confirm counts, positions, and event mutes refresh cleanly; verify disambiguation when track names or selections change |
| Batch-duplicate 128 audio events and import a short WAV | Verify counts, mutes, track membership, bounds, and undo/redo integrity; read back before retrying on unknown outcomes |

> Record timings with a consistent clock (marking visual estimates explicitly), keep only one writing MCP client connected, and never attach private projects, audio, or raw logs to public issues.

---

## Implementation Entry Points

- **Scoped Track Tree** ([`native/src/project-track-tree.inc`](../native/src/project-track-tree.inc)): Traverses real indices and identities while skipping unrelated event names/types during parent lookup; never reuses stale cross-request pointers or selections.
- **Audio Batching & Arrangement Readback** ([`cubase_mcp/adapters/audio_event_ops.py`](../cubase_mcp/adapters/audio_event_ops.py), [`cubase_mcp/core/arrangement.py`](../cubase_mcp/core/arrangement.py), [`native/tests/audio_copy.cpp`](../native/tests/audio_copy.cpp)): Minimizes redundant traversal during batched copies and scoped reads.
- **Plugin Parameter Handling** ([`cubase_mcp/adapters/plugin_ops.py`](../cubase_mcp/adapters/plugin_ops.py)): Reduces redundant queries for known `plugin_id` targets while refreshing live parameter pages for name-based writes.
- **Mixdown Channel Resolution** ([`cubase_mcp/adapters/mixdown_channels.py`](../cubase_mcp/adapters/mixdown_channels.py), [`tests/test_d93_channels.py`](../tests/test_d93_channels.py)): Handles duplicate names, channel deduplication, mid-job interrupts, and selection changes.

See also [Large-Project Pagination](PAGING.md) and [Verification Matrix & Benchmarks](VALIDATION.md).
