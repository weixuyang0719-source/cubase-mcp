"""Create new tracks through Cubase's own MediaBay command. Never apply over a selection."""
import math
import os
from pathlib import Path
import time

from ..core import batch_scope
from ..core.host import active_project
from ..core.mailbox import BridgeError, ModalDialogUp
from ..core.routing import read_routing
from ..core.track_preset_catalog import preview_track_preset, resolve_track_presets, search_track_presets
from .track_preset_browser import select_preset
from .track_preset_inventory import describe, snapshot
from .track_preset_native import inspect_job, run_command
from .preset_outputs import internal_outputs


def _guard(session, project):
    if active_project(session).id != project.id:
        raise BridgeError("Active project changed during the track-preset operation.")


def _stamp(path):
    st = Path(path).stat()
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns


def _error(row, exc):
    if isinstance(exc, ModalDialogUp):
        row.update(busy=True, reason="modal_dialog_open", dialogs=exc.names)
    if getattr(exc, "outcome", None) == "unknown":
        row.update(status="incomplete", outcome="unknown", result_unknown=True, automatic_retry_allowed=False)
    if getattr(exc, "pending_batch", None) is not None:
        row["pending_batch"] = exc.pending_batch
    if getattr(exc, "request_id", None):
        row.update(request_id=str(exc.request_id))
    row["error"] = str(exc)


def _watch(studio, session, project, before, row, preview, timeout, checkpoint):
    # A returned command can still be materializing tracks. Observe only, never replay.
    deadline = time.monotonic() + timeout
    desired = preview.get("track_count")
    delay = .06
    while True:
        if checkpoint:
            checkpoint()
        inv = snapshot(studio, session, project)
        delta = inv.delta(before)
        row.update(delta)
        if (delta["missing_prior_ids"] or
                (delta["track_ids"] and (not desired or len(delta["track_ids"]) >= desired))
                or time.monotonic() >= deadline):
            return inv, delta
        time.sleep(delay)
        delay = min(.55, delay * 1.6)


def _load_one(studio, session, project, row, preview, stamp, timeout, checkpoint, previous):
    path = row["path"]
    _guard(session, project)
    chosen = select_preset(session, project, path, timeout=timeout, checkpoint=checkpoint)
    if chosen.get("status") != "selected":
        row.update(browser=chosen, error=chosen.get("error") or "No exact MediaBay selection.")
        if chosen.get("busy"):
            row.update(busy=True, reason=chosen.get("reason"))
        return
    if not os.path.samefile(chosen["path"], path):
        raise BridgeError("MediaBay selection does not identify the requested file.")
    before = snapshot(studio, session, project)
    _guard(session, project)
    if _stamp(path) != stamp:
        raise BridgeError("Track preset changed during selection. Search for the current file again.")
    row.update(status="incomplete", outcome="unknown", automatic_retry_allowed=False)
    try:
        job = run_command(session, project, "create", timeout=timeout,
                          checkpoint=checkpoint, selection=chosen,
                          remember=lambda ticket: setattr(studio, "_last_track_preset_job", ticket))
    except (BridgeError, ModalDialogUp) as exc:
        if isinstance(exc, ModalDialogUp) or exc.outcome == "not_submitted":
            row.update(status="not_submitted", outcome="not_submitted")
        raise
    row["job"] = job
    if job.get("busy"):
        row.update(busy=True, reason=job.get("reason"))
    if job["state"] == "not_submitted" and not job.get("dispatch_attempted"):
        row.update(status="not_submitted", outcome="not_submitted", error=job.get("error"))
        return
    if job["state"] != "returned" or not job.get("dispatch_attempted"):
        row.update(error=job.get("error") or "Load still pending. Use action='job' and inspect the project.")
        return
    inv, delta = _watch(studio, session, project, before, row, preview, timeout, checkpoint)
    if not delta["track_ids"] and not delta["channel_ids"]:
        row.update(error=job.get("error") or "No new tracks observed. Check the project before another load.")
        return
    row.update(outcome="new_ids_observed")
    if delta["missing_prior_ids"]:
        row.update(error="Existing identities disappeared. Review the current project before continuing.")
        return
    row.update(describe(session, project, inv, delta, preview, checkpoint, previous))
    closing = snapshot(studio, session, project)
    _guard(session, project)
    if closing.delta(before) != delta:
        row.update(error="Track or mixer membership changed during verification.", closing=closing.delta(before))
        return
    if not job.get("error") and row["issues"] and _stamp(path) == stamp and job.get("native_result") == 0:
        internal_outputs(session, project, closing, row, preview, checkpoint, previous, create=True)
        if row.get("restored_internal_outputs"):
            for channel in row["channels"]:
                if not channel.get("output"):
                    continue
                if checkpoint:
                    checkpoint()
                fresh = read_routing(session, project, channel["id"], "output")["current"]
                if fresh != channel["output"]:
                    channel["closing_output"] = fresh
                    row["issues"].append("output_changed_after_preset_routing")
            final = snapshot(studio, session, project).delta(before)
            _guard(session, project)
            if final != delta:
                row.update(error="Track or mixer membership changed after preset routing.", closing=final)
                return
    if job.get("error") or row["issues"] or _stamp(path) != stamp:
        row.update(error=job.get("error") or "New IDs observed. Preset topology could not be fully confirmed.")
        return
    row.update(status="applied", outcome="structure_verified")


def _load(studio, session, project, paths, previews, timeout, checkpoint):
    results, prior = [], {}
    reply = dict(project_id=project.id, status="applied", results=results, automatic_retry_allowed=False)
    for index, path in enumerate(paths, 1):
        preview, stamp = previews[path]
        row = dict(instance=index, path=path, status="not_submitted", outcome="not_submitted",
                   expected_track_count=preview.get("track_count"))
        results.append(row)
        try:
            if not all(project.supports(op) for op in ("track_preset_native", "inspect_track_preset_job")):
                raise BridgeError("This bridge does not advertise track_preset_native. "
                                  "Use MediaBay to create the tracks or load the matching bridge.")
            _load_one(studio, session, project, row, preview, stamp, timeout, checkpoint, prior)
        except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
            _error(row, exc)
        finally:
            if scope := batch_scope.current():
                scope.reset()
        if row["status"] != "applied":
            reply.update(status="not_submitted" if index == 1 and row["status"] == "not_submitted" else "incomplete",
                         error=row.get("error"), stopped_at=index,
                         recovery="Check job and new IDs first. Cubase owns undo. No automatic retry, track "
                                  "deletion, project switch or plug-in replacement was performed.")
            for key in ("pending_batch", "request_id", "dialogs"):
                if key in row:
                    reply[key] = row[key]
            if row.get("outcome") == "unknown":
                reply.update(result_unknown=True)
            if row.get("busy"):
                reply.update(busy=True, reason=row.get("reason"))
            results.extend(dict(instance=j, path=p, status="not_run") for j, p in enumerate(paths[index:], index+1))
            break
        prior.update(row["internal_destinations"])
    # The final creation can retarget a previous output. Check the earlier instances once,
    # with their own channel IDs. Refresh stale display caches for new homonyms
    # during load, so later inspect never needs a mutating prepare request.
    if len(results) > 1 and reply["status"] == "applied":
        try:
            bus_labels = [c["name"].strip().casefold() for instance in results for c in instance["channels"]
                          if c["role"] in ("GroupChannel", "FxChannel")]
            duplicates = {n for n in set(bus_labels) if bus_labels.count(n) > 1}
            for old in results[:-1]:
                refresh = any(c["role"] in ("GroupChannel", "FxChannel")
                              and c["name"].strip().casefold() in duplicates for c in old["channels"])
                for c in old["channels"]:
                    if not c.get("output"):
                        continue
                    if checkpoint:
                        checkpoint()
                    current = read_routing(session, project, c["id"], "output",
                                           prepare_choices=refresh, checkpoint=checkpoint)["current"]
                    if current != c["output"]:
                        c["closing_output"] = current
                        old["issues"].append("output_changed_during_batch")
                        old.update(status="incomplete", outcome="route_changed")
                        reply.update(status="incomplete", error="Earlier routing changed during the batch.")
            _guard(session, project)
        except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
            reply.update(status="incomplete", final_routes_verified=False)
            _error(reply, exc)
        reply.update(final_routes_verified=reply["status"] == "applied")
    reply.update(instances_verified=sum(r["status"] == "applied" for r in results))
    return reply


def exchange(studio, action="search", *, preset=None, roots=None, query="", preview=False, offset=0, limit=20,
             track_ids=None, channel_ids=None, job_id=None, timeout=15., checkpoint=None):
    if action == "search":
        if preset is not None or track_ids or channel_ids or job_id:
            raise ValueError("Use query for search. Pass preset to load or inspect.")
        return search_track_presets(query, roots=roots, offset=offset, limit=limit, preview=preview)
    if action not in ("load", "inspect", "job"):
        raise ValueError("Choose search, load, inspect or job.")
    if query or preview or offset:
        raise ValueError("query, preview and offset are search options.")
    if action != "inspect" and (track_ids or channel_ids):
        raise ValueError("Only inspect accepts track_ids and channel_ids. Load always creates new tracks.")
    if action == "job":
        token = job_id if job_id is not None else getattr(studio, "_last_track_preset_job", None)
        if not token or preset is not None:
            raise ValueError("Use the command's job_id or query the latest creation job on this connection.")
        with batch_scope.fresh_reads(), studio.mailbox.session() as session:
            return inspect_job(session, token)
    elif job_id is not None or not preset:
        raise ValueError("Supply preset as a path, unique name or ordered list.")
    paths = resolve_track_presets(preset, roots=roots) if preset else []
    if action == "inspect" and (len(paths) != 1 or not (track_ids or channel_ids)):
        raise ValueError("Inspect one preset with the track_ids and channel_ids of its instance.")
    if action == "load" and (not math.isfinite(timeout) or timeout <= 0 or not paths):
        raise ValueError("Use a positive wait time and at least one preset.")
    previews = {}
    for path in dict.fromkeys(paths):
        stamp = _stamp(path)
        previews[path] = preview_track_preset(path), stamp
    with batch_scope.fresh_reads(), studio.mailbox.session() as session:
        project = active_project(session)
        if action == "load":
            return _load(studio, session, project, paths, previews, timeout, checkpoint)
        delta = dict(track_ids=list(track_ids or []), channel_ids=list(channel_ids or []))
        for ids in delta.values():
            if len(set(ids)) != len(ids) or any(not i.startswith(project.id + ".") for i in ids):
                raise ValueError("Use distinct IDs observed in this project.")
        inv = snapshot(studio, session, project)
        observed = describe(session, project, inv, delta, previews[paths[0]][0], checkpoint)
        internal_outputs(session, project, inv, observed, previews[paths[0]][0], checkpoint)
        _guard(session, project)
        return dict(project_id=project.id, path=paths[0], **delta, **observed,
                    status="verified" if not observed["issues"] else "incomplete")
