# Cubase MCP

<p align="center">
  <strong>Model Context Protocol (MCP) server for Steinberg Cubase Pro 15 on Windows</strong>
</p>

<p align="center">
  <a href="https://modelcontextprotocol.io"><img src="https://img.shields.io/badge/MCP-stdio-2563eb.svg" alt="Model Context Protocol"></a>
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-0078d4.svg" alt="Platform: Windows x64">
  <img src="https://img.shields.io/badge/Cubase-Pro%2015.0.30.287-e11d48.svg" alt="Cubase Pro 15.0.30.287">
  <img src="https://img.shields.io/badge/Python-3.12%2B-3776ab.svg" alt="Python 3.12+">
  <img src="https://img.shields.io/badge/Tools-81%20MCP%20Tools-16a34a.svg" alt="81 MCP Tools">
  <a href="NOTICE.md"><img src="https://img.shields.io/badge/License-Source--Available%20(NOTICE.md)-475569.svg" alt="Source-Available"></a>
</p>

<p align="center">
  <strong>English</strong> · <a href="README.zh-CN.md">简体中文</a> · <a href="docs/TOOLS.md">Tool Reference</a> · <a href="docs/ARCHITECTURE.md">Architecture</a> · <a href="NOTICE.md">Legal Notice</a>
</p>

---

**Cubase MCP** connects MCP-compatible AI clients — including **Claude Desktop**, **Cursor**, **OpenAI Codex**, **Claude Code**, **Windsurf**, and custom stdio agents — directly to **Steinberg Cubase Pro 15** on Windows.

Instead of relying on brittle virtual MIDI wrappers or blind UI clicking, Cubase MCP combines a typed Python MCP stdio server with an in-process C++ native bridge (`CodexMultiBridge.dll`), exposing **81 structured tools**, **8 live MCP resources**, and **6 workflow prompts** for end-to-end music production: MIDI composition, arrangement, mixer & routing, automation, VST/Kontakt/synth patch editing, and verified multi-channel audio export.

> [!IMPORTANT]
> **Target Environment & Safety**
> - The in-process native bridge targets **Windows x64** and **Steinberg Cubase Pro 15.0.30 (`Cubase15.exe` file version `15.0.30.287`)** strictly verified by SHA-256 fingerprint (`scripts/check_host.py`).
> - It interoperates with Cubase via reverse-engineered, undocumented interfaces. Back up your projects and test on disposable projects first.
> - **No Cubase required for offline workflows:** schema inspection, Standard MIDI File (SMF) tools, structured synth preset editing, and the full Python unit test suite run completely offline.
> - Independent community project — not affiliated with or endorsed by Steinberg Media Technologies GmbH or Yamaha Corporation. Source-available only; see [NOTICE.md](NOTICE.md).

---

## Features

- **Full MCP Primitive Support**: Exposes **81 tools** (`core` 49 / `full` 81 / `maintenance` 84 profiles), **8 `cubase://` resources**, and **6 workflow prompts** with MCP `ToolAnnotations` (`readOnlyHint`, `destructiveHint`, `idempotentHint`).
- **MIDI & Arrangement Editing**: Create, edit, transform, duplicate, and glue MIDI parts with sub-tick precision; edit notes, CC, pitch bend, aftertouch, Note Expression, Expression Maps, tempo, time signatures, and markers using musical coordinates (`2:1`, `1/8T`, `sci:D4` or Cubase `C3=60`).
- **Mixer, Routing & Automation**: Control faders, pan, mute, solo, Channel Strip slots, audio/MIDI routing, FX sends (`1–8`), sidechains, live channel/LUFS metering, and point/curve automation.
- **Plugins, Synth Patching & Kontakt 8**: Search, load, reorder, and automate VST plugins; inspect, diff, edit, and audition presets for **Serum 2**, **Vital**, **Phase Plant**, **Spire**, and **NEXUS** (including track-free `init` patching); inspect and route **Kontakt 8** multi-racks, slots, and snapshots.
- **Headless Export & Write Safety**: Run multi-channel stem mixdowns and Render in Place with WAV integrity verification; protect sessions with project-ID pinning, target-identity checks, durable write recovery journals, and compact batch receipts (`receipt="ids"` / `"summary"`).
- **Optional Extensions (Off by Default)**:
  - **Offline VST3 Synth Host** (`extensions/synth-host`): Isolated VST3 reload verification, Init patch creation, and loudness-matched A/B audio auditioning without opening Cubase.
  - **Real-Time Audio Feedback** (`extensions/codex-listen`): Opt-in VST3 audio tap for capturing phrases and loudness-matched A/B comparisons from live Cubase buses.

---

## Architecture

```text
┌─────────────────────────────────────────────────────────────┐
│  MCP Client (Claude Desktop / Cursor / Codex / Claude Code) │
└──────────────────────────────┬──────────────────────────────┘
                               │ MCP over stdio (JSON-RPC)
┌──────────────────────────────▼──────────────────────────────┐
│  cubase-mcp (Python MCP Server)                             │
│  • 81 Tools (core / full / maintenance) · 8 Resources · 6 Prompts
│  • Facade, musical-time planner, identity & safety guards   │
│  • Offline MIDI / SMF & synth preset engines                │
└───────────┬──────────────────────────────────┬──────────────┘
            │ Local per-user mailbox           │ Optional sidecars (opt-in)
            │ (%LOCALAPPDATA%\Cubase MCP\...)  │
┌───────────▼────────────────────────┐  ┌──────▼──────────────────────────┐
│  Cubase Pro 15.0.30.287 (Win x64)  │  │  • synth-host (PatchDesk/Wire)  │
│  • CodexMultiBridge.dll (C++)      │  │  • codex-listen (CubaseListen)  │
│  • Scoped project/mixer/MIDI ops   │  └─────────────────────────────────┘
└────────────────────────────────────┘
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the full request lifecycle, thread-yielding design, and concurrency boundaries.

---

## Prerequisites

### Offline Workflows & MCP Server
- **OS**: Windows 10 / 11 (64-bit)
- **Python**: 64-bit Python **3.12+** (reference dependency lock tested on Python 3.14)

### Live Cubase Control (Native Bridge)
- **DAW**: Licensed **Steinberg Cubase Pro 15.0.30** (`Cubase15.exe` `15.0.30.287`)
- **Build Tools**: Visual Studio with **Desktop development with C++** (MSVC x64) and **Windows SDK**
- **Source-only repository**: No prebuilt binaries, DAW files, vendor SDKs, plugins, presets, or samples are distributed. You build the native bridge locally from source.

---

## Quick Start

### 1. Install the MCP Server

Clone the repository and install `cubase-mcp` into a virtual environment:

```powershell
git clone https://github.com/XDSK-Phase/cubase-mcp.git
cd cubase-mcp

py -3.14 -m venv .venv
$python = ".\.venv\Scripts\python.exe"
& $python -m pip install -c constraints-tested.txt .
```

> Using Python 3.12 or 3.13? You can install with `& $python -m pip install .` to resolve dependencies within the `pyproject.toml` version bounds.

### 2. Verify Offline (Optional — No Cubase Required)

Validate the stdio MCP contract, unit tests, and offline MIDI / synth preset pipelines before touching Cubase:

```powershell
& $python -B -m unittest discover -s tests -v
& $python scripts/catalog.py --profile full
& $python scripts/midi_roundtrip.py
& $python scripts/synth_roundtrip.py
```

- `catalog.py` starts a real stdio server in a temporary directory and runs `initialize` + `tools/list`.
- `midi_roundtrip.py` creates a multi-track Standard MIDI File with tempo changes and sustain pedals, inspects/splits/merges it through MCP tools, and verifies exact event readback.
- `synth_roundtrip.py` generates a temporary Vital preset, adjusts `env_1_release` to `85ms` via `synth_patch`, saves, and verifies round-trip readback.

### 3. Verify Cubase Build & Install the Native Bridge

Check that your installed `Cubase15.exe` matches the verified binary fingerprint:

```powershell
& $python scripts/check_host.py
# Or specify a custom install path:
# & $python scripts/check_host.py --exe "D:\Steinberg\Cubase 15\Cubase15.exe"
```

If the SHA-256 matches `15.0.30.287`:
1. Build the bridge in an **x64 Native Tools Command Prompt for Visual Studio** (see [native/README.md](native/README.md)):
   ```bat
   python native\build.py
   ```
2. Install the locally built DLL into Steinberg Shared Components (see [native/INSTALL.md](native/INSTALL.md) for pre-install checks and clean rollback):
   ```powershell
   # Standard user: create mailbox & run preflight check
   New-Item -ItemType Directory -Path "$env:LOCALAPPDATA\Cubase MCP\cubase-internals" -Force | Out-Null
   .\native\install.ps1 -Action Check

   # Elevated 64-bit PowerShell (with Cubase/Nuendo closed):
   .\native\install.ps1 -Action Install
   ```
3. Launch Cubase (staying at the Hub is fine) and verify connectivity:
   ```powershell
   & $python scripts/connection.py --host
   ```
   Confirm `connected: true`, `build_id` matches your `native/build/build.json` (`580fc50bdfcf5aca` for `v1.3.1`), and `pending_receipts: 0`.

> [!WARNING]
> If `check_host.py` reports an unmatched SHA-256, **do not bypass the check or install the bridge**. Stick to offline tools and open an issue with your Cubase build version.

---

## MCP Client Configuration

You can auto-generate a ready-to-paste config using your active virtual environment (prints to stdout only, never modifies your files):

```powershell
& $python scripts/config.py --format json   # Claude Desktop, Cursor, Windsurf, VS Code
& $python scripts/config.py --format toml   # OpenAI Codex
```

### Claude Desktop / Cursor / Windsurf / VS Code (`mcpServers` JSON)

Add the following to your client's MCP configuration file (e.g. `%APPDATA%\Claude\claude_desktop_config.json`, `.cursor/mcp.json`, or `.vscode/mcp.json`):

```json
{
  "mcpServers": {
    "cubase": {
      "command": "C:\\path\\to\\cubase-mcp\\.venv\\Scripts\\python.exe",
      "args": [
        "-I",
        "-m",
        "cubase_mcp",
        "--profile",
        "full",
        "--mailbox",
        "C:\\Users\\<you>\\AppData\\Local\\Cubase MCP\\cubase-internals"
      ]
    }
  }
}
```

### OpenAI Codex (`~/.codex/config.toml`)

```toml
[mcp_servers.cubase]
command = "C:\\path\\to\\cubase-mcp\\.venv\\Scripts\\python.exe"
args = ["-I", "-m", "cubase_mcp", "--profile", "full", "--mailbox", "C:\\Users\\<you>\\AppData\\Local\\Cubase MCP\\cubase-internals"]
startup_timeout_sec = 60
tool_timeout_sec = 300
```

### Claude Code

```powershell
claude mcp add cubase -- "C:\path\to\cubase-mcp\.venv\Scripts\python.exe" -I -m cubase_mcp --profile full
```

> Do not run two active MCP server instances against the same Cubase session simultaneously.

### CLI Options & Environment Variables

| Option / Variable | Default | Description |
| --- | --- | --- |
| `--profile` | `full` | Tool exposure tier: `core` (49 tools), `full` (81 tools), or `maintenance` (84 tools) |
| `--mailbox` / `CUBASE_BRIDGE_ROOT` | `%LOCALAPPDATA%\Cubase MCP\cubase-internals` | Local bridge mailbox directory (must match the Windows account running Cubase; avoid synced/network drives) |
| `--timeout` | `6.0` | Per-request timeout in seconds for native bridge responses |
| `--media-root` | *(none)* | Authorized local WAV sample folder (repeatable) |
| `--sound-root` / `CUBASE_MCP_SOUND_ROOTS` | Standard VST3 Presets | Additional preset/sound library roots for `media_search` and `instrument_preset_load` (repeatable) |
| `--state-dir` | Local default | Directory for the SQLite durable write recovery journal |
| `--project-id` | *(none)* | Pin host tools to a single verified project session ID from `project_overview` |
| `--project-output-root` | *(none)* | Authorized folder for `project_save` copies |
| `--cubase-exe` / `CUBASE_EXE_PATH` | Auto-discovered | Explicit path to `Cubase15.exe` for `cubase_launch` |
| `--background-only` | `false` | Disable window-opening operations (`plugin_load`, `audio_import`, legacy Save As) |
| `CUBASE_MCP_EMPTY_TEMPLATE` | `%LOCALAPPDATA%\Cubase MCP\templates\empty.cpr` | Blank `.cpr` template used by `project_create` |
| `CUBASE_MCP_SYNTH_HOST` | *(unset)* | Path to locally built `host.json` to enable offline VST3 auditioning & Init patching |

---

## MCP Surface Overview

### Tool Profiles

| Profile | Tools | Recommended Use |
| --- | ---: | --- |
| `core` | 49 | Context-efficient daily composition, mixing, plugins, automation, and export |
| `full` *(default)* | 81 | Complete production surface including synth patching, Kontakt 8, Note Expression, MIDI lanes, and SMF I/O |
| `maintenance` | 84 | Adds `cubase_ui`, `cubase_window_capture`, and `cubase_command` for UI fallbacks and diagnostics |

### Tool Categories

| Domain | Representative Tools | Count |
| --- | --- | ---: |
| **Project & Session** | `cubase_status`, `cubase_launch`, `project_create`, `project_overview`, `arrangement_read`, `project_save`, `project_switch`, `undo_edit` | 11 |
| **Transport & Tempo** | `transport_read`, `transport_control`, `tempo_edit`, `time_signature_edit`, `markers_edit` | 5 |
| **Tracks, Parts & Audio** | `tracks_create`, `track_organize`, `track_preset`, `part_create`, `part_duplicate`, `parts_glue`, `audio_event_read`, `audio_event_edit` | 16 |
| **MIDI & Expression** | `midi_read_notes`, `midi_add_notes`, `midi_compose`, `midi_transform_notes`, `midi_add_controls`, `note_expression_edit`, `expression_map`, `smf_file_exchange` | 18 |
| **Mixer, Routing & Automation** | `mixer_read`, `mixer_meters_read`, `mixer_edit`, `routing_set`, `mixer_send_edit`, `sidechain_connect`, `channel_strip_edit`, `automation_edit` | 14 |
| **Plugins, Synths & Kontakt** | `plugins_search`, `plugin_load`, `plugin_parameters_read`, `plugin_parameters_set`, `instrument_preset_load`, `synth_patch`, `kontakt_rack` | 10 |
| **Media, Export & Batch** | `media_search`, `mediabay_cache_search`, `audio_import`, `audio_export_render`, `wav_export_verify`, `cubase_batch` | 7 |
| **Maintenance (`maintenance` profile)** | `cubase_ui`, `cubase_window_capture`, `cubase_command` | 3 |

Inspect all 81 `full` schemas offline in [docs/tools.full.json](docs/tools.full.json) or read the categorized index in [docs/TOOLS.md](docs/TOOLS.md).

### MCP Resources (8)

| URI | Description |
| --- | --- |
| `cubase://status` | Bridge connection, PID, loaded `build_id`, capabilities, and active project |
| `cubase://project/overview` | Project snapshot: tempo, meter, transport, tracks, channels, inserts, and selection |
| `cubase://project/mixer` | Current mixer faders, pan, mute, solo, and automation states |
| `cubase://project/arrangement` | Paginated timeline of MIDI parts and audio events with musical positions |
| `cubase://part/{part}/notes` | Notes inside a specific MIDI part (by ID or unique name) |
| `cubase://channel/{channel}/strip` | Cubase Channel Strip slots (`0..5`) and key parameters for a channel |
| `cubase://capabilities` | Live bridge build ID and unlocked native capability flags |
| `cubase://guide/quickstart` | Agent workflow playbook (coordinates, `C3=60` pitch rule, safe editing loop) |

### MCP Prompts (6)

| Prompt | Workflow |
| --- | --- |
| `compose_midi_part` | Inspect project, create/select a MIDI part, write expressive notes + CC, verify readback |
| `arrange_chord_progression` | Arrange coordinated multi-track progressions (chords, bass, pad/arp, drums) via `midi_compose` |
| `inspect_and_revise` | Audit an existing MIDI part, fix pitches/timing, remove clutter, and refine dynamics |
| `mix_and_automate` | Balance channels, insert plugins, configure FX sends/sidechains, and write automation |
| `master_loudness_check` | Sample live channel peaks and master LUFS/True Peak and iterate toward a target profile |
| `export_and_verify_master` | Run headless mixdown or Render in Place, verify WAV RIFF/SHA integrity, and save a backup |

---

## Example Prompts

Once connected to your MCP client, try prompts like:

- *"Check `cubase_status`, create a new 90 BPM project named `FirstStudy`, add a MIDI track called `Piano`, and write a 4-bar chord progression with sustain pedal (CC64)."*
- *"Duplicate the `Piano` part from bar 2 to bar 6 including all CC64 sustain events, then read both parts back to verify nothing was dropped."*
- *"Automate Send 3 on channel `Room Dry` from `-26 dB` at bar 2:1 up to `-8 dB` at bar 3:1, and color the FX return track using palette index 12."*
- *"Start a new Serum 2 patch from Init, set ENV 1 Release to `85ms` and Sustain to `-19 dB`, save the preset, and render a loudness-matched A/B audition against Init."*
- *"Inspect the Kontakt 8 rack on the currently selected track, list all loaded slots and snapshots, and show its MIDI routing."*
- *"Export separate 24-bit WAV stems for `Kick` and `Snare` from bar 1:1 to bar 9:1 and verify the output files."*

---

## Optional Extensions

Both extensions are **disabled by default** and require you to build them locally using your own copy of the [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk):

- **[Offline VST3 Synth Host](extensions/synth-host/README.md)** (`PatchDesk.exe`, `Wire.exe`, `NexusGraph.exe`) — Enables isolated VST3 `init` patch creation, plugin reload verification, parameter display queries, and loudness-matched offline audio auditioning via `synth_patch` without running Cubase.
- **[Real-Time Audio Feedback — Cubase Listen](extensions/codex-listen/README.md)** (`CubaseListen.vst3`) — Opt-in VST3 audio tap and dedicated MCP entrypoint (`codex_listen.py`) for capturing live bus audio phrases and A/B loudness-matched comparisons.

---

## Documentation

| Guide | Contents |
| --- | --- |
| [docs/TOOLS.md](docs/TOOLS.md) | Complete index of all 84 tools, 8 resources, and 6 prompts |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Request lifecycle, three-layer design, and concurrency model |
| [docs/STDIO-CLIENT.md](docs/STDIO-CLIENT.md) | Programmatic Python stdio client (`scripts/client.py`), JSON batch jobs, musical input syntax, and compact receipts |
| [docs/SYNTH.md](docs/SYNTH.md) | Synth preset workflows (`synth_patch`) for Serum 2, Vital, Phase Plant, Spire, and NEXUS |
| [docs/PAGING.md](docs/PAGING.md) | Scoped pagination (`arrangement_read`) and bridge capability flags for large projects |
| [docs/INTERACTION.md](docs/INTERACTION.md) | Multi-channel stem mixdown and large-project UI responsiveness |
| [docs/TESTING.md](docs/TESTING.md) | Offline unit tests, live verification scenarios, and sanitized issue reporting |
| [docs/UPGRADE-1.3.md](docs/UPGRADE-1.3.md) | v1.3.x release notes, Kontakt 8 guide, and upgrade/rollback procedures |
| [docs/VALIDATION.md](docs/VALIDATION.md) | Verification matrix and reference latency benchmarks |
| [native/README.md](native/README.md) | Building and verifying the Windows x64 native bridge (`CodexMultiBridge.dll`) |
| [native/INSTALL.md](native/INSTALL.md) | Installing, smoke-testing, upgrading, and cleanly removing the native bridge |

---

## Security & Operational Safety

- **Local-only trust boundary**: Cubase MCP can edit projects, load plugins, and write exported files. Connect only trusted local MCP clients and run Cubase and the MCP server under the same Windows user account.
- **Keep mailbox & logs private**: Never store the mailbox directory (`%LOCALAPPDATA%\Cubase MCP\cubase-internals`) on cloud-synced or shared folders, and never upload configs, absolute paths, raw logs, projects, commercial presets, or audio to public issues.
- **Model data awareness**: Project metadata, and (when explicitly enabled) screenshots or audio snippets, may be sent to your configured LLM provider through your MCP client. Operate only on material you are authorized to share.
- **Read-before-retry**: Always obtain live IDs from `project_overview` / `arrangement_read` and refresh after switching projects. If a write times out or returns `result_unknown`, inspect current state before retrying.

---

## Contributing & Feedback

Bug reports and workflow feedback are welcome in English or Chinese via [GitHub Issues](https://github.com/XDSK-Phase/cubase-mcp/issues/new/choose). Please omit personal paths, credentials, raw logs, projects, commercial presets, and copyrighted audio from public posts.

---

## Legal Notice & Licensing

This repository is **source-available** for review and local use; **no general open-source license is granted** for the project as a whole. Cubase and VST are trademarks of Steinberg Media Technologies GmbH. This project is independently developed and is not affiliated with or endorsed by Steinberg, Yamaha, or any referenced plug-in vendor.

Read [NOTICE.md](NOTICE.md) in full before building or installing.
