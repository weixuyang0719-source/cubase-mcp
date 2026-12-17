"""Serum 2 FX 'Automate'. The VST ParamID is rack+slot. fxID is local to that rack."""

from .synth_ids import IDS
from .synth_controller_labels import TITLES


def _label(title):
    return title.removeprefix("FX ").partition(" ")[2].strip()


def parameter_name(kind, field):
    """Accept exact keys and the measured VST3 label; do not invent units."""
    if not isinstance(field, str) or not kind.startswith("FX") or field.startswith("kParam"):
        return field
    folded = " ".join(field.casefold().split())
    if not folded:
        return field
    candidates = {k.split(":")[1]: t for k, t in TITLES.items() if k.startswith(kind + ":")}
    if folded == "mix" and "kParamWet" in candidates:
        return "kParamWet"
    exact = [k for k in candidates if k[6:].casefold() == folded]
    named = [k for k, t in candidates.items() if folded in (t.casefold(), _label(t).casefold())]
    keys = set(exact + named)
    if len(keys) > 1:
        raise ValueError(f"Ambiguous FX control {field}; use " + " or ".join(sorted(keys)))
    return next(iter(keys), field)


def options():
    out = {}
    for key, title in TITLES.items():
        typ, native = key.split(":")
        out.setdefault(typ[2:], {})[native] = _label(title) or native
    return out


PAGE = 64


def _same_title(a, b):
    return " ".join(a.split()) == " ".join(b.split())


def published(studio, pid, records, *, query="FX"):
    """One scoped query, matched by ParamID. Further pages are read only while a wanted ID is missing.

    host_status:
      observed          the ID is listed and its title equals expected_title (or there is nothing to compare)
      title_mismatch    the ID is listed and the host names a different control. Positive evidence.
      title_unavailable the ID is listed without a readable title. No evidence either way.
      not_returned      the ID is not listed. listing_complete says whether every page was read.
    """
    if not records or not hasattr(studio, "plugin_parameters_read"):
        return []
    wanted = {q.get("parameter_id") for q in records} - {None}
    by_id = {}
    complete = False
    offset = 0
    while wanted:
        kw = dict(query=query, limit=PAGE, display=True)
        if offset:
            kw["offset"] = offset
        response = studio.plugin_parameters_read(pid, **kw)
        rows = response.get("parameters") or []
        fresh = [row for row in rows if row.get("parameter_id") not in by_id]
        for row in fresh:
            by_id[row.get("parameter_id")] = row
        if wanted <= by_id.keys():
            break
        if rows and not fresh:
            break
        if "next_offset" in response:
            value = response["next_offset"]
            if value is None:
                complete = True
                break
            if type(value) is not int or value <= offset or not rows:
                break
            offset = value
        elif len(rows) < PAGE:
            complete = True
            break
        else:
            offset += len(rows)
    out = []
    for q in records:
        item = by_id.get(q.get("parameter_id"))
        if item is None:
            out.append(dict(q, host_status="not_returned", listing_complete=complete))
            continue
        info = {
            k: item.get(k)
            for k in ("title", "normalized", "display", "units", "can_automate", "step_count", "range")
        }
        expected = q.get("expected_title")
        title = info["title"]
        status = "observed"
        if isinstance(expected, str) and expected.strip():
            if not isinstance(title, str) or not title.strip():
                status = "title_unavailable"
            elif not _same_title(title, expected):
                status = "title_mismatch"
        out.append(dict(q, host_status=status, host=info))
    return out


BASE = 17000000
SIZE = 16
STRIDE = 1000


def parameter_id(bus, zero):
    return BASE + STRIDE * bus + zero


def slot_of(pid):
    if type(pid) is not int:
        return None
    bus, slot = divmod(pid - BASE, STRIDE)
    if bus in range(3) and slot in range(SIZE):
        return bus, slot
    return None


def table(o, bus):
    return o[f"FXRack{bus}"].get("proxyParams") or {}


def _put(o, bus, items):
    rack = o[f"FXRack{bus}"]
    if items:
        rack["proxyParams"] = items
    else:
        rack.pop("proxyParams", None)


def review(o):
    result = []
    for bus in range(3):
        rack = o[f"FXRack{bus}"]
        rows = table(o, bus)
        if not isinstance(rows, dict):
            result.append(dict(bus=bus, resolved=False, reason="unknown_proxy_table"))
            continue
        for key, item in sorted(rows.items(), key=lambda pair: str(pair[0])):
            if not isinstance(item, dict) or not str(key).isdigit() or not 0 <= int(key) < SIZE:
                result.append(dict(bus=bus, resolved=False, key=str(key), reason="unknown_proxy_slot"))
                continue
            zero = int(key)
            row = dict(bus=bus, slot=zero + 1, parameter_id=parameter_id(bus, zero), resolved=False)
            ix = item.get("fxID")
            code = item.get("paramIndex")
            row.update(index=ix, param_index=code)
            result.append(row)
            if type(ix) is not int or not 0 <= ix < len(rack["FX"]):
                row.update(reason="missing_fx")
                continue
            effect = rack["FX"][ix]
            typ = next((name for name in effect if name.startswith("FX")), "")
            ref = f"fx:{100 * bus + ix}"
            row.update(ref=ref, type=typ[2:])
            matched = [k.split(":")[1] for k, v in IDS.items() if k.startswith(typ + ":") and v == code]
            if not typ or len(matched) != 1 or o.get("productVersion") != "2.0.20":
                row.update(reason="unmapped_effect_parameter")
                continue
            param = matched[0]
            title = TITLES.get(typ + ":" + param, "")
            row.update(
                param=param,
                target=ref + "." + param.removeprefix("kParam"),
                resolved=True,
                control=_label(title) or param,
                expected_title=f"FX {ix + 1}: {title}" if title else None,
            )
    return sorted(result, key=lambda r: (r["bus"], r.get("slot", SIZE + 1)))


def _slot(o, bus, protected, first=None):
    slots = table(o, bus)
    order = [first, *range(SIZE)] if first is not None else range(SIZE)
    for i in order:
        if str(i) not in slots and parameter_id(bus, i) not in protected:
            return i


class Assignments:
    def __init__(self, o, protected=()):
        self.o = o
        self.reserved = set(protected)
        self.events = []
        # ParamID vacated by a cross-bus move in this batch -> (current FX address, paramIndex)
        # of the control that left it. Lets a return trip land on its own lane again.
        self.origin = {}

    def ready(self):
        if self.o.get("productVersion") != "2.0.20":
            raise ValueError(
                "FX Automate routing is verified on Serum 2.0.20. Inspect controller assignments on this version."
            )
        for b in range(3):
            value = table(self.o, b)
            if not isinstance(value, dict):
                raise ValueError(f"Unrecognized FXRack{b} assignment table")
            for k, v in value.items():
                if (
                    not isinstance(k, str)
                    or not k.isdigit()
                    or str(int(k)) != k
                    or int(k) not in range(SIZE)
                    or not isinstance(v, dict)
                    or type(v.get("fxID")) is not int
                    or type(v.get("paramIndex")) is not int
                ):
                    raise ValueError(f"Unrecognized FXRack{b} controller assignment {k}")

    def change(self, e, dest, edit, resolved=None):
        """resolved: optional dict that dest() fills when a positional ref named another address."""
        self.ready()
        bound = None

        def emit(**event):
            if bound:
                event["resolved"] = dict(bound)
            self.events.append(event)

        target = e.get("target")
        if not target and e.get("ref") and e.get("param"):
            target = str(e["ref"]) + "." + str(e["param"])
        action = e.get("action", "set")
        removing = action in ("remove", "delete", "unassign") or e.get("delete") is True
        if not removing and action not in ("set", "assign", "add", "move"):
            raise ValueError("expose uses target='fx:0.mix', optional slot, or action='remove'")
        assignment = None
        pid = e.get("parameter_id")
        key = slot_of(pid)
        if pid is not None and not key:
            raise ValueError("Expected a Serum FX parameter_id, or use slot 1..16 with a target")
        bus = key[0] if key else None
        zero = key[1] if key else None
        if target:
            address = dest(target)
            bound = dict(resolved) if resolved else None
            if not address["destModuleTypeString"].startswith("FX"):
                raise ValueError("Use an internal FX reference, e.g. echo.Feedback")
            b, ix = divmod(address["destModuleID"], 100)
            if bus is not None and bus != b:
                raise ValueError("The published parameter belongs to a different FX bus")
            bus = b
            assignment = {"fxID": ix, "paramIndex": address["destModuleParamID"]}
        if bus is None:
            raise ValueError("Use target='echo.mix' or remove by exposed parameter_id")
        if "slot" in e:
            slot = e["slot"]
            if type(slot) is not int or not 1 <= slot <= SIZE:
                raise ValueError("Serum 2 exposes 16 FX controls per rack. Choose slot 1..16")
            if zero is not None and zero + 1 != slot:
                raise ValueError("parameter_id and slot name different assignments")
            zero = slot - 1
        old = dict(table(self.o, bus))
        hits = [
            i
            for i in range(SIZE)
            if assignment is not None
            and str(i) in old
            and all(old[str(i)].get(k) == v for k, v in assignment.items())
        ]
        if removing:
            if zero is not None:
                if target and zero not in hits:
                    raise ValueError("That slot is not attached to this control")
                hits = [zero] if str(zero) in old else []
            if not hits:
                emit(edit=edit, action="already_unassigned", target=target, parameter_id=pid)
            for i in hits:
                pid = parameter_id(bus, i)
                old.pop(str(i))
                self.reserved.add(pid)
                emit(edit=edit, action="unassigned", previous_id=pid)
        else:
            if not assignment:
                raise ValueError("Supply the internal target to expose")
            if zero is None:
                zero = hits[0] if hits else _slot(self.o, bus, self.reserved)
            if zero is None:
                raise ValueError(
                    "All 16 slots are assigned or have curves. Choose an explicit slot to reassign."
                )
            pid = parameter_id(bus, zero)
            if zero in hits:
                emit(edit=edit, action="already_exposed", target=target, parameter_id=pid)
                return
            for i in hits:
                old.pop(str(i))
                self.reserved.add(parameter_id(bus, i))
            previous = old.get(str(zero))
            old[str(zero)] = assignment
            emit(
                edit=edit,
                action="reassigned" if previous or hits else "exposed",
                target=target,
                parameter_id=pid,
                slot=zero + 1,
                previous_ids=[parameter_id(bus, i) for i in hits],
                previous=previous,
            )
        _put(self.o, bus, old)

    def _home(self, bus, record):
        """The slot this control left earlier in the batch, if it is on this bus and still free."""
        rows = table(self.o, bus)
        here = (100 * bus + record["fxID"], record["paramIndex"])
        free = [
            slot_of(pid)[1]
            for pid, left in self.origin.items()
            if left == here and slot_of(pid)[0] == bus and str(slot_of(pid)[1]) not in rows
        ]
        return min(free, default=None)

    def move(self, moved, edit):
        """Preserve a lane on reindex. Never transfer Cubase points across buses."""
        if not moved:
            return
        # Follow the controls that left a slot earlier, all addresses in one step.
        self.origin = {
            pid: (moved.get(a, a), p) for pid, (a, p) in self.origin.items() if moved.get(a, a) is not None
        }
        if not any(table(self.o, b) for b in range(3)):
            return
        self.ready()
        cross = []
        for bus in range(3):
            old = dict(table(self.o, bus))
            for key, record in list(old.items()):
                address = 100 * bus + record["fxID"]
                if address not in moved:
                    continue
                zero = int(key)
                pid = parameter_id(bus, zero)
                now = moved[address]
                event = dict(edit=edit, previous_id=pid, old_ref=f"fx:{address}")
                if now is None:
                    old.pop(key)
                    self.reserved.add(pid)
                    event.update(action="destination_removed")
                else:
                    nb, ix = divmod(now, 100)
                    event["new_ref"] = f"fx:{now}"
                    dest = dict(record, fxID=ix)
                    if nb == bus:
                        old[key] = dest
                        event.update(action="retained", parameter_id=pid)
                    else:
                        old.pop(key)
                        self.reserved.add(pid)
                        self.origin[pid] = (now, record["paramIndex"])
                        cross.append((event, nb, zero, dest))
                self.events.append(event)
            _put(self.o, bus, old)
        for event, bus, preferred, record in cross:
            zero = self._home(bus, record)
            if zero is not None:
                # Same control, same ParamID as before the batch: its own lane, not a transfer.
                self.origin.pop(parameter_id(bus, zero))
                event["restored_original_slot"] = True
            else:
                zero = _slot(self.o, bus, self.reserved, preferred)
            event.update(host_curve_transferred=False, action="changed_bus")
            if zero is None:
                event.update(parameter_id=None, reason="no_unused_slot_on_destination_bus")
            else:
                rows = dict(table(self.o, bus))
                rows[str(zero)] = record
                _put(self.o, bus, rows)
                event.update(parameter_id=parameter_id(bus, zero), slot=zero + 1)
