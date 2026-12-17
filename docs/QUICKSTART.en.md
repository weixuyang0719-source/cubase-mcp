# Quick Start Guide

This guide walks you through running **Cubase MCP** offline in under 5 minutes and then connecting it to a live **Cubase Pro 15** installation on Windows x64. For full feature coverage, MCP client templates, and CLI reference, see the [main README](../README.md).

---

## 1. Install & Try Offline (No Cubase Required)

Open PowerShell at the repository root with 64-bit Python 3.12+ installed (reference lockfile tested on Python 3.14):

```powershell
py -3.14 -m venv .venv
$python = ".\.venv\Scripts\python.exe"
& $python -m pip install -c constraints-tested.txt .

# Enumerate all 81 tools over a real MCP stdio handshake
& $python scripts/catalog.py --profile full

# Run end-to-end offline smoke tests (temporary files only)
& $python scripts/midi_roundtrip.py
& $python scripts/synth_roundtrip.py
```

- `catalog.py` validates the MCP `initialize` + `tools/list` contract. See [Tool Reference](TOOLS.md) and [tools.full.json](tools.full.json).
- `midi_roundtrip.py` creates a multi-track Standard MIDI File with tempo changes and sustain pedals, splits/merges it through MCP tools, and verifies event integrity.
- `synth_roundtrip.py` edits a temporary Vital preset to `85ms` release via `synth_patch` and verifies round-trip readback.

---

## 2. Connect to Live Cubase Pro 15 (Windows x64)

> [!IMPORTANT]
> The in-process native bridge targets **Windows x64 · Cubase Pro 15.0.30 (`Cubase15.exe` `15.0.30.287`)**. It relies on undocumented, reverse-engineered interfaces that can crash the host or modify project state. Always back up your work and verify on a disposable project first. See [NOTICE.md](../NOTICE.md).

### Step A — Verify the Cubase Binary Fingerprint

```powershell
& $python scripts/check_host.py
```

If the SHA-256 differs from `15.0.30.287`, **do not install the bridge**—stick to the offline workflows above.

### Step B — Build & Install the Native Bridge

1. Build locally from source using an x64 Visual Studio Native Tools Command Prompt: see [native/README.md](../native/README.md).
2. Save and close Cubase/Nuendo, then run the preflight check and installation script: see [native/INSTALL.md](../native/INSTALL.md).
3. Launch Cubase (Hub is fine) and verify bridge connectivity:
   ```powershell
   & $python scripts/connection.py --host
   ```

### Step C — Configure Your MCP Client

Generate a configuration block for your active virtual environment (prints to stdout only):

```powershell
& $python scripts/config.py --format json   # Claude Desktop, Cursor, Windsurf, VS Code
& $python scripts/config.py --format toml   # OpenAI Codex
```

Keep generated local machine paths private, connect only trusted local clients, and remember that tool results may be transmitted to your configured LLM provider. Optional audio listening extensions are disabled by default.

---

## 3. First Live Verification

1. Call `cubase_status` to confirm `connected: true`, the expected `build_id`, and `pending_receipts: 0`.
2. Create an empty test project (`project_create(name="FirstStudy", bpm=90)` or open an empty 120 BPM, 4/4 project).
3. Run the [MIDI part duplication walkthrough](TESTING.md#midi-copy) and confirm both the original and duplicated parts contain two notes and two CC64 events.
4. If any write returns an uncertain outcome (`result_unknown`), inspect actual Cubase state via read tools before retrying.

---

## Reporting Issues

Found a bug or workflow friction? Open a [Bug Report](https://github.com/XDSK-Phase/cubase-mcp/issues/new?template=bug_report.md) in English or Chinese. Remember that GitHub Issues are public—omit credentials, absolute paths, raw logs, crash dumps, `.cpr` projects, audio files, and commercial presets.
