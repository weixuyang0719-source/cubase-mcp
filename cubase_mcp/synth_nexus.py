"""Nexus 5 panel editing via VST3. No parsing of proprietary bank bytes.

The 5.4.14 panel occupies the first 46 of 2126 parameters. Titles come from
the running instrument. Read one short page, and leave all other controls
accessible through the ordinary title, ID and paging interfaces.
"""

from __future__ import annotations

import math
import re
from . import synth_bank


def panel(studio, pid, *, display):
    return studio.plugin_parameters_read(
        pid, query="", offset=0, limit=46, include_hidden=True, display=display
    )


def _words(text):
    return " ".join(re.split(r"[-_.\s]+", text.casefold().strip()))


_GROUPS = {
    "amp": "amp-mod",
    "amp mod": "amp-mod",
    "amp modifier": "amp-mod",
    "flt": "flt-mod",
    "filter mod": "flt-mod",
    "filter modifier": "flt-mod",
    "flt mod": "flt-mod",
    "main": "main",
    "delay": "delay",
    "reverb": "reverb",
    "macro": "macro",
    "macros": "macro",
    "au": "automation source",
    "automation source": "automation source",
}


def _title(key):
    name = _words(key)
    m = re.fullmatch(r"(au|macro|m)\s*(\d+)", name)
    if m:
        return ("automation source " if m[1] == "au" else "macro ") + m[2]
    head = next((k for k in sorted(_GROUPS, key=len, reverse=True) if name.startswith(k + " ")), None)
    if head:
        rest = name[len(head) + 1 :]
        if head in ("delay", "reverb"):
            rest = {
                "lowcut": "low-cut",
                "highcut": "high-cut",
                "low cut": "low-cut",
                "high cut": "high-cut",
            }.get(rest, rest)
        return _GROUPS[head] + " " + rest
    return key.strip()


def _setting(name, value):
    if isinstance(value, dict):
        if "parameter_id" in value:
            raise ValueError(f"{name}: put the parameter name in the key only")
        return dict(value, parameter_id=name)
    if type(value) is bool:
        return dict(parameter_id=name, normalized=float(value))
    return dict(parameter_id=name, display=value)


def expand(controls):
    """Dictionary numbers mean the displayed value. No emulated 127-level conversion."""
    if not isinstance(controls, dict):
        return controls
    if "parameter_id" in controls:
        return [dict(controls)]
    out = []
    for key, value in controls.items():
        if not isinstance(key, str):
            out.append(_setting(key, value))
            continue
        group = _GROUPS.get(_words(key))
        if group is not None and isinstance(value, dict):
            if not value:
                raise ValueError(f"Specify at least one control in {key}")
            out.extend(_setting(_title(f"{group} {k}"), v) for k, v in value.items())
        else:
            name = int(key) if key.isdecimal() else _title(key)
            out.append(_setting(name, value))
    return out


def prepare(studio, pid, raw):
    """Resolve grouped requests from the current instrument's short page.

    There is no static ParamID table. The original full title lookup is the
    fallback for unknown controls or titles outside the short page.
    """
    items = expand(raw)
    if not isinstance(items, list) or not all(isinstance(q, dict) for q in items):
        return items
    if not any(isinstance(q.get("parameter_id"), str) for q in items):
        return items
    page = panel(studio, pid, display=False)
    by_title = {}
    for row in page.get("parameters", []):
        name = _words(row.get("title") or "")
        if name and row.get("parameter_id") is not None:
            by_title.setdefault(name, []).append(row["parameter_id"])
    out = []
    for q in items:
        key = q.get("parameter_id")
        ids = by_title.get(_words(key), ()) if isinstance(key, str) else ()
        out.append(dict(q, parameter_id=ids[0]) if len(ids) == 1 else q)
    return out


def requested(j):
    return isinstance(j.get("parameters"), dict) or j.get("options") == "panel"


def confirmed_values(changes, page):
    """A new capture is not required for normal controller confirmation."""
    rows = {
        z["parameter_id"]: z for z in (page or {}).get("parameters", []) if z.get("parameter_id") is not None
    }
    if not changes:
        return False
    for item in changes:
        if item.get("confirmed") is False or item.get("status") not in (
            "exact",
            "nearest",
            "unchanged",
            "no_change",
            "applied",
            None,
        ):
            return False
        actual = item.get("after_normalized", item.get("normalized"))
        if type(actual) not in (int, float) or not math.isfinite(actual):
            return False
        now = rows.get(item.get("parameter_id"), {}).get("normalized")
        if now is not None and not math.isclose(actual, now, rel_tol=1e-6, abs_tol=1e-7):
            return False
        if item.get("confirmed") is True:
            continue
        target = item.get("resolved_normalized", item.get("requested_normalized"))
        if item.get("status") not in ("exact", "nearest", "no_change") or type(target) not in (int, float):
            return False
        if item.get("status") != "nearest" and not math.isclose(actual, target, rel_tol=1e-6, abs_tol=1e-7):
            return False
    return True


def disagreements(r, entries, page):
    """Record explicit contradictions, not missing pages or the requested vs. rounded value."""
    observed = {
        v["parameter_id"]: v.get("normalized")
        for v in (page or {}).get("parameters", ())
        if "parameter_id" in v
    }
    final = {v["parameter_id"]: v for v in entries if "parameter_id" in v}
    for key, entry in final.items():
        if entry.get("confirmed") is False:
            continue
        now = observed.get(key)
        value = entry.get("after_normalized")
        if not all(type(v) in (int, float) and math.isfinite(v) for v in (now, value)):
            continue
        if not math.isclose(value, now, rel_tol=1e-6, abs_tol=1e-7):
            r.setdefault("unconfirmed", []).append(key)
            r.setdefault("observed_conflicts", []).append(
                dict(parameter_id=key, receipt_normalized=value, observed_normalized=now)
            )
    if r.get("observed_conflicts"):
        r.setdefault(
            "error", "Current controls differ from the setter receipt. See observed_conflicts. No replay."
        )


def observed(r, page):
    """Distinguish live modulation sources from persisted knobs.

    Controller confirmation is never inferred from a snapshot hash.
    Source-only writes are called live only after a second host readback.
    """
    if r.get("registered_version") != "5.4.14":
        return False
    rows = {q["parameter_id"]: q for q in page.get("parameters", [])}
    changes = (r.get("native") or {}).get("parameters") or (r.get("native") or {}).get("changes") or []
    live = []
    for entry in changes:
        key = entry.get("parameter_id")
        host = rows.get(key, {})
        title = (host.get("title") or "").casefold()
        expected = (
            f"automation source {key - 27}"
            if type(key) is int and 28 <= key <= 35
            else {42: "pitchbend wheel", 43: "mod wheel", 44: "aftertouch"}.get(key)
        )
        if title != expected:
            continue
        after = entry.get("after_normalized")
        now = host.get("normalized")
        ok = (
            (entry.get("status") in ("exact", "nearest", "no_change") or entry.get("confirmed") is True)
            and entry.get("confirmed") is not False
            and type(after) in (float, int)
            and type(now) in (float, int)
            and math.isclose(after, now, rel_tol=1e-6, abs_tol=1e-7)
        )
        live.append(dict(parameter_id=key, title=title, observed=now, receipt_match=ok))
    if live:
        r["performance_controls"] = dict(
            sources=live,
            scope="Live controller values. The tested 5.4.14 snapshots do not store them. Use host automation or MIDI for playback.",
        )
    return bool(live) and len(live) == len(changes) and all(q["receipt_match"] for q in live)


def scoped(page, items):
    """For the new grouped input, return all requested panel rows, not 46 unrelated dials.

    The full panel remains available with options=panel. Any uncertainty or
    request outside this page keeps the original paging response unchanged.
    """
    wanted = {q.parameter_id for q in items}
    rows = [q for q in page.get("parameters", []) if q.get("parameter_id") in wanted]
    if not wanted or {q["parameter_id"] for q in rows} != wanted:
        return page
    result = dict(
        page,
        parameters=rows,
        scope="requested_controls",
        matched_count=len(rows),
        next_offset=None,
        offset=0,
    )
    if "display_shown" in result:
        result["display_shown"] = sum(bool(q.get("display")) for q in rows)
    return result


def bank_result(bank, before, after, r):
    """Describe an exact match only, no guess about opaque components after a static edit."""
    a, b = bank.inspect(before), bank.inspect(after)
    r.update(rack=a, rack_after=b)
    if not a.get("match") or a.get("layout_known") is False:
        return
    changed = (
        (r.get("native") or {}).get("parameters")
        or (r.get("native") or {}).get("changes")
        or r.get("parameters")
        or []
    )
    keys = {q.get("parameter_id") for q in changed}
    names = {"Filter": range(0, 3), "Delay": range(3, 8), "Reverb": range(8, 13)}
    findings = {}
    for name, ids in names.items():
        if not keys.intersection(ids):
            continue
        matches = [
            dict(ref=q["ref"], bypass=q["bypass"])
            for q in a["fx"]
            if q["group"].casefold() == "main fx" and q["type"].casefold() == name.casefold()
        ]
        findings[name] = dict(
            labelled_main_fx_before=matches,
            status="multiple"
            if len(matches) > 1
            else "not_labelled"
            if not matches
            else "bypassed"
            if matches[0]["bypass"]
            else "present",
        )
    if findings:
        r["rack_context"] = dict(
            basis=synth_bank.BASIS,
            effects=findings,
            note="Public controls may respond even with no active effect. The dial alone cannot identify a particular duplicate.",
        )


def context(r, entries):
    """Published dials, performance controls and instantiated effects are different evidence."""
    sdk = r.get("sdk") or {}
    if (r.get("registered_version") or sdk.get("module", {}).get("version")) != "5.4.14":
        return
    touched = {q.get("parameter_id") for q in entries}
    perf = sorted(touched.intersection((*range(28, 36), 42, 43, 44)))
    fx = [
        n
        for n, ids in [("Filter", range(3)), ("Delay", range(3, 8)), ("Reverb", range(8, 13))]
        if touched.intersection(ids)
    ]
    if perf:
        r["performance_sources"] = dict(
            ids=perf, scope="Live input, not a saved knob. Use MIDI or automation for playback."
        )
    if fx:
        r["internal_fx_notice"] = (
            "Main FX "
            + ", ".join(fx)
            + ": the controller is available even when the module is absent or bypassed. Its value alone does not identify the active rack."
        )
