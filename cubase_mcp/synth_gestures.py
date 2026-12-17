"""Short musical gestures translated into the existing, ordered editor operations.

A rack reference names one instance within a job. Expanding a multi-target
gesture happens *before* any topology, protection, or automation indexing.
"""

import re

from .synth_codec import PP, SERUM, VITAL


def _links(links):
    if not isinstance(links, dict):
        return links
    return [dict(v, target=k) if isinstance(v, dict) else dict(target=k, amount=v) for k, v in links.items()]


def _phase_macro(value):
    if isinstance(value, str):
        match = re.fullmatch(r"macro(?:\s*:\s*|\s+|_)?(\d+)", value.strip(), re.I)
        if match:
            return "macro:" + match[1]


def _phase_link(row, where):
    # Preserve PP's native indices, container scope, named refs and plain amount.
    if "slot" in row or row.get("delete"):
        raise ValueError(f"{where}: Phase Plant uses stable_index or ref. Remove with op=mod, action=delete")
    if isinstance(row.get("amount"), str) and row["amount"].strip().endswith("%"):
        raise ValueError(f"{where}: use a Phase Plant native amount, e.g. 0.18")
    row["source"] = _phase_macro(row.get("source")) or row["source"]


def expand(cid, edits):
    if cid not in (SERUM, PP, VITAL):
        return edits, None
    result, origins = [], []
    for i, op in enumerate(edits):
        q = dict(op)
        if cid == VITAL:
            # Let Vital handle per-target errors, relationship updates and protected slots.
            if q.get("op") == "bind":
                q["op"] = "mod"
                if "targets" in q:
                    q["targets"] = _links(q["targets"])
                elif isinstance(q.get("target"), list):
                    q["targets"] = q.pop("target")
            result.append(q)
            origins.append(dict(edit=i))
            continue
        if q.get("op") == "fx":
            a = q.get("action")
            if a in ("bypass", "unbypass", "enable", "disable"):
                q.setdefault("bypass", a in ("bypass", "disable"))
                q["action"] = "set"
            elif a == "remove":
                q["action"] = "delete"
            if cid == SERUM and not a and ("before" in q or "after" in q):
                q["action"] = "move"
        phase_bind = cid == PP and q.get("op") == "bind" and _phase_macro(q.get("source"))
        if phase_bind or (cid == SERUM and q.get("op") in ("mod", "bind")):
            q["op"] = "mod"
            if isinstance(q.get("target"), list) and "targets" not in q:
                q["targets"] = q.pop("target")
            if "targets" in q:
                links = _links(q.pop("targets"))
                if "target" in q or q.get("delete"):
                    raise ValueError(f"edit[{i}]: use targets by itself to add or adjust modulation links")
                if not isinstance(links, list) or not links:
                    if phase_bind:
                        raise ValueError(
                            f"edit[{i}]: use targets like " + '{"fx:2.mix":0.18,"fx:3.mix":0.1}'
                        )
                    raise ValueError(
                        f"edit[{i}]: use targets like " + '{"WT A.pos":26,"Filter 1.cutoff":18}'
                    )
                used = set()
                for n, link in enumerate(links):
                    if isinstance(link, str):
                        link = {"target": link}
                    if not isinstance(link, dict) or not link.get("target"):
                        raise ValueError(f"edit[{i}].targets[{n}] needs a destination")
                    row = {**q, **link}
                    row["op"] = "mod"
                    if phase_bind:
                        _phase_link(row, f"edit[{i}].targets[{n}]")
                        if row.get("action", "set") == "set":
                            for key in ("ref", "index", "stable_index", "current_index"):
                                if key in row:
                                    mode = (
                                        key
                                        if key != "index"
                                        else (
                                            "current_index"
                                            if row.get("index_mode") == "current"
                                            else "stable_index"
                                        )
                                    )
                                    address = (row.get("container", ""), mode, row[key])
                                    if address in used:
                                        raise ValueError(f"edit[{i}].targets[{n}] reuses {key} {row[key]}")
                                    used.add(address)
                    elif row.get("slot") is not None:
                        slot = int(row["slot"])
                        if slot in used:
                            raise ValueError(
                                f"edit[{i}] assigns slot {slot} twice. Omit slot to allocate separate links."
                            )
                        used.add(slot)
                    result.append(row)
                    origins.append(dict(edit=i, target=n))
                continue
            if phase_bind:
                _phase_link(q, f"edit[{i}]")
        result.append(q)
        origins.append(dict(edit=i))
    return result, origins if result != edits else None
