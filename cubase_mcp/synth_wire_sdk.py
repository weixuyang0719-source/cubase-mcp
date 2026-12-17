"""A single short-lived VST3 worker per component. No IPlugView or sound device."""

from __future__ import annotations

import heapq
import os
import shutil
import struct
import subprocess

from . import synth_desk as desk, synth_panel as panel, synth_paths
from .synth_codec import NEXUS, fresh, phase_read, phase_write, split, wrap

HEAP = "B486FE5C0015405E0011CA40000EEB8D"
BUILD = "9cd7be389ac5e97c5798267092cb5c3749a6b297d4108fbb1572ab3d7c783ca6"


def preset(cid, data):
    return wrap(b"VST3" + struct.pack("<I", 1) + cid.encode("ascii"), {b"Comp": data})


def sound_file(data):
    """Accept a Nexus VST3 state, or a complete program saved by Nexus 5."""
    if data[:4] == b"CcnK":
        if not (
            len(data) >= 76
            and data[8:12] == b"FPCh"
            and data[16:20] == b"NEXU"
            and data[60:76] == b"NEXUS5 Preset\0\0\0"
            and int.from_bytes(data[4:8], "big") + 8 == len(data)
            and int.from_bytes(data[56:60], "big") + 60 == len(data)
        ):
            raise ValueError("Expected a complete NEXUS 5 user .fxp (NEXU/FPCh) or a .vstpreset")
        return preset(NEXUS, data[60:]), True
    cid, chunks = split(data)
    if cid != NEXUS or not chunks.get(b"Comp"):
        raise ValueError("Use a NEXUS sound as source. Use fx_source for a Snap Heap preset.")
    return data, False


def decode_fx(data):
    cid, chunks = split(data)
    if cid != HEAP or not chunks.get(b"Comp"):
        raise ValueError("fx_source needs a Snap Heap .vstpreset")
    obj = phase_read(chunks[b"Comp"])[2]
    if (
        not isinstance(obj, dict)
        or not isinstance(obj.get("model"), dict)
        or obj["model"].get("$type") != "micropass"
    ):
        raise ValueError("Expected the native Snap Heap rack inside this .vstpreset")
    return obj


def encode_fx(obj, original=None, resources=None):
    if not original:
        return preset(HEAP, phase_write(b"1", {"state.json": b"", **(resources or {})}, obj))
    cid, chunks = split(original)
    if cid != HEAP:
        raise ValueError("Expected Snap Heap")
    header, files, _ = phase_read(chunks[b"Comp"])
    if resources:
        for path, data in resources.items():
            if path in files and files[path] != data:
                raise ValueError(f"Resource name collision: {path}")
            files[path] = data
    chunks[b"Comp"] = phase_write(header, files, obj)
    return wrap(original, chunks)


def _program():
    return synth_paths.helper("Wire.exe", BUILD, desk._home)[0]


def _module(cid):
    if cid == NEXUS:
        return desk._plugin(cid)
    if cid == HEAP:
        root = (synth_paths.folder("CommonProgramFiles") / "VST3").resolve()
        mod = (root / "kiloHearts" / "Snap Heap.vst3").resolve()
        if mod.is_relative_to(root) and mod.exists():
            return mod
    raise ValueError("No installed VST3 at Common Files/VST3/kiloHearts/Snap Heap.vst3")


def _key(key):
    if type(key) is int and 0 <= key <= 0xFFFFFFFF:
        return "#" + str(key)
    if isinstance(key, str) and key.strip() and not any(c in key for c in "\t\r\n\0"):
        return "=" + key.strip()
    raise ValueError(f"Use a VST3 title or numeric ID. Received {key!r}.")


def _feed(d, controls, motion, cp):
    targets = {}

    def register(key):
        return targets.setdefault(_key(key), len(targets))

    if controls:
        lines = "".join(f"{register(key)}\t{data}\n" for key, data, _ in controls)
        fresh(d / "controls.in", lines.encode("utf-8"))
    count = 0
    if motion:

        def series(index, stream):
            return ((pos, index, v) for pos, v in stream)

        streams = [series(register(key), points) for key, points in motion]
        with (d / "motion.in").open("x", encoding="ascii", newline="\n") as f:
            for pos, index, v in heapq.merge(*streams):
                if count % 4096 == 0 and cp:
                    cp()
                f.write(f"{pos} {index} {v:.17g}\n")
                count += 1
    if targets:
        fresh(d / "targets.tsv", ("\n".join(targets) + "\n").encode("utf-8"))
    return list(targets), count


def _modal(pid):
    # Windows may show a plug-in's own error box even in a UI-less VST3 host.
    # Observe visible dialogs in our private worker only. Never send window input.
    import ctypes as c
    from ctypes import wintypes as w

    user = c.WinDLL("user32", use_last_error=True)
    callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    user.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
    user.IsWindowVisible.argtypes = [w.HWND]
    user.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
    user.GetWindowTextW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
    user.EnumWindows.argtypes = [callback, w.LPARAM]
    found = False
    owner = w.DWORD()

    @callback
    def check(hwnd, _):
        nonlocal found
        user.GetWindowThreadProcessId(hwnd, c.byref(owner))
        if owner.value == pid and user.IsWindowVisible(hwnd):
            name = c.create_unicode_buffer(128)
            user.GetClassNameW(hwnd, name, len(name))
            is_dialog = name.value == "#32770"
            user.GetWindowTextW(hwnd, name, len(name))
            found = is_dialog or name.value.strip() == "Kilohearts Error"
        return not found

    user.EnumWindows(check, 0)
    return found


def _execute(d, cid, mode, cp, targets):
    """Only launch the pinned helper with the installed module and a private cwd."""
    args = [str(_program()), str(_module(cid)), cid, d.name, mode]
    with (d / "worker.log").open("xb") as log:
        proc = subprocess.Popen(
            args,
            cwd=d,
            env=desk._env(),
            stdin=subprocess.DEVNULL,
            stdout=log,
            stderr=log,
            shell=False,
            close_fds=True,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        try:
            polls = 0
            while True:
                try:
                    code = proc.wait(timeout=0.075)
                    break
                except subprocess.TimeoutExpired:
                    if cp:
                        cp()
                    polls += 1
                    if polls % 12 == 0 and _modal(proc.pid):
                        raise ValueError(
                            "The plug-in opened a dialog in the isolated VST3 worker. That private run was discarded. Cubase was not touched."
                        )
        finally:
            # This process is our own private reader, never Cubase or a shared worker.
            if proc.poll() is None:
                proc.terminate()
                proc.wait()
            if not (d / "exit").exists():
                # Let transient() reclaim only this completed worker's temporary files.
                log.close()
                (d / "worker.log").rename(d / "abnormal-exit.log")
    if code == 97:
        pos = int(desk._read(d, "unresolved"))
        raise ValueError(
            f"{desk._identity(d, cid)['name']}: no unique VST3 control {targets[pos][1:]!r}. Use its exact title or parameter ID."
        )
    if code == 98:
        if (d / "conflict").exists():
            a, b, pid = map(int, desk._read(d, "conflict").split())
            raise ValueError(
                f"Both {targets[a][1:]!r} and {targets[b][1:]!r} address VST3 parameter {pid}. Use a single gesture per target."
            )
        raise ValueError("Use a single gesture per VST3 target.")
    if code in (91, 92, 93, 94):
        why = ""
        if (d / "panel_edits.jsonl").is_file():
            notes = panel._read_lines(d, "panel_edits.jsonl")
            why = str(
                [
                    (e.get("line"), e.get("status"))
                    for e in notes
                    if e.get("status") not in ("submitted", "superseded")
                ]
            )
        raise ValueError(
            f"VST3 control input failed ({code}). {why} Try normalized 0..1 or the displayed units."
        )
    if code:
        desk._error(code)
    if desk._read(d, "exit").strip() != b"0":
        raise ValueError("Missing final VST3 response")


def process(resources, raw, cp, *, controls=None, motion=None, phrase=None, feed=None):
    """Return the plugin state BEFORE performing per-note motion and the optional PCM path."""
    if cp:
        cp()
    d = resources.enter_context(desk.transient())
    cid = desk._supply(d, raw)
    assets = False
    if phrase and cid == HEAP:
        from .synth_wire_assets import has_assets

        assets = has_assets(decode_fx(raw))
        if assets:
            fresh(d / "has-assets", b"1")
    if phrase:
        if cid == HEAP:
            if not feed:
                raise ValueError("Provide a stereo source for Snap Heap")
            phrase = phrase.splitlines()[0] + b"\n"
            try:
                os.link(feed, d / "audio.f32")
            except OSError:
                shutil.copyfile(feed, d / "audio.f32")
        fresh(d / "phrase.tsv", phrase)
    elif motion:
        raise ValueError("Motion needs a phrase")
    targets, count = _feed(d, controls, motion, cp)
    _execute(d, cid, "render" if phrase else "check", cp, targets)
    saved, proof = desk._capture(d, "final", raw)
    info = dict(proof, comp_bytes=proof["component_bytes"])
    if assets:
        info["resource_warmup_ms"] = 740
        info["resource_readiness"] = "Workers given time to load. No per-resource ready flag."
    if proof.get("missed_parameter_flushes"):
        info["unflushed"] = proof["missed_parameter_flushes"]
    if targets:
        ids = list(map(int, desk._read(d, "resolved.tsv").splitlines()))
        resolved = dict(zip(targets, ids, strict=True))
        if controls:
            edits = panel._read_lines(d, "panel_edits.jsonl")
            info["controls"] = []
            for item, e in zip(controls, edits, strict=True):
                if e.get("id") != resolved[_key(item[0])]:
                    raise ValueError("Controller reported another parameter")
                info["controls"].append(
                    dict(
                        parameter_id=e["id"],
                        control=item[0],
                        requested=item[2],
                        status=e["status"],
                        target=e.get("target"),
                        before=e.get("before"),
                        observed=e.get("after"),
                    )
                )
        if motion:
            info["motion"] = [dict(control=k, parameter_id=resolved[_key(k)]) for k, _ in motion]
    wave = None
    if phrase:
        wave = d / "preview.f32"
        frames, delay, points, mode, bits = map(int, desk._read(d, "render.tsv").split())
        if (
            frames != int(phrase.splitlines()[0].split()[1])
            or wave.stat().st_size != 8 * frames
            or count != points
        ):
            raise ValueError("Incomplete isolated render")
        info.update(
            frames=frames, compensated_frames=delay, events=points, process_bits=bits, process_mode=mode
        )
    return saved, info, wave
