# Optional Extension: Real-Time Audio Feedback (`Cubase Listen`)

**Cubase Listen** is an opt-in extension that lets supported MCP clients capture real audio from a Cubase bus via a lightweight VST3 audio tap (`CubaseListen.vst3`) and compare phrases with loudness-matched A/B delivery.

> [!IMPORTANT]
> - **Disabled by default**: Standard `cubase-mcp` entrypoints never register audio capture tools.
> - **Privacy & rights**: Audio captured from Cubase buses may be transmitted to your configured AI model provider. Only enable listening on buses containing material you are authorized to share—never send unreleased or unlicensed vocals/music unintentionally.

---

## Building the VST3 Plugin

Prepare on **Windows x64**:
- Visual Studio with **Desktop development with C++** (MSVC x64)
- **CMake 3.25+**
- Your own copy of the **[Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk)** (reference build verified with `v3.8.1_build_84`, commit `3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96`, including `base`, `cmake`, `pluginterfaces`, and `public.sdk` submodules; comply with the SDK license)

Run from `extensions/codex-listen` in a Developer PowerShell (adjust `-G` for your Visual Studio version):

```powershell
$env:VST3_SDK = "C:\path\to\vst3sdk"
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 "-DSDK=$env:VST3_SDK"
cmake --build build --config Release --target validator CubaseListen ListenHost
& .\build\bin\Release\validator.exe .\build\VST3\Release\CubaseListen.vst3
```

After `validator.exe` passes:
1. Close Cubase and copy the built `CubaseListen.vst3` bundle into your VST3 scan folder (verify before overwriting any existing bundle).
2. `ListenHost` is a development test harness only and does not need to be installed.
3. To remove later, unload the plugin from projects, exit Cubase, and remove the bundle.

Run the offline Python test suite (37 tests using synthetic signals and a mock mailbox):

```powershell
python -B -m unittest discover -s extensions/codex-listen/tests -v
```

---

## Dedicated MCP Entrypoint

Because the standard entrypoint never registers `audio_listen`, enable it via a dedicated Codex MCP server configuration:

1. Point `command` to the **Windows Python executable inside your installed `cubase-mcp` virtual environment**.
2. Replace `["-I", "-m", "cubase_mcp", ...]` with `["C:\\path\\to\\cubase-mcp\\extensions\\codex-listen\\codex_listen.py", "--profile", "full", "--mailbox", "..."]`.
3. Set `CUBASE_CODEX_LISTEN = "opt-in-v1"` in the server's `env`.
4. Do not run the standard `cubase` server and the `codex_listen` server concurrently against the same Cubase host.

> `codex_listen.py` validates the supported Windows Codex package identity and direct parent process; outside that environment, it falls back to exposing only standard MCP tools.

---

## Usage Workflow (`audio_listen`)

### Basic Capture
1. Insert **Cubase Listen** on the target bus (e.g., `Stereo Out`) in a test project and check sources:
   ```json
   {"action": "status"}
   ```
2. Enable capture for the desired source (`action="on"`), play audio, and retrieve captured audio via `action="get"` (accepts seconds, bar ranges, or half-open `[start_ppq, end_ppq)` quarter-note intervals).
3. If discontinuities, jumps, or dropouts are reported in diagnostics, capture a fresh continuous pass. When finished, turn listening `off` and remove the insert.

### Phrase Capture
With playback stopped and listening enabled on the target source:

```json
{
  "action": "phrase",
  "source": "Stereo Out",
  "start": "5:1",
  "end": "9:1",
  "preroll_seconds": 0.25
}
```

Supports single ranges, `ranges` lists, or `start_ppq` / `end_ppq` pairs. Audio is aligned to project time with preroll excluded from the delivered clip. Inspect `status`, `restored`, and diagnostics; if interrupted or taken over manually, verify live transport state before continuing.

### Loudness-Matched A/B Comparison
1. Capture the baseline range with `pin="A", delivery="pin"`.
2. Make your mix or sound edit, then capture the same range with `pin="B", delivery="pair", match_loudness=true`.
   - Loudness matching attenuates the delivered comparison copy only—original project audio and faders remain untouched.
   - Inspect `loudness_matched` and diagnostics if a clip is silent, too short, or unmatchable.
   - For multi-range requests that fail partway through, verified earlier segments may still return with `incomplete` (`delivered_indexes`, `restored`, `playback_may_be_active`). Receiving audio does not guarantee transport was restored—check live host state before proceeding.
