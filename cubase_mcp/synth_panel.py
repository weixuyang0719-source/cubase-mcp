"""VST3 panel of a file, in its own SDK instance. Does not invoke a DAW.

Read-only conversion is explicit. One plug-in call receives the whole batch.
Do not silently interpret normalized values as the instrument's display unit.
"""

from __future__ import annotations

import json
import math
from pathlib import Path
import re
from uuid import uuid4

from .synth_codec import NEXUS, SPIRE, PP, fresh, sha, split
from . import synth_desk as desk, synth_formats, synth_nexus, synth_spire


def _label(s):
    return re.sub(r"[\s._-]+", "", str(s)).casefold()


def _is_number(value):
    return type(value) in (int, float) and math.isfinite(value)


def _read_lines(d, name):
    return [json.loads(line) for line in desk._read(d, name).splitlines() if line]


def _rows(d):
    rows = []
    for i, r in enumerate(_read_lines(d, "panel.jsonl")):
        if r.get("index") != i:
            raise ValueError("VST3 controller returned a partial parameter catalog")
        r["parameter_id"] = r.pop("id", None)
        r["normalized_only"] = not r.get("display")
        if r.get("flags") is not None:
            r["read_only"] = bool(r["flags"] & 2)
            r["hidden"] = bool(r["flags"] & 16)
        rows.append(r)
    return rows


def catalog(d, cid, j, *, keys=None):
    rows = _rows(d)
    profile = cid == SPIRE and synth_spire.file_profile(desk._plugin(cid))
    return select(rows, cid, j, keys=keys, profile=profile)


def select(rows, cid, j, *, keys=None, profile=False):
    query = j.get("display_query", j.get("query", ""))
    names = query if isinstance(query, list) else [query] if query not in ("", None) else []
    visible = [r for r in rows if not r.get("hidden") or j.get("include_hidden") or keys or names]
    if keys is not None:
        want = set(keys)
        matched = [r for r in rows if r.get("parameter_id") in want]
    elif names:
        # Term normalization must scale with titles + queries, not titles * queries.
        ids = {q for q in names if type(q) is int}
        labels = {q for q in names if isinstance(q, str) and q}
        terms = tuple(k for k in dict.fromkeys(_label(q) for q in labels) if k)
        matched = []
        for r in visible:
            key = r.get("parameter_id")
            if key in ids or str(key) in labels:
                matched.append(r)
                continue
            if terms:
                title = _label(r.get("title", ""))
                if any(q in title for q in terms):
                    matched.append(r)
    elif cid == NEXUS and j.get("options") == "panel":
        # Prefer the native titles, even when a later version adds panel controls.
        matched = [
            r for r in visible if (r.get("flags", 0) & 1) or r.get("flags", 0) & 16 == 0 and r["index"] < 46
        ]
    else:
        matched = visible
    off = j.get("offset", 0) if keys is None else 0
    default = len(matched) if keys is not None or names or j.get("options") == "panel" else 40
    size = j.get("limit", max(1, default)) if keys is None else max(1, default)
    if type(off) is not int or type(size) is not int or off < 0 or size <= 0:
        raise ValueError("Specify offset >= 0 and a positive page limit")
    part = matched[off : off + size]
    out = dict(
        parameter_count=len(rows),
        matched_count=len(matched),
        parameters=part,
        offset=off,
        next_offset=off + len(part) if off + len(part) < len(matched) else None,
        display_shown=sum(bool(r.get("display")) for r in part),
    )
    if profile:
        synth_spire.annotate_page(out)
    return out


def _expand(inputs, cid):
    if cid == NEXUS:
        inputs = synth_nexus.expand(inputs)
    elif isinstance(inputs, dict):
        if "parameter_id" in inputs:
            inputs = [inputs]
        else:
            inputs = [
                dict(v, parameter_id=k) if isinstance(v, dict) else dict(parameter_id=k, display=v)
                for k, v in inputs.items()
            ]
    if not isinstance(inputs, list) or not inputs:
        raise ValueError(
            "Use a list with parameter_id and normalized or display, or a title/value dictionary"
        )
    items = []
    for i, q in enumerate(inputs):
        if not isinstance(q, dict):
            raise ValueError(f"Parameter {i} needs a title or parameter_id")
        q = dict(q)
        if cid == SPIRE and synth_spire.UNITS.intersection(q):
            if not synth_spire.file_profile(desk._plugin(cid)):
                raise ValueError("Spire version differs from the calibrated control list. Use normalized.")
            q = synth_spire.convert(q)
        key = q.get("parameter_id", q.get("title", q.get("id")))
        if isinstance(key, str):
            key = key.strip()
            if key.isdecimal():
                key = int(key)
        if (type(key) is not int or not 0 <= key <= 0xFFFFFFFF) and not (isinstance(key, str) and key):
            raise ValueError(f"Parameter {i} needs a title or VST3 ParamID")
        if ("normalized" in q) == ("display" in q):
            raise ValueError(f"Parameter {i} ({key}): specify one of normalized or display")
        if "normalized" in q:
            v = q["normalized"]
            if not _is_number(v) or not 0 <= v <= 1:
                raise ValueError(f"Parameter {i} ({key}): normalized is 0..1. For panel units use display.")
            data = format(v, ".17g")
        else:
            v = q["display"]
            if not (isinstance(v, str) and v.strip() or _is_number(v)) or re.search(r"[\x00\t\r\n]", str(v)):
                raise ValueError(f"Parameter {i} ({key}): use a single displayed value")
            data = "text\t" + str(v)
        items.append((key, data, v))
    return items


def _resolve(cid, items, rows):
    names = {}
    for q in rows:
        if not q.get("title") or q.get("parameter_id") is None:
            continue
        names.setdefault(_label(q["title"]), []).append(q["parameter_id"])
    targets = []
    for index, (name, data, v) in enumerate(items):
        key = name
        if isinstance(key, str):
            if cid == NEXUS:
                key = synth_nexus._title(key)
            matches = names.get(_label(key), [])
            if len(matches) != 1:
                hint = (
                    matches
                    or [r["title"] for r in rows if r.get("title") and _label(key) in _label(r["title"])][:8]
                )
                raise ValueError(
                    f"Parameter {index}: {name!r} is not a unique VST3 title. Use its exact ID. Matches: {hint}"
                )
            key = matches[0]
        targets.append((key, data, v))
    return targets


def _call(preset, cp, items=None, write=False):
    if cp:
        cp()
    with desk.transient() as d:
        cid = desk._supply(d, preset)
        cmd = "panel_write" if write else "panel"
        if items:
            data = "".join(f"{key}\t{value}\n" for key, value, _ in items).encode("utf8")
            fresh(d / ("panel.tsv" if write else "panel_query.tsv"), data)
        proc = desk._start(d, cid, cmd)
        try:
            desk._finished(d, proc, cp)
        except ValueError:
            if not items or not (d / "panel_edits.jsonl").is_file() or not (d / "panel.jsonl").is_file():
                raise
            err = int(desk._read(d, "exit")) if (d / "exit").is_file() else None
            if err not in (92, 93, 94):
                raise
            return (
                _rows(d),
                _read_lines(d, "panel_edits.jsonl"),
                None,
                dict(module=desk._identity(d, cid), error=err),
            )
        rows = _rows(d)
        entries = _read_lines(d, "panel_edits.jsonl") if items else []
        output, proof = (
            desk._capture(d, "final", preset) if write else (None, dict(module=desk._identity(d, cid)))
        )
        return rows, entries, output, proof


def _batch(preset, cid, params, cp, write):
    if cid == NEXUS:
        from . import synth_nexus_macro as macro
        if macro.named_controls(params):
            from . import synth_nexus_edit
            params = macro.public_controls(params, synth_nexus_edit.labels(preset, cp))
    questions = _expand(params, cid)
    rows = _call(preset, cp)[0] if any(isinstance(k, str) for k, _, _ in questions) else []
    targets = _resolve(cid, questions, rows)
    table, events, output, proof = _call(preset, cp, targets, write)
    if len(events) != len(targets):
        raise ValueError("Incomplete controller report. Original file unchanged.")
    for event, (ident, _, _) in zip(events, targets, strict=True):
        if event["id"] != ident:
            raise ValueError("VST3 parameter response did not match the requested control")
    return targets, table, events, output, proof


def audition_patch(preset, params, cp):
    """Apply controls on an isolated candidate, never publish a throwaway preset."""
    cid = split(preset)[0]
    _, _, events, output, _ = _batch(preset, cid, params, cp, True)
    if not output:
        failed = [e["id"] for e in events if e.get("status") != "submitted"]
        raise ValueError(f"Controller did not accept the audition batch. Check parameters {failed}.")
    return output, events


def operate(raw, j, cp):
    """A file job. Its only permanent side effect, if requested, is a new output file."""
    preset = desk._prepare(raw, j, cp)
    cid = split(preset)[0]
    params = j.get("parameters")
    converting = j.get("convert") or j.get("query_only")
    write = bool(params and not converting)
    bank = None
    if write and cid == NEXUS and j.get("rack_bank"):
        bank = synth_nexus.synth_bank.Rack(j["rack_bank"])
    if write:
        dst = (
            Path(j["output"]).resolve()
            if j.get("output")
            else desk._home() / "presets" / (uuid4().hex + ".vstpreset")
        )
        if dst.suffix.casefold() != ".vstpreset" or dst.exists():
            raise ValueError("Use a fresh .vstpreset path for the edited instrument copy or omit output")
    if params:
        targets, table, events, output, proof = _batch(preset, cid, params, cp, write)
    else:
        targets = []
        table, events, output, proof = _call(preset, cp)
    profile = cid == SPIRE and synth_spire.file_profile(desk._plugin(cid))
    keys = [k for k, _, _ in targets] or None
    page = select(table, cid, j, keys=keys, profile=profile)
    ans = dict(
        status="ok", route="isolated_vst3_parameters", sdk=proof, published=page, cubase_changed=False
    )
    if not targets:
        return ans
    index = {v["parameter_id"]: v for v in table}
    for event, (ident, _, asked) in zip(events, targets, strict=True):
        event["parameter_id"] = event.pop("id")
        event["requested"] = asked
        event["title"] = index.get(ident, {}).get("title")
        if profile and _is_number((event.get("after") or {}).get("normalized")):
            event["spire"] = synth_spire.describe(ident, event["after"]["normalized"])
    ans["parameters"] = events
    ans["scope"] = (
        "VST3 controller response in a separate instance. No Cubase parameter or playback changed."
    )
    if not write:
        ans["converted"] = True
        ans["unresolved"] = [q["line"] - 1 for q in events if q["status"] != "queried"]
        return ans
    if not output:
        return dict(
            ans,
            status="incomplete",
            error="Controller did not accept this batch. No file saved.",
            automatic_retry_allowed=False,
        )
    if cp:
        cp()
    ans.update(
        output_revision=synth_formats.phase_revision(output) if cid == PP else sha(output),
        file_sha256=sha(output),
        component_changed=split(output)[1][b"Comp"] != split(preset)[1][b"Comp"],
    )
    if cid == NEXUS and proof["module"].get("version") == "5.4.14":
        synth_nexus.context(ans, events)
        if bank is not None:
            synth_nexus.bank_result(bank, preset, output, ans)
    if j.get("reload") or j.get("reload_check"):
        try:
            loaded, _, _, module = _call(output, cp)
            reread = {v["parameter_id"]: v for v in loaded}
            compare = []
            for event in events:
                key = event["parameter_id"]
                if event["status"] != "submitted":
                    continue
                before = event["before"]["normalized"]
                end = reread.get(key, {})
                n = end.get("normalized")
                target = event["target"]["normalized"]
                if not _is_number(n):
                    outcome = "unavailable"
                elif math.isclose(n, target, abs_tol=1e-6):
                    outcome = "target_observed"
                elif math.isclose(n, before, abs_tol=1e-6):
                    outcome = "original_value"
                else:
                    outcome = "different_value"
                compare.append(
                    dict(parameter_id=key, normalized=n, display=end.get("display"), outcome=outcome)
                )
            ans["reload"] = dict(module=module.get("module"), values=compare)
        except (ValueError, OSError) as exc:
            ans["reload"] = dict(status="unverified", error=str(exc))
    if cp:
        cp()
    # Publish only once, after validating the bank and assembling the report.
    ans.update(status="saved", output=fresh(dst, output))
    return ans
