# Verification Matrix & Reference Benchmarks

This document records the automated checks and controlled reference measurements executed across the Python MCP server, native C++ bridge, and optional extensions.

> Reference measurements reflect specific test environments and synthetic projects—they are not cross-machine performance guarantees. Always verify live behavior on your own Windows x64 + Cubase Pro 15.0.30.287 setup with disposable projects.

---

## Automated Verification Summary

| Component | Verified Checks | Scope & Boundaries |
| --- | --- | --- |
| **Python Package & Stdio Contract** | Clean venv wheel build + `pip check` on Python 3.14 (Windows x64); live stdio `tools/list` matches [tools.full.json](tools.full.json) (`core`: 49, `full`: 81, `maintenance`: 84); standard entrypoint does not register audio listening tools | Other Python versions (3.12 / 3.13) and third-party MCP UI clients should be tested per environment |
| **Python Unit & Round-Trip Suite** | **347 unit tests** passing (`tests/`); live stdio round-trips passing for temporary multi-track SMF (`midi_roundtrip.py`), Vital `85ms` preset edit (`synth_roundtrip.py`), and track-free `init` synth workflows (56 stdio calls across Serum 2, Phase Plant, Vital, Spire, and NEXUS) | Unit tests use synthetic fixtures; live plugin audio, licensing, and user libraries depend on the target machine |
| **Native Bridge (`CodexMultiBridge.dll`)** | MSVC x64 release build (`build_id`: `580fc50bdfcf5aca`, 899 inputs / 370 components); **9 offline C++ test suites** passing (1,788 digest pins, mailbox path checks, batched audio copy, phrase metadata, receipt archiving, paging, volume & plugin WAL journals, target identity, drag yielding, and 11 synthetic audio detail scenarios) | Locally built DLL hashes vary per compile; install/uninstall scripts validate ownership receipts against `%CommonProgramFiles%\Steinberg\Shared Components` |
| **Offline Synth Host (`extensions/synth-host`)** | MSVC x64 release build (`PatchDesk.exe`, `Wire.exe`, `NexusGraph.exe`); **3/3 CTest** manifest SHA-256 & argument-guard checks passing; isolated VST3 envelope & Init verification performed against Serum 2, Vital, Phase Plant, Spire, and NEXUS | Requires user-supplied VST 3 SDK and licensed third-party plugins; free-running synth oscillators do not guarantee byte-identical repeated renders |
| **Real-Time Audio Feedback (`extensions/codex-listen`)** | **37 offline Python tests** passing (incomplete phrases, manual takeover, tool gating, loudness-matched A/B pairing) + VST3 `validator.exe` check | Real ASIO hardware, bus routing, and live audio continuity vary by interface and buffer size |

---

## Compact Receipt Payload Comparison (`v1.3.1`)

In a controlled write of two batches totaling **491 notes and 42 CC events** followed by a velocity edit referencing the first note ID:

| `receipt` Mode | Serialized JSON Response Size |
| --- | ---: |
| `"full"` *(default)* | ~97,000 characters |
| `"ids"` | ~8,400 characters (~91% reduction) |

Both modes preserve request metadata and exception `event_details`, and downstream `cubase_batch` steps retain full `${step.added...}` access.

---

## Reference Large-Project Pagination Benchmark

Controlled single-machine comparison on a synthetic **Cubase Pro 15.0.30** project with **50 tracks and 1,200 audio events**, executing 13 sequential stdio reads (`cubase_status`, `project_overview`, full 10-page traversal at `limit=128`, repeated head/tail pages, and single-event detail read) before and after scoped pagination (`D98` vs. `D99`):

| Metric (milliseconds) | Legacy Traversal (`D98`) | Scoped Pagination (`D99`) |
| --- | ---: | ---: |
| Median single-request round-trip | `614.0 ms` | `131.5 ms` |
| Peak window message wait (`WM_NULL` probe) | `322.1 ms` | `61.6 ms` |
| Longest bridge main-thread hold | `266.0 ms` | `48.6 ms` |
| Longest single event-geometry read | `266.0 ms` | `22.7 ms` |
| Total round-trip time across all 10 pages | `6,320.9 ms` | `1,386.0 ms` |

- All 13 arrangement readbacks matched item-for-item by object correspondence across both runs, reducing bridge exchanges from 40 to 27.
- In a follow-up single-call read of 1,201 audio events sharing one track-row observation across 10 internal batches, total round-trip measured `574.4 ms` with a `44.7 ms` peak `WM_NULL` wait.
- In subsequent `v1.3` optimizations (`D153`), listing 20 instrument tracks dropped from 42 native calls to 23, with peak `WM_NULL` waits of `44.56 ms` and `27.43 ms` across two six-event detail sequences.
- `WM_NULL` wait probes measure message-loop latency only and do not directly quantify mouse feel or ASIO audio dropout margins.

To measure performance on your own system, follow [docs/PAGING.md](PAGING.md) and [docs/INTERACTION.md](INTERACTION.md).
