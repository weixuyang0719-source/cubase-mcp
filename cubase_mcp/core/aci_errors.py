"""SWE-agent / Anthropic-style Agent-Computer Interface (ACI) self-correcting error diagnostics.

Maps low-level Cubase bridge / validation failures into concise, deterministic recovery actions
so LLM agents self-correct in 1 turn instead of blindly retrying.
"""

from __future__ import annotations

from dataclasses import dataclass

_RECOVERY_RULES: tuple[tuple[str, str], ...] = (
    (
        "did not answer",
        "Call `cubase_status` to check if Cubase 15 is running. If Cubase is not running, call `cubase_launch(wait_for_bridge=true)` to start it and wait for CodexMultiBridge.dll. Do NOT retry write tools while offline.",
    ),
    (
        "did not reply",
        "Call `cubase_status` to check if Cubase 15 is running. If Cubase is not running, call `cubase_launch(wait_for_bridge=true)` to start it and wait for CodexMultiBridge.dll. Do NOT retry write tools while offline.",
    ),
    (
        "active project changed",
        "Check the active project and current state with `project_overview`. Check which changes already landed before making another edit.",
    ),
    (
        "expected_active_project_mismatch",
        "Call `cubase_status` or `project_overview` to verify the active project root (or call `project_switch` first).",
    ),
    (
        "stop_transport",
        "Stop playback first with `transport_control(action='stop')`, then retry the operation.",
    ),
    (
        "stopped playback",
        "Stop playback first with `transport_control(action='stop')`, then retry.",
    ),
    (
        "pending_mixer_edits",
        "A previous native edit receipt is still open. Check `cubase_status().pending_receipts` and settle or reconcile before sending new edits.",
    ),
    (
        "settle_existing",
        "An earlier write receipt is still pending; reconcile or settle it instead of blindly retrying.",
    ),
    (
        "requires_foreground_ui",
        "This slot/action can trigger a Cubase UI confirmation dialog. Re-call with `allow_foreground_ui=true` only when safe, or skip in unattended background runs.",
    ),
    (
        "unnamed_project_refused",
        "Headless `project_save` modes require a named source .cpr. Use Cubase Save As to name this project, or start a named project with `project_create`.",
    ),
    (
        "target_exists_overwrite_refused",
        "Overwrite is refused by safety policy. Choose a new unused filename/path.",
    ),
    (
        "overwrite_refused",
        "Overwrite is refused by safety policy. Choose a fresh non-existing destination path.",
    ),
    (
        "sample_rate_differs",
        "Headless WAV import currently requires the WAV sample rate to match the active project sample rate. Check project rate or pre-convert the WAV offline.",
    ),
    (
        "not_in_stock_export_list",
        "Use a standard Cubase export sample rate (e.g. 44100, 48000, 88200, 96000).",
    ),
    (
        "native_application_singleton_type_mismatch",
        "The loaded CodexMultiBridge.dll rejected Cubase's application singleton vtable (requires patched build 055b432400d8b5ce+). Do NOT retry; deploy the patched DLL and restart Cubase 15.",
    ),
    (
        "has no audio mixer channel",
        "Pure MIDI, Folder, and Marker tracks do not have audio mixer channels, VST3 insert slots, or audio channel automation. Use an Audio or Instrument track (create one with `tracks_create(kind='instrument')` for an instrument, `kind='audio'` for audio effects) and do NOT retry on this MIDI track.",
    ),
    (
        "source_track_has_no_renderable_audio_events",
        "Render in Place requires at least one audio event/part on the target Audio track. Import or record audio onto the track first before calling `audio_export_render(action='render_in_place')`.",
    ),
    (
        "previous_render_in_place_receipt_must_be_retained_or_undone",
        "An earlier Render in Place receipt is still pending in the bridge. Do NOT retry `render_in_place`; report the pending receipt status honestly or use `mixdown_start` instead.",
    ),
    (
        "foreground_changed_during_setfx",
        "Another window stole foreground focus during plugin insertion. Re-call `plugin_load` once Cubase is idle, or verify with `plugins_read_slots` first.",
    ),
    (
        "invalid_or_stale_scoped_insert_move_request",
        "Re-read `plugins_read_slots` to refresh slot occupancy/instances, and ensure Cubase 15 is running patched unified 623-op CodexMultiBridge.dll (055b432400d8b5cf+). Do NOT retry identically without checking `cubase_status`.",
    ),
    (
        "channel_automation_unqualified_mixer_owner",
        "The channel's native mixer owner vtable was rejected by the loaded bridge. Ensure Cubase 15 is running patched unified 623-op CodexMultiBridge.dll (055b432400d8b5cf+), or use `target='channel_volume'` for basic volume automation.",
    ),
    (
        "concrete_unlocked_part_without_opaque_attributes",
        "Verify the MIDI Part is unlocked and not shared/aliased; if using `crossing_note_policy`, ensure Cubase 15 is running patched unified 623-op CodexMultiBridge.dll (055b432400d8b5cf+).",
    ),
    (
        "no_empty_slot_for_reorder",
        "Ticket 2R lossless insert reorder requires at least one empty slot among slots 0..15 for safe recovery. Clear an unused slot first.",
    ),
    (
        "all 16 insert slots are occupied",
        "Clear at least one unused insert slot (0..15) so lossless empty-slot recovery has headroom.",
    ),
    (
        "does not advertise",
        "Inspect `cubase_status().capabilities` to see which native bridge features are supported by the currently loaded CodexMultiBridge.dll build.",
    ),
    (
        "does not support",
        "Inspect `cubase_status().capabilities` to confirm whether this operation requires the unified 623-op CodexMultiBridge.dll build.",
    ),
    (
        "cubase could not verify",
        "Inspect current state first (for example `mixer_read`, `midi_read_notes` or `automation_read`). Verify the actual state instead of replaying the write.",
    ),
    (
        "unknown arguments",
        "Check the tool's parameter names in its schema and remove unrecognized keys.",
    ),
    (
        "pass a current mixer channel id",
        "Call `mixer_read` or `project_overview` and pass a current channel name or ID.",
    ),
    (
        "pass a current plugin_id",
        "Call `plugins_read_slots` to get the current `plugin_id` (format: `<channel_id>.insert.<slot>.<node>.<ctrl>`).",
    ),
    (
        "effective_priority_mismatch",
        "Cubase's Project Window is not the active internal command recipient (e.g. MixConsole or a plugin/editor window currently holds Cubase focus). Do NOT retry identically—ask the user to focus the Cubase Project window, or move on to background-safe operations.",
    ),
    (
        "current_output_is_not_mme",
        "This MIDI track's output currently goes to a non-MME destination (usually a VST instrument) and Cubase's MME device could not be located from it. Call `midi_routing_read(mode='vst_instrument')` to see the current target. To move the track back to an MME port, call `midi_routing_set(mode='mme', destinations=[...])` with a `port_ref` taken from `midi_routing_read(mode='mme')` on a track that already uses an MME output, or reassign the output in Cubase's Inspector. Do not retry the same call unchanged.",
    ),
    (
        "mme_catalog_or_graph_incomplete",
        "Cubase's MME port catalog for this track could not be proven complete (the detail after the colon names the failing step). Read the track with `midi_routing_read(mode='vst_instrument')` to check whether it routes to a VST instrument, and report the detail instead of retrying unchanged.",
    ),
    (
        "no current piano editor view",
        "No Key Editor window is open for this part. Re-call the same MIDI read tool (`midi_read_notes`, `midi_read_controls` or `midi_read_lanes`) with default `scope='part'` (omit `scope`), or ask the user to open the part in the Key Editor before using `scope='editor_selection'`.",
    ),
    (
        "complete_selected_root_midi_or_folder_midi_subtree",
        "Cubase's native `remove_project_tracks` only deletes root MIDI/Folder tracks when the Project window is the active command recipient and no unsupported audio/subtype constraint blocks project snapshot capture. Do NOT retry the same call — delete individual parts with `parts_delete` instead, or focus the Cubase Project window.",
    ),
    (
        "unsupported_operation",
        "The currently loaded `CodexMultiBridge.dll` build does not export this native operation. Call `cubase_status` to inspect `capabilities` and `build_id`, and report the missing capability honestly instead of retrying.",
    ),
    (
        "nativeplanned_move_requires_explicit_canonical_duration",
        "Native note timing moves require explicit canonical duration alongside start time. Refresh `midi_read_notes` and retry with duration preserved.",
    ),
    (
        "crossing_note_policy",
        "Omit `crossing_note_policy` on pre-1c8a bridges to split with Cubase's default policy, or upgrade to the unified 623-op CodexMultiBridge.dll for explicit 'split'/'keep_left' policy.",
    ),
    (
        "select exactly one midi part",
        "Pass a MIDI Part name or ID from `project_overview` or `arrangement_read` instead of relying on Cubase's current selection.",
    ),
    (
        "pitch",
        "Remember Cubase/Yamaha pitch convention: Middle C (MIDI 60) = 'C3' (not C4). Valid examples: 'C3', 'F#4', 'Bb2', or integer 0..127.",
    ),
)


def enrich_error_message(message: str) -> str:
    """Append a concise, deterministic ACI recovery hint when a known failure pattern matches."""
    if not message or "[Recovery Hint]" in message:
        return message
    lowered = message.casefold()
    for needle, hint in _RECOVERY_RULES:
        if needle in lowered:
            return f"{message}\n[Recovery Hint] {hint}"
    return message


_PENDING = ("applied_pending", "restored_pending", "receipt_pending")
# Walk receipt envelopes only. Musical data, names, free text, cached snapshots and unrelated properties
# can contain the word "unknown" without saying anything about the outcome of a write.
_FAILED_OUTCOMES = ("failed_outcome", "failed_batch_outcome", "stage_outcome")
_SINGLE_RECEIPTS = ("failed_batch", "failed_result", "pending_batch", "last_event", "stopped", "failure")
_GROUP_RECEIPTS = ("batches", "curves_applied", "results", "operations", "parameters")


@dataclass(slots=True)
class Receipt:
    unknown: bool = False
    pending: bool = False
    partial: bool = False
    review: bool = False
    no_retry: bool = False

    @property
    def hold(self):
        return self.unknown or self.pending or self.review

    def flags(self):
        hints = {}
        if self.no_retry:
            hints["retryable"] = False
        if self.hold:
            hints["automatic_retry_allowed"] = False
        if self.pending:
            hints["receipt_pending"] = True
        if self.unknown:
            hints["result_unknown"] = True
        return hints

    def include(self, other):
        self.pending |= other.pending
        self.unknown |= other.unknown
        self.partial |= other.partial
        self.review |= other.review
        self.no_retry |= other.no_retry

    def advice(self):
        hints = []
        if self.pending:
            hints.append("A write receipt is still unsettled. Check its request and release state.")
        if self.unknown:
            hints.append("Read back the affected targets. Some writes may already have taken effect.")
        if self.partial:
            hints.append("Keep confirmed changes and identify what remains.")
        if not hints:
            hints.append("Check the failed call and its actual effects before deciding what remains.")
        return " ".join(hints + ["Do not replay the failed call or batch."])


def receipt(result, *, descend=True):
    """Separate retry guidance from a batch-local write hold. A terminal refusal need not stop other work."""
    risk = Receipt()
    if not isinstance(result, dict):
        return risk
    todo = [result]
    seen = set()
    while todo:
        row = todo.pop()
        if not isinstance(row, dict) or id(row) in seen:
            continue
        seen.add(id(row))
        status = row.get("status")
        failed_outcomes = tuple(row.get(k) for k in _FAILED_OUTCOMES)
        outcomes = (row.get("outcome"), *failed_outcomes)
        released = row.get("receipt_released") is True or row.get("receipt_pending") is False
        pending = not released and (row.get("receipt_pending") is True or bool(row.get("pending_receipt"))
                                    or bool(row.get("pending_batch")) or status in _PENDING
                                    or any(o in _PENDING for o in outcomes))
        refused = (status in ("refused", "not_run", "not_submitted") or row.get("nothing_ran") is True
                   or row.get("written") is False or row.get("outcome") == "not_submitted")
        failed = (status in ("incomplete", "partial", "unknown", "failed", "needs_user", "unconfirmed", "timeout")
                  or row.get("ok") is False or "unknown" in outcomes or "changed_after_load" in outcomes)
        unknown = (row.get("result_unknown") is True or row.get("plan_result_unknown") is True or
                   "unknown" in failed_outcomes or
                   (not refused and (status == "unknown" or "unknown" in outcomes)
                    and status not in ("applied", "no_change", "completed", "retained")))
        partial = status == "partial" or (failed and row.get("written") is True)
        closed = refused or row.get("outcome") in ("rolled_back", "restored", "retained", "no_change")
        # An unresolved failed writer may forbid automatic submission without calling the actual effect unknown.
        review = (failed and not closed and not released and not (unknown or pending)
                  and (row.get("automatic_retry_allowed") is False or status == "needs_user"
                       or "changed_after_load" in outcomes))
        no_retry = (unknown or pending or partial or status == "needs_user" or "changed_after_load" in outcomes
                    or row.get("automatic_retry_allowed") is False or row.get("retryable") is False)
        risk.include(Receipt(unknown, pending, partial, review, no_retry))
        if row is result and isinstance(row.get("kontakt_failure"), dict):
            # An initial load can be settled while a subsequent route still owns a different receipt.
            issue = row["kontakt_failure"]
            risk.include(Receipt(unknown=issue.get("result_unknown") is True,
                                 pending=issue.get("receipt_pending") is True,
                                 partial=issue.get("earlier_applied") is True,
                                 review=issue.get("review_write") is True, no_retry=True))
        if descend and (failed or row is not result or row.get("failed_batch") or row.get("curves_applied")):
            todo.extend(row[k] for k in _SINGLE_RECEIPTS if isinstance(row.get(k), dict))
            for k in _GROUP_RECEIPTS:
                children = row.get(k)
                if isinstance(children, (tuple, list)):
                    todo.extend(child for child in children if isinstance(child, dict))
    return risk

# Scoped to Kontakt. A sound, its parameter metadata and a slot inventory are not write receipts.
_RACK_EDGES = ("routing", "cubase_midi_routing", "parent_result", "apply", "drop", "panel", "load",
               "plugin_load", "load_result", "post_read", "receipt", "result", "cleanup", "routes", "layers", "edits",
               "steps", "items", "stages", "channels", "tracks", "native", "apply_result", "route_results",
               "drop_result", "cleanup_result", "pending_receipt", "native_receipt", *_SINGLE_RECEIPTS,
               "batches", "results", "operations")
_RACK_DONE = ("ok", "loaded", "applied", "no_change", "unchanged", "already_mapped", "recorded_observed",
              "retained", "released", "completed", "saved", "verified")
_RACK_IDS = ("request_id", "receipt_id", "retain_request_id", "editor_receipt")


def kontakt_result(reply, *, write, need_routing=False, verify_routes=False):
    """Summarize a multi-stage result before the generic retry check. Keep native sub-receipts intact."""
    if not isinstance(reply, dict):
        reply = dict(status="incomplete", result_unknown=write, error="Missing Kontakt reply.")
    risk = Receipt()
    issue, rank, changed, modal = {}, (0, 0), False, False
    todo = [(reply, "", {}, 0)]
    unknown_stage, unknown_depth = {}, -1
    seen = set()
    while todo:
        row, path, parent, depth = todo.pop()
        if not isinstance(row, dict) or id(row) in seen:
            continue
        seen.add(id(row))
        where = dict(parent)
        for k in ("track", "track_id", "slot"):
            if isinstance(row.get(k), (str, int)):
                where[k] = row[k]
        if "track" not in row and isinstance(row.get("track_name"), str):
            where["track"] = row["track_name"]
        for key in reversed(_RACK_EDGES):
            sub = row.get(key)
            child = f"{path}.{key}" if path else key
            if isinstance(sub, dict):
                todo.append((sub, child, where, depth + 1))
            elif isinstance(sub, (list, tuple)):
                for i in range(len(sub) - 1, -1, -1):
                    if isinstance(sub[i], dict):
                        todo.append((sub[i], f"{child}[{i}]", where, depth + 1))

        status = row.get("status")
        item = row is reply or depth == 1 and path.startswith("results[")
        if (item and need_routing and status == "loaded" and row.get("slot_routing_applied") is not True
                and (not isinstance(row.get("routing"), dict) or not row["routing"].get("status"))):
            child = f"{path}.routing" if path else "routing"
            todo.append((dict(status="incomplete", result_unknown=True,
                              error="Instrument loaded. Routing receipt missing. Inspect routing before continuing."),
                         child, where, depth + 1))
        state = receipt(row, descend=False)
        state.pending |= (row.get("cleanup_pending") is True or row.get("editor_closed") is False
                          or row.get("receipt_released") is False or row.get("receipt_pending") is True)
        if row.get("receipt_released") is not True and row.get("receipt_pending") is not False:
            state.pending |= (status in ("pending", "cleanup_pending") or row.get("outcome") == "pending"
                              or row.get("applied_pending") is True or row.get("restored_pending") is True)
        state.unknown |= (status == "result_unknown" or row.get("outcome") == "result_unknown"
                          or row.get("submission_unconfirmed") is True or (row.get("outcome") == "unknown"
                          and status not in _RACK_DONE))
        state.review |= bool(row.get("needs_user") or row.get("busy") or status in ("busy", "needs_user")
                             or status == "finished" and row.get("plugin_accepted_file") is True)
        modal |= row.get("busy") is True and row.get("reason") == "modal_dialog_open"
        changed |= (row.get("written") is True or row.get("parent_loaded") is True
                    or row.get("instrument_loaded") is True or row.get("state_changed") is True
                    or (status in ("loaded", "applied") and row.get("written") is not False))
        mismatch = row.get("confirmed") is False and ("requested" in row or path.startswith("routes[")
                                                       or ".routes[" in path)
        mismatch |= bool(verify_routes and row.get("slot_routing_applied") is False and status in _RACK_DONE)
        missing = item and status is None
        rows = row.get("results")
        if row is reply and type(row.get("track_count")) is int and not row.get("not_attempted"):
            missing |= not isinstance(rows, list) or len(rows) != row["track_count"] or any(
                not isinstance(result, dict) for result in rows)
        if missing:
            state.unknown |= write
        if state.unknown and depth > unknown_depth:
            unknown_depth = depth
            unknown_stage = dict(path=path or "kontakt_rack", **where,
                                 **{k:row[k] for k in _RACK_IDS if isinstance(row.get(k), (str,int))})
        risk.include(state)
        if (state.hold or state.partial or missing or mismatch or row.get("ok") is False
                or status not in _RACK_DONE and (status is not None or row is reply)
                or row.get("not_attempted")):
            # Prefer the actual packet over an aggregate, the first track over an equally severe later one.
            priority = (3 if state.pending else 2 if state.unknown else 1, depth)
            if not issue or priority > rank:
                rank = priority
                detail = (row.get("error") or row.get("reason") or row.get("why_not") or row.get("note"))
                issue = {**where, "path": path or "kontakt_rack", "status": status or "unconfirmed",
                         **{k: row[k] for k in _RACK_IDS if isinstance(row.get(k), (str, int))}}
                if isinstance(detail, str) and detail:
                    issue["reason"] = detail[:320]
    if not issue:
        return reply
    # A known refusal without a submission is safe for independent later writes. Never replay a partly
    # completed rack, including a successful instrument load followed by a rejected routing request.
    rows = reply.get("results")
    none_submitted = (isinstance(rows, list) and rows and all(isinstance(x, dict) and
                      (x.get("written") is False or x.get("status") in ("not_submitted", "refused", "no_change"))
                      for x in rows))
    if write and (changed or risk.partial and not none_submitted and reply.get("written") is not False):
        risk.review = True
        if changed:
            issue["earlier_applied"] = True
    if risk.review:
        issue["review_write"] = True
    if unknown_stage and unknown_stage.get("path") != issue["path"]:
        issue["unknown_stage"] = unknown_stage
    risk.no_retry = True
    issue.update({k: v for k, v in risk.flags().items() if k in ("receipt_pending", "result_unknown")})
    out = {**reply, **risk.flags(), "kontakt_failure": issue}
    if modal:
        out.update(busy=True, reason="modal_dialog_open")
    if reply.get("status") in _RACK_DONE or reply.get("status") is None:
        out.update(reported_status=reply.get("status"), status="partial" if write and changed else "incomplete")
    if not out.get("error"):
        out["error"] = issue.get("reason") or f"Kontakt {issue['path']}: {issue['status']}."
    return out
