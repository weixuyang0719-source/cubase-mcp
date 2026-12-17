"""Resolve musical names against a single observed patch. Never follow a recycled position."""

import re
from . import synth_serum as serum, synth_spire
from .synth_codec import PP, VITAL, SERUM, SPIRE, NEXUS


def destination(kind, index, field):
    short = {"pos": "TablePos", "wtpos": "TablePos", "cutoff": "Freq", "mix": "Wet"}.get(
        serum.token(field), field
    )
    short = serum.synth_proxy.parameter_name(kind, short)
    matches = [
        x.split(":")[1]
        for x in serum.IDS
        if x.startswith(kind + ":")
        and serum.token(x.split(":")[1][6:]) == serum.token(short.removeprefix("kParam"))
    ]
    return f"{kind}:{index}.{matches[0] if len(matches) == 1 else field}"


def forward(k, record):
    if not record:
        return k
    if not k.startswith("fx:"):
        return record.get("handles", {}).get(k, k)
    # 'fx:N' that the batch published as the alias of an added effect names that effect,
    # not whichever effect passed through address N before it. Same rule as the editor.
    name = record.get("numeric_aliases", {}).get(k)
    if name is not None:
        now = record.get("handles", {}).get(name)
        if now is not None:
            return now
    address = k.split(":", 1)[1]
    for step in record.get("changes", []):
        moved = step.get("address_changes", {})
        if address not in moved:
            continue
        if moved[address] is None:
            return None
        address = str(moved[address])
    return "fx:" + address


def serum_target(k, raw, state, record):
    who, field = k.rsplit(".", 1)
    native = re.fullmatch(r"(FX\w+):(\d+)", who)
    if native:
        who = "fx:" + native[2]
    key = forward(who, record)
    if key is None:
        raise ValueError("target_removed")
    if not key.startswith("fx:") and record is None:
        typ = re.fullmatch(r"(.+?)(?:\s*#(\d+)|\[(\d+)\])?", key)
        name = serum.token(typ[1]).removeprefix("fx/") if typ else ""
        pool = [r for r in state["fx"] if serum.token(r["type"]) == name]
        if pool:
            n = typ[2] or typ[3]
            if not n and len(pool) > 1:
                raise ValueError("Select one FX by ref or name with #2")
            if n and not 1 <= int(n) <= len(pool):
                raise ValueError("No such FX instance")
            key = pool[int(n or 1) - 1]["ref"]
    if key.startswith("fx:"):
        row = next((e for e in state["fx"] if e["ref"] == key), None)
        if row is None:
            raise ValueError("no_such_effect")
        typ = "FX" + row["type"]
        if native and native[1] != typ:
            raise ValueError("effect_type_changed")
        return destination(typ, key[3:], field)
    if re.fullmatch(r"\w+:\d+", who):
        label, i = who.split(":")
        return destination(label, i, field)
    kind, i, _ = serum.module(raw, who)
    return destination(kind, i, field)


def vital_target(k, state):
    from .synth_vital_actions import target

    return target(k, state["params"])


def one(cid, raw, state, k, record):
    if cid == SERUM:
        return serum_target(k, raw, state, record)
    if cid == VITAL:
        return vital_target(k, state)
    if cid == SPIRE:
        return synth_spire.canonical_target(k)
    if cid == PP:
        from . import synth_ppslot

        try:
            data = synth_ppslot.path(raw["model"], k, (record or {}).get("handles"))
            return synth_ppslot.resolve(raw["model"], data)["target"]
        except (KeyError, IndexError, ValueError, TypeError):
            # Modulation-only paths need not be valid automation endpoints.
            if k in state.get("modulators_by_target", {}):
                return k
            raise
    raise ValueError("matrix_not_exposed")


def _phase_index(raw, state):
    """Inner master and proxy nodes can describe a single control in two vocabularies."""
    table = {}

    def canonical(key):
        # The reviewed inventory already uses native leaf paths. Only these
        # mirrors need another resolution pass through a nested host.
        if not (
            key.startswith("rack:")
            and key.endswith((".master.mix", ".master.gain"))
            or key.startswith("fx:")
            and ".macro_modulation_sources." in key
        ):
            return key
        try:
            return one(PP, raw, state, key, None)
        except (KeyError, IndexError, ValueError, TypeError):
            return key

    for name, routes in state.get("modulators_by_target", {}).items():
        key = canonical(name) if name.startswith(("rack:", "fx:")) else name
        table.setdefault(key, []).extend(routes)
    slots = {}
    for row in state.get("automation_slots", []):
        if row.get("resolved") and row.get("parameter_id") is not None:
            slots.setdefault(canonical(row["target"]), []).append(row["parameter_id"])
    return table, slots


def report(result, cid, raw, state, query, record=None, *, phase="current"):
    if not query:
        return
    if cid == NEXUS:
        from . import synth_nexus_macro as macros

        key = "trace_before" if phase == "before" else "trace"
        rack = (
            (result.get("rack_after") or record or {})
            if phase in ("planned", "observed", "serialized")
            else result.get("rack") or {}
        )
        links = macros.trace(rack, query)
        if links:
            result[key] = links["links"] if isinstance(query, list) else links["links"][query]
            result[key + "_info"] = {"phase": phase, "basis": links["basis"]}
            if links.get("issues"):
                result[key + "_info"]["unresolved"] = links["issues"]
            return
    multiple = isinstance(query, list)
    data = {}
    paths = {}
    reverse = state.get("modulators_by_target", {})
    if cid == PP:
        reverse, slots = _phase_index(raw, state)
    for value in query if multiple else [query]:
        k = str(value)
        try:
            path = one(cid, raw, state, k, record)
            ids = reverse.get(path, [])
            links = {str(n): state["modulations"][str(n)] for n in ids}
            paths[k] = {"target": path, "status": "linked" if links else "no_matching_link"}
            if cid == PP:
                ids = slots.get(path, [])
                if ids:
                    paths[k]["exposed_parameter_ids"] = ids
            if cid == SERUM and path.startswith("FX"):
                ids = [
                    e["parameter_id"]
                    for e in state.get("fx_automation", [])
                    if e.get("resolved")
                    and path == f"FX{e['type']}:{e['bus'] * 100 + e['index']}.{e['param']}"
                ]
                if ids:
                    paths[k]["exposed_parameter_ids"] = ids
            if cid == PP:
                info = paths[k]
                info["modulation_status"] = info["status"]
                info["automation_status"] = "exposed" if ids else "not_exposed"
                info["automation_basis"] = "patch_slot"
                if ids and not links:
                    info["status"] = "automation_exposed"
            data[k] = links
        except (KeyError, ValueError, TypeError, StopIteration, IndexError) as exc:
            data[k] = {}
            paths[k] = {"status": "unresolved", "reason": str(exc) or "unknown_target"}
            if cid == PP:
                paths[k].update(modulation_status="unresolved", automation_status="unresolved")
    key = "trace_before" if phase == "before" else "trace"
    result[key] = data if multiple else data[str(query)]
    result[key + "_info"] = dict(phase=phase, targets=paths)
