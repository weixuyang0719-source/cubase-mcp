# Programmatic Stdio Client & Workflow Recipes

Standard MCP clients (Claude Desktop, Cursor, Codex, Claude Code) keep a persistent stdio connection automatically. When writing standalone Python automation or reproducible integration scripts, use [`scripts/client.py`](../scripts/client.py) to reuse a single `full`-profile MCP handshake across multiple calls.

---

## Exporting Contracts Offline

Inspect the live registered tool schemas and server instructions without starting Cubase:

```powershell
python -B scripts/client.py list --export "$env:TEMP\cubase-contract"
```

This writes `tools.json` (keyed by tool name, e.g., `tools["midi_add_notes"]["inputSchema"]`) and `instructions.txt` (raw MCP handshake instructions with a brief usage header).

---

## Persistent Python Client

Specify the bridge mailbox via `--mailbox`, the `Client(mailbox=...)` constructor, or `CUBASE_BRIDGE_ROOT` (explicit arguments take precedence):

```python
from scripts.client import Client

with Client() as client:
    status = client.call("cubase_status")
    if status.get("active_project"):
        print(client.call("project_overview", identity_only=True))
```

For quick one-off calls in a single script, you can also use `from scripts.client import call`. Keep multi-step workflows inside the same `with Client(...) as client:` block so the MCP handshake is not repeated on every step. If you copy `client.py` outside the repo, point it to a trusted source checkout via `CUBASE_MCP_SOURCE` or `--source`, or run against an installed `cubase-mcp` package.

---

## Running JSON Job Files & Timing Logs

Execute a single JSON request or an ordered array of requests from a file (or pass `-` to read UTF-8 from stdin; UTF-8 BOM is tolerated):

```powershell
python -B scripts/client.py jobs.json
```

```json
[
  {"tool": "cubase_status", "args": {}},
  {"tool": "project_create", "args": {"list_templates": true}}
]
```

> Use forward slashes for Windows paths in JSON, or generate JSON via Python so paths are escaped properly.

- Array jobs execute sequentially and halt on tool errors or uncertain writes without re-submitting prior steps.
- For server-side step referencing (`${step_id.field}`) or dependency handling, use the `cubase_batch` tool instead.
- Logging is **off by default**. Enable local JSONL logging via `--log`, `Client(log=...)`, or `CUBASE_MCP_LOG`. Entries include `startup_ms` (process startup + MCP handshake) and per-call `elapsed_ms` (round-trip time, not UI stall duration). Keep log files local—they contain full arguments, responses, and file paths.

---

## Musical Input Conventions

The snippets below assume an active `with Client(...) as client:` session, a MIDI track named `Keys`, and an FX send configured on slot 3 of channel `Room Dry`.

### Musical Time, Pitch & Duration

```python
client.call("midi_add_notes", track="Keys", notes=[
    {"start": "2:5", "pitch": "sci:D4", "duration": "1/8", "velocity": 80},
    {"start": "2:6", "pitch": "sci:F4", "duration": "1/8", "velocity": 68},
])
```

- **Pitch notation**: Bare note names follow Cubase convention (`C3 = MIDI 60`). Prefix with `sci:` for Scientific Pitch Notation (`sci:C4 = MIDI 60`, so `sci:D4` and Cubase `D3` both resolve to MIDI `62`).
- **Musical positions & durations**: `start: "2:5"` addresses bar 2, beat 5 (e.g., in 6/8). `duration` supports musical strings such as `"1/8"`, `"1/8T"`, or `"1 bar"` for both insertion and edits. Legacy `duration_beats` (quarter-note units) and `duration_ticks` (raw ticks) remain supported.

### Send Automation (`send_number` 1–8)

```python
client.call(
    "automation_edit",
    channel="Room Dry",
    send_number=3,
    action="add_points",
    points=[{"position": "2:1", "db": -26}, {"position": "3:1", "db": -8}],
)
lane = client.call("automation_read", channel="Room Dry", send_number=3)
```

`send_number` is 1-indexed (`1..8`), matching Cubase MixConsole. Legacy `send2_level` remains supported; passing conflicting send identifiers raises a pre-write validation error. Pass `detail=True` to `automation_read`, `automation_edit`, or `project_create` when raw diagnostic fields are needed.

### Project Saving Modes

- **Default (`save_copy`)**: Saves a copy to a new path without overwriting the active working `.cpr`.
- **In-place save (`mode="save"`)**: Confirm the active project ID via `cubase_status`, then call:
  ```python
  client.call("project_save", mode="save", project_id=project_id)
  ```
- Legacy `headless_save` remains compatible.

---

## Compact Batch Receipts (`receipt`)

`midi_add_notes`, `midi_add_controls`, `midi_add_lane_points`, and `cubase_batch` accept a `receipt` parameter to keep LLM context compact on large writes:

| `receipt` Value | Returned Payload |
| --- | --- |
| `"full"` *(default)* | Full list of written event objects |
| `"ids"` | `added_count` and ordered `added_ids`, plus request metadata and any exception `event_details` |
| `"summary"` | Counts, request metadata, and exception `event_details` only |

Even when a batch uses `receipt="ids"` or `"summary"`, subsequent steps inside `cubase_batch` can still reference the complete `${step.added...}` objects:

```python
client.call("cubase_batch", receipt="ids", steps=[
    {
        "id": "m",
        "tool": "midi_add_notes",
        "args": {
            "track": "Keys",
            "notes": [{"start": "1:1", "pitch": 60, "duration": "1/4", "velocity": 78}],
        },
    },
    {
        "tool": "midi_edit_notes",
        "args": {
            "part": "${m.part_id}",
            "edits": [{"id": "${m.added.0.id}", "velocity": 82}],
        },
    },
])
```

- Individual steps can override the batch receipt via `args.receipt`.
- Partial completions, unknown outcomes, pending receipts, or missing/duplicate event IDs automatically fall back to full details so diagnostic information is never lost.

---

## Pan, FX Return Colors & Parameter Multipliers

- **Unified Pan (`0.0–1.0`)**: Both `mixer_read(channel="Dry", fields=["pan"])` and `mixer_edit(edits=[{"channel": "Dry", "pan": 0.38}])` share the `0.0..1.0` scale (`0.5` = center). `pan_normalized` is accepted as an alias; passing conflicting values for both raises an error.
- **FX Return Colors**: `track_organize(action="set_color", track=fx_track_id, palette_index=12)` directly colors FX return tracks (pass the track ID when names collide; `palette_index` must exist in the project palette). Read assigned indices with `track_organize(action="read_color", tracks=[fx_track_id, folder_id])` (`null` indicates no explicitly assigned index; folder inheritance and final visual rendering are governed by Cubase).
- **Multiplier Display vs. Relative Factor**: For plugin parameters formatted as multipliers (e.g., `"0.65 X"`):
  - `{"parameter_id": "BassMult", "display": "0.65 X"}` sets the **absolute** displayed value to `0.65 X`.
  - `{"parameter_id": "BassMult", "factor": 2}` **multiplies** the current value by 2 (e.g., `0.65 X` → `1.30 X`).
  - Time and frequency parameters still accept relative string syntax such as `"2x"`. When display conversion is unavailable on a read-only automation path, pass `normalized` directly.
