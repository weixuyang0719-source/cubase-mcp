"""One selection of VST channels, one native mixdown job per distinct channel.

Never change selection, routes, mute, solo, gain or insert controls to isolate a stem.
Only the existing native Mixdown entry renders. A poll never starts more work.
"""
from __future__ import annotations

from contextlib import contextmanager
from pathlib import Path
import re
from time import monotonic

from ..core import batch_scope, cooperation
from ..core.lenient import clean_stem
from ..core.mailbox import BridgeError, ModalDialogUp, MailboxSession, RUNNING_REQUEST_CAP_SECONDS
from .export_guard import _pause
from . import removal_reads
from .track_ops import _selection_ids

# The Export Audio Mixdown channel list, not all MixConsole strips. Only used to
# expand "all"; explicit channels always go through Cubase's own eligibility check.
_AUDIO_ROLES = {"OutputChannel", "GroupChannel", "FxChannel", "AudioChannel", "Synth", "SamplerChannel"}


def deadline():
    # The deployed client uses a 300 s tool timeout. Reserve 30 s for observation and delivery.
    return monotonic() + RUNNING_REQUEST_CAP_SECONDS - 30.0


def out_of_time(end):
    return end is not None and monotonic() >= end - 2.0


@contextmanager
def budget(session, end):
    if end is None or not isinstance(session, MailboxSession):
        yield
        return
    previous = session.export_deadline
    session.export_deadline = end
    try:
        yield
    finally:
        session.export_deadline = previous


def exact_id(target, by_id):
    from ..facade import _MIXER_CHANNEL_ID
    # Do not use former names to remap a stale job to a different root or serial.
    if target not in by_id and _MIXER_CHANNEL_ID.fullmatch(target):
        raise BridgeError(f"Channel {target!r} changed or is in a different project. Refresh mixer_read.")


def _instrument(studio, session, project, ref):
    from ..facade import read_midi_output_routing
    routing = read_midi_output_routing(session, project, ref, mode="vst_instrument")
    return studio._one_midi_instrument(f"{project.id}.{ref}", routing)


def resolve(studio, session, project, mixer, channels, track):
    """Bind every requested identity before the first job. Return mixer rows and provenance."""
    from ..facade import TRACK_ROWS, checked, tdel
    by_id = {ch["id"]: ch for ch in mixer["channels"]}
    if channels == "all":
        if mixer.get("complete") is not True:
            raise BridgeError("The channel list is incomplete. Refresh mixer_read or name the channels explicitly.")
        wanted = [key for key, ch in by_id.items() if ch.get("role") in _AUDIO_ROLES]
    else:
        wanted = [track] if track is not None else (channels if isinstance(channels, list) else [channels])
    rows = None
    if channels == "selected" or track is not None:
        with batch_scope.fresh_reads():
            rows = checked(session, f"{TRACK_ROWS}:{project.wire}")
        if rows.get("active_root", project.root) != project.root:
            raise BridgeError("Project changed while resolving mixdown tracks.")
        if channels == "selected":
            wanted = _selection_ids(project, rows.get("selected_track_refs"))
            if wanted is None or rows.get("selected_set_complete") is not True:
                raise BridgeError("Cubase did not identify the current track selection. Pass channels=[name or ID, ...].")
        elif track not in by_id:
            wanted = [studio._resolve_track_id(project, rows, track)]
    if not wanted or any(not isinstance(x, str) or not x.strip() for x in wanted):
        raise ValueError("No channels selected. Pass channels=[name or ID, ...] or select tracks in the Project window.")
    prefix = f"{project.id}."
    for target in wanted:
        exact_id(target, by_id)
    refs = list(dict.fromkeys(x[len(prefix):] for x in wanted if x.startswith(prefix) and x not in by_id))
    identities, midi, skipped = {}, {}, []
    if refs:
        with batch_scope.fresh_reads():
            if rows is None:
                rows = checked(session, f"{TRACK_ROWS}:{project.wire}")
            if rows.get("active_root", project.root) != project.root:
                raise BridgeError("Project changed while resolving channel IDs.")
            tree = rows.get("tree") or []
            tracks = tdel.track_nodes(tree)
            kinds = tdel.classify(tree, mixer["channels"])
            ai = [ref for ref in refs if str(tracks.get(ref, {}).get("native_class_family") or "").startswith(
                ("native_audio_track_event", "native_instrument_track_event"))]
            identities.update(removal_reads.channel_ids(session, project, ai))
            for ref in refs:
                node = tracks.get(ref)
                if node is None:
                    raise BridgeError(f"Track {prefix + ref!r} is not in the active project. Refresh project_overview.")
                kind = kinds.get(ref)
                if kind == "midi":
                    instrument = _instrument(studio, session, project, ref)
                    midi[prefix + ref] = instrument
                    identities[ref] = studio._resolve_channel_id(session, project, instrument, mixer=mixer)
                elif kind in ("folder", "container", "marker", "tempo", "signature", "chord",
                              "ruler", "vca", "input_bus"):
                    skipped.append({"track_id": prefix + ref, "name": node.get("name"), "kind": kind})
                elif ref not in identities:
                    role = {"group": "GroupChannel", "fx": "FxChannel", "output_bus": "OutputChannel",
                            "sampler": "SamplerChannel"}.get(kind)
                    candidates = [x for x in by_id.values() if x.get("name") == node.get("name")]
                    hits = [x["id"] for x in candidates if role and x.get("role") == role]
                    if ref in ai or len(hits) != 1:
                        options = ", ".join(f"{x['id']} ({x.get('role')})" for x in candidates)
                        raise BridgeError(f"Cannot identify a unique mixer channel for {node.get('name')!r}. "
                                          f"Use the exact mixer_read channel ID. Candidates: {options or 'none'}")
                    identities[ref] = hits[0]
    result = {}
    ignored = {item["track_id"] for item in skipped}
    for item in wanted:
        if item in ignored:
            continue
        cid = identities.get(item.removeprefix(prefix)) if item.startswith(prefix) else None
        if not cid:
            cid = studio._resolve_channel_id(session, project, item, mixer=mixer)
        if cid not in by_id or not by_id[cid].get("role"):
            raise BridgeError(f"The mixer channel for {item!r} changed. Refresh mixer_read.")
        result.setdefault(cid, []).append(item)
    if not result:
        raise ValueError("The selection has no audio channel to export. Use channels=[mixer name or ID, ...].")
    notes = {}
    if skipped:
        notes["non_audio_tracks"] = skipped
    if midi:
        notes.update(midi_instruments=midi, midi_scope="Entire instrument output, including any other MIDI feeding it.")
    return [(by_id[cid], names) for cid, names in result.items()], notes


def _stem(prefix, ch):
    name = re.sub(r'[\\/:*?"<>|\x00-\x1f]', "_", ch.get("name") or "").strip(" .")
    if not name:
        name = "Channel " + ch["id"].rsplit("-", 1)[-1]
    prefix = clean_stem(prefix or "")
    if prefix:
        return f"{prefix} - {name}"
    if re.fullmatch(r"(?i)(con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\..*)?", name):
        name = "_" + name
    return name


def _error(exc):
    out = {"status": "incomplete", "ok": False, "error": str(exc) or type(exc).__name__}
    if getattr(exc, "request_id", None) is not None:
        out["request_id"] = str(exc.request_id)
    if getattr(exc, "outcome", None) == "unknown" or isinstance(exc, MemoryError):
        out.update(status="unknown", result_unknown=True, outcome="unknown")
    if getattr(exc, "pending_batch", None) is not None:
        out["pending_batch"] = exc.pending_batch
    if isinstance(exc, ModalDialogUp):
        out.update(busy=True, reason="modal_dialog_open", dialogs=exc.names)
    return out


def verify(item, channel, target, auto_verify):
    """Only contradict actual native evidence. Keep the original native state and verification data."""
    if item.get("status") != "completed":
        return
    poll = item.get("verified_poll") or {}
    mismatch = []
    if item.get("active_project_unchanged") is False:
        mismatch.append("project_unconfirmed")
    if item.get("channel_serial") not in (None, int(channel["id"].rsplit("-", 1)[1])):
        mismatch.append("channel_serial_changed")
    if item.get("channel_kind") not in (None, channel["role"]):
        mismatch.append("channel_kind_changed")
    if any(path and Path(path) != target for path in (item.get("target_path"), poll.get("target_path"))):
        mismatch.append("target_changed")
    if not item.get("target_path"):
        mismatch.append("target_unconfirmed")
    if auto_verify and (not item.get("job_id") or "verified_poll_error" in item or poll.get("ok") is not True
                        or poll.get("terminal") is not True or poll.get("product_unchanged_since_finish") is None):
        mismatch.append("poll_unconfirmed")
    if poll.get("product_unchanged_since_finish") is False:
        mismatch.append("product_changed")
    if poll.get("job_id") is not None and poll.get("job_id") != item.get("job_id"):
        mismatch.append("job_changed")
    if poll.get("state") not in (None, "completed") or poll.get("status") == "failed":
        mismatch.append("poll_state_changed")
    if mismatch:
        item["verification_issues"] = mismatch
        for reason in mismatch:
            _pause(item, reason)


def can_continue(item):
    return (item.get("ok") is True and item.get("status") == "completed" and not item.get("busy")
            and not item.get("collaboration", {}).get("pause") and not item.get("verification_issues")
            and item.get("active_project_unchanged") is not False)


def run(targets, notes, render, end, args):
    """Stop at a handoff. Keep each native receipt and exact arguments for only untouched channels."""
    results = []
    out = dict(project_id=args["project_id"], channel_count=len(targets), results=results,
               mode="native_channel_per_file", **notes)
    for i, (ch, names) in enumerate(targets):
        turn = cooperation.current()
        if out_of_time(end):
            out.update(reason="reply_budget", next="Stopped between channels before the tool timeout.")
            break
        if turn and turn.drag_thread and (active := cooperation.captured(turn.drag_thread)):
            _pause(out, cooperation.capture_reason(active))
            break
        try:
            item = render(ch, _stem(args.get("file_stem"), ch), i + 1 == len(targets))
        except (BridgeError, ValueError, OSError, ModalDialogUp, MemoryError) as exc:
            item = _error(exc)
        item.update(channel_id=ch["id"], channel_name=ch.get("name"), requested=names)
        results.append(item)
        if not can_continue(item):
            break
    remaining = [ch["id"] for ch, _ in targets[len(results):]]
    completed = [r for r in results if r.get("ok") is True and r.get("status") == "completed"]
    confirmed = [r for r in completed if not r.get("verification_issues")]
    out.update(completed_count=len(completed), target_paths=[r["target_path"] for r in confirmed if r.get("target_path")],
               verified_count=sum(r.get("verified_poll", {}).get("product_unchanged_since_finish") is True
                                  for r in confirmed),
               not_attempted=remaining)
    last = results[-1] if results else {}
    if last.get("job_id") is not None:
        out["last_job_id"] = last["job_id"]
    out.update({k: last[k] for k in ("collaboration", "result_unknown", "pending_batch", "busy", "reason", "dialogs",
                                      "error", "failure", "next", "outcome") if k in last and last[k] is not None})
    if last.get("status") == "running":
        out.update(status="running", ok=None, terminal=False)
        out.update({k: last[k] for k in ("job_id", "request_id", "observation_args", "target_path", "execution")
                    if k in last})
    elif len(confirmed) == len(targets):
        out.update(status="completed", ok=True, terminal=True)
    else:
        out.update(status="unknown" if last.get("result_unknown") else "incomplete", ok=False)
        if "verification_issues" in last:
            out["verification_issues"] = last["verification_issues"]
        if "request_id" in last:
            out["request_id"] = last["request_id"]
    if remaining:
        out["remaining_args"] = {k: v for k, v in args.items() if v is not None} | {"channels": remaining}
        out["next"] = (out.get("next", "") + " After resolving the current job or handoff, use remaining_args "
                       "for untouched channels only. Do not replay completed or uncertain exports.").strip()
    return out
