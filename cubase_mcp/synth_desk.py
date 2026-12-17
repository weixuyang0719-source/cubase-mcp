"""Work on one cloned VST3 instance. No live playback, insertion, focus or write-back here.

This module owns the offline SDK process only. All requests to apply a copy
to a track still use the normal instrument pathway and native readback.
"""

from __future__ import annotations

import json
from contextlib import contextmanager
from tempfile import TemporaryDirectory
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import time
from uuid import uuid4

from . import synth_formats, synth_vital_pcm, synth_paths
from .synth_codec import (
    FAMILIES,
    NEXUS,
    PP,
    SERUM,
    SPIRE,
    VITAL,
    compact,
    decode,
    fresh,
    sha,
    split,
    wrap,
)

BUILD = "9e4ec76c1cab25d1a9c4ba36f7798b11ea6e184113b8e749fad0a717a712fb41"
_MODULES = {
    NEXUS: "Nexus",
    SERUM: "Serum2",
    PP: "kiloHearts/Phase Plant",
    VITAL: "Vital",
    SPIRE: "Reveal Sound/Spire",
}
_FAULT = {
    1: "Invalid session, or another worker already owns this directory.",
    2: "VST3 module did not open.",
    3: "Component did not initialize.",
    4: "Controller did not initialize.",
    5: "Class ID was not in the installed module.",
    6: "Cannot record the module identity.",
    30: "Worker does not implement this action.",
    31: "Component state missing.",
    32: "Processor declined the state.",
    33: "Controller data unreadable.",
    34: "Controller declined the state.",
    35: "VST3 editor unavailable.",
    36: "Cannot register editor frame.",
    37: "No editor window.",
    38: "Plug-in did not attach its view.",
    39: "Editor did not become ready.",
    40: "No component state returned.",
    41: "Cannot save processor data.",
    42: "Cannot save controller data.",
    43: "Cannot publish copy.",
    44: "SDK worker exception.",
    70: "Invalid MIDI phrase timing or unreadable event list.",
    71: "Invalid note position, pitch, velocity or MIDI channel.",
    72: "No VST3 audio processor.",
    73: "Required note input or output bus is missing or invalid.",
    74: "The instrument declined this sample rate or format.",
    75: "Unable to activate a main bus.",
    76: "VST3 setActive failed.",
    77: "VST3 setProcessing failed.",
    78: "Note list overflow or out of order event.",
    79: "The processor stopped before the last frame.",
    80: "Processor produced an invalid sample.",
    81: "Could not start the preview file.",
    82: "Preview data was not written in full.",
    83: "Could not finalize the preview file.",
    84: "Not enough memory for this audition.",
    85: "The instrument raised an exception during the preview.",
    86: "Phrase or event ID is outside the SDK representation.",
    87: "Phase Plant preparation interrupted.",
    45: "Could not publish the helper status marker.",
    90: "The controller did not supply parameter information.",
    91: "Use a ParamID with one normalized or displayed value.",
    92: "See the per-control replies for values the plugin could not interpret.",
    93: "Controller did not accept this parameter change.",
    94: "Processor rejected the parameter update.",
    95: "Could not write the parameter report.",
    96: "Plugin controller raised an exception.",
}


def _home():
    return synth_paths.folder("LOCALAPPDATA") / "Cubase MCP" / "PatchDesk"


def _program():
    return synth_paths.helper("PatchDesk.exe", BUILD, _home)[0]


def _plugin(cid):
    # A preset supplies the class identity, never a binary path or arguments.
    base = (synth_paths.folder("CommonProgramFiles") / "VST3").resolve()
    path = (base / (_MODULES[cid] + ".vst3")).resolve()
    if not path.exists() or not path.is_relative_to(base):
        raise ValueError(
            "Patch Desk cannot find the registered instrument under Common Files/VST3: " + FAMILIES[cid]
        )
    return path


def _key(v):
    if not isinstance(v, str) or not re.fullmatch("[a-f0-9]{32}", v):
        raise ValueError("Use the 32-character ID from editor_session or editor_take")
    return v


def _directory(token=None):
    root = _home() / "sessions"
    d = root / (_key(token) if token is not None else uuid4().hex)
    if token is None:
        d.mkdir(parents=True, exist_ok=False)
    if not d.is_dir() or d.resolve().parent != root.resolve() or d.resolve().name != d.name:
        raise ValueError("No such Patch Desk session")
    return d


@contextmanager
def transient():
    # Keep editors and their intermediate takes indefinitely. Short SDK calls
    # own a separate temporary folder. Never clean a running worker's files.
    root = _home() / "work"
    root.mkdir(parents=True, exist_ok=True)
    tmp = TemporaryDirectory(dir=root, delete=False, ignore_cleanup_errors=True)
    d = Path(tmp.name) / uuid4().hex
    d.mkdir()
    try:
        yield d
    finally:
        if (d / "exit").is_file() or not (d / "worker.log").exists():
            tmp.cleanup()


def _read(d, name):
    path = d / name
    if not path.is_file() or path.resolve().parent != d.resolve():
        raise ValueError(f"Missing isolated state {name} in session {d.name}")
    return path.read_bytes()


def _once(path, content):
    # Re-reading a completed session is idempotent, exporting a named file isn't.
    if path.exists():
        if path.read_bytes() != content:
            raise ValueError("An earlier snapshot differs at " + str(path))
    else:
        with TemporaryDirectory(dir=path.parent, prefix=".prepare-") as d:
            stage = Path(d) / "tmp"
            fresh(stage, content)
            try:
                if os.name == "nt":
                    stage.rename(path)
                else:
                    os.link(stage, path)
            except FileExistsError:
                if path.read_bytes() != content:
                    raise


def _env():
    # Keep ordinary VST path, license and profile resolution, not API credentials.
    system = {
        "systemroot",
        "windir",
        "systemdrive",
        "programdata",
        "allusersprofile",
        "programfiles",
        "programfiles(x86)",
        "programw6432",
        "commonprogramfiles",
        "commonprogramfiles(x86)",
        "commonprogramw6432",
        "computername",
        "username",
        "userdomain",
        "userprofile",
        "public",
        "appdata",
        "localappdata",
        "temp",
        "tmp",
        "homedrive",
        "homepath",
        "processor_architecture",
        "number_of_processors",
        "os",
        "logonserver",
        "sessionname",
        "lang",
        "path",
        "pathext",
        "comspec",
    }
    return synth_paths.complete_env({k: v for k, v in os.environ.items() if k.casefold() in system})


def _timeout(j, fallback):
    n = float(j.get("wait_seconds", fallback))
    if not math.isfinite(n) or n < 0:
        raise ValueError("wait_seconds must be a finite nonnegative wait")
    return n


def _start(d, cid, command, *, expected_build=None):
    # Only a vetted executable, fixed class path, internal mode and random token
    # enter the argv vector. Never render or load a caller-supplied DLL path.
    worker, build = synth_paths.helper("PatchDesk.exe", BUILD, _home)
    if expected_build is not None and expected_build != build:
        raise ValueError("PatchDesk changed while opening the editor")
    module = _plugin(cid)
    params = [str(worker), str(module), cid, d.name, command]
    with (d / "worker.log").open("xb") as log:
        proc = subprocess.Popen(
            params,
            cwd=d,
            env=_env(),
            shell=False,
            close_fds=True,
            stdin=subprocess.DEVNULL,
            stdout=log,
            stderr=log,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    return proc


def _error(code):
    name = _FAULT.get(
        code,
        "Offline audio processing failed." if 70 <= code <= 89 else "Isolated worker ended unexpectedly.",
    )
    raise ValueError(f"Patch Desk {code}. {name} No Cubase change submitted.")


def _wait(d, path, seconds, cp, proc=None):
    until = time.monotonic() + seconds
    while True:
        if path.is_file():
            return True
        if path.with_suffix(".error").is_file():
            _error(int(_read(d, path.with_suffix(".error").name)))
        if (d / "exit").is_file():
            code = int(_read(d, "exit"))
            if code:
                _error(code)
            return path.is_file()
        if proc is not None:
            ret = proc.poll()
            if ret is not None:
                if ret:
                    _error(ret)
                if not (d / "exit").is_file():
                    raise ValueError("Patch Desk exited without its completion record. No automatic retry.")
                return path.is_file()
        elif ((d / "ready").is_file() or (d / "started").is_file()) and not (d / "running").is_file():
            if (d / "exit").is_file():
                continue
            if not path.is_file():
                raise ValueError(
                    "Editor is closed without a completed copy. Earlier saved takes can still be used."
                )
            return True
        if cp:
            cp()
        remain = until - time.monotonic()
        if remain <= 0:
            return False
        time.sleep(min(0.035, remain))


def _finished(d, proc, cp):
    while not _wait(d, d / "exit", 2.0, cp, proc):
        if proc.poll() is not None:
            break
    if not (d / "exit").is_file():
        _error(proc.wait() or 44)
    code = int(_read(d, "exit"))
    if code:
        _error(code)
    # The marker follows SDK shutdown. Let Windows release the temporary
    # working directory too, including the inherited log handle.
    try:
        code = proc.wait(timeout=1.0)
    except subprocess.TimeoutExpired:
        return
    if code:
        _error(code)


def _identity(d, cid):
    observed = _read(d, "plugin").decode("utf8", errors="replace").splitlines()
    if len(observed) < 2 or observed[0] != cid:
        raise ValueError("Isolated VST3 class changed")
    return dict(name=observed[1], class_id=observed[0], version=observed[2] if len(observed) > 2 else None)


def _supply(d, preset):
    cid, ch = split(preset)
    for k, file in ((b"Comp", "input.comp"), (b"Cont", "input.cont")):
        if ch.get(k):
            fresh(d / file, ch[k])
    return cid


def _capture(d, which, template):
    cid, chunks = split(template)
    size, ui, link, control, unflushed, flags = map(int, _read(d, which + ".ok").split())
    chunks[b"Comp"] = _read(d, which + ".comp")
    if len(chunks[b"Comp"]) != size or size <= 0:
        raise ValueError("Incomplete editor component")
    if ui:
        chunks[b"Cont"] = _read(d, which + ".cont")
        if len(chunks[b"Cont"]) != ui:
            raise ValueError("Incomplete editor controller")
    elif chunks.get(b"Cont"):
        raise ValueError("The controller stopped returning its previous state. Use the earlier take.")
    data = wrap(template, chunks)
    evidence = dict(
        module=_identity(d, cid),
        component_bytes=size,
        controller_bytes=ui,
        set_component_state=link,
        get_controller_state=control,
        missed_parameter_flushes=unflushed,
        restart_flags=flags,
    )
    return data, evidence


def _template_capture(cid, cp):
    """Read a new instance's startup state and its SDK identity in the same worker."""
    if cp:
        cp()
    with transient() as d:
        proc = _start(d, cid, "init")
        _finished(d, proc, cp)
        empty = wrap(b"VST3" + struct.pack("<I", 1) + cid.encode("ascii"), {})
        return _capture(d, "final", empty)


def _template(cid, cp):
    return _template_capture(cid, cp)[0]


def revision(raw):
    cid, ch = split(raw)
    if cid == PP:
        return synth_formats.phase_revision(raw)
    return sha(compact([cid, sha(ch[b"Comp"]), sha(ch[b"Cont"]) if ch.get(b"Cont") else None]))


def same(old, new):
    return revision(old) == revision(new)


def _prepare(raw, j, cp):
    if raw[:4] == b"VST3":
        return raw
    cid = decode(raw)[0]
    template = Path(j["template"]).read_bytes() if j.get("template") else _template(cid, cp)
    return synth_formats.convert(raw, ".vstpreset", template=template)


def _stamp(d, meta):
    fresh(d / "session.json", compact(meta))


def _manifest(d):
    meta = json.loads(_read(d, "session.json"))
    if meta["session"] != d.name or meta["kind"] != "editor":
        raise ValueError("This is not the requested editor instance")
    template = _read(d, "source.vstpreset")
    if sha(template) != meta["input_sha"] or split(template)[0] != meta["class_id"]:
        raise ValueError("Source copy changed after opening its editor")
    return meta, template


def plan(j):
    from .synth_nexus_plan import plan as operations

    from . import synth_nexus_steps as steps

    p = (
        steps.plan(j)
        if steps.handles(j)
        else operations(j.get("before"), j.get("edits"), j.get("goal"), scope=j.get("scope", "main"))
    )
    return dict(
        status="ok" if p.get("status") in ("ok", "unknown_start") else "incomplete",
        plan=p,
        executed=False,
        route="editor",
        cubase_changed=False,
    )


def begin(j, raw, ctx, cp, *, parent=None):
    seconds = _timeout(j, 5.0)
    preset = _prepare(raw, j, cp)
    cid = split(preset)[0]
    todo = None
    if any(k in j for k in ("goal", "before", "edits")):
        if cid != NEXUS:
            raise ValueError(
                "Use edit/apply for structured edits. Open editor without edits to work in the native view."
            )
        todo = plan(j)["plan"]
    origin = ctx.get("instance")
    current = ctx.get("before", {}).get("path")
    fingerprint = revision(Path(current).read_bytes()) if current else None
    if parent and parent.get("instance"):
        # Forks keep the original binding and revision even across MCP restarts.
        # Reopening a take never silently authorizes a later live sound.
        inherited = parent["instance"]
        if origin and (origin["track"], origin["plugin_id"]) != (inherited["track"], inherited["plugin_id"]):
            raise ValueError(
                "This take belongs to a different target. Use its file path for an intentional copy."
            )
        origin = inherited
        current = parent["host_snapshot"]
        fingerprint = parent["host_revision"]
        ctx.update(parent_session=parent["session"], parent_take=j.get("editor_take", "final"))
    if cp:
        cp()
    _, build = synth_paths.helper("PatchDesk.exe", BUILD, _home)
    d = _directory()
    _supply(d, preset)
    fresh(d / "source.vstpreset", preset)
    meta = dict(
        session=d.name,
        kind="editor",
        class_id=cid,
        build=build,
        input_sha=sha(preset),
        instance=origin,
        host_revision=fingerprint,
        host_snapshot=current,
        parent=parent.get("session") if parent else None,
    )
    _stamp(d, meta)
    proc = _start(d, cid, "view", expected_build=build)
    follow = dict(action="editor_result", editor_session=d.name)
    ctx.update(
        editor_session=d.name,
        window="Patch Desk " + d.name[:10],
        next=follow,
        cubase_changed=False,
        route="isolated_vst3_view",
        copy=str(d / "source.vstpreset"),
    )
    if todo is not None:
        ctx.update(plan=todo, executed=False)
    ctx["editor_status"] = "starting"
    # No automatic replay on a late startup. The session survives the MCP worker.
    ready = _wait(d, d / "ready", seconds, cp, proc)
    if ready:
        first, proof = _capture(d, "initial", preset)
        ctx.update(sdk=proof, initial_state_equal=same(preset, first))
    return dict(
        status="ok",
        editor_status="closed" if (d / "final.ok").is_file() else ("open" if ready else "starting"),
        hint="Edit this copy in the named window. editor_result captures a take while open or reads the final copy on close. No automatic application.",
        automatic_retry_allowed=False,
    )


def _take_name(value):
    return value if value in ("initial", "final") else _key(value)


def _portable(data, meta, template, proof):
    # A Vital edit may span several serialization cycles. Reuse the proven
    # input tail for the *same* sample only. Keep the raw output as evidence.
    if meta["class_id"] != VITAL or proof["module"]["version"] != "1.5.5":
        return data
    _, state, emit = decode(data)
    if state.get("synth_version") != "1.5.5":
        return data
    original = decode(template)[1]["settings"].get("sample")
    sample = state["settings"].get("sample")
    if sample and sample.get("samples"):
        repaired, note = synth_vital_pcm._repair(sample, original)
        proof["vital_sample"] = note
        if sample != repaired:
            state["settings"]["sample"] = repaired
            data = emit(state)
    return data


def _materialize(d, key, meta, template):
    data, proof = _capture(d, key, template)
    saved = d / (key + ".vstpreset")
    raw_sha = sha(data)
    data = _portable(data, meta, template, proof)
    _once(saved, data)
    _once(d / (key + ".sha256"), sha(data).encode("ascii"))
    return data, str(saved), dict(proof, raw_sha256=raw_sha)


def read_take(j):
    d = _directory(_key(j.get("editor_session")))
    key = _take_name(j.get("editor_take", "final"))
    meta, template = _manifest(d)
    if not (d / (key + ".ok")).is_file():
        raise ValueError(
            "Take not completed. Use editor_result to save an open editor or close it for the final copy."
        )
    data, source, proof = _materialize(d, key, meta, template)
    return meta, data, source, proof


def resolve(j, t, r):
    if j.get("source"):
        raise ValueError("Use editor_session or source, one copy at a time")
    meta, data, source, proof = read_take(j)
    instance = meta.get("instance")
    target = j.get("action") in ("apply", "restore")
    if (target or (j.get("action") == "editor" and t)) and instance and t != instance["track"]:
        raise ValueError(
            "The editor belongs to a different instrument. To transfer this sound use the saved path as source."
        )
    r.update(editor_session=meta["session"], editor_take=j.get("editor_take", "final"), sdk=proof)
    if (target or (j.get("action") == "editor" and t)) and instance:
        if j.get("plugin_id", instance["plugin_id"]) != instance["plugin_id"]:
            raise ValueError("Selected plug-in no longer owns the opened copy")
        j = dict(j, plugin_id=instance["plugin_id"])
    return dict(j, source=source), meta, sha(data)


def verify_target(meta, captured):
    if meta.get("host_revision") and revision(Path(captured["path"]).read_bytes()) != meta["host_revision"]:
        raise ValueError(
            "Sound changed during this edit. The copy is saved. Inspect the new sound, or intentionally load the saved file using source."
        )


def result(j, ctx, cp):
    d = _directory(_key(j.get("editor_session")))
    meta, template = _manifest(d)
    seconds = _timeout(j, 5.0)
    ctx.update(
        editor_session=d.name,
        cubase_changed=False,
        plugin=FAMILIES[meta["class_id"]],
        window="Patch Desk " + d.name[:10],
        class_id=meta["class_id"],
    )
    key = j.get("editor_take")
    if "editor_take" in j:
        key = _take_name(key)
    opened = (d / "ready").is_file()
    if not opened and not key:
        opened = _wait(d, d / "ready", seconds, cp)
    if not opened and not key:
        return dict(status="ok", editor_status="starting", ready=False, automatic_retry_allowed=False)
    closed = (d / "exit").is_file() or (d / "final.ok").is_file()
    lost = (
        opened
        and not (d / "running").is_file()
        and not (d / "exit").is_file()
        and not (d / "final.ok").is_file()
    )
    if lost:
        ctx.update(
            editor_status="interrupted",
            ready=False,
            takes=sorted(p.stem for p in d.glob("*.ok")),
            automatic_retry_allowed=False,
        )
        if not key or j.get("state_only"):
            raise ValueError(
                "Patch Desk was interrupted. Read a completed editor_take from takes, or reopen the source."
            )
    if j.get("state_only"):
        if closed and (d / "exit").is_file():
            code = int(_read(d, "exit"))
            if code:
                _error(code)
        return dict(
            status="ok",
            editor_status="closed" if closed else "open" if opened else "starting",
            ready=opened,
            takes=sorted(p.stem for p in d.glob("*.ok")),
        )
    if not key:
        if closed:
            key = "final"
        else:
            key = uuid4().hex
            if cp:
                cp()
            fresh(d / (key + ".capture"), b"")
    key = _take_name(key)
    if key not in ("initial", "final") and not any(
        (d / (key + s)).is_file() for s in (".ok", ".capture", ".started", ".error")
    ):
        raise ValueError("No capture with this ID belongs to the specified editor session")
    ctx["editor_take"] = key
    if not _wait(d, d / (key + ".ok"), seconds, cp):
        if (d / "final.ok").is_file() and "editor_take" not in j:
            key = ctx["editor_take"] = "final"
        elif (d / "exit").is_file() or (d / "final.ok").is_file():
            follow = {}
            if (d / "final.ok").is_file() and key != "final":
                follow["next"] = dict(action="editor_result", editor_session=d.name, editor_take="final")
            return dict(
                status="incomplete",
                editor_status="closed",
                ready=False,
                error="Editor closed before the requested take completed. No take was substituted.",
                automatic_retry_allowed=False,
                **follow,
            )
        else:
            return dict(
                status="ok",
                ready=False,
                editor_status="waiting",
                next=dict(action="editor_result", editor_session=d.name, editor_take=key),
                automatic_retry_allowed=False,
            )
    data, path, proof = _materialize(d, key, meta, template)
    link = dict(editor_session=d.name, editor_take=key)
    ctx.update(
        status="saved",
        output=path,
        revision=sha(data),
        ready=True,
        output_revision=synth_formats.phase_revision(data) if meta["class_id"] == PP else sha(data),
        changed_from_input=not same(template, data),
        sdk=proof,
        editor_status=(
            "interrupted"
            if lost
            else ("closed" if (d / "final.ok").is_file() or (d / "exit").is_file() else "open")
        ),
        audition=dict(action="audition", **link),
        inspect=dict(action="inspect", source=path),
    )
    if proof["missed_parameter_flushes"]:
        ctx.update(
            controller_confirmation="unconfirmed",
            warning="A controller update could not be flushed. This copy is the state the processor returned. Check its settings before using it.",
        )
    if (d / "initial.ok").is_file():
        raw = _capture(d, "initial", template)[0]
        ctx["changed_in_editor"] = not same(raw, _capture(d, key, template)[0])
    if meta.get("instance"):
        origin = meta["instance"]
        ctx["apply"] = dict(action="apply", track=origin["track"], plugin_id=origin["plugin_id"], **link)
        ctx["original_snapshot"] = meta.get("host_snapshot")
    if j.get("output"):
        export = Path(j["output"])
        if export.suffix.casefold() != ".vstpreset":
            raise ValueError("Export this copy to a fresh .vstpreset")
        ctx["exported"] = fresh(export, data)
    return {}


def _observed(preset, rec, proof, j, page=None):
    """Separate reload of the intended controls from how the plug-in serialized them."""
    from . import synth_patch as patch, synth_trace, synth_vital_lanes, synth_spire

    cid, before, _ = decode(preset)
    got, after, _ = decode(rec)
    if got != cid:
        raise ValueError("VST3 returned another class on reload")
    expected, actual = patch.review(cid, before, preset), patch.review(cid, after, rec)
    delta, defaults = patch.preset_differences(cid, expected, actual)
    extra = [x for x in patch.diff(expected, actual) if x.get("missing_in") == "expected"]
    note = {}
    if (
        cid == VITAL
        and proof["module"].get("version") == expected.get("version") == actual.get("version") == "1.5.5"
    ):
        rounded = synth_vital_lanes.explain(delta)
        if rounded:
            note["component_rounding"] = rounded
        if page:
            from .synth_envelopes import vital_differences

            delta.extend(vital_differences(expected, page))
        pcm = synth_vital_pcm.prove(before["settings"].get("sample"), after["settings"].get("sample"))
        if pcm:
            note["sample_serialization"] = pcm
            delta = [v for v in delta if not v["path"].startswith("/sample/pcm_sha256/")]
    if cid == SPIRE:
        a, b = split(preset)[1], split(rec)[1]
        if a.get(b"Cont") != b.get(b"Cont"):
            delta.append(dict(path="/controller", reason="controller_bytes_differ"))
        else:
            equivalent = synth_spire.same_serialized_parameters(a, b)
            if equivalent:
                note["serialization"] = dict(equivalent, raw_differences=delta)
                delta = []
    if cid == NEXUS:
        if not same(preset, rec):
            delta = [dict(path="/component_or_controller", reason="opaque_state_changed")]
        scope = "whole Nexus state, not individual hidden controls"
    else:
        scope = "represented patch fields, not a comparison of sound"
    note.update(
        settings_match=not delta and not extra,
        readback_scope=scope,
        readback_differences=delta,
        sparse_defaults=defaults,
    )
    if extra:
        note["additional_fields"] = extra
        note["submitted_fields_match"] = not delta
    if "fields" in j:
        note["state"] = {key: actual[key] for key in j["fields"] if key in actual}
    synth_trace.report(note, cid, after, actual, j.get("trace"), None, phase="vst3_reload")
    return note


def check(raw, j, cp):
    preset = _prepare(raw, j, cp)
    with transient() as d:
        cid = _supply(d, preset)
        display = j.get("display_query") is not None or j.get("options") == "panel"
        proc = _start(d, cid, "check_panel" if display else "check")
        _finished(d, proc, cp)
        rec, proof = _capture(d, "final", preset)
        if display:
            from .synth_panel import catalog

            page = catalog(d, cid, j)
    ans = dict(
        status="ok",
        route="vst3_reload",
        sdk=proof,
        same_state=same(preset, rec),
        component_match=split(preset)[1][b"Comp"] == split(rec)[1][b"Comp"],
        reloaded_state_sha256=sha(rec),
        cubase_changed=False,
    )
    if display:
        ans["instance_display"] = page
    if j.get("output"):
        dst = Path(j["output"])
        if dst.suffix.casefold() != ".vstpreset":
            raise ValueError("Use a new .vstpreset path to keep the plug-in's actual returned state")
        if cp:
            cp()
        ans["output"] = fresh(dst, rec)
    try:
        ans.update(_observed(preset, rec, proof, j, ans.get("instance_display")))
    except (ValueError, KeyError, TypeError, AttributeError, IndexError, OverflowError, struct.error) as exc:
        ans.update(settings_match=None, comparison_unavailable=str(exc) or type(exc).__name__)
    matches = ans.get("settings_match")
    result = (
        "settings_match"
        if matches is True
        else "settings_differ"
        if matches is False
        else "same_state"
        if ans["same_state"]
        else "uncompared"
    )
    summary = {
        "settings_match": "Reloaded controls match.",
        "settings_differ": "Reloaded settings differ. See the measured differences.",
        "same_state": "Plug-in returned the same VST3 state.",
        "uncompared": "The plug-in wrote a different state. The individual settings could not be compared.",
    }[result]
    if matches is True and not ans["same_state"]:
        summary += " Plug-in serialized different bytes. No retry needed."
    # Keep the original byte fields for clients that compare serialized states.
    return dict(
        {
            "status": ans["status"],
            "summary": summary,
            "reload_result": result,
            "settings_match": matches,
            "serialization_only": matches is True and not ans["same_state"],
        },
        **ans,
    )
