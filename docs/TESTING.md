# Testing & Verification Guide

Cubase MCP includes a fast offline test suite that requires **no Cubase installation**, along with structured live-host verification scenarios for Windows x64 + Cubase Pro 15.0.30.287.

---

## 1. Offline Test Suite (No Cubase Required)

Run from the repository root inside your installed virtual environment:

```powershell
# Main Python test suite (347 tests)
python -B -m unittest discover -s tests -v

# Optional Cubase Listen extension suite (37 tests — synthetic audio & mock mailbox)
python -B -m unittest discover -s extensions/codex-listen/tests -v

# End-to-end stdio smoke scripts (temporary files only)
python scripts/catalog.py --profile full
python scripts/midi_roundtrip.py
python scripts/synth_roundtrip.py
```

These tests verify MCP registration (`core` / `full`), schema contracts, musical time math, MIDI/SMF pipelines, synth preset codecs, and error recovery without starting Cubase or loading plugins.

### Key Test Modules

| Test Module(s) | Coverage |
| --- | --- |
| `test_musical_time.py`, `test_note_units.py`, `test_units155.py` | Pitch notation (`C3=60` vs `sci:`), meter changes, carry boundaries, display precision vs. raw ticks, musical duration strings |
| `test_part_copy.py` | Sub-tick CC64 preservation, project switches before readback, unknown write outcomes |
| `test_tool_contracts.py`, `test_stdio_client.py`, `test_reports155.py` | Profile visibility, `cubase_batch` step references, compact `receipt` modes, stale routing menus |
| `test_mediabay.py` | Transient MediaBay busy states, stale result lists, multilingual paths, concurrent user dialogs |
| `test_d92_audio_batch.py`, `test_d99_audio_bounds.py`, `test_d99_facade_tree.py` | Large-arrangement readback, audio import, batch duplication, cross-project guards |
| `test_d93_channels.py` | Multi-channel stem mixdown, deduplication, selection semantics, job interrupts |
| `test_d94_interaction.py`, `test_arrangement_detail.py`, `test_instrument_slots.py` | Duplicate track names, dynamic parameter renames, 1,200-event pagination, slot toggles |
| `test_manual_capture.py`, `test_transport_handover.py` | User menu handover, manual transport relocation, partial batch completion |
| `test_preview_contracts.py`, `test_synth_preview.py`, `test_synth_init156.py`, `test_env155.py` | `synth_patch` partial edits, `init` workflows, envelope display units, plugin identity checks |
| `test_kontakt_d129.py`, `test_joint130.py` | Synthetic Kontakt 8 multi-rack/instrument files, slots, controls, and MIDI routing |

---

## 2. Live Cubase Pre-Flight Checklist

Before running live tests against **Cubase Pro 15.0.30.287 (Windows x64)**:

1. Verify `Cubase15.exe` via `python scripts/check_host.py`. If the SHA-256 does not match, stop and stay with offline tests.
2. Save and close personal projects; work inside a dedicated disposable test folder.
3. Start the MCP server with `--profile full`, call `cubase_status` to verify `connected: true` and your expected `build_id`, and call `project_overview` to confirm the active project is your test project.
4. If any write returns `result_unknown`, pending receipts, an unexpected modal dialog, or a project switch, stop writing and inspect live Cubase state before retrying.

<a name="midi-copy"></a>

---

## 3. Core Live Scenario: MIDI Part Duplication with Sub-Tick CC64

Create an empty **4/4, 120 BPM** project (bar 1 at project start, 480 ticks per quarter note). Run the following tool calls sequentially, substituting `<track>` and `<part>` with the IDs returned by `tracks_create` and `part_create`:

```text
tracks_create       {"tracks":[{"kind":"midi","name":"Test MIDI"}]}
part_create         {"track":"<track>","name":"Source","start":"2:1","end":"3:1"}
midi_add_notes      {"part":"<part>","notes":[{"pitch":"C3","start":"2:1","duration_ticks":240,"velocity":95},{"pitch":"E3","start":"2.1.3.0","duration_ticks":120,"velocity":79,"channel":2}]}
midi_add_controls   {"part":"<part>","controls":[{"controller":64,"value":127,"position":"2:1"},{"controller":64,"value":0,"position":"tick:2580.125"}]}
part_duplicate      {"source_part":"<part>","target_track":"<track>","name":"Copy","start":"3:1","include_controls":true}
```

Call `midi_read_notes` and `midi_read_controls` on both `<part>` and the duplicated copy, and inspect both parts in the Cubase Key Editor. Verify that the copy has an independent ID, the original part is untouched, and all four events match:

| Event | Source Tick | Duplicated Tick |
| --- | ---: | ---: |
| C3 · Channel 1 (dur 240, vel 95) | `1920` | `3840` |
| E3 · Channel 2 (dur 120, vel 79) | `2160` | `4080` |
| CC64 Sustain Down · Value `127` | `1920` | `3840` |
| CC64 Sustain Up · Value `0` | `2580.125` | `4500.125` |

> The Cubase grid UI may round fractional positions visually; verify fractional tick precision against the readback `project_tick`.

---

## 4. Additional Live Verification Scenarios

- **Modal Dialog Safety**: Open Cubase's native *Save As* dialog, then call read-only `project_overview`. Cubase MCP should report a busy/modal state without closing your dialog; cancel the dialog manually afterward.
- **Automation Lane Visibility**: Create two tracks with volume automation and test `track_organize` (`show_used_automation` and `collapse_automation`) across `scope` values `selection`, `tracks`, and `all`. Musical automation data should remain unchanged.
- **Duplicate Multi-Track Preset Loading**: Load two identical multi-track presets with `track_preset`, then inspect each returned `track_ids` / `channel_ids` set independently to confirm internal routing, inserts, and solo isolation.
- **Native Undo Verification**: Perform edits in a disposable project and step through Cubase's Undo/Redo history to verify how many host history steps are created and which objects revert.
- **v1.3 Feature Checks**: See [Release Notes & Upgrade Guide](UPGRADE-1.3.md) for compact `receipt`, FX return colors, Serum 2 envelope units, Kontakt 8 rack inspection, and [Multi-Channel Mixdown](INTERACTION.md) for stem export & large-project checks.

---

## 5. Submitting Clean Bug Reports

File one issue per problem using the [Bug Report Template](https://github.com/XDSK-Phase/cubase-mcp/issues/new?template=bug_report.md) (English or Chinese).

**Before posting, strip all sensitive or restricted data**: user paths, credentials, raw mailbox/SQLite logs, crash dumps, `.cpr` projects, commercial presets, and copyrighted audio. Include:
- Repository commit / version and native bridge `build_id`
- Windows version, exact `Cubase15.exe` version, Python version, MCP client, and `--profile`
- Minimal sanitized tool calls, `request_id`, expected vs. actual response, and actual Cubase state
- For latency reports: project scale, playback state, elapsed time, and longest UI stall (marking estimates clearly)
