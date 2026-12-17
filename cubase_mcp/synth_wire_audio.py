"""File-only audition. Keep source and processed samples aligned at frame zero."""

from __future__ import annotations

from pathlib import Path
import math
from . import synth_audition as audio, synth_wire_sdk as sdk
from .synth_codec import fresh, compact


def _row(path, fmt):
    from .core.loudness import _stream

    with path.open("rb") as stream:
        lufs, tp, peak = _stream(stream, fmt["sample_rate"], 2, 3, 4, fmt["frames"])
    return dict(wave=path, raw_lufs=lufs, raw_peak=peak, peak_estimate=tp, silent=peak == 0)


def listen(job, cp, directory, fmt, before, after):
    """The A side is the very input to the insert including source gestures."""
    compare = job.get("preview") in ("ab", "pair")
    rows = []
    if compare:
        if not before or before == after:
            raise ValueError("Use preview=true for just the NEXUS instrument")
        rows.append(dict(_row(before, fmt), label="before FX"))
    rows.append(dict(_row(after, fmt), label="after FX" if before != after else "voice"))
    match = job.get("match", job.get("match_loudness", True))
    if type(match) is not bool:
        raise ValueError("Use a boolean match")
    matched = audio._gains(rows, match)
    requested = job.get("preview_lufs")
    if requested is not None:
        requested = audio._number(requested)
        # One common trim. Preserve A/B balance and give overs a dB of headroom.
        valid = [r for r in rows if r["estimated_lufs"] is not None]
        if valid:
            peak = max(r["peak_estimate"] * 10 ** (r["gain_db"] / 20) for r in rows)
            trim = requested - max(r["estimated_lufs"] for r in valid)
            if peak > 0:
                trim = min(trim, -1.0 - 20 * math.log10(peak))
            for r in rows:
                r["gain_db"] += trim
                if r["estimated_lufs"] is not None:
                    r["estimated_lufs"] += trim
    name = "AB.wav" if compare else "preview.wav"
    path = Path(directory) / name
    audio._pcm(path, rows, fmt, cp)
    if path.stat().st_size < 2 * 2 * fmt["frames"] * len(rows):
        raise ValueError("Incomplete WAV output")
    return dict(
        file=name,
        matched_levels=matched,
        preview_target_lufs=requested,
        stages=rows,
        seconds_per_take=fmt["frames"] / fmt["sample_rate"],
        **fmt,
    )


def controls(raw, params, rack):
    if not params:
        return []
    from . import synth_panel as panel, synth_nexus_macro as mac

    if mac.named_controls(params):
        if not rack:
            raise ValueError("Use a matching rack_bank for macro names, or address M1, M2…")
        params = mac.public_controls(params, rack)
    return panel._expand(params, sdk.NEXUS)


def context(obs):
    if obs.get("controls"):
        from .synth_nexus import context as explain

        summary = dict(sdk=obs)
        explain(summary, obs["controls"])
        obs.update({k: v for k, v in summary.items() if k != "sdk"})


def render(job, stack, cp, directory, voice, fx, patch, anchor, names):
    from . import synth_wire_motion as paths

    want = job.get("preview", ("gesture" in job or "notes" in job or "part" in job))
    if type(want) is not bool and want not in ("ab", "pair"):
        raise ValueError("preview is true, false or 'ab' (NEXUS before and after the FX rack)")
    if want and voice is None:
        raise ValueError("Give a voice, e.g. rack_from='First Voice', to preview the FX")
    if job.get("gesture") is not None and not want:
        raise ValueError("gesture is a playback instruction. Use preview=true, or omit preview.")
    if want:
        phrase, fmt = audio.phrase(job)
    else:
        phrase = fmt = None
    motion, paths_info = paths.gestures(job.get("gesture"), fmt, patch, voice is not None, names)
    state = {}
    wave = before = None
    if voice is not None:
        preset, fxp = voice
        params = controls(preset, job.get("parameters"), anchor)
        if want or params or fxp or job.get("reload_check"):
            saved, obs, before = sdk.process(
                stack, preset, cp, controls=params, motion=motion["nexus"], phrase=phrase
            )
            state["nexus"] = obs
            if fxp or params:
                preset = saved
            if fxp:
                obs["source_format"] = "NEXUS5 user FXP"
            context(obs)
        wave = before
        voice = preset
    if fx and (want or job.get("reload_check")):
        saved, obs, wave = sdk.process(stack, fx, cp, motion=motion["fx"], phrase=phrase, feed=before)
        actual = sdk.decode_fx(saved)
        state["fx"] = obs
        fx = saved
        patch = actual
    preview = listen(job, cp, directory, fmt, before, wave) if want else None
    perf = None
    if paths_info:
        perf = paths.report(paths_info, fmt, state)
        fresh(directory / "performance.json", compact(perf))
    return voice, fx, patch, state, preview, perf
