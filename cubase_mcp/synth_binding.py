"""Reconcile intentional changes to a published instrument control.

This runs only *after* native settlement, whole-patch readback and curve
checks. A changed assignment is not a preserved route. The lane and all of
its existing points stay on the same ParamID, even while hidden by Serum.
No mutation, undo, new host scan, assignment fallback or replay is done here.
"""

import os
from .synth_codec import PP, SERUM
from . import synth_owner, synth_ppslot, synth_proxy, synth_verify


def check_restore_slots(studio, pid, cp, prior, expected, receipt):
    """Read only prospective newly-visible Serum slots. Never allocate a lane."""
    appeared = synth_owner.controls(expected).keys() - synth_owner.controls(prior).keys()
    if not appeared:
        return {}
    observed, _ = synth_owner.read(studio, pid, appeared, cp)
    if observed:
        receipt["slot_observations"] = list(observed.values())
    return observed


def _slot(cid, key):
    if cid == PP:
        return synth_ppslot.slot_of(key)
    address = synth_proxy.slot_of(key)
    return address[1] + 1 if address else None


def _index(items):
    rows = {q.get("parameter_id"): q for q in items}
    if None in rows or len(rows) != len(items):
        raise ValueError("unknown or repeated parameter")
    return rows


def _identity(q):
    return tuple(
        q.get(k)
        for k in (
            "parameter_id",
            "resolved",
            "slot",
            "target",
            "ref",
            "type",
            "type_id",
            "module",
            "container",
            "raw_path",
            "param",
            "param_index",
            "bus",
            "index",
        )
    )


def _label(name, expected):
    return bool(name and expected and synth_proxy._same_title(name, expected))


def _points(cid, key, row, before, after, left, right, slot_evidence):
    """Report exactly the evidence obtained. No simulated hidden point match."""
    if left is not None and right is not None:
        if row.get("points_match") is not True:
            return None
        if {k: v for k, v in left.items() if k != "title"} != {
            k: v for k, v in right.items() if k != "title"
        }:
            return None
        count = left.get("point_count")
        curve = before.get("curves", {}).get(str(key)) or {}
        if (
            count
            and count == curve.get("count")
            and curve.get("sha256")
            and curve == after.get("curves", {}).get(str(key))
        ):
            return count
    elif cid == SERUM and row.get("visibility") and row.get("owner_frame_match") is True:
        proof = slot_evidence.get(key) or {}
        count = row.get("owner_point_count")
        if not (
            count
            and proof.get("status") == "written"
            and proof.get("owner_frame_sha256")
            and proof.get("point_count") == count
            and row.get("points_match") is None
        ):
            return None
        if left and row["visibility"] == "no_longer_reported" and row.get("stored_after") == "written":
            return count if count == left.get("point_count") == row.get("before_count") else None
        if right and row["visibility"] == "now_reported":
            return count if count == right.get("point_count") == row.get("after_count") else None
    return None


def _source_restore(cid, request, r, expected, actual, target):
    """Only the requested restore file can authorize re-exposing its own slot."""
    if request.get("action") != "restore" or not request.get("source") or request.get("edits"):
        return False
    source = os.path.normcase(os.path.realpath(request["source"]))
    if source != os.path.normcase(r.get("source") or ""):
        return False
    if r.get("output") or cid == PP and r.get("revision") != r.get("actual_revision"):
        return False
    if cid == PP and target.get("module") != "fx":
        # Complete semantic archive equality was checked above.
        return True
    kind = target.get("type_id") if cid == PP else target.get("type")
    proof = synth_verify._effect_match(
        expected, actual, target.get("ref"), kind, phase=cid == PP, controlled=target.get("param")
    )
    return bool(proof and proof["current"] == target.get("ref"))


def _asked_target(cid, command, event, record, target, state, raw):
    """Resolve a named intent by the same vocabulary as the planner, including Mix/Wet."""
    key, slot = target["parameter_id"], target["slot"]
    if command.get("parameter_id") not in (None, key) or command.get("slot") not in (None, slot):
        return False
    requested = command.get("target")
    if not requested and command.get("ref") and command.get("param"):
        requested = str(command["ref"]) + "." + command["param"]
    if command.get("op") not in ("expose", "automate"):
        # Inline exposure must name the chosen slot, not merely ask the
        # allocator to find a free one.
        named = command.get("expose")
        names = [name for name, value in named.items() if value == slot] if isinstance(named, dict) else []
        if len(names) != 1:
            return False
        op = command.get("op")
        if op == "fx":
            ref = str(command.get("ref") or ("new:" + str(event["edit"]) if cid == PP else ""))
            if not ref:
                return False
            requested = ref + "." + names[0]
        elif cid == PP and op in ("generator", "modulator") and type(command.get("index")) is int:
            requested = op + ":" + str(command["index"]) + "." + names[0]
        else:
            return False
    if not requested:
        return command.get("slot") == slot or command.get("parameter_id") == key
    if cid == PP:
        aliases = record.get("handles", {})
        scope = str(command.get("container", ""))
        scope = aliases.get(scope, scope)
        if "target" not in command and command.get("op") not in ("generator", "modulator"):
            requested = "fx:" + requested.removeprefix("fx:")
        return synth_ppslot.path(raw["model"], requested, aliases, scope) == target["raw_path"]
    from .synth_trace import serum_target

    address = str(target["bus"] * 100 + target["index"])
    return serum_target(requested, None, state, record) == f"FX{target['type']}:{address}.{target['param']}"


def _deleted(cid, event, cmd, record, prior_target):
    if cmd.get("action") != "delete" or cmd.get("op") != "fx":
        return False
    old = prior_target["ref"]
    ref = str(cmd.get("ref", ""))
    if cid == PP:
        # A member's local number may designate a different object in
        # every container. Follow the edit's full-address map, not aliases
        # recorded after a later delete/replace has recycled a local ID.
        actions = [row for row in record.get("changes", []) if "address_changes" in row]
        if actions:
            at = old
            for row in actions:
                if row["edit"] > event["edit"]:
                    break
                mapping = row["address_changes"]
                if row["edit"] == event["edit"]:
                    expected = prior_target["target"]
                    if at != old and expected.startswith("fx:" + old + "."):
                        expected = "fx:" + at + expected[3 + len(old) :]
                    return bool(
                        row.get("action") == "delete"
                        and row.get("input_ref") == ref
                        and row.get("input_container") == str(cmd.get("container", ""))
                        and at in mapping
                        and mapping[at] is None
                        and event.get("previous_target") in (prior_target["target"], expected)
                    )
                at = mapping.get(at, at)
                if at is None:
                    return False
            return False
        ref = ref.removeprefix("fx:")
        aliases = record.get("handles", {})
        ref = aliases.get(ref, ref)
        scope = str(cmd.get("container", ""))
        if scope and "/" not in ref:
            ref = aliases.get(scope, scope) + "/" + ref
        return bool(
            event.get("previous_target") == prior_target["target"]
            and (old == ref or old.startswith(ref + "/"))
            and any(
                row.get("removed_or_moved") == ref and row.get("action") == "delete"
                for row in record.get("changes", [])
            )
        )
    if event.get("old_ref") != old:
        return False
    addr = old.removeprefix("fx:")
    return any(
        q.get("edit") == event["edit"]
        and q.get("ref") == ref
        and q.get("address_changes", {}).get(addr, "missing") is None
        for q in record.get("changes", [])
    )


def _intent(cid, key, request, r, prior, expected, actual, old, now, raw):
    if request.get("source"):
        if (
            now
            and (not old or (cid == PP and old.get("target") != now.get("target")))
            and _source_restore(cid, request, r, expected, actual, now)
        ):
            # Undoing a container move via a complete, independently verified
            # archive puts the same slot back on its saved local address.
            return "restored"
        return None
    record = r.get("edit") or {}
    edits = request.get("edits") or []
    events = [
        ev
        for ev in record.get("automation_changes" if cid == PP else "fx_automation_changes", [])
        if key in (ev.get("parameter_id"), ev.get("previous_id"))
        and ev.get("action") not in ("retained", "already_exposed")
    ]
    if len(events) != 1:
        return None
    event = events[0]
    i = event["edit"]
    if type(i) is not int or not 0 <= i < len(edits):
        return None
    cmd = edits[i]
    kind = event.get("action")
    if old and not now:
        if kind == "destination_removed" and _deleted(cid, event, cmd, record, old):
            return "destination_removed"
        if (
            kind == "unassigned"
            and cmd.get("op") in ("expose", "automate")
            and (cmd.get("action") in ("remove", "unassign", "delete") or cmd.get("delete") is True)
            and _asked_target(cid, cmd, event, record, old, prior, raw)
        ):
            return "unassigned"
    if now and kind in ("exposed", "reassigned") and event.get("parameter_id") == key:
        if cid == PP and (event.get("explicit") is not True or event.get("target") != now.get("target")):
            return None
        if cmd.get("op") in ("expose", "automate") and not synth_owner.explicit(cmd):
            return None
        if _asked_target(cid, cmd, event, record, now, expected, raw):
            return "reassigned" if old else "reexposed"
    return None


def _qualify(cid, request, r, prior, expected, actual, raw):
    report = r["automation_report"]
    native = r["native"]
    verification = native.get("verification") or {}
    submitted = (r.get("converted") or {}).get("path") or r.get("output") or r.get("source")
    if (
        native.get("status") not in ("applied", "loaded")
        or native.get("receipt_pending") is not False
        or not native.get("inspect_request_id")
        or (native.get("receipt_id") and not native.get("settle_request_id"))
        or not submitted
        or os.path.normcase(native.get("preset_path") or "") != os.path.normcase(submitted)
        or not all(
            verification.get(k) is True
            for k in ("independent_readback_attempted", "independent_readback_matches", "sdk_setters_ok")
        )
        or not r.get("actual_revision")
        or not r.get("after", {}).get("component_sha256")
        or r.get("after", {}).get("state_unstable")
        or r.get("before", {}).get("state_unstable")
        or native.get("track_id") != r.get("track")
        or native.get("track_id") != r.get("instance", {}).get("track")
        or report.get("host_titles_unconfirmed")
        or report.get("host_points_edited") is not False
    ):
        return
    split = r.get("split_review", {})
    if split and (not split.get("branch_slots_match") or split.get("layout") == "flat"):
        return
    pre, post = r["lanes_before"], r["lanes_after"]
    rw = pre.get("automation_read_write") or {}
    if (
        any(x.get("lanes_not_checkable") != 0 for x in (pre, post))
        or rw != post.get("automation_read_write")
        or not all(type(rw.get(k)) is bool for k in ("read", "write"))
    ):
        return
    left, right = _index(pre["automated_parameters"]), _index(post["automated_parameters"])
    field = "automation_slots" if cid == PP else "fx_automation"
    old, want, now = (_index(state.get(field, [])) for state in (prior, expected, actual))
    host = _index(r.get("automation_controls" if cid == PP else "fx_controls", []))
    if want.keys() != now.keys() or host.keys() != now.keys():
        return
    for key, item in now.items():
        if not item.get("resolved") or item.get("slot") != _slot(cid, key):
            return
        if (
            _identity(want[key]) != _identity(item)
            or _identity(host[key]) != _identity(item)
            or host[key].get("host_status") != "observed"
        ):
            return
    written = {k for entries in (left, right) for k, item in entries.items() if item.get("point_count") != 0}
    if set(_index(report["curves"])) != written:
        return
    observed = _index(r.get("slot_observations", []))
    pending = []
    reasons = set()
    for row in report["curves"]:
        k, dest = row["parameter_id"], row["destination"]
        if (
            dest.get("verified") is True
            and row.get("identity_match") is True
            and row.get("points_match") is True
        ):
            if not _points(cid, k, row, pre, post, left.get(k), right.get(k), observed):
                return
            continue
        slot = _slot(cid, k)
        before, after = old.get(k), now.get(k)
        if (
            not slot
            or not (before or after)
            or before
            and (not before.get("resolved") or before.get("slot") != slot)
            or dest.get("reason")
            not in (
                "slot_target_exposed_or_detached",
                "phase_slot_destination_changed",
                "fx_controller_slot_reassigned_or_unassigned",
                "fx_target_removed_or_replaced",
                "previous_fx_slot_unresolved",
            )
        ):
            return
        # Same destination on a different ParamID is never evidence that
        # Cubase transferred a curve. Multi-slot ambiguity still needs review.
        if after and any(q.get("target") == after["target"] and other != k for other, q in old.items()):
            return
        if before and any(q.get("target") == before["target"] and other != k for other, q in now.items()):
            return
        count = _points(cid, k, row, pre, post, left.get(k), right.get(k), observed)
        if not count:
            return
        previous_title = left.get(k, {}).get("title")
        title = right.get(k, {}).get("title")
        empty = f"Automation slot {slot} > Slot {slot}" if cid == PP else None
        if before and before.get("expected_title") and not _label(previous_title, before["expected_title"]):
            return
        if after and (
            not _label(title, host[k].get("host", {}).get("title"))
            or after.get("expected_title")
            and not _label(title, after["expected_title"])
        ):
            return
        if cid == PP and ((not before and previous_title != empty) or (not after and title != empty)):
            return
        if cid == SERUM and (bool(before) != (k in left) or bool(after) != (k in right)):
            return
        action = _intent(cid, k, request, r, prior, expected, actual, before, after, raw)
        if not action:
            return
        reasons.add(dest["reason"])
        if row.get("visibility"):
            reasons.add("fx_lane_" + row["visibility"])
            if after:
                reasons.add("existing_curve_exposed")
        elif not row.get("identity_match"):
            reasons.add("host_curve_changed_or_unreadable")
        info = dict(
            parameter_id=k,
            action=action,
            prior=(before or {}).get("target"),
            now=(after or {}).get("target"),
            point_count=count,
            host_curve_transferred=False,
        )
        pending.append((row, info, previous_title))
    if not pending or not report["reasons"] or set(report["reasons"]) != reasons:
        return
    # Commit diagnostics only after every problematic curve and issue has a proof.
    report.update(reasons=[], binding_changes=[v for _, v, _ in pending])
    for row, info, previous_title in pending:
        d = row["destination"]
        d.pop("reason", None)
        d.update(
            verified=True,
            requested_change=info["action"],
            route_preserved=False,
            host_curve_transferred=False,
        )
        if row.get("visibility"):
            row.pop("slot_notice", None)
            row.update(slot_identity_match=True)
        elif not row.get("identity_match"):
            row.update(identity_match=True, title_before=previous_title, title_changed=True)
    r["automation_check"] = "binding_changed_points_preserved"


def confirm(cid, request, r, prior, expected, actual, raw, differences):
    if (
        cid not in (PP, SERUM)
        or r.get("automation_check") != "review_needed"
        or differences
        or not r.get("attempted")
    ):
        return
    try:
        _qualify(cid, request, r, prior, expected, actual, raw)
    except (LookupError, TypeError, ValueError, AttributeError):
        # An unfamiliar observation must retain the original conservative report.
        return
