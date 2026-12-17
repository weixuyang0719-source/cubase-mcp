# Cubase MCP for Windows · Public test

Try one task you normally do in Cubase. For example, duplicate a piano part and check whether the sustain pedal comes with it. [Tell us what happened](https://github.com/weixuyang0719-source/cubase-mcp/issues/new?template=field-test.md), including what worked on the first try and where you needed the mouse.

Use **main** for this test. It includes starting a synth patch from Init without a track. The two older releases retain their original private-preview instructions.

### Try the tools offline

Open PowerShell at the repository root with 64-bit Python 3.14 installed. These examples use temporary files and do not need Cubase, plug-ins or an active project.

```powershell
py -3.14 -m venv .venv
$python = ".\.venv\Scripts\python.exe"
& $python -m pip install -c constraints-tested.txt .
& $python scripts/catalog.py --profile full
& $python scripts/midi_roundtrip.py
& $python scripts/synth_roundtrip.py
```

The first script lists the tools over MCP stdio. The other two check a synthetic MIDI file with tempo changes and a temporary Vital preset. See the [tool catalog](TOOLS.md) and [schemas](tools.full.json).

### Try a disposable project

The native bridge runs inside **Cubase Pro 15.0.30.287 on Windows x64**. It relies on undocumented, reverse-engineered interfaces and can crash the host or change project data. See the [independent project notice](../NOTICE.md). Check the exact build first.

```powershell
& $python scripts/check_host.py
```

If the fingerprint differs, stay with the offline examples. If it matches, review the [build](../native/README.md) and [install and removal](../native/INSTALL.md) instructions before proceeding. Both guides are in Chinese. Use your own licensed installation. Back up your work and exit Cubase before installing or removing the bridge. The repository supplies source only.

Generate a client configuration with `& $python scripts/config.py --format json`. Keep machine paths private. Connect only a trusted local client. Audio listening is optional and off by default. Tool results may be sent to your model provider.

Open an empty test project at 120 BPM in 4/4. Follow the [MIDI example and expected event table](TESTING.md#midi-copy). Both parts should contain two notes and two CC64 events. If the result of a write is uncertain, check the project before sending another request.

### Give useful feedback

One example is enough. Include your build, the smallest steps, the result in Cubase and any manual intervention. For performance reports separate elapsed time from the longest time the window stopped responding. Mark estimates as estimates. **Issues are public.** Omit credentials, full paths, raw logs, dumps, projects, audio and commercial presets.
