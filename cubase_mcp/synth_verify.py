"""Host curves and synth destinations are different layers. Observe both, never write lanes."""

import hashlib
import json

from .synth_codec import PP, SERUM, VITAL
from . import synth_vital_lanes
from .synth_proxy import slot_of
from . import synth_ppslot


def digest(obj):
    return hashlib.sha256(
        json.dumps(
            obj,
            sort_keys=True,
            separators=(",", ":"),
            ensure_ascii=False,
            allow_nan=False,
        ).encode("utf8")
    ).hexdigest()


def _stored_owner(session, scope):
    """A complete native frame is a comparison witness, never an SDK conversion.

    A partial frame or an unsupported owner extension can use the full lane
    reader. Identity, host, modal and transport failures must propagate.
    """
    from .core.automation import _rows, _token
    from .synth_owner import evidence
    from .adapters.removal_reads import _check_host

    reply = session.call(scope.binding_wire)
    _check_host(reply, scope.project)
    observed = evidence(reply, scope, allow_missing=True)
    if not observed or observed.get("status") not in ("written", "empty", "absent"):
        return None
    # A genuinely empty or absent lane disagrees with a nonzero inventory.
    # Preserve the conflict instead of trying to find an older matching frame.
    if observed["status"] == "written":
        row = reply["parameter_owner_key_observation"]
        frame = row["stored_point_frame"]
        if (
            not _token(row.get("lane_canonical"))
            or row.get("truncated")
            or row.get("cycle")
            or row.get("query_failed")
            or reply.get("reply_truncated")
            or row.get("traversal_complete", True) is not True
            or row.get("owner_collection_match_count", 1) != 1
            or frame.get("error")
            or _rows(frame["points"]) is None
        ):
            return None
        # _rows validates the raw id/time/value/flags/property and shape fields.
        # The hash from evidence covers the *entire* native frame, not projected
        # values. A canonical token is not a reusable public lane_generic ID.
        observed["owner_lane"] = row["lane_canonical"]
    return dict(plugin_id=scope.plugin_id, parameter_id=scope.parameter_id, owner_frame=observed)


def inventory(studio, pid, cp=None, *, exposed_ids=None, raw_ids=(), public_ids=()):
    """Pin one fresh instance. Keep the comparison source stable across an edit."""
    if hasattr(studio, "_plugin_automation_rw") and hasattr(studio, "mailbox"):
        from .core.automation import (
            read_plugin_automation_lanes,
            read_plugin_automation_points,
            _plugin_scope,
        )
        from .core.host import active_project
        from .core.mailbox import BridgeError
        from .core.batch_scope import fresh_reads

        with fresh_reads(), studio.mailbox.session() as session:
            project = active_project(session)
            result = dict(read_plugin_automation_lanes(session, project, pid, checkpoint=cp))
            result["automation_read_write"] = studio._plugin_automation_rw(session, project, pid)
            owner_capable = result.get("section") == "Instrument" and project.supports(
                "inspect_mixer_automation_parameter_bindings"
            )

            def points(key):
                # public_ids / raw_ids transfer the evidence *kind*, never
                # cached point data, plugin identity or controller state.
                prefer = owner_capable and (key in raw_ids or key not in public_ids)
                if prefer:
                    raw = _stored_owner(session, _plugin_scope(project, pid, key))
                    if raw is not None:
                        return raw
                    if cp:
                        cp()
                try:
                    return read_plugin_automation_points(session, project, pid, key)
                except BridgeError as exc:
                    # Keep the old narrow fallback for the controller cache
                    # conflict. Never retry the same unavailable owner read.
                    if (
                        prefer
                        or exposed_ids is None
                        or "native_parameter_cache_vs_SDK_normalized_value_not_joined" not in str(exc)
                    ):
                        raise
                    if cp:
                        cp()
                    scope = _plugin_scope(project, pid, key)
                    if scope.section != "Instrument":
                        raise
                    raw = _stored_owner(session, scope)
                    if raw is None:
                        raise
                    return raw

            return _inventory(result, pid, cp, points, exposed_ids=exposed_ids)
    return _inventory(
        studio.automation_read("plugin_parameter", plugin_id=pid),
        pid,
        cp,
        lambda key: studio.automation_read("plugin_parameter", plugin_id=pid, parameter_id=key),
        exposed_ids=exposed_ids,
    )


def _inventory(result, pid, cp, read_points, *, exposed_ids=None):
    out = {
        k: result.get(k)
        for k in (
            "automated_parameters",
            "lanes_not_checkable",
            "automation_read_write",
        )
    }
    if exposed_ids is not None and out["automated_parameters"]:
        # Serum may keep a now-detached parameter in the formal inventory as
        # non-writable. A point read through the writer join must not be used.
        inactive = [
            row
            for row in out["automated_parameters"]
            if slot_of(row.get("parameter_id"))
            and row["parameter_id"] not in exposed_ids
            and row.get("writer_eligible") is False
        ]
        if inactive:
            out["inactive_fx_lanes"] = inactive
            out["automated_parameters"] = [row for row in out["automated_parameters"] if row not in inactive]
    indexes = {}
    for p in out["automated_parameters"] or []:
        n = p.get("point_count")
        key = p.get("parameter_id")
        if n == 0 or key is None or n is None:
            continue
        if cp:
            cp()
        # A drift or unavailable parameter prevents a positive claim. A modal,
        # mailbox or ownership failure escapes to the batch guard without replay.
        try:
            r = read_points(key)
        except ValueError as exc:
            indexes[str(key)] = {"error": str(exc)}
            continue
        if "owner_frame" in r and r.get("plugin_id") == pid and r.get("parameter_id") == key:
            raw = r["owner_frame"]
            if (
                raw.get("status") == "written"
                and raw.get("point_count") == n
                and raw.get("owner_frame_sha256")
            ):
                indexes[str(key)] = dict(
                    count=n,
                    sha256=raw["owner_frame_sha256"],
                    source="native_owner_frame",
                    **({"owner_lane": raw["owner_lane"]} if "owner_lane" in raw else {}),
                )
            else:
                indexes[str(key)] = dict(error="Cannot verify the stored curve through the host owner")
            continue
        if r.get("plugin_id") != pid or r.get("parameter_id") != key or len(r.get("points") or []) != n:
            indexes[str(key)] = {"error": "Curve identity, size or availability changed during read"}
            continue
        points = [
            {
                k: x[k]
                for k in (
                    "id",
                    "project_seconds",
                    "normalized",
                    "shape_kind",
                    "shape_parameters",
                    "curve_shape",
                )
                if k in x
            }
            for x in r["points"]
        ]
        if not all("normalized" in x and "project_seconds" in x for x in points):
            indexes[str(key)] = {"error": "No authoritative point values"}
            continue
        indexes[str(key)] = {
            "lane": r.get("lane_id"),
            "sha256": digest(points),
            "count": len(points),
        }
    if indexes:
        out["curves"] = indexes
    return out


def _serum_macro_routes(o, number):
    result = []
    source = f"macro {number}"
    for slot, link in o.get("modulations", {}).items():
        if source not in link.get("source", []):
            continue
        dest = link.get("destination") or {}
        kind = dest.get("destModuleTypeString", "")
        result.append(
            dict(
                slot=str(slot),
                roles=[i for i, x in enumerate(link["source"]) if x == source],
                type=kind,
                id=dest.get("destModuleID"),
                param=dest.get("destModuleParamName"),
                parameter_index=dest.get("destModuleParamID"),
            )
        )
    return sorted(result, key=lambda x: x["slot"])


def serum_bindings(key, before, after, changes):
    if type(key) is int and before.get("version") == after.get("version") == "2.0.20":
        # Fixed controller ParamIDs read on this version. FX Param N aliases
        # are dynamic and must never be approved from their titles alone.
        for base, size, last, name in [
            (3000000, 4, 7, "Env"),
            (4000000, 10, 4, "LFO"),
            (2000003, 2, 0, "VoiceFilter"),
        ]:
            i, offset = divmod(key - base, 1000)
            tag = name + str(i)
            if (
                0 <= i < size
                and offset <= last
                and all(tag in s.get("modules", {}) for s in (before, after))
            ):
                return dict(verified=True, scope="fixed_serum_parameter", module=tag, parameter_id=key)
        if key in (1000039, 1001039, 1002039):
            osc = "Oscillator" + str((key - 1000039) // 1000)
            if all(
                any(k.startswith("WTOsc") for k in state.get("oscillators", {}).get(osc, {}))
                and state["oscillators"][osc].get("params", {}).get("kParamType") is None
                for state in (before, after)
            ):
                return dict(verified=True, scope="fixed_serum_wt_position", module=osc, parameter_id=key)
    if not (type(key) is int and 7000000 <= key <= 7007000 and key % 1000 == 0):
        # Unresolved FX slots / matrix assignments cannot be inferred from
        # the plugin parameter title.
        return {"verified": False, "reason": "published_parameter_route_not_resolved"}
    number = (key - 7000000) // 1000 + 1
    prior = _serum_macro_routes(before, number)
    now = _serum_macro_routes(after, number)
    expected = []
    remap = []
    for link in prior:
        nxt = link.copy()
        if link["type"].startswith("FX"):
            address = str(link["id"])
            for step in changes:
                addr = step.get("address_changes", {})
                if address in addr:
                    if addr[address] is None:
                        return {
                            "verified": False,
                            "reason": "macro_destination_replaced_or_removed",
                            "prior": prior,
                            "now": now,
                        }
                    address = str(addr[address])
            nxt["id"] = int(address)
            if link["id"] != nxt["id"]:
                remap.append(
                    {
                        "slot": link["slot"],
                        "from": link["id"],
                        "to": nxt["id"],
                        "module": nxt["type"],
                    }
                )
        expected.append(nxt)
    report = dict(macro=number, verified=expected == now, prior=prior, now=now, remapped=remap)
    if expected != now:
        report.update(reason="macro_destination_changed")
    elif any(q["slot"] in {t.get("slot") for t in after.get("inactive_matrix_targets", ())} for q in now):
        report.update(verified=False, reason="macro_destination_on_inactive_source")
    return report


def _phase_bound(state, route):
    """Map a modulation target to an instance, retaining its type across moves."""
    path = route["target_address"]
    if path.startswith("fx:"):
        ref = path[3:].split(".", 1)[0]
        hits = [x for x in state["fx"] if x["ref"] == ref]
        return (path, hits[0]["type_id"]) if len(hits) == 1 else (path, None)
    entries = route.get("target", {}).get("path", {}).get("entries", [])
    if not entries:
        return (path, None)
    scope = state.get("containers", {}).get(route.get("container"), state)
    if entries[:2] == ["voice", "modules"] and len(entries) > 2:
        kind, slot = "generators", entries[2]
    elif entries[:1] == ["modulators"] and len(entries) > 1:
        kind, slot = "modulators", entries[1]
    elif entries[0] in ("macros", "lanes", "voice", "master"):
        return (path, entries[0])
    else:
        return (path, None)
    hit = [x for x in scope.get(kind, []) if str(x["array_index"]) == slot]
    return (path, hit[0]["type"] if len(hit) == 1 else None)


def phase_impact(before, after, edits):
    changes = [
        e for e in edits if e.get("action") in ("move", "replace", "delete", "add") or e["op"] == "layer"
    ]
    if not changes:
        return []
    issues = []
    for scope, body in [("", before), *before.get("containers", {}).items()]:
        new = after.get("containers", {}).get(scope, {}) if scope else after
        if not scope and ("automation_slots" in before and "automation_slots" in after):
            # Dynamic assignments read back in the component, with a
            # separate identity check for each actual host curve below.
            unresolved = [q for q in after["automation_slots"] if not q.get("resolved")]
            if any(q not in before["automation_slots"] for q in unresolved):
                issues.append("unknown_dynamic_slot_target")
        elif body.get("automation") != new.get("automation") and (
            body.get("automation") or new.get("automation")
        ):
            issues.append("internal_automation_changed")
    # Native links are scoped by host id. A new or explicitly removed
    # link is checked against the authored state by preset_differences.
    old = before.get("modulations", {})
    if not old and before.get("routing"):
        issues.append("inspect_dynamic_routes")
    for key, v in after.get("modulations", {}).items():
        if not _phase_bound(after, v)[1]:
            issues.append("inspect_dynamic_routes")
    if not any(q.get("op") == "mod" or q.get("action") in ("delete", "replace") for q in edits):
        for k, v in old.items():
            nxt = after.get("modulations", {}).get(k)
            if (
                not nxt
                or _phase_bound(before, v) != _phase_bound(after, nxt)
                or v.get("source") != nxt.get("source")
            ):
                issues.append("graph_links_changed")
    return list(dict.fromkeys(issues))


def phase_bindings(key, before, after):
    if key in (413, 414, 418, 419, 423, 424, 5124, 5125, 5126, 5127, 5128, 5129):
        return {"verified": True, "scope": "fixed_phase_plant_lane"}
    if type(key) is int and 427 <= key <= 434:

        def targets(s):
            return sorted(
                _phase_bound(s, e)
                for e in s.get("modulations", {}).values()
                if not e.get("container")
                and e.get("source_address") == f"macros.{key - 427}.modulation_source"
            )

        a, b = targets(before), targets(after)
        ok = a == b and all(k for p, k in a)
        out = dict(verified=ok, scope="fixed_phase_plant_macro", macro=key - 426, prior=a, now=b)
        if not ok:
            out["reason"] = "macro_destination_changed"
        return out
    return {"verified": False, "reason": "unmapped_semantic_target"}


def _effect_signature(item, phase=False, controlled=None):
    """Match an effect's own settings independently of power and its rack address."""
    payload = dict(item.get("params") or {})
    if controlled:
        payload.pop(controlled, None)
    if phase:
        ui = dict(payload.pop("defaults", {}) or {})
        for key in ("enabled", "minimized", "parent_group"):
            ui.pop(key, None)
        payload["defaults"] = ui
        return digest([item.get("type_id"), item.get("label"), payload])
    payload.pop("kParamEnable", None)
    return digest([item["type"], payload])


def _same_published_effect(prior, actual, item, controlled, old, now):
    """A fixed local address alone is insufficient for a whole-preset load.

    Require the controlled parameter plus a second independent published
    control on this particular module, its entire mapping left in place,
    one instance of the kind on this bus, and every other peer unchanged.
    """
    bus, ref = item.get("bus"), item.get("ref")
    if bus is None or ref is None:
        return False
    for group in (old, now):
        here = [q for q in group if q.get("bus") == bus]
        if len(here) != 1 or here[0].get("ref") != ref:
            return False
    if [q for q in old if q["ref"] != ref] != [q for q in now if q["ref"] != ref]:
        return False

    def bindings(state):
        links = [q for q in state.get("fx_automation", []) if q.get("ref") == ref]
        if any(
            not q.get("resolved")
            or q.get("bus") != bus
            or q.get("type") != item.get("type")
            or not q.get("param")
            or q.get("parameter_id") is None
            or q.get("param_index") is None
            for q in links
        ):
            return []
        return sorted((q["parameter_id"], q["param_index"], q["param"]) for q in links)

    rows = bindings(prior)
    names = {q[2] for q in rows}
    return (
        controlled in names
        and len(names) >= 2
        and len({q[0] for q in rows}) == len(rows)
        and len({q[1] for q in rows}) >= 2
        and rows == bindings(actual)
    )


def _effect_match(prior, actual, ref, kind, phase=False, controlled=None):
    """Require a unique type or an unambiguous same-type payload in both states.

    This verifies an observable semantic destination, not object persistence.
    Local IDs alone do not prove that an effect carried over between presets.
    """
    kind_field = "type_id" if phase else "type"
    fx = [e for e in prior.get("fx", []) if e.get("ref") == ref]
    if not kind or len(fx) != 1 or fx[0].get(kind_field) != kind:
        return None
    item = fx[0]

    def peers(s):
        return [
            q
            for q in s.get("fx", ())
            if q.get(kind_field) == kind and (not phase or q.get("container") == item.get("container"))
        ]

    old, now = peers(prior), peers(actual)
    previous = _effect_signature(item, phase)
    if len(old) == len(now) == 1:
        method = "unique_type"
    else:
        old = [q for q in old if _effect_signature(q, phase) == previous]
        now = [q for q in now if _effect_signature(q, phase) == previous]
        method = "unique_non_bypass_settings"
        if len(old) != 1 or len(now) != 1:
            # Use an independent fingerprint of the other controls only if
            # even that smaller set identifies exactly one peer at each end.
            if not controlled:
                return None
            key = _effect_signature(item, phase, controlled)
            old = [q for q in peers(prior) if _effect_signature(q, phase, controlled) == key]
            now = [q for q in peers(actual) if _effect_signature(q, phase, controlled) == key]
            method = "unique_other_controls"
            if len(old) != 1 or len(now) != 1:
                # A grouped Phase Plant copy may differ only in its Mix
                # control. For a fixed address require the same lane/group
                # and all its peers untouched. A flat slot number won't do.
                stable_serum = not phase and _same_published_effect(
                    prior, actual, item, controlled, peers(prior), peers(actual)
                )
                if not phase and not stable_serum:
                    return None

                def locality(q):
                    return q.get("lane"), q.get("group")

                def other_peers(state):
                    return {q["ref"]: q for q in peers(state) if q["ref"] != ref}

                if stable_serum:
                    old = [item]
                    now = [q for q in peers(actual) if q["ref"] == ref]
                    method = "same_bus_and_independent_assignments"
                else:
                    old = [q for q in old if locality(q) == locality(item)]
                    now = [q for q in now if locality(q) == locality(item)]
                    if (
                        len(old) != 1
                        or len(now) != 1
                        or now[0].get("ref") != ref
                        or not all(item.get(k) is not None for k in ("lane", "group"))
                        or other_peers(prior) != other_peers(actual)
                    ):
                        return None
                    method = "fixed_group_and_unchanged_peers"
    q = now[0]
    if not q.get("ref") or len([r for r in actual.get("fx", ()) if r.get("ref") == q["ref"]]) != 1:
        return None
    return dict(
        method=method,
        previous=ref,
        current=q["ref"],
        kind=kind,
        power_changed=item.get("bypass") != q.get("bypass"),
        other_settings_changed=previous != _effect_signature(q, phase),
        location_changed=any(item.get(k) != q.get(k) for k in ("ref", "bus", "lane", "index", "group")),
    )


def _serum_file_binding(key, prior, actual, review):
    check = serum_bindings(key, prior, actual, [])
    if not check.get("macro"):
        return check
    matches = {}
    expected = {}
    for link in check["prior"]:
        if not link["type"] or link["id"] is None or not link["param"]:
            return review
        if link["type"].startswith("FX"):
            ref = f"fx:{link['id']}"
            if ref in matches:
                if matches[ref]["kind"] != link["type"][2:]:
                    return review
                continue
            proof = _effect_match(prior, actual, ref, link["type"][2:], controlled=link["param"])
            if not proof:
                check.update(verified=False, reason="preset_destination_missing_or_ambiguous", ref=ref)
                return check
            if any(v["current"] == proof["current"] for v in matches.values()):
                return review
            matches[ref] = proof
            address = str(proof["current"])
            if not address.startswith("fx:") or not address[3:].isdigit():
                return review
            expected[str(link["id"])] = int(address[3:])
    if matches:
        check = serum_bindings(key, prior, actual, [{"address_changes": expected}])
        check.update(scope="observed_macro_destinations", effect_correspondence=list(matches.values()))
    return check


def _serum_proxy_check(key, prior, actual, changes, loaded):
    """A fixed VST3 slot and a movable internal target must BOTH correspond."""

    def assignment(s):
        rows = [row for row in s.get("fx_automation", []) if row.get("parameter_id") == key]
        return rows[0] if len(rows) == 1 else None

    old = assignment(prior)
    now = assignment(actual)
    out = dict(verified=False, scope="serum_fx_controller_slot", parameter_id=key, prior=old, now=now)
    if not old:
        return dict(out, reason="previous_fx_slot_unresolved")
    if not old.get("resolved"):
        # No control name, yet bus / slot / fxID / paramIndex / effect type identify the
        # binding. A missing effect or an unknown table shape has no ref and stays unapproved.
        if not (old.get("ref") and old.get("type") and type(old.get("param_index")) is int):
            return dict(out, reason="previous_fx_slot_unresolved")
        out["scope"] = "serum_fx_controller_slot_raw"
    address = 100 * old["bus"] + old["index"]
    if not loaded:
        for step in changes:
            moved = step.get("address_changes", {})
            address = moved.get(str(address), address)
            if address is None:
                return dict(out, reason="fx_target_removed_or_replaced")
    else:
        proof = _effect_match(prior, actual, old["ref"], old["type"], controlled=old.get("param"))
        if not proof:
            return dict(out, reason="preset_destination_missing_or_ambiguous")
        out["effect_correspondence"] = [proof]
        address = int(proof["current"].split(":")[1])
    target = f"fx:{address}"
    matching = [
        item
        for item in actual.get("fx_automation", ())
        if item.get("ref") == target
        and all(item.get(k) == old.get(k) for k in ("type", "param_index", "param", "resolved"))
    ]
    out["expected_ref"] = target
    if not now or now not in matching:
        if len(matching) == 1:
            return dict(
                out,
                reason="fx_target_changed_parameter_id",
                new_parameter_id=matching[0]["parameter_id"],
                host_curve_transferred=False,
            )
        return dict(out, reason="fx_controller_slot_reassigned_or_unassigned")
    return dict(out, verified=True, moved_with_effect=old["ref"] != target)


def _file_target_check(cid, key, prior, actual):
    """Compare concrete observed destinations across whole preset loads.

    A saved file contains its own local identifiers. A matching numeric slot
    on its own is never proof of the same plug-in-internal effect.
    """
    review = {"verified": False, "reason": "preset_replacement_review_destination"}
    if cid == PP:
        check = phase_bindings(key, prior, actual)
        if not check["verified"] or not check.get("macro"):
            return check
        # The top-level macro number is fixed. Compare exactly the modules
        # it actually points at. A different, unrelated layer is immaterial.
        source = "macros.%d.modulation_source" % (check["macro"] - 1)

        matches = {}

        def endpoints(s):
            records = {}
            for route in s.get("modulations", {}).values():
                if route.get("container") or route.get("source_address") != source:
                    continue
                target = route["target_address"]
                if target.startswith("fx:"):
                    ref = target[3:].split(".", 1)[0]
                    row = [u for u in s["fx"] if u["ref"] == ref]
                    if len(row) != 1:
                        return None
                    proof = _effect_match(
                        prior,
                        actual,
                        ref,
                        row[0].get("type_id"),
                        phase=True,
                        controlled=target.split(".", 1)[-1],
                    )
                    if not proof or proof["current"] != ref:
                        return None
                    matches[ref] = proof
                    records[target] = (proof["kind"], ref)
                elif target.startswith(("voice.modules.", "modulators.")):
                    voice = target.startswith("voice.modules.")
                    idx = target.split(".")[2 if voice else 1]
                    row = [
                        u for u in s["generators" if voice else "modulators"] if str(u["array_index"]) == idx
                    ]
                    if len(row) != 1:
                        return None
                    records[target] = digest(row[0])
                else:
                    # A master / lane / macro parameter is addressed by
                    # path and cannot be reassigned to another effect.
                    if not target.startswith(("master.", "lanes.", "macros.", "voice.")):
                        return None
                    records[target] = target
            return records

        a, b = endpoints(prior), endpoints(actual)
        check["effect_correspondence"] = list(matches.values())
        check["loaded_targets_match"] = a is not None and a == b
        check["loaded_target_payloads_match"] = check["loaded_targets_match"] and not any(
            m["power_changed"] or m["other_settings_changed"] for m in matches.values()
        )
        if not check["loaded_targets_match"]:
            check.update(verified=False, reason="preset_destination_module_changed")
        return check
    if cid == SERUM:
        return _serum_file_binding(key, prior, actual, review)
    if cid == VITAL:
        return synth_vital_lanes.binding(key, prior, actual)
    return review


def consequence(r, edits):
    """Advisories about existing routes do not turn a confirmed load into a failed write."""
    report = r["automation_report"]
    reasons = set(report.get("reasons", []))
    if "channel_read_write_changed" in reasons:
        report["interference"] = "channel_or_automation_switch_changed"
        return True
    for curve in report.get("curves", []):
        if curve.get("count_changed") is True:
            report["interference"] = "stored_points_changed"
            return True
        key = str(curve["parameter_id"])
        a, b = (r.get(k, {}).get("curves", {}).get(key) or {} for k in ("lanes_before", "lanes_after"))
        if (
            a.get("sha256")
            and b.get("sha256")
            and a.get("source") == b.get("source")
            and a["sha256"] != b["sha256"]
        ):
            report["interference"] = "stored_points_changed"
            return True
    requested = any(x.get("op") in ("automate", "expose") or "expose" in x for x in edits)
    if requested and reasons.intersection({"fx_host_titles_need_review", "phase_slot_title_unconfirmed"}):
        report["binding_unconfirmed"] = True
        return True
    return False


def _switches(probe):
    value = probe.get("automation_read_write")
    if not isinstance(value, dict):
        return value
    return tuple(value.get(k) for k in ("channel_id", "read", "write"))


def assess(cid, prior, actual, pre, post, edits, receipt, *, loaded_source=False):
    issues = []
    if pre.get("lanes_not_checkable") != 0 or post.get("lanes_not_checkable") != 0:
        issues.append("lane_inventory_incomplete")
    a, b = pre.get("automated_parameters"), post.get("automated_parameters")
    if a is None or b is None:
        issues.append("lane_inventory_missing")
    if _switches(pre) != _switches(post):
        issues.append("channel_read_write_changed")
    rows = {}
    before = {r.get("parameter_id"): r for r in a or []}
    after = {r.get("parameter_id"): r for r in b or []}
    for target in (a or []) + (b or []):
        key = target.get("parameter_id")
        if key is None or target.get("point_count") is None:
            issues.append("unknown_lane_identity_or_count")
            continue
        if target["point_count"] != 0:
            rows[key] = target
    details = []
    for key in rows:
        entry = dict(parameter_id=key)
        pa, pb = before.get(key), after.get(key)
        if pa and pb:
            na, nb = pa.get("point_count"), pb.get("point_count")
            if type(na) is int and type(nb) is int and min(na, nb) >= 0 and na != nb:
                entry.update(count_changed=True, before_count=na, after_count=nb)
        ca = pre.get("curves", {}).get(str(key))
        cb = post.get("curves", {}).get(str(key))
        same_points = bool(ca and ca.get("sha256") and ca == cb)
        entry.update(
            points_match=same_points,
            identity_match=pa == pb,
            title=rows[key].get("title"),
        )
        if cid == SERUM and slot_of(key):
            x = _serum_proxy_check(key, prior, actual, receipt.get("changes", []), loaded_source)
        elif cid == PP and synth_ppslot.slot_of(key):
            x = synth_ppslot.compare(
                key, prior, actual, receipt.get("automation_changes", []), loaded=loaded_source
            )
        elif loaded_source:
            x = _file_target_check(cid, key, prior, actual)
        elif cid == SERUM:
            x = serum_bindings(key, prior, actual, receipt.get("changes", []))
        elif cid == PP:
            x = phase_bindings(key, prior, actual)
        elif cid == VITAL:
            x = synth_vital_lanes.binding(key, prior, actual)
        else:
            x = {"verified": False, "reason": "unmapped_semantic_target"}
        if pa and pb and pa.get("title") != pb.get("title"):
            # The title is for presentation. Point identity and semantic
            # destination are checked separately, even for an unchanged title.
            entry.update(title_before=pa.get("title"), title_changed=True)
            entry["identity_match"] = {k: v for k, v in pa.items() if k != "title"} == {
                k: v for k, v in pb.items() if k != "title"
            }
        if cid == SERUM and slot_of(key) and bool(pa) != bool(pb):
            # Serum reports an unassigned proxy as hidden/read-only. A slot
            # leaving the inventory does not prove any change to its points.
            state = "no_longer_reported" if pa else "now_reported"
            entry.update(
                visibility=state,
                points_match=None,
                before_count=pa and pa.get("point_count"),
                after_count=pb and pb.get("point_count"),
            )
            issues.append("fx_lane_" + state)
        elif not same_points or not entry["identity_match"]:
            issues.append("host_curve_changed_or_unreadable")
        entry["destination"] = x
        if not x["verified"]:
            issues.append(x["reason"] if "reason" in x else "changed_links")
        details.append(entry)
    if cid == PP:
        issues.extend(
            phase_impact(prior, actual, [{"op": "load", "action": "replace"}] if loaded_source else edits)
        )
    skipped = sum(p.get("point_count") == 0 for p in a or [])
    label = (
        "review_needed"
        if issues
        else "curves_and_routes_preserved"
        if details
        else "no_written_points"
        if skipped
        else "no_existing_lanes"
    )
    return label, dict(
        curves=details,
        empty_lanes=skipped,
        reasons=list(dict.fromkeys(issues)),
        host_points_edited=False,
    )
