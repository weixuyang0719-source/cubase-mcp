# Native Bridge Build Guide (`CodexMultiBridge.dll`)

The native bridge runs inside **Steinberg Cubase Pro 15.0.30.287 (Windows x64)** and executes scoped project reads and edits requested by the local Python MCP server over the per-user mailbox.

> [!IMPORTANT]
> The bridge depends on internal host layouts of one exact Cubase binary build. Never bypass the version or SHA-256 fingerprint checks, and always validate locally built binaries on a disposable empty project first. See [NOTICE.md](../NOTICE.md).

---

## Prerequisites

- **OS**: Windows x64
- **Toolchain**: Visual Studio with **Desktop development with C++** (MSVC x64) and **Windows SDK**
- **Python**: Python **3.12+** (standard library only; do not invoke with `-O`)
- **Shell**: **x64 Native Tools Command Prompt for Visual Studio**

---

## Building from Source

Run from the repository root inside an x64 Native Tools Command Prompt:

```bat
python native\build.py
```

Pass `--out <directory>` to write artifacts outside the default `native/build/` directory (keep output directories outside `native/src/`).

### Build Outputs

| Artifact | Purpose |
| --- | --- |
| `CodexMultiBridge.dll` | Locally compiled bridge DLL loaded by Cubase |
| `multi_bridge.manifest.json` | Manifest of source inputs, native components, and generated-file digests |
| `build.json` | Full SHA-256 hashes for the built DLL and manifest, expected host SHA-256, and `build_id` |

All code generation and compilation happen in a temporary directory—building never launches Cubase, installs files, or writes generated files into `native/src/`. Always invoke `native/build.py` rather than running internal helper scripts directly.

Next step: [Installation, Verification & Removal](INSTALL.md).

---

## Target Version, Fingerprints & Integrity

| Field | Reference Value (`v1.3.1`) |
| --- | --- |
| Target binary | `Cubase15.exe` (`15.0.30.287`, Windows x64) |
| Expected host SHA-256 | `8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763` |
| Native `build_id` | `580fc50bdfcf5aca` |
| Mailbox path | `%LOCALAPPDATA%\Cubase MCP\cubase-internals` (same Windows account for Cubase & MCP; avoid synced/shared folders) |

- **Strict binary pin (`src/host_fingerprint.inc`)**: Even builds displaying `15.0.30` in the UI can have different binary fingerprints. Run `python scripts/check_host.py` first; if the SHA-256 does not match, stop and do not install.
- **Digest-based compatibility pins (`src/compat-pins.hpp`)**: Uses 1,788 length + SHA-256 digest entries instead of shipping proprietary binary reference snippets. Existing address, object-identity, readability, and bounds checks remain active. In low-level beat-list diagnostics, `expected_hex` is `null` and replaced by `expected_sha256`.
- **Factory Note Expression preset lookup**: The Pan One Shot Note Expression path reads and verifies `Presets\Logical Edit\Note Expression\Create Pan One Shot.xml` directly from the local Cubase installation (no factory presets are bundled). If absent or modified, the action returns `factory_pan_xml_missing_or_not_recognized`.
- **Reproducible source identity**: Compare `cubase_status` against your local `native/build/build.json`. Source or line-ending changes alter `build_id`; repeated compiles from identical source preserve `build_id` while the DLL's PE timestamp/hash may differ.
- **Compiler & linker flags**: Built via `src/prepare_multi_bridge.py` with MSVC `/O2 /Ob1 /fp:precise /GS` and linker `/OPT:NOICF`, with static checks for raw memory access, indexing, and stack bounds.

---

## Key Runtime Behaviors (`v1.3.x`)

- **Scoped Read Views**: Supports lightweight read-only track, MIDI, and paginated audio views (`track_row_views_v1`, `audio_geometry_page_v1`, `audio_geometry_detail_v1`) as well as grouped mixer reads. Event detail reads re-verify event identity, dual file observations, and project history—unavailable properties or fades are never fabricated as `0`.
- **Insert Target Identity (`plugin_target_identity_v1`, `empty_insert_load_v1`)**: Insert slot operations validate project, device node, and controller identity before writing and reject mismatches. Note that if Cubase recycles an object address in the same slot, pointer identity alone cannot prove instance continuity across lifecycles.
- **Drag Yielding & Background Journaling**: During interactive mouse drags, regular requests yield briefly while transport commands can still dispatch directly. When background journaling is enabled, isolated fader/send/plugin writes record WAL entries off-thread and re-verify the target on the main thread before committing. Post-commit journal errors return `result_unknown`—always inspect state before retrying.
- **Phase Timing Diagnostics**: `native_phases_us` breaks down native execution phases, with `volume_journal_us` and `plugin_journal_us` reported separately. Measure end-to-end tool round-trip, window message responsiveness, and audio continuity independently.

---

## Offline Native Checks

`native/build.py` builds 899 source inputs across 370 components and automatically runs **9 offline C++ test suites** covering:
- 1,788 compatibility digest pins and per-user mailbox path resolution
- Batched audio event copy (`audio_copy.cpp`) and 11 synthetic audio detail scenarios (`audio_detail.cpp`)
- Scoped bounds/paging (`bounds_page_test.cpp`) and phrase tap metadata (`phrase_tap.cpp`)
- Receipt archiving (`archive.cpp`), volume & plugin WAL journals (`volume_journal.cpp`, `plugin_journal.cpp`)
- Target identity guards and interactive drag yielding (`guard.cpp`)

> Compiler warnings during local MSVC x64 builds are expected (`316` warnings in the reference build); all 9 offline suites must pass before `build.py` succeeds.
