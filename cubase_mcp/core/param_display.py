"""What the host shows for a plug-in parameter (deploy 29, blind g1/g2: "values without Hz / ms / mode names").

Uses only the bridge's read-only IEditController conversions (no setter is ever called):
- inspect_mixer_parameter_options:   discrete parameters - getParamStringByValue(index / stepCount) per option.
- inspect_mixer_parameter_plain_values: plainParamToNormalized + getParamStringByValue. The current value's text is
  reported only when the plug-in's plain value equals its normalized value (checked per call: the bridge returns the
  normalized it formatted, and it must be exactly the current one). Plug-ins with a real plain domain (Hz, dB) get
  no text from this route: the build-29 bridge has no "format the current value" read.
- inspect_mixer_parameter_display_values: getParamValueByString - a display text ("1200 Hz", "Saw") to normalized,
  for plugin_parameters_set(display=...).
"""
from __future__ import annotations

import math
import struct
from typing import Any

from .host import Project
from .mailbox import BridgeError, MailboxSession
from .plugins import _parameter_address

MAX_DISPLAY_ROWS = 40          # rows per plugin_parameters_read that get display text (fallback route: one read each)
VALUES_OP = "inspect_plugin_parameter_values"   # build 30: display + units + step labels for many ids in one read
PROGRAM_LISTS_OP = "inspect_plugin_program_lists"  # IUnitInfo unit names (disambiguates duplicate parameter titles)
MAX_OPTIONS = 16               # legacy single-parameter requests only
_UNIT_NAME_CACHE: dict[str, dict[int, str]] = {}


def forget_unit_names(plugin_id: str | None = None, *, prefix: str | None = None) -> None:
    """Clear cached IUnitInfo unit names for one instance, a slot/project prefix, or all instances."""
    if plugin_id is not None:
        _UNIT_NAME_CACHE.pop(plugin_id, None)
    elif prefix is not None:
        for key in [k for k in _UNIT_NAME_CACHE if k.startswith(prefix)]:
            _UNIT_NAME_CACHE.pop(key, None)
    else:
        _UNIT_NAME_CACHE.clear()


def unit_names(session: MailboxSession, project: Project, plugin_id: str) -> dict[int, str]:
    """Cached VST3 IUnitInfo unit_id -> hierarchical unit name ('Env 1', 'Filter > Env') for a plug-in instance.

    Read-only; returns {} when unsupported or when the plug-in has no meaningful sub-units."""
    if plugin_id in _UNIT_NAME_CACHE:
        return _UNIT_NAME_CACHE[plugin_id]
    supports = getattr(project, "supports", None)
    if supports is None or not supports(PROGRAM_LISTS_OP):
        return {}
    try:
        reply = session.call(f"{PROGRAM_LISTS_OP}:{_head(project, plugin_id)}")
    except (BridgeError, ValueError):
        return {}
    if reply.get("ok") is not True or not _instance(reply, plugin_id):
        return {}
    ui = reply.get("unit_info")
    rows = ui.get("units") if isinstance(ui, dict) else None
    if not isinstance(rows, list) or not rows:
        _UNIT_NAME_CACHE[plugin_id] = {}
        return {}
    by_id: dict[int, tuple[int | None, str]] = {}
    for u in rows:
        if isinstance(u, dict) and type(u.get("id")) is int:
            nm = str(u.get("name") or "").strip()
            par = u.get("parent") if type(u.get("parent")) is int else None
            by_id[u["id"]] = (par, nm)
    resolved: dict[int, str] = {}
    for uid in by_id:
        parts: list[str] = []
        cur: int | None = uid
        seen: set[int] = set()
        while cur is not None and cur in by_id and cur not in seen:
            seen.add(cur)
            par, nm = by_id[cur]
            if nm and not (cur == 0 and nm.casefold() in ("root", "root unit")):
                parts.append(nm)
            cur = par if par != cur else None
        if parts:
            resolved[uid] = " > ".join(reversed(parts))
    if len(_UNIT_NAME_CACHE) > 256:
        _UNIT_NAME_CACHE.clear()
    _UNIT_NAME_CACHE[plugin_id] = resolved
    return resolved


def _scope(project: Project, plugin_id: str, parameter_id: int) -> str:
    native, section, slot, _node, _controller = _parameter_address(project, plugin_id)
    return f"{native}:section={section}:slot={slot}:child=0:parameter_id={int(parameter_id)}"


def _head(project: Project, plugin_id: str) -> str:
    native, section, slot, _node, _controller = _parameter_address(project, plugin_id)
    return f"{native}:section={section}:slot={slot}:child=0"


def _instance(reply: dict, plugin_id: str) -> bool:
    node, controller = reply.get("node_identity_token"), reply.get("controller_identity_token")
    return (node is None and controller is None) or plugin_id.endswith(f".{node}.{controller}")


def parameter_values(session: MailboxSession, project: Project, plugin_id: str, ids: list[int] | None = None, *,
                     steps: bool = True, parse: dict[int, str] | None = None) -> dict | None:
    """Build 30 read-only inspect_plugin_parameter_values (no setter). ids=None -> all (first 256). Returns the reply, or
    None when the bridge has no such op (older build) so callers fall back to the per-parameter reads."""
    supports = getattr(project, "supports", None)
    if supports is None or not supports(VALUES_OP):
        return None
    if ids is not None and len(ids) > 256:
        # A page limit is not a batch limit. Do not silently drop later IDs or
        # attach the full parse list to every page.
        merged = None
        for i in range(0, len(ids), 256):
            page = ids[i:i+256]
            reply = parameter_values(session, project, plugin_id, page, steps=steps,
                                     parse={k: parse[k] for k in page if parse and k in parse})
            if not reply or reply.get("ok") is not True:
                return reply
            if merged is None:
                merged = {**reply, "parameters": [], "parses": [], "formats": []}
            for key in ("parameters", "parses", "formats"):
                merged[key].extend(reply.get(key) or [])
        return merged
    sel = "all:limit=256" if ids is None else ",".join(str(int(i)) for i in ids)
    wire = f"{VALUES_OP}:{_head(project, plugin_id)}:ids={sel}"
    if parse:
        wire += ":parse=" + ",".join(f"{int(k)}@{_utf16_hex(v)}" for k, v in parse.items())
    if steps:
        wire += ":steps=1"
    try:
        reply = session.call(wire)
    except BridgeError as exc:
        if "unknown" in str(exc).casefold() or "unsupported" in str(exc).casefold():
            return None
        raise
    if reply.get("ok") is not True and str(reply.get("error") or "").startswith(("unknown_operation", "unsupported")):
        return None
    if not _instance(reply, plugin_id):
        raise BridgeError("Plug-in instance changed during parameter read. Refresh plugins_read_slots.")
    return reply


def _utf16_hex(text: str) -> str:
    units = text.encode("utf-16-le")
    codes = [struct.unpack_from("<H", units, i)[0] for i in range(0, len(units), 2)]
    if not codes or len(codes) > 63 or any(c < 32 for c in codes):
        raise ValueError(f"Display text {text!r} must be 1..63 printable characters.")
    return "".join(f"{c:04x}" for c in codes)


def _double_hex(value: float) -> str:
    return f"{struct.unpack('<Q', struct.pack('<d', float(value)))[0]:016x}"


def options(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, step_count: int) -> list[str] | None:
    """Option labels of a discrete parameter (index = round(normalized * step_count)), or None."""
    if not 1 <= step_count < MAX_OPTIONS:
        return None
    reply = session.call(f"inspect_mixer_parameter_options:{_scope(project, plugin_id, parameter_id)}"
                         f":option_offset=0:option_limit={step_count + 1}")
    if not _instance(reply, plugin_id):
        raise BridgeError("Plug-in instance changed during parameter read. Refresh plugins_read_slots.")
    rows = reply.get("options") if reply.get("ok") is True else None
    if not isinstance(rows, list) or len(rows) != step_count + 1 or not all(r.get("ok") is True for r in rows):
        return None
    labels = [r.get("display_value") for r in rows]
    return labels if usable_labels(labels, step_count) else None


def current_text(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, normalized: float) -> str | None:
    """Text for the current value of a continuous parameter whose plain value equals its normalized value."""
    reply = session.call(f"inspect_mixer_parameter_plain_values:{_scope(project, plugin_id, parameter_id)}"
                         f":plain_values={_double_hex(normalized)}")
    if not _instance(reply, plugin_id):
        raise BridgeError("Plug-in instance changed during parameter read. Refresh plugins_read_slots.")
    rows = reply.get("values") if reply.get("ok") is True else None
    if not isinstance(rows, list) or len(rows) != 1 or rows[0].get("ok") is not True:
        return None
    row = rows[0]
    if row.get("mapped_normalized") != normalized or reply.get("current_normalized_before") != normalized:
        return None  # the plug-in has its own plain domain: this text would belong to another value
    text = row.get("display_value")
    return text if has_text(text) else None


def has_text(value: object) -> bool:
    return isinstance(value, str) and bool(value.strip())


def usable_labels(labels: object, steps: int) -> bool:
    return (isinstance(labels, list) and len(labels) == steps + 1 and all(map(has_text, labels))
            and len({t.strip() for t in labels}) > 1)


def _finite_number(value: object) -> bool:
    return type(value) in (float, int) and math.isfinite(value)


def decorate(row: dict, v: dict) -> None:
    """Attach a coherent observation from one SDK read, preserving the raw text and units."""
    current = v.get("normalized")
    if _finite_number(current) and 0 <= current <= 1:
        row["normalized"] = current
    for key in ("units", "short_title", "flag_names", "step_count", "flags"):
        if v.get(key) or (key in ("flags", "flag_names", "step_count") and v.get(key) is not None):
            row[key] = v[key]
    if _finite_number(v.get("plain")):
        row["plain"] = v["plain"]
    text = v.get("display")
    if has_text(text):
        row["display"] = text
    else:
        row["display"] = None
        row["display_status"] = ("no_text" if v.get("display_result") == 0 else
                                 "formatter_failed" if v.get("display_result") is not None else "unavailable")
        row["normalized_only"] = True
    steps = row.get("step_count") or 0
    labels = v.get("step_labels")
    if steps > 0:
        n = row.get("normalized")
        if _finite_number(n) and 0 <= n <= 1:
            row["step_index"] = math.floor(n * steps + .5)
        if usable_labels(labels, steps):
            row["options"] = labels
            row.pop("normalized_only", None)
        elif isinstance(labels, list) and any(map(has_text, labels)):
            row["step_labels"] = labels
    if v.get("formatter_ignores_requested_value") is True:
        row["formatter"] = "current_only"
    elif usable_labels(v.get("range"), 2):
        row["range"] = v["range"]


def write_text(value: object, units: object) -> str | None:
    from .param_intent import with_units
    return with_units(value, units if has_text(units) else None) if has_text(value) else None


def write_details(entry: dict) -> dict:
    """A batch row may have numbers without text. Only the actual readback names the current value."""
    details = {k: entry[k] for k in ("step_count", "display_status", "target_formatter", "resolved_normalized")
               if entry.get(k) is not None}
    if has_text(entry.get("units")):
        details["units"] = entry["units"]
    if _finite_number(entry.get("plain_after")):
        details["plain_after"] = entry["plain_after"]
    if "display_target" in entry:
        details["display_target"] = write_text(entry["display_target"], entry.get("units"))
    if entry.get("display_status") == "no_text":
        details["normalized_only"] = True
    return details


def _read_label_pages(session, project, plugin_id: str, ids: list[int]) -> dict[int, dict]:
    """The native limit is per read. Never use page one as proof of page two's owner."""
    from .batch_scope import fresh_reads

    _, section, slot, _, _ = _parameter_address(project, plugin_id)
    seen: dict[int, dict] = {}
    with fresh_reads():
        for start in range(0, len(ids), 256):
            page = ids[start:start + 256]
            reply = parameter_values(session, project, plugin_id, page, steps=False)
            if (not isinstance(reply, dict) or reply.get("ok") is not True
                    or reply.get("complete") is False or reply.get("table_complete") is False
                    or reply.get("target_unchanged") is False or reply.get("project_root_unchanged") is False
                    or reply.get("section", section) != section or reply.get("slot", slot) != slot
                    or reply.get("setter_called") is True or reply.get("read_only") is False
                    or not reply.get("node_identity_token") or not reply.get("controller_identity_token")
                    or not _instance(reply, plugin_id) or not isinstance(reply.get("parameters"), list)):
                break
            eligible = set(page)
            for row in reply["parameters"]:
                pid = row.get("id") if isinstance(row, dict) else None
                if type(pid) is int and pid in eligible:
                    seen[pid] = row if pid not in seen else {}
    return seen


def refresh_current_text(session, project, plugin_id: str, result: dict) -> None:
    """Some labels lag the controller until processing. Never retry a gesture to fill in text.

    For changed parameters with late text, make one fresh list read, outside
    the write / re-resolution branch. Merge missing-label work into that read.
    Keep the value observed in the write, even if the user has since moved it.
    """
    from .mailbox import ModalDialogUp

    wanted, ids = {}, []
    for change in result.get("changes") or ():
        if (not isinstance(change, dict) or type(change.get("parameter_id")) is not int
                or change.get("confirmed") is not True or change.get("changed") is not True
                or not _finite_number(change.get("after_normalized"))):
            continue
        inline = has_text(change.get("display_after"))
        if change.get("target_formatter") != "current_only" and inline:
            continue
        pid = change["parameter_id"]
        wanted[pid] = change
        if inline or change.get("display_status") != "no_text":
            ids.append(pid)
    if not wanted:
        return
    seen = {}
    reason = "post_read_unavailable"
    if (ids and not result.get("result_unknown") and not result.get("receipt_pending")
            and not result.get("pending_batch") and result.get("status") in ("applied", "no_change")):
        try:
            seen = _read_label_pages(session, project, plugin_id, ids)
        except ModalDialogUp as exc:
            reason = "post_read_busy"
            result.update(status="partial", busy=True, reason="modal_dialog_open", dialogs=exc.names,
                          post_read_request_id=str(exc.request_id), written=True, retryable=False,
                          automatic_retry_allowed=False,
                          error="Parameters were written. A dialog blocked the display read. Do not repeat the write.")
        except MemoryError:
            reason = "post_read_memory_pressure"
        except (BridgeError, ValueError, OSError, TypeError, OverflowError):
            pass

    for pid, change in wanted.items():
        row = seen.get(pid, {})
        value = change["after_normalized"]
        inline = change.get("display_after")
        current = row.get("normalized")
        txt = None
        status = "no_text" if change.get("display_status") == "no_text" else reason
        if row.get("known") is True and _finite_number(current) and 0 <= current <= 1:
            if not math.isclose(current, value, abs_tol=1e-12, rel_tol=0):
                status = "value_moved"
            elif (("step_count" in change and row.get("step_count", change["step_count"]) != change["step_count"])
                  or (change.get("units", "") != (row.get("units") or "") and "step_count" in change)
                  or not isinstance(row.get("units") or "", str)):
                status = "metadata_changed"
            elif row.get("display_result", 0) == 0:
                txt = write_text(row.get("display"), row.get("units"))
                status = "plugin" if txt else "no_text"
        extra = {"display_status": status, "display_source": "post_write_read" if txt else "unavailable"}
        if has_text(inline) and txt != inline:
            extra["display_in_write"] = inline
        if not txt:
            extra["normalized_only"] = True
        elif _finite_number(row.get("plain")):
            extra["plain_after"] = row["plain"]
        # Do not replace the controller result or the target conversion.
        change.update(extra, display_after=txt)
        result.setdefault("_after_by_id", {})[pid] = txt, value
        result.setdefault("_details_by_id", {}).setdefault(pid, {}).update(extra)


def automation_displays(session, project, plugin_id: str, pid: int, points: list[dict]) -> dict:
    """Format the lane's distinct point values, never the static knob in their place."""
    if not points or not getattr(project, "supports", lambda _: False)(VALUES_OP):
        return {}
    unique = list(dict.fromkeys(p["normalized"] for p in points if _finite_number(p.get("normalized"))
                                and 0 <= p["normalized"] <= 1 and "stored_value_out_of_range" not in p))
    if not unique:
        return {}
    by_value: dict[float, dict] = {}
    meta: dict = {}
    try:
        for start in range(0, len(unique), 256):
            values = unique[start:start+256]
            enc = ",".join(f"{pid}@{struct.pack('>f', x).hex()}" for x in values)
            reply = session.call(f"{VALUES_OP}:{_head(project,plugin_id)}:ids={pid}:format={enc}")
            if not reply.get("ok") or not _instance(reply, plugin_id):
                return {"point_display_status": "unavailable"}
            current = next((p for p in reply.get("parameters") or [] if p.get("id")==pid and p.get("known")), {})
            if not current:
                return {"point_display_status": "unavailable"}
            info = {k:current[k] for k in ("title","step_count","units") if k in current}
            if start and info != meta:
                return {"point_display_status": "metadata_changed"}
            meta = info
            rows = reply.get("formats") or []
            if len(rows) != len(values):
                return {"point_display_status": "unavailable"}
            for v, row in zip(values, rows):
                wire_value = struct.unpack(">f",struct.pack(">f",v))[0]
                if row.get("id") != pid or row.get("normalized") != wire_value:
                    continue
                if row.get("formatter_ignores_requested_value"):
                    return {"point_display_status": "current_only", "parameter_info": meta}
                if has_text(row.get("display")):
                    by_value[v] = {"display": row["display"]}
                    if wire_value != v:
                        by_value[v]["formatted_normalized"] = wire_value
                    if _finite_number(row.get("plain")):
                        by_value[v]["plain"] = row["plain"]
    except (BridgeError, ValueError):
        return {"point_display_status": "unavailable"}
    for point in points:
        if "stored_value_out_of_range" not in point:
            point.update(by_value.get(point.get("normalized"), {}))
    return {"parameter_info": meta, "point_display_status": "plugin" if len(by_value)==len(unique)
            else "partial" if by_value else "normalized_only"}


def add_display(session: MailboxSession, project: Project, plugin_id: str, parameters: list[dict]) -> dict:
    """Adds display, native plain values, units and the published step labels in place.

    Build 30: one inspect_plugin_parameter_values read for all listed rows (getParamStringByValue(current) for every
    parameter, whatever its plain domain). Older bridges: the per-parameter fallback below."""
    ids = [r.get("parameter_id") for r in parameters if type(r.get("parameter_id")) is int]
    reply = parameter_values(session, project, plugin_id, ids, steps=True) if ids else None
    if reply is not None and reply.get("ok") is True:
        by_id = {p.get("id"): p for p in reply.get("parameters") or [] if p.get("known")}
        shown, continuous = 0, []
        for row in parameters:
            v = by_id.get(row.get("parameter_id"))
            if not v:
                continue
            decorate(row, v)
            if has_text(row.get("display")):
                shown += 1
            if ("range" not in v and not v.get("step_count") and has_text(v.get("display"))
                    and not v.get("formatter_ignores_requested_value")):
                continuous.append(row["parameter_id"])
        out: dict[str, Any] = {"display_shown": shown}
        if shown < len(ids):
            out["display_note"] = f"{len(ids) - shown} parameter(s) have no display text from the plug-in."
        _add_ranges(session, project, plugin_id, parameters, continuous)
        blind = sum(row.get("formatter") == "current_only" for row in parameters)
        if blind:
            from . import param_intent as _pi
            unprobed = 0
            for row in parameters:
                if row.get("formatter") == "current_only":
                    shown_txt = _pi.with_units(row.get("display"), row.get("units")) if isinstance(row.get("display"), str) else None
                    if _pi.quantity(shown_txt) is None and _pi._pan_quantity(shown_txt) is None:
                        row["normalized_only"] = True
                        unprobed += 1
            if unprobed:
                out["formatter_note"] = (
                    f"{blind} parameter(s) marked formatter 'current_only' ({unprobed} non-numeric marked "
                    "normalized_only=true: not probed, pass normalized 0..1; numeric ones can use display= while transport is stopped)."
                )
            else:
                out["formatter_note"] = (f"{blind} parameter(s) marked formatter 'current_only': the plug-in shows only its "
                                         "current value; plugin_parameters_set display= probes it (stopped transport).")
        return out
    return _add_display_per_parameter(session, project, plugin_id, parameters)


RANGE_POINTS = (0.0, 0.5, 1.0)
RANGE_CHUNK = 120   # parameters per format read (3 entries each, ~14 chars) -> well under the 8 KiB wire


def _add_ranges(session: MailboxSession, project: Project, plugin_id: str, parameters: list[dict], ids: list[int]) -> int:
    """d55 B READ: for continuous parameters the plug-in's text at 0 / 0.5 / 1 ('range'), from format reads of
    RANGE_CHUNK parameters each; a formatter that answers all three with one text is marked 'current_only' instead.
    Returns how many were marked. A failed read only leaves the rows without a range."""
    import struct as _st
    by_row = {r.get("parameter_id"): r for r in parameters}
    texts: dict[int, dict[float, str]] = {}
    native_blind: set[int] = set()   # the bridge's own verdict: formatter_ignores_requested_value (display null)
    for k in range(0, len(ids), RANGE_CHUNK):
        part = ids[k:k + RANGE_CHUNK]
        enc = ",".join(f"{int(i)}@{_st.unpack('<I', _st.pack('<f', x))[0]:08x}" for i in part for x in RANGE_POINTS)
        try:
            reply = session.call(f"{VALUES_OP}:{_head(project, plugin_id)}:ids={','.join(str(int(i)) for i in part)}"
                                 f":format={enc}")
        except (BridgeError, ValueError):
            continue
        if isinstance(reply, dict) and not _instance(reply, plugin_id):
            raise BridgeError("Plug-in instance changed during parameter read. Refresh plugins_read_slots.")
        for r in reply.get("formats") or [] if isinstance(reply, dict) else []:
            if r.get("formatter_ignores_requested_value") is True and r.get("id") in part:
                native_blind.add(r["id"])
            elif has_text(r.get("display")) and _finite_number(r.get("normalized")) and r.get("id") in part:
                texts.setdefault(r["id"], {})[round(float(r["normalized"]), 3)] = r["display"]
    blind = 0
    for pid in native_blind:
        if pid in by_row:
            by_row[pid]["formatter"] = "current_only"
            blind += 1
    for pid, got in texts.items():
        if pid in native_blind:
            continue
        row = by_row.get(pid)
        if row is None or len(got) != len(RANGE_POINTS):
            continue
        shown = [got[round(x, 3)] for x in RANGE_POINTS]
        if len({s.strip() for s in shown}) == 1:
            row["formatter"] = "current_only"
            blind += 1
        else:
            row["range"] = shown
    return blind


def _add_display_per_parameter(session: MailboxSession, project: Project, plugin_id: str, parameters: list[dict]) -> dict:
    """Pre-build-30 route: discrete options + identity-domain continuous values only."""
    shown = missing = 0
    for row in parameters[:MAX_DISPLAY_ROWS]:
        pid, norm, steps = row.get("parameter_id"), row.get("normalized"), row.get("step_count") or 0
        if type(pid) is not int or not isinstance(norm, (int, float)):
            continue
        try:
            text = None
            if steps > 0:
                labels = options(session, project, plugin_id, pid, steps)
                if labels:
                    text = labels[math.floor(norm * steps + .5)]
                    row["options"] = labels
            if text is None and steps == 0:
                text = current_text(session, project, plugin_id, pid, float(norm))
        except (BridgeError, ValueError):
            text = None
        if text is not None:
            row["display"] = text
            shown += 1
        else:
            missing += 1
            row["normalized_only"] = True
    out: dict[str, Any] = {"display_shown": shown}
    if missing:
        out["display_note"] = (f"{missing} parameter(s) have no display text here: this plug-in maps values in its own "
                               "units and the bridge cannot format the current value yet; 'units' still applies, and "
                               "plugin_parameters_set accepts display='<text>' (e.g. '1200 Hz').")
    return out


_NUM = __import__("re").compile(r"[-+]?\d+(?:[.,]\d+)?")


# Deploy 31 (blind g3-b31 '-12 dB'): plug-ins print minus as U+2212 / dashes, and infinity as text.
_MINUS = str.maketrans({"−": "-", "–": "-", "‒": "-", "—": "-", "﹣": "-", "－": "-"})


_KILO = __import__("re").compile(r"^\s*[-+]?\d+(?:[.,]\d+)?\s*k(?:hz)?\b", __import__("re").IGNORECASE)


# d54.1 blind d7: Vital shows '1.40514e-12 secs' - the exponent was dropped (read as 1.40514, "matching" '1.4 s').
_NUM_E = __import__("re").compile(r"(?:[-+]\s*)?(?:\d+(?:[.,]\d+)?|[.,]\d+)(?:[eE][-+]?\d+)?")
# value-unit families, scaled to the base unit so '900 ms' == '0.9 s' and '1.2 kHz' == '1200 Hz'
_UNIT = __import__("re").compile(
    r"^\s*(?P<u>µs|us|ms|msec|msecs|s|sec|secs|second|seconds|min|mins|minutes?|hz|khz|mhz)\b", __import__("re").IGNORECASE)
_SCALE = {"μs": ("time", 1e-6), "us": ("time", 1e-6), "ms": ("time", 1e-3), "msec": ("time", 1e-3),
          "msecs": ("time", 1e-3), "s": ("time", 1.0), "sec": ("time", 1.0), "secs": ("time", 1.0),
          "second": ("time", 1.0), "seconds": ("time", 1.0), "min": ("time", 60.0), "mins": ("time", 60.0),
          "minute": ("time", 60.0), "minutes": ("time", 60.0), "hz": ("freq", 1.0), "khz": ("freq", 1e3),
          "mhz": ("freq", 1e6)}
# d54.1 blind d7: '1/1' was written as '1/64' (both read as the number 1). Note values compare as fractions + suffix.
_FRACTION = __import__("re").compile(r"^\s*(\d+)\s*/\s*(\d+)\s*(.*?)\s*$")


def _quantity(text: str | None) -> tuple[float, str | None] | None:
    """(value in the unit family's base unit, family) - family None when the text names no known unit."""
    t = (text or "").translate(_MINUS)
    m = _NUM_E.search(t)
    if not m:
        return None
    try:
        value = float(m.group(0).replace(" ", "").replace("	", "").replace(",", "."))
    except ValueError:
        return None
    unit = _UNIT.match(t[m.end():])
    if unit:
        family, scale = _SCALE[unit.group("u").casefold()]
        return value * scale, family
    if __import__("re").match(r"\s*k\b", t[m.end():], __import__("re").IGNORECASE):
        return value * 1000.0, None   # '1.2 k' (a bare kilo on a Hz parameter)
    return value, None


def _number(text: str | None) -> float | None:
    q = _quantity(text)
    return None if q is None else q[0]


def _fraction(text: str | None) -> tuple[float, str] | None:
    m = _FRACTION.match((text or "").translate(_MINUS))
    if not m or int(m.group(2)) == 0:
        return None
    return int(m.group(1)) / int(m.group(2)), _label_key(m.group(3))


def _value_of(text: str | None) -> tuple[float, str] | None:
    """A display text as (number, kind key) for nearest-value searches: a note value '1/8 D' is (0.125, 'frac:d'),
    a quantity '900 ms' is (0.9, 'time'); a note value never compares with a plain number (d54.1 d7: '1/1' vs '1/64')."""
    f = _fraction(text)
    if f is not None:
        return f[0], "frac:" + f[1]
    q = _quantity(text)
    return None if q is None else (q[0], q[1] or "")


def _comparable(a: tuple[float, str], b: tuple[float, str]) -> bool:
    if a[1].startswith("frac:") or b[1].startswith("frac:"):
        return a[1] == b[1]
    return not (a[1] and b[1] and a[1] != b[1])


def _same_text(shown: str | None, text: str) -> bool:
    if not isinstance(shown, str):
        return False
    if shown.strip().casefold() == text.strip().casefold():
        return True
    fa, fb = _fraction(shown), _fraction(text)
    if fa is not None or fb is not None:   # a note value: same fraction and the same dotted/triplet marker
        return fa is not None and fb is not None and abs(fa[0] - fb[0]) < 1e-12 and fa[1] == fb[1]
    from .param_intent import quantity, same_quantity
    shown_q, want_q = quantity(shown), quantity(text)
    if shown_q is None or want_q is None:
        # Never equate two options such as 'Filter 2' and 'Room 2' by their embedded number.
        return _label_key(shown) == _label_key(text)
    if shown_q.dim and want_q.dim:
        # Physical units have a defined dimension and a last printed digit.
        # Keep the legacy comparison for bare text such as "120.06" vs "120".
        return shown_q.dim == want_q.dim and same_quantity(shown_q, want_q.value)
    a, b = _quantity(shown), _quantity(text)
    if a is None or b is None or (a[1] and b[1] and a[1] != b[1]):
        return False
    return abs(a[0] - b[0]) <= max(1e-9 if (a[1] or b[1]) else 1e-6, abs(b[0]) * 0.005)


_NEG_INF = __import__("re").compile(r"^\s*-\s*(?:inf(?:inity)?\b|oo\b|∞)|^\s*(?:negative\s+infinity|-?\s*∞)",
                                    __import__("re").IGNORECASE)


def _neg_inf(text: str | None) -> bool:
    return bool(_NEG_INF.search((text or "").translate(_MINUS)))


def _lowest_end(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, text: str,
                parsed: dict) -> dict | None:
    """Regress d3d: '-inf dB' on a parameter whose range ends at a finite level (e.g. -40 dB) is that lowest end,
    written and reported as clamped. The end is the one the plug-in itself shows with the lower number."""
    try:
        ends = _formats(session, project, plugin_id, parameter_id, [0.0, 1.0])
    except BridgeError:
        ends = []
    nums = [(_number(d), v, d) for v, d in ends if _number(d) is not None or _neg_inf(d)]
    nums = [(-float("inf") if _neg_inf(d) else n, v, d) for n, v, d in nums]
    if len(nums) != 2:
        if parsed.get("parse_result") == 0 and parsed.get("normalized") == 0:
            d = parsed.get("display_of_parsed")
            return {"normalized": 0.0, "display": d, "requested": text, "applied_display": d,
                    "clamped_or_quantized": not _neg_inf(d), "reason": "lowest_value", "via": "plugin_parser"}
        return None
    if nums[0][0] == nums[1][0]:
        return None   # both ends show the same text: the formatter does not follow the value (live d52b ValhallaRoom)
    n, v, d = min(nums)
    out = {"normalized": float(v), "display": d, "requested": text, "via": "range_end"}
    if not _neg_inf(d):
        out.update(applied_display=d, clamped_or_quantized=True, reason="clamped_to_range",
                   plugin_range=sorted([x[0] for x in nums]))
    return out


def _formats(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, values: list[float]) -> list[tuple[float, str]]:
    import struct as _st
    enc = ",".join(f"{int(parameter_id)}@{_st.unpack('<I', _st.pack('<f', v))[0]:08x}" for v in values)
    reply = session.call(f"{VALUES_OP}:{_head(project, plugin_id)}:ids={int(parameter_id)}:format={enc}")
    if not _instance(reply, plugin_id) or reply.get("ok") is False:
        return []
    return [(float(r.get("normalized")), r.get("display")) for r in reply.get("formats") or []
            if has_text(r.get("display")) and _finite_number(r.get("normalized"))
            and r.get("id",parameter_id) == parameter_id and not r.get("formatter_ignores_requested_value")]


def _formats_many(session: MailboxSession, project: Project, plugin_id: str,
                  param_values: list[tuple[int, list[float]]]) -> dict[int, list[tuple[float, str]]]:
    """Batch getParamStringByValue queries across multiple parameter IDs into < 7,800 B requests."""
    import struct as _st
    head = f"{VALUES_OP}:{_head(project, plugin_id)}:ids="
    out: dict[int, list[tuple[float, str]]] = {}
    batch_ids: list[str] = []
    batch_enc: list[str] = []
    batch_bytes = 0

    def flush() -> None:
        nonlocal batch_ids, batch_enc, batch_bytes
        if not batch_enc:
            return
        reply = session.call(f"{head}{','.join(batch_ids)}:format={','.join(batch_enc)}")
        if not _instance(reply, plugin_id) or reply.get("ok") is False:
            raise BridgeError("The plug-in no longer supplies this parameter page.")
        for r in reply.get("formats") or []:
            pid = r.get("id")
            if type(pid) is int and has_text(r.get("display")) and _finite_number(r.get("normalized")) and not r.get("formatter_ignores_requested_value"):
                out.setdefault(pid, []).append((float(r["normalized"]), r["display"]))
        batch_ids, batch_enc, batch_bytes = [], [], 0

    for pid, vals in param_values:
        items = [f"{int(pid)}@{_st.unpack('<I', _st.pack('<f', v))[0]:08x}" for v in vals]
        chunk_len = sum(len(x) + 1 for x in items) + len(str(int(pid))) + 1
        if batch_enc and (len(head) + batch_bytes + chunk_len + 16 > 7800 or len(batch_enc) + len(items) > 360):
            flush()
        batch_ids.append(str(int(pid)))
        batch_enc.extend(items)
        batch_bytes += chunk_len
        out.setdefault(int(pid), [])
    flush()
    return out


def _formatter_blind(rows: list[tuple[float, str]]) -> bool:
    """Live d52b (ValhallaRoom / ValhallaDelay on 52.1): the plug-in's formatter answers every value with the text of
    its CURRENT value, so a search over it found '2.00 s' for 4.5 s and wrote the range end as 'clamped'. A formatter
    that shows one text across the whole range says nothing about the value: never searched, never listed."""
    return len(rows) >= 3 and len({d.strip() for _, d in rows}) == 1


def _search_by_format(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, text: str) -> dict | None:
    """normalized whose display (the plug-in's own getParamStringByValue) matches a numeric `text`; None if not found."""
    want = _value_of(text)
    if want is None:
        return None
    target = want[0]
    lo, hi, best, span = 0.0, 1.0, None, None
    try:
        for _ in range(3):  # each pass narrows to one grid cell (33 points): 1/32, 1/1024, 1/32768 of the range
            grid = _formats(session, project, plugin_id, parameter_id, [lo + (hi - lo) * i / 32 for i in range(33)])
            if span is None and _formatter_blind(grid):
                return {"formatter_blind": True, "display": grid[0][1]}
            vals = [(v, _value_of(d), d) for v, d in grid]
            pts = [(v, q[0], d) for v, q, d in vals if q is not None and _comparable(q, want)]
            if span is None and pts:
                span = (min(n for _, n, _ in pts), max(n for _, n, _ in pts))
            cand = [(abs(n - target), v, d) for v, n, d in pts]
            if cand and (best is None or min(cand)[0] < best[0]):
                best = min(cand)
            if best is not None and best[0] <= 1e-9:
                break
            cell = next(((v1, v2) for (v1, n1, _), (v2, n2, _) in zip(pts, pts[1:]) if min(n1, n2) <= target <= max(n1, n2)), None)
            if cell is None:
                break
            lo, hi = cell
    except BridgeError:
        return None
    if best is None:
        return None
    err, v, d = best
    if err > max(1e-6, abs(target) * 0.01):
        # DeepSeek d3: a value the plug-in cannot show exactly is written as the nearest value it can (clamped to its
        # range, or rounded to its steps), and reported as such.
        if span is None:
            return None
        outside = target < span[0] or target > span[1]
        return {"normalized": max(0.0, min(1.0, v)), "display": d, "requested": text, "applied_display": d,
                "clamped_or_quantized": True, "reason": "clamped_to_range" if outside else "nearest_step",
                "plugin_range": [span[0], span[1]], "via": "formatter_search"}
    return {"normalized": max(0.0, min(1.0, v)), "display": d, "requested": text, "via": "formatter_search"}


def _label_key(text: str) -> str:
    """Use the same separators and signed labels as the public intent parser."""
    from .param_intent import label_key
    return label_key(text)


def _match_label(labels: list[str], text: str) -> int | None:
    want = text.strip().casefold()
    idx = next((i for i, lab in enumerate(labels) if lab.strip().casefold() == want), None)
    if idx is None:
        key = _label_key(text)
        hits = [i for i, lab in enumerate(labels) if _label_key(lab) == key]
        if not hits and key:
            hits = [i for i, lab in enumerate(labels) if _label_key(lab).startswith(key)]
        idx = hits[0] if len({_label_key(labels[i]) for i in hits}) == 1 else None
    return idx


SCAN_POINTS = 64       # a continuous parameter is sampled at this many steps to list the names it shows


def _scan_labels(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int,
                 step_count: int | None) -> list[tuple[float, str]]:
    """Blind d5 (ValhallaRoom 'Large Room': no options listed): the names the plug-in itself shows across its range,
    from its own formatter (one read). Stepped: one value per step (<= 256 steps). Continuous: SCAN_POINTS samples,
    each distinct text once at the middle of its run. [(normalized, text)]; empty when nothing is readable."""
    n = int(step_count) if step_count and 0 < int(step_count) <= 256 else SCAN_POINTS
    try:
        rows = _formats(session, project, plugin_id, parameter_id, [i / n for i in range(n + 1)])
    except BridgeError:
        return []
    if step_count and 0 < int(step_count) <= 256:
        return rows
    runs: list[list] = []
    for v, d in rows:
        if runs and runs[-1][2] == d:
            runs[-1][1] = v
        else:
            runs.append([v, v, d])
    return [((a + b) / 2, d) for a, b, d in runs]


def parse_many(session: MailboxSession, project: Project, plugin_id: str, texts: dict[int, str]) -> dict | None:
    """Blind d6 (12 display values, 13 reads): every parameter's display text parsed in ONE values read (the plug-in's
    getParamValueByString + step labels per id). The reply is passed to normalized_for_text(prefetched=...)."""
    clean = {int(k): " ".join(str(v).split()) for k, v in texts.items()}
    if not clean or any(not v for v in clean.values()):
        return None
    try:
        reply = parameter_values(session, project, plugin_id, sorted(clean), steps=True, parse=clean)
    except BridgeError as exc:
        if "instance changed" in str(exc).casefold():
            raise
        return None
    except ValueError:
        return None
    if reply is None or reply.get("ok") is not True:
        return None
    return _resolve_by_probe(session, project, plugin_id, clean, reply)


RESOLVE_OP = "resolve_plugin_parameter_display"   # d54.1: opt-in probe (set -> read text -> restore), a WRITE
NEEDS_PROBE = "display_text_needs_probe"


class ProbeRefused(ValueError):
    """A display text that only a probe could map, and the probe was not possible (unsafe parameter, transport playing,
    an older bridge). Nothing was written."""


class ProbeSideEffect(BridgeError):
    """The display probe (a WRITE: set briefly, read text, restore) left or may have left a side effect: a value it
    could not restore, or a set/restore that ran on another instance than the one named. Never an ordinary refusal:
    it carries the native request id, the raw restore_failures (original_normalized / current_normalized) and the
    instance difference in `detail`, and its outcome is never 'not_submitted', so no layer re-runs the call."""

    def __init__(self, message: str, *, outcome: str = "applied", request_id: int | None = None,
                 detail: dict | None = None) -> None:
        super().__init__(message, outcome=outcome, request_id=request_id)
        self.detail = dict(detail or {})


def _resolve_by_probe(session: MailboxSession, project: Project, plugin_id: str, texts: dict[int, str],
                      reply: dict) -> dict:
    """d54.1 R92: the values READ never sets a parameter; for a plug-in whose formatter ignores the requested value
    (JUCE legacy, ValhallaRoom) it answers parse_status 'display_text_needs_probe'. Only plugin_parameters_set (a write
    tool) comes here: those ids are resolved with resolve_plugin_parameter_display, which sets each value briefly,
    reads the text and restores it (bit for bit, checked natively; no History entry). Cubase refuses it while playing.
    The rows replace the read's parse rows; reply['display_probe'] states what happened."""
    needs = {row.get("id"): texts[row.get("id")] for row in reply.get("parses") or []
             if row.get("parse_status") == NEEDS_PROBE and row.get("id") in texts}
    if not needs:
        return reply
    if any(str(row.get("parse_status") or "").startswith(NEEDS_PROBE + "_unsafe") for row in reply.get("parses") or []
           if row.get("id") in texts):
        return reply  # live gate: one text that cannot be probed refuses the call, so nothing is probed for the rest
    supports = getattr(project, "supports", None)
    if supports is None or supports(RESOLVE_OP) is not True:
        return reply
    wire = (f"{RESOLVE_OP}:{_head(project, plugin_id)}:ids={','.join(str(int(i)) for i in sorted(needs))}"
            ":parse=" + ",".join(f"{int(k)}@{_utf16_hex(v)}" for k, v in sorted(needs.items())))
    # D151 (core/target_guard.py): the probe SETS values. On a bridge that advertises plugin_target_identity_v1 the
    # request names the root/node/controller this plugin_id stands for and the bridge compares them with the target it
    # acquired before the first set: an instance swapped in since the values read is never probed (nothing to restore).
    from . import target_guard
    _native, _section, _slot, node, controller = _parameter_address(project, plugin_id)
    guard = target_guard.suffix(project, node, controller)
    if guard is not None:
        wire += f":{guard}"
    try:
        res = session.call(wire, writes=True)
    except ValueError as exc:  # the mailbox words a first-write refusal as PreWriteRefusal
        code = target_guard.refusal_code(exc) if guard is not None else None
        if code is None:
            raise
        raise target_guard.refusal_error(code, getattr(exc, "reply", None),
                                         request_id=getattr(exc, "request_id", None)) from exc
    if not isinstance(res, dict):
        raise ProbeSideEffect("The display probe returned no readable reply, so whether it set and restored the "
                              "parameter is unknown. Read the parameter before any further write.",
                              outcome="unknown", detail={"parameters": sorted(needs)})
    # The side effect is read BEFORE the identity verdict: a probe that set a value and could not put it back is
    # reported as exactly that, whatever else is wrong with the reply (review 2026-12-17, P0-3).
    failures = [dict(f) for f in res.get("restore_failures") or [] if isinstance(f, dict)]
    raw_failures = res.get("restore_failures")
    setter = res.get("setter_called")
    sets = res.get("probe_sets")
    # Only an explicit native "no setter ran" counts as nothing touched.
    touched = setter is True or (type(sets) is int and sets > 0) or bool(raw_failures)
    untouched = not touched and (setter is False or res.get("write_attempted") is False)
    same_instance = _instance(res, plugin_id) and res.get("target_unchanged") is not False
    restore_failed = bool(raw_failures) or res.get("error") == "probe_restore_failed_after_retry_see_restore_failures"
    if guard is not None and untouched and not restore_failed:
        target_guard.raise_if_refused(res)
    if restore_failed or not same_instance:
        try:
            _native, _section, _slot, want_node, want_ctrl = _parameter_address(project, plugin_id)
        except Exception:  # noqa: BLE001 - the report must not fail on its own formatting
            want_node = want_ctrl = None
        detail = {
            "request_id": str(res.get("id")) if res.get("id") is not None else None,
            "native_error": res.get("error"),
            "setter_called": setter, "probe_sets": sets,
            "restore_failures": failures if failures else (raw_failures or []),
            "host_undo_entry": bool(res.get("host_undo_entry")),
            "parameters": sorted(needs),
            "automatic_retry_allowed": False, "retryable": False,
        }
        if not same_instance:
            detail["instance_changed"] = {
                "requested": {"plugin_id": plugin_id, "node": want_node, "controller": want_ctrl},
                "observed": {"node": res.get("node_identity_token"), "controller": res.get("controller_identity_token"),
                             "target_unchanged": res.get("target_unchanged")},
            }
        if restore_failed:
            where = ("the plug-in now in that slot (NOT the requested plugin_id)" if not same_instance
                     else "this plug-in")
            raise ProbeSideEffect(
                "plugin_parameters_set did not write the requested value, but its display probe set a value on "
                f"{where} and could not put it back: restore_failures={failures if failures else raw_failures} "
                f"(request {detail['request_id']}; Cubase Undo does not cover a probe). "
                + (f"The slot holds instance {res.get('node_identity_token')}.{res.get('controller_identity_token')}, "
                   f"the request named {want_node}.{want_ctrl}: read plugins_read_slots and decide with the user "
                   "which instance to repair; the old plugin_id is not written again. " if not same_instance else
                   "To repair, set each listed id to its original_normalized with "
                   "plugin_parameters_set(normalized=...). ")
                + "Not repeated automatically.",
                outcome="applied", request_id=res.get("id"), detail=detail)
        if not untouched:
            # Another instance was in the slot while the probe ran and the bridge reports no restore failure: its
            # values were set briefly (or the reply does not say) on an instance this call did not name.
            raise ProbeSideEffect(
                "The plug-in in that slot changed during the display probe: the probe ran on instance "
                f"{res.get('node_identity_token')}.{res.get('controller_identity_token')}, not on the requested "
                f"{want_node}.{want_ctrl} (request {detail['request_id']}, probe_sets={sets}, no restore failure "
                "reported). The requested value was not written and the conversion is discarded. Refresh "
                "plugins_read_slots; not repeated automatically.",
                outcome="applied" if touched else "unknown", request_id=res.get("id"), detail=detail)
        raise BridgeError("Plug-in instance changed during parameter display probe (no value was set). "
                          "Refresh plugins_read_slots.", request_id=res.get("id"))
    rows = {r.get("id"): r for r in res.get("parses") or [] if isinstance(r, dict)}
    parses = []
    for row in reply.get("parses") or []:
        pid = row.get("id")
        if pid in needs:
            got = rows.get(pid)
            row = dict(got) if got else {**row, "probe_error": res.get("error") or "no_probe_row"}
        parses.append(row)
    probe = {"used": bool(res.get("setter_called")), "parameters": sorted(needs), "probe_sets": res.get("probe_sets"),
             "restored": not failures and all(rows.get(i, {}).get("probe_restored") is not False for i in needs),
             "history_entry": bool(res.get("host_undo_entry"))}
    if res.get("ok") is not True:
        probe["refused"] = res.get("error")
    return {**reply, "parses": parses, "display_probe": probe}


def _probe_answer(got: dict, parameter_id: int, text: str) -> dict | None:
    """A parse row of resolve_plugin_parameter_display: the value whose text the plug-in showed while probed."""
    norm = got.get("normalized")
    if got.get("parse_method") and got.get("probe_restored") is True and got.get("parse_result") == 0 \
            and isinstance(norm, (int, float)) and 0 <= norm <= 1:
        shown = got.get("display_of_parsed")
        out = {"normalized": float(norm), "display": shown, "requested": text, "via": "display_probe",
               "parse_method": got["parse_method"], "probe": {"sets": got.get("probe_sets"), "restored": True}}
        if not _same_text(shown, text):
            out.update(applied_display=shown, clamped_or_quantized=True, reason="nearest_value_shown")
        return out
    status = str(got.get("parse_status") or "")
    error = str(got.get("probe_error") or "")
    if status.startswith(NEEDS_PROBE) or error:
        why = got.get("probe_unsafe_reason") or error or status
        if "transport" in why:
            hint = "Stop the transport and retry (the probe needs it stopped), or pass normalized (0..1)."
        elif "unsafe" in status or "unsafe" in why:
            hint = "This parameter is not probed (it may trigger an action); pass normalized (0..1)."
        else:
            hint = "Pass normalized (0..1); plugin_parameters_read shows the current value."
        raise ProbeRefused(f"Nothing was written: this plug-in shows the same text "
                           f"({str(got.get('current_display') or '').strip()!r}) for every value of parameter {parameter_id}, "
                           f"so {text!r} maps to a value only by setting it briefly to read the text ({why}). {hint}")
    return None


def normalized_for_text(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, text: str,
                        step_count: int | None = None, *, prefetched: dict | None = None) -> dict:
    """Display text -> normalized. Blind d5 (52.1): surrounding / repeated spaces are ignored ('4.5 s ' == '4.5 s'),
    option names match case/space-insensitively, and a name on a parameter that lists no options is found among
    the texts the plug-in itself shows; a refusal lists those real options."""
    text = " ".join(str(text).split())
    if not text:
        raise ValueError(f"Nothing was written: display for parameter {parameter_id} is empty. Pass a value the "
                         "plug-in shows (e.g. '940 Hz', '940' or an option name), or normalized.")
    return _normalized_for_text(session, project, plugin_id, parameter_id, text, step_count, prefetched=prefetched)


def _normalized_for_text(session: MailboxSession, project: Project, plugin_id: str, parameter_id: int, text: str,
                         step_count: int | None = None, *, prefetched: dict | None = None) -> dict:
    """{normalized, display} the plug-in itself maps `text` to (getParamValueByString). Raises ValueError otherwise.

    Live deploy 29 f13 (Cubase Channel Strip EQ): the parser rejected 'On' for 'EQ 1 On' although the plug-in DISPLAYS
    'On' (SDK_display_text_parser_rejected). For a discrete parameter the plug-in's own option labels
    (getParamStringByValue per step) are therefore matched when its parser refuses."""
    pre = (prefetched if prefetched is not None and any(
        x.get("id") == parameter_id for x in prefetched.get("parses") or []) else None)
    pv = pre if pre is not None else parameter_values(session, project, plugin_id, [parameter_id], steps=True,
                                                       parse={parameter_id: text})
    row: dict = {}
    reply: dict = {}
    labels = None
    searched = False
    blind: str | None = None
    if pv is not None and pv.get("ok") is True:
        # Build 30: getParamValueByString through inspect_plugin_parameter_values parse= (and the step labels).
        got = next((x for x in pv.get("parses") or [] if x.get("id") == parameter_id), {})
        probed = _probe_answer(got, parameter_id, text)  # d54.1: resolved by probe, or refused with the reason
        if probed is not None:
            return probed
        norm = got.get("normalized")
        if got.get("parse_result") == 0 and isinstance(norm, (int, float)) and 0 <= norm <= 1 and _same_text(got.get("display_of_parsed"), text):
            return {"normalized": float(norm), "display": got.get("display_of_parsed"), "requested": text}
        # Live d30 g5: Vital parsed 'Tempo' to 0.0, which it DISPLAYS as 'Seconds'; a parse whose own display does
        # not read back as the text is not trusted (labels / formatter search below decide).
        row = {"error": f"parse_result={got.get('parse_result')}, normalized={norm}, "
                        f"which it displays as {got.get('display_of_parsed')!r}"}
        info = next((x for x in pv.get("parameters") or [] if x.get("id") == parameter_id), {})
        labs = info.get("step_labels")
        if isinstance(labs, list) and usable_labels(labs, info.get("step_count") or len(labs)-1):
            labels, step_count = labs, len(labs) - 1
        elif not info.get("step_count"):
            if _neg_inf(text):
                low = _lowest_end(session, project, plugin_id, parameter_id, text, got)
                if low is not None:
                    return low
            shown_v, want_v = _value_of(got.get("display_of_parsed")), _value_of(text)
            if shown_v is not None and want_v is not None and not _comparable(shown_v, want_v):
                shown_v = None   # d54.1 d7: '1/1' parsed to '1/64' is not "rounded"; a note value must match its kind
            shown_num, want_num = (shown_v or (None,))[0], (want_v or (None,))[0]
            if (got.get("parse_result") == 0 and isinstance(norm, (int, float)) and 0 <= norm <= 1
                    and shown_num is not None and want_num is not None
                    and (abs(shown_num - want_num) <= abs(want_num) * 0.25
                         or (norm in (0, 1) and (want_num - shown_num) * (1 if norm == 1 else -1) > 0))):
                # DeepSeek d3: the plug-in's own parser converted the text to a value it shows slightly differently
                # (rounded to its resolution, or clamped at the end of its range): write that, and say so.
                return {"normalized": float(norm), "display": got.get("display_of_parsed"), "requested": text,
                        "applied_display": got.get("display_of_parsed"), "clamped_or_quantized": True,
                        "reason": "clamped_to_range" if norm in (0, 1) and abs(shown_num - want_num) > abs(want_num) * 0.25
                        else "plugin_rounded", "via": "plugin_parser"}
            # Live d30 g5: Vital's parser answers '120' (BPM) with 2.0 (out of range). The plug-in's FORMATTER is
            # reliable, so a numeric text on a continuous parameter is found by formatting grids and narrowing.
            searched = True
            found = _search_by_format(session, project, plugin_id, parameter_id, text)
            if found is not None and found.get("formatter_blind"):
                blind = found["display"]
            elif found is not None:
                return found
    else:
        reply = session.call(f"inspect_mixer_parameter_display_values:{_scope(project, plugin_id, parameter_id)}"
                             f":display_values={_utf16_hex(text)}")
        if not _instance(reply, plugin_id):
            raise BridgeError("Plug-in instance changed during parameter read. Refresh plugins_read_slots.")
        rows = reply.get("values") if isinstance(reply.get("values"), list) else []
        row = rows[0] if rows else {}
        norm = row.get("mapped_normalized")
        if reply.get("ok") is True and row.get("ok") is True and isinstance(norm, (int, float)) and 0 <= norm <= 1:
            return {"normalized": float(norm), "display": row.get("display_value"), "requested": text}
    if step_count and labels is None:
        try:
            labels = options(session, project, plugin_id, parameter_id, int(step_count))
        except BridgeError:
            labels = None
    if labels:
        idx = _match_label(labels, text)
        if idx is None:
            idx = next((i for i, lab in enumerate(labels) if _same_text(lab, text)), None)
        if idx is not None:
            return {"normalized": idx / int(step_count), "display": labels[idx], "requested": text, "via": "option_labels"}
        switch = [lab.strip().casefold() for lab in labels]
        if len(labels) == 2 and set(switch) == {"off", "on"} and _number(text) is not None \
                and text.strip().translate(_MINUS).lstrip("+-").replace(".", "", 1).replace(",", "", 1).isdigit():
            # Regress d3c: a plain number for an Off/On switch: 0 is Off, any other number On (said so).
            idx = switch.index("off" if _number(text) == 0 else "on")
            return {"normalized": idx / int(step_count), "display": labels[idx], "requested": text,
                    "via": "switch_number", "mapping": "a number on an Off/On switch: 0 = Off, any other number = On"}
        if text.strip().isdigit() and 0 <= int(text.strip()) < len(labels):
            # DeepSeek d3: a list index ('1' = the second option), when no option is literally called that.
            idx = int(text.strip())
            return {"normalized": idx / int(step_count), "display": labels[idx], "requested": text,
                    "via": "option_index", "mapping": f"index {idx} of {labels} (0 = first)"}
    if pv is not None and pv.get("ok") is True and _number(text) is not None and not searched:
        # Deploy 31: a numeric text whose parse did not read back (e.g. '-12 dB') on a stepped parameter without
        # a matching label: the plug-in's formatter decides.
        found = _search_by_format(session, project, plugin_id, parameter_id, text)
        if found is not None and found.get("formatter_blind"):
            blind = found["display"]
        elif found is not None:
            return found
    scanned: list[tuple[float, str]] = []
    if not labels and _number(text) is None and pv is not None and pv.get("ok") is True and blind is None:
        # a name on a parameter without listed options (or with more than MAX_OPTIONS steps): the plug-in's own texts
        scanned = _scan_labels(session, project, plugin_id, parameter_id, step_count)
        names = [d for _, d in scanned]
        if len(scanned) == 1 and not step_count:
            blind, scanned, names = scanned[0][1], [], []
        idx = _match_label(names, text) if names else None
        if idx is not None:
            v, d = scanned[idx]
            return {"normalized": max(0.0, min(1.0, float(v))), "display": d, "requested": text, "via": "formatter_names"}
    if blind is not None:
        raise ValueError(f"Nothing was written: this plug-in shows the same text ({blind.strip()!r}) for every value of "
                         f"parameter {parameter_id}, so {text!r} cannot be mapped to a value through its display. "
                         "Pass normalized (0..1); plugin_parameters_read shows the current value.")
    shown = labels or list(dict.fromkeys(d for _, d in scanned))
    choices = (f" Its options: {', '.join(shown[:40])}" + (" ..." if len(shown) > 40 else "") + "."
               if shown and (labels or len(shown) <= 40 or _number(text) is None) else "")
    raise ValueError(f"Nothing was written: the plug-in did not accept {text!r} for parameter {parameter_id} "
                     f"({row.get('error') or reply.get('error') or 'no conversion'}).{choices} Pass one of those, or normalized.")
