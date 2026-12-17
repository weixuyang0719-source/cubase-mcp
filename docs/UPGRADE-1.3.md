# Release Notes & Upgrade Guide (v1.3.x)

---

## Native Bridge Build IDs

| Version | Native Bridge `build_id` | Target Cubase Build |
| --- | --- | --- |
| `v1.3.1` *(current)* | `580fc50bdfcf5aca` | Cubase Pro `15.0.30.287` (Win x64) |
| `v1.3.0` | `186d9d44222d88f8` | Cubase Pro `15.0.30.287` (Win x64) |
| `v1.2.0` | `689a4d1f3a9c95d3` | Cubase Pro `15.0.30.287` (Win x64) |

---

## What's New on `main` (Post-1.3.1)

- **Track-Free `init` Synth Patching**: Start Serum 2, Vital, Phase Plant, Spire, or NEXUS patches directly from a fresh isolated plugin instance via `synth_patch` + [PatchDesk](../extensions/synth-host/README.md) without opening Cubase or creating a track, and compare variants via `audition(against="init")`. No native Cubase bridge rebuild is required for this feature. See [docs/SYNTH.md](SYNTH.md).

---

## v1.3.1 Highlights

Retains all **81 `full` tools** while improving ergonomics, token efficiency, and parameter accuracy:

- **Compact MIDI & Batch Receipts**: `midi_add_notes`, `midi_add_controls`, `midi_add_lane_points`, and `cubase_batch` accept `receipt="ids"` or `"summary"` to dramatically reduce response payload size while keeping `${step.added...}` references intact for downstream batch steps.
- **FX Return Track Colors & Unified Pan**: `track_organize` directly sets (`action="set_color"`) and reads (`action="read_color"`) palette indices on FX return tracks (requires rebuilding the `v1.3.1` native bridge `580fc50bdfcf5aca`). `mixer_read` and `mixer_edit` now share a unified `pan` field (`0.0..1.0`).
- **Serum 2.0.20 Envelope Units & Multipliers**: Support for panel-unit envelope previews/edits (`"-19 dB"` on ENV 1 Sustain, `{"display": "14%"}` on ENV 2–4 Sustain) and unambiguous absolute `display` (`"0.65 X"`) vs. relative `factor` (`2`) multiplier edits.
- **Improved First-Run & Musical Ergonomics**: Idle-Hub blank project bootstrap fallback, 1-indexed `send_number` (`1..8`) automation, `sci:` pitch notation, musical `duration` strings (`"1/8T"`, `"1 bar"`), and explicit in-place `project_save(mode="save")`.

See [docs/STDIO-CLIENT.md](STDIO-CLIENT.md) and [docs/SYNTH.md](SYNTH.md) for usage examples.

---

## v1.3.0 Highlights

Expanded the `full` profile from 79 to **81 tools** with two major synthesis workflows plus safer concurrency:

- **`synth_patch`**: Structured preset inspection, planning, partial editing, diffing, isolated VST3 reload verification, and loudness-matched A/B auditioning for Serum 2, Vital, Phase Plant, Spire, and NEXUS. See [docs/SYNTH.md](SYNTH.md).
- **`kontakt_rack`**: Multi-rack inspection, slot/snapshot/multi loading, control discovery, and internal MIDI routing for **Kontakt 8** (see below).
- **Target Identity Guards & Drag Yielding**: `plugin_remove` accepts `expected_plugin_id` (`plugin_target_identity_v1` native capability) to prevent mutating a replaced plugin slot. The native bridge yields gracefully during interactive mouse drags and accelerates large audio event detail reads (`audio_geometry_detail_v1`, `track_row_views_v1`).
- **A/B Loudness-Matched Phrase Capture**: Added loudness-matched `pin` / `pair` comparisons to the optional [Cubase Listen](../extensions/codex-listen/README.md) extension (disabled by default).

---

## Using `kontakt_rack` (Kontakt 8)

Select an instrument track running Kontakt 8 (or pass explicit track IDs):

```json
{"action": "inspect", "track": "@selected", "param_limit": 16}
```

```json
{"action": "controls", "track": "@selected", "read_state": true, "param_limit": 16}
```

- Slots are 1-indexed (or addressed by unique full name).
- Use `load_slot`, `load_snapshot`, and `load_multi` for instruments, snapshots, and full multi-racks respectively, and `set_routing` to update multiple `routes` on a rack. Modifying Kontakt's internal MIDI receive/output keeps Cubase track channel settings untouched by default.
- Optional panel inspection (`read_panel=true`) relies on compatible Kontakt 8 Classic View, Windows PowerShell, and English Windows OCR (with Instrument Navigator visible when appending). System script policies, window layout, or missing OCR language packs can make panel inspection unavailable.
- Configure local library roots via explicit paths or `--sound-root`. Control hints from libraries and live host-published parameter values are labeled separately; unmapped libraries do not assume CC1 behavior.

---

## Upgrading & Rolling Back

### Upgrading from `v1.2.0` or `v1.3.0` to `v1.3.1`

1. **Back up** your MCP client config and keep your previous `native/build` directory for rollback.
2. **Update Python package**: Pull the latest commit and reinstall into your virtual environment (`pip install -c constraints-tested.txt .`), then disconnect and reconnect your MCP client so it loads the updated Python modules. (If you only use offline tools or preset file editing, you can stop here.)
3. **Rebuild & swap native bridge** (required for `v1.3.1` FX return colors and `v1.3.0` identity/paging capabilities):
   - Build locally following [native/README.md](../native/README.md) and confirm `native/build/build.json` reports `580fc50bdfcf5aca`.
   - Save work and exit Cubase/Nuendo cleanly.
   - Uninstall the previous bridge (`.\native\install.ps1 -Action Uninstall`) and install the new build (`.\native\install.ps1 -Action Install`) per [native/INSTALL.md](../native/INSTALL.md).
4. **Verify**: Launch Cubase, run `python scripts/connection.py --host` or call `cubase_status`, confirm `build_id == "580fc50bdfcf5aca"`, and test on a disposable project.

### Rolling Back

1. Save work and exit Cubase/Nuendo cleanly.
2. Run `.\native\install.ps1 -Action Uninstall` from an elevated 64-bit PowerShell.
3. Reinstall your backed-up native build via `.\native\install.ps1 -Action Install -BuildDir <previous_build_dir>` and restore your previous Python environment (e.g., `git checkout v1.3.0` or `25a3742` for `v1.2.0`). Your mailbox, templates, presets, and configs remain untouched.
