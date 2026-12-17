# Architecture & Design

**Cubase MCP** separates high-level agent orchestration from low-level Cubase host interaction across a typed Python MCP server, a local file-backed IPC mailbox, and an in-process C++ native bridge.

```text
MCP Client (Claude Desktop / Cursor / Codex / Claude Code)
   │  JSON-RPC 2.0 over stdio
   ▼
cubase_mcp/server.py           ← MCP Tools (81+3), Resources (8), Prompts (6), lean schemas
   │
   ▼
cubase_mcp/facade.py           ← Identity resolution, project guards, musical coordinates
   │
   ▼
cubase_mcp/core/ & adapters/   ← Domain planners (MIDI, mixer, automation, export, synths)
   │
   ▼
cubase_mcp/core/mailbox.py     ← Per-user local mailbox + SQLite durable write journal
   │  %LOCALAPPDATA%\Cubase MCP\cubase-internals
   ▼
CodexMultiBridge.dll (native/) ← In-process C++ bridge inside Cubase Pro 15.0.30.287
```

---

## End-to-End Request Lifecycle

Consider a real-world production task: *"Duplicate an existing piano MIDI part to the next section and preserve its sustain pedal (CC64)."* A subtle failure mode in DAW automation is copying the notes cleanly while dropping a sub-tick CC64 release point. Here is how Cubase MCP executes and verifies the request:

1. **Tool Contract (`cubase_mcp/server.py`)**: Declares the typed `part_duplicate` schema and MCP `ToolAnnotations`. The client supplies live `source_part` and `target_track` identifiers obtained from `arrangement_read`.
2. **Facade & Session Guard (`cubase_mcp/facade.py`)**: Resolves track/part names, IDs, musical positions, and explicit project identity. If the user switched projects in Cubase, a stale request tied to the previous project ID is rejected before mutation.
3. **Domain Planner (`cubase_mcp/core/part_duplicate.py`)**: Reads source notes and requested controller events, computes destination positions accounting for host coordinate round-trip mapping (avoiding lossy integer truncation on fractional ticks), and prepares the write plan.
4. **Local Mailbox & Native Bridge (`cubase_mcp/core/mailbox.py` → `native/`)**: Sends the structured request across the per-user local mailbox to `CodexMultiBridge.dll` inside the Cubase process. Reads and writes share host UI/message-loop time, with distinct latency profiles for short edits, large batches, and synchronous renders.
5. **Post-Write Verification**: Re-reads the target part to verify event counts, values, MIDI channels, and timing. If a part is created but controllers are only partially written, the response preserves traceable object IDs and receipts so the agent can inspect actual state rather than blindly retrying.

---

## Architectural Layers

| Layer | Key Entry Points | Responsibilities & Verification Focus |
| --- | --- | --- |
| **MCP Interface & Contracts** | [`cubase_mcp/server.py`](../cubase_mcp/server.py), [`cubase_mcp/lean_schema.py`](../cubase_mcp/lean_schema.py) | Schema compactness (`core` / `full` / `maintenance` profiles), MCP Resources & Prompts, `ToolAnnotations`, consistent single vs. batch readback |
| **Domain Logic & Musical State** | [`cubase_mcp/core/`](../cubase_mcp/core/), [`cubase_mcp/adapters/`](../cubase_mcp/adapters/) | Musical time & meter changes, duplicate track/group disambiguation, project-switch invalidation, automation ID stability, offline MIDI/synth codecs |
| **Native Bridge & Optional Sidecars** | [`native/`](../native/), [`extensions/synth-host/`](../extensions/synth-host/), [`extensions/codex-listen/`](../extensions/codex-listen/) | In-process host reads/writes, target-identity guards, UI drag yielding, multi-language/DPI compatibility, isolated VST3 auditioning & optional live bus capture |

---

## Key Engineering Principles

### 1. Explicit Musical Intent & Transparent Host Semantics
Tools expose concrete musical primitives—note timing, velocity, CC values, parameter targets, and object IDs—while leaving Cubase in charge of native grouping, undo history, and edit semantics. Composite batches report per-step outcomes clearly: some steps may commit while later steps fail or yield, and callers should not assume an entire multi-tool batch collapses into a single Cubase undo entry.

### 2. Identity-Verified Targeting (Names Are Not Unique)
Cubase projects frequently contain identically named tracks, FX channels, or buses. Multi-track presets ([`track_preset_ops.py`](../cubase_mcp/adapters/track_preset_ops.py)) separate searching, loading, and independent post-load inspection. Internal output restoration ([`preset_outputs.py`](../cubase_mcp/adapters/preset_outputs.py)) acts only when new instances and target identities are unambiguous; when two instances are loaded separately, stale routing menus may need `routing_read(prepare_choices=true)` before verification. MediaBay indexing, active location, and filters also affect search results.

### 3. Native Plugin Display Mapping vs. Normalized Values
A plugin's internal `0..1` normalized parameter does not map linearly to panel units—even two percentage knobs inside the same plugin can have different scales. Cubase MCP prioritizes native plugin-formatted display strings and independent readback whenever available. When a plugin does not publish units, enumerations, or display conversions, raw normalized values and boundary conditions are reported explicitly. Matching raw state bytes alone does not guarantee identical audio output.

### 4. Separation of Tool Latency and UI Responsiveness
Because the native bridge shares the Cubase process, end-to-end tool round-trip latency, main-thread UI stalls, and synchronous rendering time are tracked separately. When a read-only call encounters an open user modal dialog (such as *Save As*), the server reports a busy/modal state rather than dismissing the user's dialog. Real-time audio observation is isolated in an opt-in extension (`extensions/codex-listen`) so standard workflows incur zero audio-thread overhead.

---

## Related Guides

- [Tool, Resource & Prompt Reference](TOOLS.md)
- [Large-Project Pagination & Scoped Reads](PAGING.md)
- [Multi-Channel Mixdown & Large-Project Interaction](INTERACTION.md)
- [Native Bridge Build & Integrity Design](../native/README.md)
