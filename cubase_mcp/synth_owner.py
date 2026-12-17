"""Local, create=false inspection of a prospective controller slot.

The ordinary inventory uses the current kCanAutomate bit. An unassigned
Serum controller loses that bit, not the Cubase data living on the ParamID.
Only observe prospective slots on this one instrument, never enable a slot
or create points as a probe. No cache survives an edit.
"""

from copy import deepcopy
from math import isclose
import re
from .synth_ids import IDS
from . import synth_verify


def qualified(studio):
    return hasattr(studio, "_plugin_automation_rw") and hasattr(studio, "mailbox")


def evidence(reply, scope, *, allow_missing=False):
    """Reuse the host owner join, including the second stable scan. No writable ParamID is inferred."""
    from .core.mailbox import BridgeError

    def untrusted(why):
        raise BridgeError(
            "Could not identify the instrument owning this automation slot: " + why,
            request_id=reply.get("id"),
        )

    ctx = reply.get("context") or {}
    p = scope.project
    expected = dict(
        pid=p.pid,
        project_root_token=p.root,
        track_id=scope.channel,
        section=scope.section,
        slot=scope.slot,
        child=0,
        node_identity_token=scope.node,
        controller_identity_token=scope.controller,
        controller_source="formal_Instrument_receiver_standard_IEditController",
    )
    if scope.section != "Instrument" or any(ctx.get(k) != v for k, v in expected.items()):
        untrusted("instrument or project changed")
    if (
        any(
            reply.get(k) is not True
            for k in ("ok", "controlled_page_state_unchanged", "read_only_project", "project_root_unchanged")
        )
        or reply.get("pid") != p.pid
        or reply.get("thread") != p.thread
    ):
        untrusted(reply.get("error") or "unstable observation")
    if allow_missing and reply.get("parameter_owner_key_observation") is None and not reply.get("error"):
        return None
    row = reply.get("parameter_owner_key_observation") or {}
    key = scope.parameter_id
    if row.get("parameter_id") != key or row.get("lookup_create") is not False:
        untrusted("no read-only observation for this parameter")
    answer = dict(parameter_id=key, request_id=str(reply.get("id")), status="unknown", point_count=None)
    if not all(
        row.get(k) is True
        for k in ("unchanged", "constructor_binding_crossjoin", "owner_key_lookup_verified")
    ):
        return dict(answer, reason=row.get("status") or "owner_unverified")
    if row.get("existing_lane_present") is False:
        return dict(answer, status="absent", point_count=0)
    frame = row.get("stored_point_frame") or {}
    if not (
        row.get("existing_lane_present") is True
        and row.get("association_verified") is True
        and row.get("typed_lane_role_verified") is True
        and row.get("stored_points_read") is True
        and all(frame.get(k) is True for k in ("complete", "read_only", "project_history_unchanged"))
        and type(frame.get("observed_count")) is int
        and frame["observed_count"] >= 0
        and isinstance(frame.get("points"), list)
        and len(frame["points"]) == frame["observed_count"]
    ):
        return dict(answer, status="existing_unknown", reason="point_frame_unavailable")
    count = frame["observed_count"]
    return dict(
        answer,
        status="written" if count else "empty",
        point_count=count,
        owner_frame_sha256=synth_verify.digest([row.get("lane_canonical"), frame]),
    )


def read(studio, pid, keys, cp=None, *, need_rw=False):
    if not keys or not qualified(studio):
        return {}, None
    from .core.automation import _plugin_scope
    from .core.host import active_project
    from .core.batch_scope import fresh_reads

    rows = {}
    with fresh_reads(), studio.mailbox.session() as session:
        project = active_project(session)
        rw = studio._plugin_automation_rw(session, project, pid) if need_rw else None
        if rw is not None and rw.get("read") is False:
            return {}, rw
        for key in sorted(set(keys)):
            if cp:
                cp()
            scope = _plugin_scope(project, pid, key)
            reply = session.call(scope.binding_wire)
            rows[key] = evidence(reply, scope)
    return rows, rw


def same_rack(before, after, ref):
    items = [q for q in before.get("fx", []) if q.get("ref") == ref]
    if len(items) != 1 or items[0].get("bus") is None:
        return False

    def rack(s):
        return [q for q in s.get("fx", []) if q.get("bus") == items[0]["bus"]]

    return rack(before) == rack(after)


def controls(state):
    return {
        q["parameter_id"]: q for q in state.get("fx_automation", []) if q.get("parameter_id") is not None
    }


def explicit(e):
    if e.get("parameter_id") is not None or e.get("slot") is not None:
        return True
    return False


def auto_targets(receipt, edits):
    """Only numbers the allocator chose. Explicit user assignments can re-use a hidden lane."""
    candidates = set()
    for event in receipt.get("fx_automation_changes", []):
        pid = event.get("parameter_id")
        if pid is None:
            continue
        action = event.get("action")
        if action == "changed_bus":
            candidates.add(pid)
        elif action in ("exposed", "reassigned"):
            e = edits[event["edit"]]
            named = e.get("expose")
            if (
                explicit(e)
                or isinstance(named, dict)
                and named.get(event.get("target", "").rsplit(".", 1)[-1]) is not None
            ):
                candidates.discard(pid)
            else:
                candidates.add(pid)
    return candidates


def prepare_serum(studio, pid, cp, pre, prior, start, edits, edit):
    """Plan once in memory. If a chosen 'empty' slot is already carrying points,
    exclude precisely that ID and re-plan from the pristine input before any load.
    Each repeat adds at least one previously unreserved slot. No host retry.
    """
    visible = {row["parameter_id"]: row.get("point_count") for row in pre["automated_parameters"]}
    protected = {key for key, n in visible.items() if n != 0}
    evidence_map = {}
    skipped = set()
    old = controls(prior)
    while True:
        draft = deepcopy(start)
        receipt = edit(draft, edits, protected=protected.copy())
        from .synth_proxy import review

        final = controls(dict(fx_automation=review(draft)))
        changed = set(final).symmetric_difference(old)
        needed = {k for k in changed if k not in evidence_map and (k not in old or visible.get(k) != 0)}
        checked, _ = read(studio, pid, needed, cp)
        evidence_map.update(checked)
        auto = auto_targets(receipt, edits) & (set(final) - set(old))
        occupied = {
            key
            for key in auto - protected
            if key in evidence_map and evidence_map[key]["status"] in ("written", "existing_unknown")
        }
        if not occupied:
            break
        protected.update(occupied)
        skipped.update(occupied)
    if skipped:
        receipt["preserved_dormant_ids"] = sorted(skipped)
    return draft, receipt, evidence_map


def static_targets(prior, expected):
    """Published FX plus the measured 2.0.20 ENV, Macro, LFO and Filter families."""
    if prior.get("version") != "2.0.20" or expected.get("version") != "2.0.20":
        return {}
    targets = {}
    bx = {q["ref"]: q for q in prior.get("fx", [])}
    ax = {q["ref"]: q for q in expected.get("fx", [])}
    before, after = controls(prior), controls(expected)
    for key, link in after.items():
        old = before.get(key)
        if not old or not link.get("resolved") or not old.get("resolved"):
            continue
        if (old.get("type"), old.get("param")) != (link.get("type"), link.get("param")):
            continue
        if bx[old["ref"]]["params"].get(old["param"]) != ax[link["ref"]]["params"].get(link["param"]):
            targets[key] = link["target"]
    for name, post in expected.get("modules", {}).items():
        m = re.fullmatch(r"(Env|Macro|VoiceFilter|LFO)([0-9]+)", name)
        if not m:
            continue
        kind = m[1]
        ix = int(m[2])
        base = {"Env": 3000000, "Macro": 7000000, "VoiceFilter": 2000000, "LFO": 4000000}[kind] + ix * 1000
        after = post.get("params", {})
        before = prior.get("modules", {}).get(name, {}).get("params", {})
        for prop in before.keys() | after.keys():
            index = IDS.get(kind + ":" + prop)
            if index is not None and before.get(prop) != after.get(prop):
                targets[base + index] = f"{kind} {ix + 1}.{prop.removeprefix('kParam')}"
    return targets


def static_advice(studio, pid, cp, prior, expected, r):
    targets = static_targets(prior, expected)
    if not targets:
        return
    if "lanes_before" in r:
        inv = r["lanes_before"]
        rw = inv.get("automation_read_write")
        rows = {row["parameter_id"]: row for row in inv.get("automated_parameters", [])}
    else:
        rows, rw = read(studio, pid, targets, cp, need_rw=True)
    if (rw or {}).get("read") is not True:
        return
    conflicts = [
        dict(parameter_id=key, target=targets[key], point_count=rows[key]["point_count"])
        for key in sorted(targets)
        if key in rows and (rows[key].get("point_count") or 0) > 0
    ]
    if conflicts:
        r["automation_priority"] = dict(
            read=True,
            controls=conflicts,
            host_points_edited=False,
            hint="Playback follows the existing curve. For a playback change, edit its points at the requested position. R/W was left untouched.",
        )


def _read_target(state, key, target):
    if target.startswith("fx:"):
        link = controls(state).get(key, {})
        if not link.get("resolved") or link["target"] != target:
            return None, None
        mod = next(
            (e for e in state.get("fx", []) if e["ref"] == link["ref"] and e["type"] == link["type"]), {}
        )
        return mod.get("params", {}).get(link["param"]), None
    m = re.fullmatch(r"(Env|Macro|LFO|VoiceFilter) (\d+)\.(.+)", target)
    if not m:
        return None, None
    mod = state.get("modules", {}).get(m[1] + str(int(m[2]) - 1), {})
    return mod.get("params", {}).get("kParam" + m[3]), mod.get("milliseconds", {}).get(m[3])


def static_result(priority, expected, actual, published):
    """Never substitute the serialized base value for the controller readback or vice versa."""
    if not priority:
        return
    hosts = {q["parameter_id"]: q for q in published}
    for row in priority["controls"]:
        key = row["parameter_id"]
        a, ms = _read_target(expected, key, row["target"])
        b, observed_ms = _read_target(actual, key, row["target"])
        match = None
        if a is not None and b is not None:
            if type(a) in (int, float) and type(b) in (int, float):
                match = isclose(a, b, rel_tol=1e-6, abs_tol=1e-8)
            else:
                match = a == b
        row.update(requested_plain=a, observed_plain=b, component_matches=match)
        if ms is not None or observed_ms is not None:
            row.update(requested_milliseconds=ms, observed_milliseconds=observed_ms)
        if key in hosts:
            h = hosts[key]
            row.update(host_status=h.get("host_status"), host=h.get("host"))


def reconcile(studio, pid, cp, r, prior, actual, checked):
    """Do not equate an invisible parameter or a newly bound lane with erased or moved points."""
    report = r.get("automation_report", {})
    after = controls(actual)
    old = controls(prior)
    issues = []
    dropped = set(old) - set(after)
    appeared = set(after) - set(old)
    touched = dropped | appeared
    if touched:
        observations = checked or {}
        after_evidence, _ = read(
            studio,
            pid,
            {
                k
                for k in touched
                if observations.get(k, {}).get("status") == "written"
                or k in dropped
                and k not in observations
            },
            cp,
        )
        for row in report.get("curves", []):
            k = row["parameter_id"]
            if k not in touched:
                continue
            a, b = observations.get(k), after_evidence.get(k)
            if a and b and "owner_frame_sha256" in a:
                row["owner_frame_match"] = a["owner_frame_sha256"] == b.get("owner_frame_sha256")
                row["owner_point_count"] = b.get("point_count")
            if k in appeared and row.get("visibility") == "now_reported":
                row["slot_notice"] = "A previously hidden host curve is now exposed. Check its destination."
                if a and a.get("status") == "written":
                    issues.append("existing_curve_exposed")
            if k in dropped:
                prev = old[k]
                if prev.get("target"):
                    row["original_slot"] = dict(op="expose", target=prev["target"], slot=prev["slot"])
                    row["original_slot_scope"] = (
                        "Only after restoring the original FX to its original address. A snapshot also restores its assignment."
                    )
                if b:
                    row["stored_after"] = b.get("status")
                    if b.get("status") != "written" and row.get("before_count"):
                        issues.append("detached_curve_not_verified")
    bad = [
        q["parameter_id"]
        for q in r.get("fx_controls", [])
        if q.get("host_status")
        in ("title_mismatch", "not_returned", "host_title_mismatch", "title_unavailable")
    ]
    if bad:
        issues.append("fx_host_titles_need_review")
        report["host_titles_unconfirmed"] = bad
    if issues:
        r["automation_check"] = "review_needed"
        report["reasons"] = list(dict.fromkeys(report.get("reasons", []) + issues))
        r["automation_report"] = report
