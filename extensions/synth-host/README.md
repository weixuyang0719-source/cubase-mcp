# Optional Extension: Offline VST3 Synth Host (`synth-host`)

Pure-file preset editing in `synth_patch` works out of the box without this extension. Build `synth-host` when you want `synth_patch` to **bootstrap patches from `init`**, **verify VST3 plugin reload readback**, **render loudness-matched offline A/B auditions**, or **open a standalone plugin editor**—all in isolated worker processes without launching Cubase.

---

## Components

| Executable | Responsibility | Operational Boundaries |
| --- | --- | --- |
| `PatchDesk.exe` | Fresh `init` state capture, published parameter read/write, reload verification, offline MIDI note auditioning, standalone plugin editor | `editor` opens a visible plugin window. Offline audition renders fixed-BPM notes from the standalone instrument's main output (does not replay Cubase inserts, track automation, or full CC streams). |
| `Wire.exe` | Hosts NEXUS and Snap Heap in isolation for `wire` routing, parameter updates, and auditioning | Requires the referenced licensed plugins; external Snap Heap chains are handled separately from NEXUS internal FX. |
| `NexusGraph.exe` | Inspects and edits NEXUS internal routing, FX, and macros via the native UI on an isolated desktop | Depends on the local NEXUS UI and Windows UI Automation; plugin UI updates may affect control discovery. |

> **Security note**: Helpers only load supported locally installed plugins. Plugins execute with your Windows user privileges and may read local assets, access the network, or open dialogs. Worker processes isolate DAW session state, not OS-level file/system access of untrusted plugins.

---

## Prerequisites & Build

Prepare on **Windows x64**:
- Visual Studio with **Desktop development with C++** (MSVC x64) and **Windows SDK**
- **CMake 3.25+**
- Your own copy of the **[Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk)** (including `base`, `cmake`, `pluginterfaces`, `public.sdk` submodules, and `LICENSE.txt`; reference build verified with VS 18 2026 / MSVC 19.51 / CMake 4.3.1 / VST3 SDK 3.8.1)

Run from `extensions/synth-host` in a Developer PowerShell (adjust the `-G` generator to match your installed Visual Studio version):

```powershell
$env:VST3_SDK = "C:\path\to\vst3sdk"
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 "-DSDK=$env:VST3_SDK"
cmake --build build --config Release --target SynthHost
ctest --test-dir build -C Release --output-on-failure
```

Verify `build\host\Release` contains:
- `PatchDesk.exe`, `Wire.exe`, `NexusGraph.exe`
- `host.json` (manifest `schema=1` recording lowercase SHA-256 digests per executable)
- `VST3-SDK-LICENSE.txt`

The 3 CTest checks verify manifest SHA-256 integrity and argument guards (they do not load third-party plugins or render audio). Rebuild and re-run `ctest` whenever you update the SDK or toolchain.

---

## Enabling in Your MCP Server

Point the MCP server process to your locally generated `host.json` via the `CUBASE_MCP_SYNTH_HOST` environment variable:

```powershell
# Current PowerShell session
$env:CUBASE_MCP_SYNTH_HOST = (Resolve-Path -LiteralPath .\build\host\Release\host.json).Path
```

For MCP clients (Claude Desktop, Cursor, Codex, etc.), add `"CUBASE_MCP_SYNTH_HOST": "C:\\path\\to\\extensions\\synth-host\\build\\host\\Release\\host.json"` under the `cubase` server's `env` configuration and reconnect.

- Do **not** copy these helpers into your VST3 plugin scan folder, and do **not** modify Cubase.
- Keep `host.json` and the executables together in a single trusted local directory (avoid network drives, junctions, or symlinks). Never pass the host path inside tool `jobs` arguments.
- If the manifest or any executable digest mismatches, `cubase-mcp` refuses to spawn the helper while pure-file preset editing continues normally. Never hand-edit hashes—rebuild instead.
- To disable, remove `CUBASE_MCP_SYNTH_HOST` and reconnect your MCP client.

For workflow examples (`init`, `reload_check`, `audition`, Serum 2 envelope units), see [docs/SYNTH.md](../../docs/SYNTH.md).
