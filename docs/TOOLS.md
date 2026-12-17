# MCP Tools, Resources & Prompts Reference

Cubase MCP exposes **Tools**, **Resources**, and **Prompts** over standard MCP stdio transport.

---

## Tool Profiles

All three profiles draw from the same underlying server; each tier is a strict superset of the previous tier:

| Profile | Tool Count | Description |
| --- | ---: | --- |
| `core` | 49 | Lean daily workflow surface (~35% smaller schema footprint for fast or smaller-context agents) |
| `full` *(default)* | 81 | Complete production toolset including synth patching, Kontakt 8, Note Expression, MIDI lanes, and SMF tools |
| `maintenance` | 84 | `full` plus in-process UI fallback & diagnostic tools (`cubase_ui`, `cubase_window_capture`, `cubase_command`) |

> Optional audio feedback tools (`audio_listen`) are **not** registered on the standard entrypoint; see [extensions/codex-listen/README.md](../extensions/codex-listen/README.md).

### Inspecting Exact Schemas Offline

- Pre-exported `full` profile snapshot (81 tools): [tools.full.json](tools.full.json)
- Query a single tool's live JSON schema without launching Cubase:
  ```powershell
  python scripts/catalog.py --profile full --tool automation_edit
  ```
- Export all schemas to a local JSON file:
  ```powershell
  python scripts/catalog.py --profile full --json tools.local.json
  ```

> **Note on `Read-Only` column**: Reflects MCP `ToolAnnotations.readOnlyHint`. It communicates intent to MCP clients and does not substitute for operational permission boundaries. Tools marked `—` perform writes or support mixed actions.

---

## Tools by Domain

### Project & Session (11)

| Tool | Starting Profile | Read-Only | Description |
| --- | --- | :---: | --- |
| `cubase_status` | `core` | Yes | Check bridge connection, PID, loaded `build_id`, capabilities, active project, and pending receipts |
| `cubase_launch` | `core` | — | Launch Cubase 15 or attach to an already running process |
| `project_create` | `core` | — | Create a project from a local blank template or idle Hub and configure initial BPM/tracks |
| `project_overview` | `core` | Yes | Summarize active project metadata, tracks, mixer channels, selection, and parts |
| `arrangement_read` | `core` | Yes | Paginated read of MIDI parts and audio events (distinguishes event mute from track mute) |
| `project_history` | `core` | Yes | Inspect Cubase undo state or look up durable write receipts by `request_id` |
| `project_save` | `core` | — | Save copy (default), save in-place (`mode="save"`), or create background Auto Save snapshots |
| `project_switch` | `core` | — | Open a `.cpr` project or switch focus between open projects |
| `project_close` | `full` | — | Close a target project with explicit handling of unsaved changes |
| `project_view_range` | `full` | — | Set visible timeline range and Lower Zone visibility |
| `undo_edit` | `core` | — | Undo supported edits in the active project |

### Transport, Tempo & Markers (5)

| Tool | Starting Profile | Read-Only | Description |
| --- | --- | :---: | --- |
| `transport_read` | `core` | Yes | Read playback state, playhead position, and cycle/locator range |
| `transport_control` | `core` | — | Start, stop, locate playhead, and configure cycle loop |
| `tempo_edit` | `core` | — | Read or edit tempo track events and curves |
| `time_signature_edit` | `core` | — | Read or edit time signature events |
| `markers_edit` | `core` | — | Create, update, or delete project markers |

### Tracks, Folders, Parts & Audio Events (16)

| Tool | Starting Profile | Read-Only | Description |
| --- | --- | :---: | --- |
| `tracks_create` | `core` | — | Batch-create MIDI, Instrument, Audio, Group, FX, or Folder tracks |
| `track_rename` | `core` | — | Rename a track by ID or unique name |
| `project_select` | `full` | — | Select tracks or arrangement objects |
| `tracks_delete` | `core` | — | Delete specified tracks |
| `tracks_group_to_folder` | `core` | — | Create a new folder track and move specified tracks into it |
| `track_organize` | `core` | — | Reorder tracks, set/read palette colors (including FX returns), manage folders and automation lane visibility |
| `track_preset` | `full` | — | Search, load, and verify multi-track presets and track creation jobs |
| `part_create` | `core` | — | Create a new MIDI part on a track |
| `part_edit` | `core` | — | Modify MIDI part bounds, name, mute, or properties |
| `parts_batch_move` | `full` | — | Batch-move multiple MIDI parts |
| `part_duplicate` | `full` | — | Duplicate a MIDI part with optional sub-tick controller preservation |
| `parts_glue` | `core` | — | Glue adjacent or selected MIDI parts |
| `parts_delete` | `core` | — | Delete specified MIDI parts |
| `audio_event_read` | `full` | Yes | Read detailed geometry, fades, and properties for audio events |
| `audio_event_edit` | `core` | — | Edit audio event bounds, gain, mute, fades, or batch-duplicate events |
| `audio_events_delete` | `full` | — | Delete audio events by event ID |

### MIDI Notes, Expression & Controllers (18)

| Tool | Starting Profile | Read-Only | Description |
| --- | --- | :---: | --- |
| `midi_read_notes` | `core` | Yes | Read notes from a MIDI part or active Key Editor selection |
| `midi_add_notes` | `core` | — | Batch-insert MIDI notes (supports `receipt="full" \| "ids" \| "summary"`) |
| `midi_compose` | `core` | — | Compose structured musical patterns, chords, and voice-led progressions |
| `midi_edit_notes` | `core` | — | Edit pitch, velocity, start, or duration of individual notes |
| `midi_transform_notes` | `core` | — | Apply group transformations (transpose, velocity scale, quantize, etc.) |
| `note_expression_read` | `full` | Yes | Read per-note Note Expression curves |
| `note_expression_edit` | `full` | — | Write or edit per-note Note Expression data |
| `midi_delete_events` | `core` | — | Delete MIDI notes or controller events |
| `midi_set_event_channels` | `full` | — | Reassign MIDI channels on targeted events |
| `midi_read_controls` | `full` | Yes | Read MIDI CC events from a part |
| `midi_add_controls` | `core` | — | Insert MIDI CC points or ramps |
| `midi_edit_controls` | `full` | — | Modify existing MIDI CC events |
| `midi_read_lanes` | `full` | Yes | Read pitch bend, aftertouch, and other non-CC MIDI lanes |
| `midi_add_lane_points` | `full` | — | Add points to non-CC MIDI lanes |
| `midi_edit_lane_points` | `full` | — | Edit values and timing of non-CC MIDI lane events |
| `expression_map` | `full` | — | Inspect or edit Expression Map attack compensation / pre-delay, or open setup |
| `midi_file_io` | `full` | — | Import/export MIDI files between disk and the active Cubase project |
| `smf_file_exchange` | `full` | — | Inspect, split, and merge Standard MIDI Files completely offline |

### Mixer, Routing & Automation (14)

| Tool | Starting Profile | Read-Only | Description |
| --- | --- | :---: | --- |
| `mixer_read` | `core` | Yes | Read mixer channel faders, `pan`, mute, solo, and status |
| `mixer_meters_read` | `core` | Yes | Sample live channel peaks and master LUFS / True Peak loudness |
| `mixer_edit` | `core` | — | Adjust volume, `pan`, mute, solo, and temporary audition states |
| `routing_read` | `core` | Yes | Inspect audio input, output, and send routing choices |
| `routing_set` | `core` | — | Assign audio input/output routing |
| `mixer_send_edit` | `full` | — | Configure FX send destinations, levels, pre/post fader, and enablement |
| `midi_routing_read` | `full` | Yes | Inspect MIDI input/output ports and channels across one or more tracks |
| `midi_routing_set` | `full` | — | Assign MIDI routing ports and channels |
| `sidechain_read` | `full` | Yes | Inspect sidechain inputs on supported plugins |
| `sidechain_connect` | `full` | — | Connect or toggle sidechain feeds |
| `channel_strip_read` | `core` | Yes | Read built-in Cubase Channel Strip slots (`0..5`) and parameters |
| `channel_strip_edit` | `full` | — | Edit Channel Strip modules and parameters |
| `automation_read` | `core` | Yes | Read channel, send (`send_number=1..8`), or plugin parameter automation curves |
| `automation_edit` | `core` | — | Create, clear, add, or modify automation points and curves |

### Plugins, Synth Patching & Kontakt 8 (10)

| Tool | Starting Profile | Read-Only | Description |
| --- | --- | :---: | --- |
| `plugins_search` | `core` | Yes | Search installed VST instruments and effects |
| `plugins_read_slots` | `core` | Yes | Inspect instrument and insert slots along with live instance IDs |
| `plugin_load` | `core` | — | Load a VST instrument or insert effect |
| `plugin_remove` | `full` | — | Remove a plugin with optional `expected_plugin_id` target guard |
| `plugin_slot_control` | `core` | — | Bypass, reorder, or manage plugin slots and slot presets |
| `plugin_parameters_read` | `core` | Yes | Read plugin parameters with native display text and normalized values |
| `plugin_parameters_set` | `core` | — | Set one or multiple plugin parameters by display string, multiplier, or normalized value |
| `instrument_preset_load` | `full` | — | Load supported instrument presets onto a track |
| `synth_patch` | `full` | — | Structured synth preset inspection, Init creation, editing, diffing, offline auditioning, and live apply ([Synth Guide](SYNTH.md)) |
| `kontakt_rack` | `full` | — | Inspect and control Kontakt 8 slots, snapshots, control mappings, and internal MIDI routing ([v1.3 Guide](UPGRADE-1.3.md)) |

### Media, Export & Batch Execution (7)

| Tool | Starting Profile | Read-Only | Description |
| --- | --- | :---: | --- |
| `media_search` | `full` | Yes | Search authorized local sample and sound library roots |
| `mediabay_cache_search` | `full` | Yes | Query the Cubase MediaBay cache |
| `media_preview` | `full` | — | Audition media files |
| `wav_export_verify` | `core` | Yes | Capture baselines and verify exported WAV RIFF/sample-rate/SHA integrity |
| `audio_import` | `core` | — | Import audio files onto project tracks |
| `audio_export_render` | `core` | — | Run single-bus or multi-channel mixdowns, poll jobs, or Render in Place ([Export Guide](INTERACTION.md)) |
| `cubase_batch` | `core` | — | Execute sequential multi-tool workflows with step references (`${step.field}`) and compact receipts |

### Maintenance Tools (`maintenance` Profile Only — 3)

| Tool | Starting Profile | Read-Only | Description |
| --- | --- | :---: | --- |
| `cubase_ui` | `maintenance` | — | Manage Cubase windows or perform explicit UI fallback actions |
| `cubase_window_capture` | `maintenance` | Yes | Capture a Cubase window screenshot for visual diagnostics |
| `cubase_command` | `maintenance` | — | Invoke supported Cubase menu/key commands |

---

## MCP Resources (8)

| Resource URI | Title | Description |
| --- | --- | --- |
| `cubase://status` | Cubase Bridge Status | Live connection, PID, `build_id`, capabilities, and active project |
| `cubase://project/overview` | Active Project Overview | Complete snapshot of tempo, meter, transport, tracks, mixer channels, inserts, parts, and selection |
| `cubase://project/mixer` | Active Project Mixer | Current mixer channel faders, pan, mute, solo, and automation states |
| `cubase://project/arrangement` | Active Project Arrangement | Paginated timeline of MIDI parts and audio events with musical positions |
| `cubase://part/{part}/notes` | MIDI Part Notes | Notes in a specific MIDI part (by ID or unique name) with `bar.beat.16th.tick` coordinates |
| `cubase://channel/{channel}/strip` | Channel Strip Inspector | Built-in Cubase Channel Strip slots (`0..5`) and key parameters for one mixer channel |
| `cubase://capabilities` | Loaded Bridge Capabilities | Live bridge `build_id`, active capability flags, and unlocked feature families |
| `cubase://guide/quickstart` | Cubase MCP Agent Quickstart | Concise workflow playbook for LLM clients (coordinates, `C3=60` pitch rule, safe editing loop) |

---

## MCP Prompts (6)

| Prompt Name | Title | Purpose |
| --- | --- | --- |
| `compose_midi_part` | Compose MIDI Part | Inspect the project, create/select a MIDI part, write expressive notes + CC, and verify readback |
| `arrange_chord_progression` | Arrange Multi-Track Progression | Compose a coordinated multi-track arrangement (chords, bass, arp/pad, drums) using `midi_compose` |
| `inspect_and_revise` | Inspect & Revise Existing Part | Audit an existing MIDI part, fix wrong notes or timing, delete clutter, and refine dynamics |
| `mix_and_automate` | Mix, Route & Automate | Balance levels, insert plugins, configure FX sends/sidechains, and draw automation |
| `master_loudness_check` | Closed-Loop Loudness & Headroom Check | Sample live channel peaks and master LUFS/True Peak and iteratively adjust to target |
| `export_and_verify_master` | Headless Mixdown, WAV Verify & Safe Save | Run headless mixdown or Render in Place, verify WAV RIFF/SHA integrity, and save a backup |
