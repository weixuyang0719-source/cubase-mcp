"""Exercise the installed MCP without a host, plug-ins or existing MIDI files."""
from __future__ import annotations

import asyncio
from pathlib import Path
import os
import sys
from tempfile import TemporaryDirectory

import mido
from mcp import ClientSession
from mcp.client.stdio import StdioServerParameters, stdio_client


def score(path):
    midi = mido.MidiFile(type=1, ticks_per_beat=480)
    tempo = midi.add_track("Conductor")
    tempo.append(mido.MetaMessage("time_signature", numerator=4, denominator=4))
    tempo.append(mido.MetaMessage("set_tempo", tempo=mido.bpm2tempo(120)))
    tempo.append(mido.MetaMessage("set_tempo", tempo=mido.bpm2tempo(104), time=960))
    for channel, name, pitch in ((0, "Keys", 60), (1, "Bass", 36)):
        line = midi.add_track(name)
        line.append(mido.Message("control_change", channel=channel, control=64, value=127))
        line.append(mido.Message("note_on", channel=channel, note=pitch, velocity=98))
        line.append(mido.Message("note_off", channel=channel, note=pitch, velocity=0, time=480))
        line.append(mido.Message("control_change", channel=channel, control=64, value=0, time=113))
        line.append(mido.Message("note_on", channel=channel, note=pitch+2, velocity=84, time=367))
        line.append(mido.Message("note_off", channel=channel, note=pitch+2, velocity=0, time=360))
    midi.save(path)


def events(path):
    midi = mido.MidiFile(path)
    tracks = []
    for track in midi.tracks:
        tick = 0
        sequence = []
        for msg in track:
            tick += msg.time
            sequence.append((tick, msg.copy(time=0).dict()))
        tracks.append(sequence)
    return midi.type, midi.ticks_per_beat, tracks


async def run(root):
    mailbox = root / "cubase-internals"
    mailbox.mkdir()
    source, parts, dest = root / "input.mid", root / "parts", root / "roundtrip.mid"
    score(source)
    expected = events(source)
    env = {k: os.environ[k] for k in ("SYSTEMROOT", "WINDIR", "PATH", "COMSPEC") if k in os.environ}
    env.update(LOCALAPPDATA=str(root), APPDATA=str(root), CUBASE_BRIDGE_ROOT=str(mailbox))
    params = StdioServerParameters(
        command=sys.executable, cwd=str(root), env=env,
        args=["-I", "-B", "-m", "cubase_mcp", "--profile", "full", "--mailbox", str(mailbox),
              "--state-dir", str(root / "journal")],
    )
    async with stdio_client(params) as (rd, wr), ClientSession(rd, wr) as session:
        await session.initialize()

        async def exchange(action, **kwargs):
            reply = await session.call_tool("smf_file_exchange", dict(action=action, **kwargs))
            if getattr(reply, "is_error", False) or getattr(reply, "isError", False):
                raise RuntimeError(f"{action} returned an MCP tool error")
            print("ok", action)

        await exchange("inspect", source_path=str(source))
        await exchange("split", source_path=str(source), target_dir=str(parts))
        files = sorted(parts.glob("part-*.mid"))
        if len(files) != 2 or not (parts / "conductor.mid").is_file():
            raise RuntimeError("The split did not preserve the expected track count")
        await exchange("bundle", conductor_path=str(parts / "conductor.mid"),
                       part_paths=[str(f) for f in files], dest_path=str(dest))
    if events(dest) != expected or events(source) != expected:
        raise RuntimeError("Round trip changed tempo, PPQ, track order, timing or event data")
    print("PASS | Type 1 | 480 PPQ | 3 tracks | tempo, notes, channels and pedal events preserved")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="cubase-mcp-smf-") as temp:
        asyncio.run(run(Path(temp)))
