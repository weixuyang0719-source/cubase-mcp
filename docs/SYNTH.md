# Synth Patching & Preset Workflows (`synth_patch`)

The `synth_patch` tool lets MCP agents inspect, plan, edit, compare, initialize, audition, and apply synthesizer patches for **Serum 2**, **Vital**, **Phase Plant**, **Spire**, and **NEXUS**.

- **Pure-file workflows** (`inspect`, `plan`, `edit`, `compare`) run completely offline—no Cubase or VST host required.
- **Isolated VST3 workflows** (`init`, `reload_check`, `audition`, `display_query`, `editor`) run through the optional [Offline VST3 Synth Host](../extensions/synth-host/README.md) without opening Cubase.
- **Live track workflows** (`snapshot`, `apply`, `restore`, track `params`) operate directly on instrument tracks inside Cubase.

> This repository does not distribute third-party plugins, factory/commercial presets, wavetables, or sample libraries.

---

## Capability Matrix

| Goal | `synth_patch` Actions | Requirements |
| --- | --- | --- |
| Discover schemas & examples | `guide`, `capabilities` | Python MCP server only (describes implemented capabilities without probing local plugins) |
| Edit structured preset files | `inspect`, `plan`, `edit`, `compare` | Supported Serum 2, Vital, or Phase Plant preset files (`display_query` readback requires offline host) |
| Search wavetables / generate ARP MIDI | `search`, `preview`, `arp` | Local user-owned WAV roots or MIDI step specs |
| Init patches, reload verification, offline audition & native UI | `init`, `reload_check`, `audition`, `editor`, `editor_result`, file-mode `params` | [Offline Synth Host](../extensions/synth-host/README.md), locally licensed VST3 plugins, and referenced assets (`editor` opens a visible window) |
| Edit NEXUS internal layers, FX, routing, macros & ARP | `inspect`, `edit`, `wire` | `NexusGraph.exe` + supported NEXUS 5 UI; external Snap Heap chains use `wire` (`Wire.exe`) |
| Snapshot, apply & restore live Cubase tracks | `track`, `@selected`, `snapshot`, `apply`, `restore`, track `params` | Connected Cubase native bridge + target plugin loaded in the active project |

Run the offline unit suite for `synth_patch` at any time:

```powershell
python -B -m unittest discover -s tests -p test_synth_preview.py -v
```

---

## Starting a Patch from `init` (Track-Free)

With [`PatchDesk.exe`](../extensions/synth-host/README.md) configured, agents can bootstrap a new patch directly from a fresh, isolated plugin instance—no open Cubase project or track required, and existing tracks remain untouched.

```json
{
  "jobs": {
    "action": "edit",
    "plugin": "Serum 2",
    "source": "init",
    "edits": [
      {
        "op": "set",
        "target": "ENV 1",
        "params": {"Release": "85ms", "Sustain": "-19 dB"}
      }
    ]
  }
}
```

- When omitting `source` and `track`, `inspect`, `edit`, `params`, and `audition` accept `plugin` directly. Do not combine `source="init"` with `track`.
- To save a clean starting state, run `{"action": "init", "plugin": "Vital"}` (auto-generates an output path if `output` is omitted). Pass `results[0].output` as `source` for subsequent iterations—passing `init` again starts from a fresh plugin instance.
- Call `{"action": "guide", "plugin": "Phase Plant"}` to inspect per-synth `workflow.init` examples and `init_module` startup notes (e.g., blank Phase Plant requires a generator + output; Spire uses `parameters`; NEXUS defaults to Layer 1 ARP).
- Use `against="original"` or `against="init"` inside `audition` to compare edited variants against the starting state (`reload_check=true` adds reload verification). Only call `apply` with a target track when you are ready to commit into Cubase.

### Chaining `init` Edit + A/B Audition via `cubase_batch`

```json
{
  "steps": [
    {
      "id": "patch",
      "tool": "synth_patch",
      "args": {
        "jobs": {
          "action": "edit",
          "plugin": "Serum 2",
          "edits": [{"op": "set", "target": "ENV 1", "params": {"Release": "85ms"}}]
        }
      }
    },
    {
      "tool": "synth_patch",
      "args": {
        "jobs": {
          "action": "audition",
          "source": "${patch.results.0.output}",
          "against": "init",
          "bpm": 120,
          "notes": [{"pitch": 60, "position": 0, "length": 360, "velocity": 90}]
        }
      }
    }
  ]
}
```

---

## Partial File Editing & Diffing

`jobs` accepts a single job object or a list. Use local absolute paths and write to a new `output` filename. Inspect outcomes by `results[].index`; if one job in a list fails, earlier generated files remain valid—do not blindly re-submit the entire batch.

```json
{
  "jobs": [
    {"action": "guide", "plugin": "Vital"},
    {"action": "inspect", "source": "<before.vital>", "fields": ["env_times_ms", "active_fx"]},
    {
      "action": "edit",
      "source": "<before.vital>",
      "output": "<after.vital>",
      "edits": [{"op": "set", "params": {"env_1_release": "85ms"}}],
      "fields": ["env_times_ms", "active_fx"]
    },
    {"action": "compare", "source": "<before.vital>", "against": "<after.vital>"}
  ]
}
```

- `file_roundtrip=true` confirms the output file re-parses cleanly and target fields match.
- Add `"reload": true` inside `edit` (or run standalone `reload_check`) to verify that the actual VST3 plugin accepts the edited state (`settings_match`, `readback_differences`, `readback_scope`). If the offline host is not configured, files still save cleanly (`plugin_verified: false`).
- Preview edits without writing to disk by replacing `"action": "edit"` with `"action": "plan"` (and omitting `output`). Pass the `revision` token from `inspect` to detect concurrent file changes.

### Per-Synth Notes

- **Serum 2**: Target modules explicitly, e.g. `{"op": "set", "target": "ENV 1", "params": {"Release": "85ms"}}`. Search local wavetables with `{"action": "search", "query": "Bell", "roots": ["<Tables folder>"]}` and assign via `{"op": "wave", "target": "WT A", "query": "Bell", "roots": ["<Tables folder>"]}` (embeds on unique match; pass `path` on collisions; `embed=false` references a plugin-resolvable `root`). `preview` scans raw WAV files only.
- **Phase Plant**: Supports `.vstpreset` and VST state ZIP archives. For legacy binary `.phaseplant` presets, load and export a supported state from the plugin first. Audition wavetable layers individually so other active layers do not mask missing external resources.
- **Spire**: Calibrated display labels/units apply to verified parameter mappings via `params`; unmapped controls remain accessible via `normalized` values with explicit readback verification.
- **NEXUS**: Accepts `.vstpreset` or supported NEXUS 5 user `.fxp` files, plus user-generated bank manifests (`rack_bank` + `rack_from`). Optional `@nexus` and `@iris` aliases are configured server-side via `CUBASE_MCP_NEXUS_BANK` and `CUBASE_MCP_IRIS_BANK` (no built-in libraries are shipped). `arp` outputs MIDI without auto-importing; `native=true` targets `.nap` files and `install_as` writes a new file into the user library.

---

## Serum 2.0.20 Envelope Display Units

```python
units = client.call(
    "synth_patch",
    jobs={"action": "capabilities", "plugin": "Serum 2", "options": "env_levels"},
)
plan = client.call(
    "synth_patch",
    jobs={
        "action": "plan",
        "source": str(my_serum_preset),
        "edits": [
            {"op": "set", "target": "ENV 1", "params": {"Sustain": "-19 dB", "Release": "85ms"}},
            {"op": "set", "target": "ENV 2", "params": {"Sustain": {"display": "14%"}}},
        ],
    },
)
```

- **ENV 1 Sustain** displays in dB (up to `0 dB`); **ENV 2–4 Sustain** display as panel percentages. All underlying preset values are stored in `0..1`.
- For backward compatibility, a bare string `"14%"` still maps to raw `0.14` (approximately `-34.2 dB` on ENV 1 or `2%` on ENV 2–4); use `{"display": "14%"}` for panel percentages. Passing a bare out-of-range number like `14` raises a range error during `plan` instead of silently dividing by 100.
- `estimated_display` in `plan` is an estimate. For authoritative plugin readback, run `action="reload_check"` with `display_query="Sustain"` and inspect `instance_display`. Vital 1.5.5 and Phase Plant 2.3.0 envelopes follow each synth's native units and bounds.

---

## Loudness-Matched Offline A/B Auditioning

Configure `CUBASE_MCP_SYNTH_HOST` on the MCP server process to point to your locally built `host.json` (see [extensions/synth-host/README.md](../extensions/synth-host/README.md)):

```json
{
  "jobs": {
    "action": "audition",
    "source": "<after.vital>",
    "against": "<before.vital>",
    "output": "<comparison.wav>",
    "bpm": 120,
    "notes": [{"pitch": 60, "start_tick": 0, "duration_ticks": 360, "velocity": 90}],
    "tail_seconds": 2,
    "match_loudness": true
  }
}
```

- Renders the reference (`against`) first, followed by the edited patch (`source`), returning `rendered.raw_peak`, `raw_lufs`, `gain_db`, `silent`, and `match_loudness`.
- Auditioning renders the standalone instrument's main stereo output at fixed BPM (`480 ticks/quarter`). It does not replay Cubase tempo maps, track automation, insert chains, full CC streams, or pitch bend. Free-running oscillators/LFOs can cause non-identical consecutive renders.

---

## Live Track Snapshot, Apply & Restore

Before modifying an instrument track in Cubase, capture a snapshot and preserve `before.path` and `instance.plugin_id`:

```json
{"jobs": {"action": "snapshot", "track": "@selected"}}
```

`apply`, `restore`, and track-mode `params` writes commit into the active Cubase project (pass a `track` list with `{i}` in output paths for batch snapshots). Restore the exact original instance with:

```json
{
  "jobs": {
    "action": "restore",
    "track": "<track_id>",
    "plugin_id": "<instance.plugin_id>",
    "source": "<before.path>"
  }
}
```

Snapshots cover the targeted plugin state only (not Cubase insert chains or host automation). If an unexpected modal dialog, instance replacement, or unknown write occurs, inspect live track state before retrying.
