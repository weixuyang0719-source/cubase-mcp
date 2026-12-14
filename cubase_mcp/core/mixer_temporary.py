"""Temporary listening edits. No stored whole mix, automatic cleanup, inverse global command or simulated Undo.

A ticket lives only on its Studio. Observe existing reads to retire claims (including an observed A-B-A),
and submit the same expected values to Cubase. Observations cannot detect an unobserved A-B-A.
"""
from __future__ import annotations

from dataclasses import dataclass
import re
from secrets import token_urlsafe
from threading import Lock

from . import batch_scope, mixer_write as w
from .mailbox import BridgeError


_lock = Lock()
_KEYS = {"volume_db": "volume", "pan_normalized": "pan", "mute": "mute"}


def pause(result: dict, *reasons: str) -> dict:
    prior = result.get("collaboration", {}).get("reasons", [])
    result["collaboration"] = {"pause": True, "reasons": list(dict.fromkeys([*prior, *reasons]))}
    return result


def _blocked(reason: str, **details):
    return pause({"status": "incomplete", "changed": [], "unchanged": [], "error": reason, **details}, reason)


def _context(rows):
    return {cid: (row["solo"], row["solo_defeat"]) for cid, row in rows.items()}


def _raw(row, field):
    if row:
        return next((c.get("raw") for c in row["controls"] if c.get("field") == field), None)
    return None


def _guard(edit, frame):
    token = frame.raw.get("native_mute_solo_context")
    if edit.field == "mute" and isinstance(token, str) and re.fullmatch("[0-9a-f]{16}", token) and int(token, 16):
        return w._GuardedMute(**edit.model_dump(), solo_context=token)
    return edit


@dataclass
class _Claim:
    channel_id: str
    field: str
    name: str | None
    role: str | None
    before: object
    before_raw: float
    temporary: object
    temporary_raw: float
    automation: tuple
    links: list[dict]
    conflict: str | None = None

    def describe(self):
        return {"channel_id": self.channel_id, "channel": self.name, "field": self.field,
                "temporary": self.temporary, "original": self.before}

    def check(self, rows, native):
        row = rows.get(self.channel_id)
        if not row or (row["name"], row["role"]) != (self.name, self.role):
            return "channel_identity_changed"
        if self.field in _KEYS and self.automation != (row["automation_read"], row["automation_write"]):
            return "automation_mode_changed"
        if row[self.field] != self.temporary:
            return "target_changed"
        if native and not w._same_raw(_raw(native.get(self.channel_id), self.field), self.temporary_raw):
            return "target_raw_changed"
        return None

    def inverse(self, frame):
        args = dict(channel_id=self.channel_id, field=self.field, expected=self.temporary, value=self.before)
        if self.field == "mute":
            return _guard(w.MixerMuteEdit(**args), frame)
        if self.field == "solo":
            return w.MixerSoloEdit(**args, linked_effects="mute_and_solo")
        if self.field == "pan_normalized":
            return w.MixerPanEdit(**args)
        if frame.raw.get("native_fader_raw_cas") is True and 0 <= self.before_raw <= 1:
            return w._RawFaderRestore(**args, raw_value=self.before_raw)
        return w.MixerVolumeEdit(**args)


@dataclass
class _Ticket:
    project: tuple
    claims: list[_Claim]
    solo: dict
    # Solo can change any other M/S switch. Keep just the relevant switches for conflict detection.
    linked_mutes: dict | None
    busy: bool = False

    def observe(self, project, rows, native):
        reason = None
        if self.project != (project.id, project.build_id):
            reason = "active_project_changed"
        elif rows is None:
            reason = "incomplete_mixer_frame"
        solo_changed = not reason and self.solo != _context(rows)
        mute_changed = not reason and self.linked_mutes is not None and self.linked_mutes != {
            cid: row["mute"] for cid, row in rows.items()}
        for c in self.claims:
            c.conflict = c.conflict or reason or c.check(rows, native)
            if c.field in ("mute", "solo") and solo_changed:
                c.conflict = c.conflict or "solo_context_changed"
            if c.field == "solo" and mute_changed:
                c.conflict = c.conflict or "linked_mute_context_changed"
        # Multiple solo operations form one native linked context. Do not apply a broken sequence.
        if any(c.field == "solo" and c.conflict for c in self.claims):
            for c in self.claims:
                if c.field in ("solo", "mute"):
                    c.conflict = c.conflict or "linked_solo_conflict"


def pending(studio):
    return bool(vars(studio).get("_mix_tickets"))


def _notify(studio, project, rows, native):
    with _lock:
        for ticket in vars(studio).get("_mix_tickets", {}).values():
            if not ticket.busy:
                ticket.observe(project, rows, native)


def observe(studio, project, state, raw=None):
    """Use a census that the caller already needed. Never trigger another read."""
    if pending(studio):
        rows = {r["id"]: r for r in state["channels"]} if state and state.get("complete") else None
        native = {f"{project.id}.{r['track_id']}": r for r in raw["channels"]} if raw else None
        _notify(studio, project, rows, native)


def observe_frame(studio, project, frame):
    if pending(studio):
        _notify(studio, project, frame.channels, frame.native_rows)


def apply(studio, session, project, edits, raw, checkpoint):
    before = w._frame(session, project, raw)
    active_solo = any(r["solo"] for r in before.channels.values())
    changing_solo = False
    for e in edits:
        if e.expected == e.value:
            continue
        if e.field == "solo":
            changing_solo = True
        elif e.field == "mute" and (changing_solo or active_solo and e.expected):
            # An already muted channel could be only implicitly muted. Never invent a manual Mute.
            return _blocked("ambiguous_solo_mute", channel_id=e.channel_id,
                            hint="Use temporary Solo alone, put deliberate Mutes before Solo, or use a normal edit.")
        elif e.field == "volume_db":
            exact = before.raw.get("native_fader_raw_cas") is True and 0 <= w._cell_raw(before, e) <= 1
            if not exact and (not w._finite(e.expected) or not -60 <= e.expected <= 6):
                return _blocked("fader_requires_exact_raw_restore", channel_id=e.channel_id)
    edits = [_guard(e, before) for e in edits]
    last = before
    fader_raw = {}

    def seen(frame):
        nonlocal last
        for e in edits:
            if e.field == "volume_db" and e.channel_id not in fader_raw:
                value = _raw(frame.native_rows.get(e.channel_id), e.field)
                if value is not None and not w._same_raw(value, w._cell_raw(before, e)):
                    fader_raw[e.channel_id] = value
        last = frame
        observe_frame(studio, project, frame)

    try:
        out = w.edit_mixer(session, project, edits, checkpoint, before_raw=before.raw, observe=seen)
    except BridgeError as exc:
        # A missing final census cannot establish ownership, even if the setter replied.
        return _blocked("temporary_write_unconfirmed", detail=str(exc), request_id=exc.request_id,
                        temporary=True, restore_token=None,
                        unconfirmed=[{"channel_id": e.channel_id, "field": e.field, "requested": e.value}
                                     for e in edits])
    claims = []
    previous_solo = _context(before.channels)
    expected_mutes = {k: v["mute"] for k, v in before.channels.items()}
    for change in out["changed"]:
        cid, key = change["channel_id"], change["field"]
        row = before.channels[cid]
        before_raw = _raw(before.native_rows[cid], key)
        # The value reported by the final read is not proof if a later gesture changed it.
        raw = change["after"] if key != "volume_db" else fader_raw.get(cid)
        if key == "volume_db" and raw is None:
            continue  # rounded to the same native fader value
        if key in ("mute", "solo"):
            for item in [change, *change["linked_changes"]]:
                name = item["channel_id"]
                if item["field"] == "solo":
                    previous_solo[name] = (item["after"], previous_solo[name][1])
                else:
                    expected_mutes[name] = item["after"]
        if raw is not None and w._same_raw(before_raw, raw):
            continue
        claims.append(_Claim(cid, key, row["name"], row["role"], change["before"], before_raw, change["after"],
                             raw, (row["automation_read"], row["automation_write"]),
                             [dict(item) for item in change["linked_changes"]]))
    out.update(temporary=True, restore_token=None, project_id=project.id)
    if not claims and out["status"] != "incomplete":
        # Composable in a fixed cubase_batch plan without a conditional cleanup step or a stored claim.
        out.update(restore_token="no_change", restore_scope="no_owned_changes")
    if claims:
        solo = any(c.field == "solo" for c in claims)
        ticket = _Ticket((project.id, project.build_id), claims, previous_solo, expected_mutes if solo else None)
        ticket.observe(project, last.channels, last.native_rows)
        token = token_urlsafe(24)
        with _lock:
            vars(studio).setdefault("_mix_tickets", {})[token] = ticket
        out["restore_token"] = token
        out["restore_scope"] = "same_studio_once"
        if any(c.field == "mute" for c in claims):
            out["mute_context_guard"] = ("native" if any(isinstance(e, w._GuardedMute) for e in edits)
                                          else "frame_comparison_only")
        if any(c.field == "volume_db" for c in claims):
            out["fader_restore"] = ("raw" if before.raw.get("native_fader_raw_cas") else "display_db")
        if any(c.conflict for c in claims):
            out["restore_conflicts"] = [{**c.describe(), "reason": c.conflict} for c in claims if c.conflict]
            pause(out, "temporary_context_changed")
    if out["status"] == "incomplete":
        pause(out, "temporary_write_incomplete")
    return out


def _plan(studio, session, project, ticket, frame):
    ticket.observe(project, frame.channels, frame.native_rows)
    observe_frame(studio, project, frame)
    wanted = [(c.channel_id, c.name or c.channel_id, _KEYS[c.field]) for c in ticket.claims
              if not c.conflict and c.field in _KEYS and c.automation[0] is True]
    lanes = {(d["channel_id"], d["parameter_key"]) for d in
             studio._automation_read_conflicts(session, project, wanted)}
    ready, preserved = [], []
    for c in reversed(ticket.claims):
        if (c.channel_id, _KEYS.get(c.field)) in lanes:
            c.conflict = "automation_lane_active"
        if c.conflict:
            preserved.append({**c.describe(), "reason": c.conflict,
                              "observed": frame.channels.get(c.channel_id, {}).get(c.field)})
        else:
            ready.append(c)
    return ready, preserved


def _memory_error(exc):
    return isinstance(exc, MemoryError) or isinstance(exc.__cause__, MemoryError)


def _return_owned(studio, session, project, ticket, frame, preview, checkpoint, out):
    ready, preserved = _plan(studio, session, project, ticket, frame)
    out.update(status="preview" if preview else "no_change", project_id=project.id, preserved=preserved)
    if preview:
        out["would_restore"] = [c.describe() for c in ready]
    else:
        def seen(current):
            nonlocal frame
            frame = current
            observe_frame(studio, project, current)

        # Restore Solo gestures in reverse. Each carries its own complete native frame CAS.
        # Group independent cells into the normal batch (same native CAS and one readback).
        while ready:
            n = 1 if ready[0].field == "solo" else next(
                (i for i, c in enumerate(ready) if c.field == "solo"), len(ready))
            group, ready = ready[:n], ready[n:]
            safe = []
            for c in group:
                reason = c.check(frame.channels, frame.native_rows)
                if reason:
                    preserved.append({**c.describe(), "reason": reason})
                else:
                    safe.append(c)
            if not safe:
                continue
            edits = [c.inverse(frame) for c in safe]
            # A later census failure can say "not_submitted" about the read, even after several writes.
            # Retire the ticket before crossing into the writer. Never replay an uncertain group.
            out["restore_token_consumed"] = True
            try:
                receipt = w.edit_mixer(session, project, edits, checkpoint, before_raw=frame.raw, observe=seen)
            except (BridgeError, MemoryError) as exc:
                out.update(status="incomplete", request_id=getattr(exc, "request_id", None),
                           unconfirmed=[c.describe() for c in safe])
                if _memory_error(exc):
                    # Leave via the mailbox exception path so any unsent deferred commands are discarded.
                    if ready:
                        out["not_attempted"] = [c.describe() for c in ready]
                    raise
                out.update(error=str(exc), failed_outcome=exc.outcome)
                break
            out["changed"].extend(receipt["changed"])
            out["unchanged"].extend(receipt["unchanged"])
            if receipt["status"] == "incomplete":
                out.update({k: v for k, v in receipt.items() if k not in ("changed", "unchanged")})
                if "failed_edit_index" in receipt:
                    out["failed_edit_index"] += len(out["changed"]) - len(receipt["changed"])
                break
            if receipt["changed"]:
                out["status"] = "applied"
            if safe[0].field == "solo":
                actual = {(v["channel_id"], v["field"]): (v["before"], v["after"])
                          for row in receipt["changed"] for v in row["linked_changes"]}
                wanted = {(v["channel_id"], v["field"]): (v["after"], v["before"]) for v in safe[0].links}
                if actual != wanted:
                    out.update(status="incomplete", error="native_linked_switches_differ")
                    break
        if ready:
            out.setdefault("not_attempted", []).extend(c.describe() for c in ready)
    if preserved or out["status"] == "incomplete":
        if not preview:
            out["status"] = "incomplete"
        if out.get("failed_outcome") == "unknown":
            out["result_unknown"] = True
        pause(out, "temporary_restore_conflict" if preserved else "temporary_restore_incomplete")
    out["restore_token_consumed"] = not preview
    return out


def restore(studio, token: str, preview: bool, checkpoint, active_project):
    if token == "no_change":
        return dict(status="preview" if preview else "no_change", changed=[], unchanged=[], preserved=[],
                    preview=preview, would_restore=[], restore_scope="no_owned_changes")
    out = dict(changed=[], unchanged=[], preview=preview, restore_token_consumed=False)
    consume = not preview
    # Serialise only the claim on this ticket. Do not hold a Python lock across mailbox I/O.
    with _lock:
        tickets = vars(studio).get("_mix_tickets", {})
        ticket = tickets.get(token)
        if not ticket:
            return _blocked("expired_or_unknown_restore_token")
        if ticket.busy:
            return _blocked("restore_in_progress")
        ticket.busy = True
    try:
        try:
            with studio.mailbox.session() as session:
                project = active_project(session)
                if ticket.project != (project.id, project.build_id):
                    ticket.observe(project, None, None)
                    return _blocked("active_project_changed", preserved=[c.describe() for c in ticket.claims],
                                    restore_token_consumed=not preview)
                frame = w._frame(session, project)
                return _return_owned(studio, session, project, ticket, frame, preview, checkpoint, out)
        except (BridgeError, MemoryError) as exc:
            if _memory_error(exc):
                if not out["restore_token_consumed"] and getattr(exc, "outcome", "not_submitted") == "not_submitted":
                    # No restore writer was entered. Keep all observed conflicts and require a fresh plan.
                    consume = False
                    return _blocked("restore_frame_unavailable", detail="insufficient_memory", preview=preview,
                                    failed_outcome="not_submitted", restore_token_consumed=False, restore_token=token,
                                    hint="No restore was submitted. Use this token in the same session when memory is available.")
                out.update(status="incomplete", error="insufficient_memory", failed_outcome="unknown",
                           result_unknown=True, restore_token_consumed=consume,
                           hint="Check the affected mixer controls. Do not repeat the restore.")
                if getattr(exc, "request_id", None):
                    out["request_id"] = exc.request_id
                return pause(out, "temporary_restore_incomplete")
            for c in ticket.claims:
                c.conflict = c.conflict or "incomplete_mixer_frame"
            return _blocked("restore_frame_unavailable", detail=str(exc), preserved=[c.describe() for c in ticket.claims],
                            restore_token_consumed=not preview)
    finally:
        with _lock:
            ticket.busy = False
            if consume:
                tickets.pop(token, None)


def invalidate(studio, action):
    """An explicit global listening command may change any linked switch (including an A-B-A)."""
    with _lock:
        for ticket in vars(studio).get("_mix_tickets", {}).values():
            for c in ticket.claims:
                if c.field in ("mute", "solo"):
                    c.conflict = c.conflict or action


def fresh():
    batch_scope.forget("inspect_mixer_channel_state")
    return batch_scope.fresh_reads()
