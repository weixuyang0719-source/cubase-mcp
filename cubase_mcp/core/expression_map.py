"""Cubase Sound Slot timing on explicitly supplied .expressionmap files.

File timing is distinct from live assignment and from Note Expression. All
edits are absolute. Never move notes, emit switches or change track delay.
"""
from __future__ import annotations

import codecs
from dataclasses import dataclass
from decimal import Decimal
from hashlib import sha256
import os
from pathlib import Path
import re
from tempfile import NamedTemporaryFile
from typing import Annotated, Callable
import xml.etree.ElementTree as ET
from xml.parsers import expat

from pydantic import BaseModel, ConfigDict, Field, StrictInt, StrictStr

Selector = StrictInt | StrictStr
_MS = {"attack_compensation_ms": "preDelayMs", "separation_ms": "actionSeparationMs"}
_ATTR = re.compile(rb"""([^\s/=>]+)\s*=\s*(['"])(.*?)\2""", re.DOTALL)
_START = re.compile(rb"""<(?:[^>"']|"[^"]*"|'[^']*')*>""")
_IntegerMS = Annotated[StrictInt, Field(ge=0)]


class SlotTiming(BaseModel):
    model_config = ConfigDict(extra="forbid")
    slot: Selector | list[Selector]
    attack_compensation_ms: _IntegerMS | None = None
    separation_ms: _IntegerMS | None = None
    target_advance_ms: _IntegerMS | None = None


def _digest(raw: bytes) -> str:
    return sha256(raw).hexdigest()


def _path(value: str) -> Path:
    p = Path(value).expanduser()
    if p.suffix.lower() != ".expressionmap":
        raise ValueError("Use the exported .expressionmap file, not a project or a MIDI file.")
    return p.absolute()


def _decode(raw: bytes):
    for bom, enc in ((codecs.BOM_UTF8, "utf-8"), (codecs.BOM_UTF16_LE, "utf-16-le"),
                     (codecs.BOM_UTF16_BE, "utf-16-be")):
        if raw.startswith(bom):
            return raw[len(bom):].decode(enc), enc, bom
    enc = "utf-16-le" if raw.startswith(b"<\0") else "utf-16-be" if raw.startswith(b"\0<") else "utf-8"
    return raw.decode(enc), enc, b""


def _node(parent, tag, name):
    found = [e for e in parent if e.tag == tag and e.get("name") == name]
    if len(found) > 1:
        raise ValueError(f"Ambiguous XML: multiple direct {tag} elements for {name}.")
    return found[0] if found else None


def _number(parent, name):
    el = _node(parent, "int", name)
    if el is None:
        return None
    value = el.get("value", "")
    if not re.fullmatch(r"[+-]?[0-9]+", value):
        raise ValueError(f"{name} needs an integer value in the exported map.")
    return int(value)


def _midi(obj):
    return {key: v for key in ("status", "data1", "data2", "channel")
            if (v := _number(obj, key)) is not None}


def _deny_dtd(*_):
    raise ValueError("Expression maps containing DTDs or external entities cannot be interpreted as plain slot data.")


@dataclass
class Slot:
    info: dict
    fields: dict


class Map:
    def __init__(self, raw: bytes):
        decoded, self.encoding, self.bom = _decode(raw)
        self.data = decoded.encode("utf8")
        # Expat's offset when given Unicode is always in UTF-8 bytes. Use element
        # identity, not a global search for identically named nested fields.
        parser = expat.ParserCreate()
        parser.StartDoctypeDeclHandler = _deny_dtd
        parser.ExternalEntityRefHandler = _deny_dtd
        starts = []
        parser.StartElementHandler = lambda name, attrs: starts.append(parser.CurrentByteIndex)
        try:
            parser.Parse(decoded, True)
            root = ET.fromstring(decoded)
        except (expat.ExpatError, ET.ParseError) as e:
            raise ValueError(f"Cannot parse this exported map: {e}") from e
        if root.tag != "InstrumentMap":
            raise ValueError("Expected a Cubase InstrumentMap document.")
        self.starts = dict(zip(root.iter(), starts, strict=True))
        name = _node(root, "string", "name")
        self.name = name.get("value") if name is not None else None
        self.version = _number(root, "fileVersion")
        self.slots: list[Slot] = []
        container = _node(root, "member", "slots")
        if container is None:
            raise ValueError("Missing InstrumentMap/slots. Export this map via Expression Map Setup.")
        elements = _node(container, "list", "obj")
        for obj in elements if elements is not None else ():
            if obj.tag != "obj" or obj.get("class") != "PSoundSlot":
                raise ValueError("Unrecognized sound slot reference. Re-export the map with Cubase.")
            i = len(self.slots) + 1
            member = _node(obj, "member", "name")
            label = _node(member, "string", "s") if member is not None else None
            action = _node(obj, "obj", "action")
            remote = _node(obj, "obj", "remote")
            if action is not None and action.get("class") != "PSlotMidiAction":
                action = None
            fields = {}
            info = dict(index=i, slot_id=("id:" + obj.get("ID")) if obj.get("ID") else None,
                        name=label.get("value") if label is not None else None, slot_type=_number(obj,"slotType"),
                        action_version=_number(action, "version") if action is not None else None)
            for key, xml in _MS.items():
                elem = _node(action, "int", xml) if action is not None else None
                info[key] = _number(action, xml) if elem is not None else None
                if elem is not None:
                    fields[key] = elem
            info["remote_trigger"] = _midi(remote) if remote is not None else None
            for field, member in (("output_events", "midiMessages"), ("off_events", "offMidiMessages")):
                path = f"./member[@name='{member}']/list/obj[@class='POutputEvent']"
                info[field] = [_midi(e) for e in action.findall(path)] if action is not None else []
            self.slots.append(Slot(info, fields))

    def select(self, selector):
        if selector is None:
            return list(range(len(self.slots)))
        selectors = selector if isinstance(selector, list) else [selector]
        if not selectors:
            raise ValueError("Use '*' to select all slots, or give one or more slot names, IDs or indexes.")
        selected = {}
        for value in selectors:
            if isinstance(value,str) and (value == "*" or value.startswith("id:")):
                collision = [s.info["index"] for s in self.slots if s.info["name"] == value]
                if collision:
                    raise ValueError(f"Reserved selector {value!r} is also a slot name. "
                                     f"Use 1-based indexes {collision} for the named slots.")
            if value == "*":
                selected.update(dict.fromkeys(range(len(self.slots))))
                continue
            if type(value) is int:
                matched = [value-1] if 1 <= value <= len(self.slots) else []
            elif isinstance(value, str):
                if value.startswith("id:"):
                    matched = [i for i,s in enumerate(self.slots) if s.info["slot_id"] == value]
                else:
                    matched = [i for i,s in enumerate(self.slots) if s.info["name"] == value]
                    if not matched:
                        matched = [i for i,s in enumerate(self.slots) if (s.info["name"] or "").casefold() == value.casefold()]
            else:
                matched = []
            if len(matched) != 1:
                choices = [i+1 for i in matched]
                raise ValueError(f"Slot {value!r} " + (f"matches indexes {choices}." if matched else "not found.") +
                                 " Read the map and use its 1-based index or slot_id.")
            selected[matched[0]] = None
        return list(selected)

    def rewrite(self, wanted):
        patches = []
        for (i, key), value in wanted.items():
            slot = self.slots[i]
            if slot.info[key] == value:
                continue
            if key not in slot.fields:
                raise ValueError(f"Slot {i+1} has no {_MS[key]} field. Export this map from Cubase 15 "
                                 "with timing enabled. No legacy migration or file write attempted.")
            elem = slot.fields[key]
            if list(elem) or (elem.text or "").strip():
                raise ValueError("Unexpected timing element content. Re-export the map.")
            tag = _START.match(self.data, self.starts[elem])
            values = [m for m in _ATTR.finditer(self.data, tag.start(), tag.end()) if m[1] == b"value"] if tag else []
            if len(values) != 1:
                raise ValueError(f"Cannot locate slot {i+1} {key} unambiguously in the original bytes.")
            patches.append((*values[0].span(3), str(value).encode("ascii")))
        chunks, end = [], 0
        for left,right,val in sorted(patches):
            if left < end:
                raise ValueError("Overlapping map edits.")
            chunks.extend((self.data[end:left], val))
            end = right
        chunks.append(self.data[end:])
        return self.bom + b"".join(chunks).decode("utf8").encode(self.encoding)


def _plan(doc, edits, delay, shift):
    wanted = {}
    total_slots = set()
    for item in edits:
        e = item if isinstance(item, SlotTiming) else SlotTiming.model_validate(item)
        values = {k:getattr(e,k) for k in _MS if getattr(e,k) is not None}
        if e.target_advance_ms is not None:
            if "attack_compensation_ms" in values:
                raise ValueError("Use either absolute attack_compensation_ms or total target_advance_ms for a slot.")
            if delay is None or shift is None:
                raise ValueError("Total target_advance_ms needs track_delay_ms and note_shift_ms. "
                                 "Pass 0 for known zero, negative for existing early offsets.")
            computed = Decimal(e.target_advance_ms) + Decimal(str(delay)) + Decimal(str(shift))
            if computed < 0 or computed != computed.to_integral_value():
                raise ValueError(f"Total needs {computed} ms of Attack Compensation. This slot stores nonnegative "
                                 "integer milliseconds. Existing offsets were left unchanged.")
            values["attack_compensation_ms"] = int(computed)
        if not values:
            raise ValueError("Give attack_compensation_ms, separation_ms or target_advance_ms, including 0 to reset.")
        for i in doc.select(e.slot):
            for key,value in values.items():
                # Explicit overrides in list order, always absolute.
                wanted[i,key] = value
                if key == "attack_compensation_ms":
                    if e.target_advance_ms is not None:
                        total_slots.add(i)
                    else:
                        total_slots.discard(i)
    return wanted, total_slots


def _describe(slot, delay, shift):
    info = dict(slot.info)
    attack = info["attack_compensation_ms"]
    if attack is not None and delay is not None and shift is not None:
        offset = Decimal(str(delay)) + Decimal(str(shift)) - attack
        info["note_offset_from_grid_ms"] = float(offset)
        sep = info["separation_ms"]
        if sep is not None and any(144 <= e.get("status", -1) <= 159 and 0 <= e.get("data1", -1) <= 127
                                   and 1 <= e.get("data2", -1) <= 127 for e in info["output_events"]):
            info["keyswitch_offset_from_grid_ms"] = float(offset-sep)
    return info


def _verify(raw, original, wanted):
    other = Map(raw)
    if (other.version,other.name,len(other.slots)) != (original.version,original.name,len(original.slots)):
        raise ValueError("Expression map identity or slot count changed during write.")
    for i,(a,b) in enumerate(zip(original.slots,other.slots)):
        expected = {**a.info, **{k:wanted[i,k] for k in _MS if (i,k) in wanted}}
        if b.info != expected:
            raise ValueError(f"Readback mismatch at slot {i+1}. Do not repeat the operation.")
    return other


def _publish(path, content, original, src, replace):
    # Keep the source unchanged by default. External files have no Cubase Undo.
    with NamedTemporaryFile(dir=path.parent, suffix=".tmp", delete=False) as tmp:
        staging = Path(tmp.name)
        try:
            tmp.write(content)
            tmp.flush()
            os.fsync(tmp.fileno())
        except BaseException:
            tmp.close()
            staging.unlink(missing_ok=True)
            raise
    backup = None
    try:
        if src.read_bytes() != original:
            raise ValueError("The source map changed during editing. Read it again.")
        if replace:
            backup = path.with_name(path.name+"."+_digest(original)[:16]+".bak")
            if not backup.exists():
                with backup.open("xb") as out:
                    out.write(original)
                    out.flush()
                    os.fsync(out.fileno())
            if backup.read_bytes() != original or src.read_bytes() != original:
                raise ValueError("Source or backup changed before replacement. No target replaced.")
            os.replace(staging,path)
        elif os.name == "nt":
            os.rename(staging,path)  # Windows fails if path already exists
        else:
            os.link(staging,path)
    finally:
        staging.unlink(missing_ok=True)
    return str(backup) if backup else None


def exchange(*, action, file_path, slots=None, edits=None, output_path=None, in_place=False,
             source_sha256=None, track_delay_ms=None, note_shift_ms=None, checkpoint: Callable | None=None):
    if type(in_place) is not bool:
        raise ValueError("in_place must be a boolean.")
    if not file_path:
        raise ValueError("Supply file_path to an exported .expressionmap file.")
    if action not in ("read","edit","preview"):
        raise ValueError("Use read, preview or edit.")
    if action == "read" and (edits or output_path or in_place):
        raise ValueError("Use preview or edit to set sound slot timing.")
    if action != "read" and (slots is not None or not edits):
        raise ValueError("Give edits=[{slot:…, attack_compensation_ms:…}]. Use slots only to filter a read.")
    if in_place and output_path:
        raise ValueError("Choose in_place or a new output_path.")
    for n in (track_delay_ms,note_shift_ms):
        if n is not None and (type(n) not in (int,float) or not Decimal(str(n)).is_finite()):
            raise ValueError("Offsets must be finite milliseconds or omitted if unknown.")
    src = _path(file_path)
    if not src.is_file() or (in_place and (src.is_symlink() or src.resolve() != src)):
        raise ValueError("Use an existing map file. For in-place edits use its real location.")
    raw = src.read_bytes()
    digest = _digest(raw)
    if source_sha256 and digest != source_sha256.lower():
        raise ValueError("Source hash changed. Read this map again before applying the requested edits.")
    doc = Map(raw)
    wanted, total_slots = _plan(doc, edits or [], track_delay_ms, note_shift_ms)
    chosen = doc.select(slots) if action == "read" else list(dict.fromkeys(i for i,k in wanted))
    changes = [{"index":i+1,"field":k,"before_ms":doc.slots[i].info[k],"requested_ms":value}
               for (i,k),value in wanted.items() if doc.slots[i].info[k] != value]
    result = dict(scope="expressionmap_file", host_assignment="not_observed", project_modified=False,
                  file_path=str(src), source_sha256=digest, map_name=doc.name, file_version=doc.version,
                  total_slots=len(doc.slots), track_delay_ms=track_delay_ms, note_shift_ms=note_shift_ms,
                  offsets_source="caller_only", file_written=False)
    final = doc
    if action == "read":
        result["status"] = "observed"
    else:
        data = doc.rewrite(wanted)
        final = _verify(data,doc,wanted)
        result.update(changes=changes,changed_slot_count=len({r["index"] for r in changes}))
        if action == "preview":
            result.update(status="preview", values="proposed")
        elif not changes and (not output_path or in_place):
            result.update(status="no_change", output_path=str(src), output_sha256=digest)
        else:
            out = src if in_place else (_path(output_path) if output_path else
                                       src.with_name(src.stem + " - Timing.expressionmap"))
            if not in_place and out.exists():
                raise ValueError("Output already exists. Use a new output_path or in_place=true for the source.")
            if checkpoint:
                checkpoint()
            backup = _publish(out,data,raw,src,in_place)
            result.update(file_written=True, output_path=str(out), backup_path=backup)
            try:
                disk = out.read_bytes()
                result["output_sha256"] = _digest(disk)
                if disk != data:
                    raise ValueError("Published file differs from the prepared bytes.")
                final = _verify(disk,doc,wanted)
            except (OSError,ValueError) as exc:
                return {**result,"status":"incomplete","verified":False,
                        "error":f"File was published but readback failed: {exc}. Inspect output_path before retrying."}
            result.update(status="applied", verified=True, values="disk_readback")
            for change in changes:
                change["after_ms"] = final.slots[change["index"]-1].info[change["field"]]
    result["slots"] = [_describe(final.slots[i],track_delay_ms,note_shift_ms) for i in chosen]
    if any(row["attack_compensation_ms"] is None or row["separation_ms"] is None for row in result["slots"]):
        result["warning"] = "Missing timing fields are unknown, not measured zero. Re-export from Cubase 15."
    elif any(row["attack_compensation_ms"] and i not in total_slots
             for i,row in zip(chosen,result["slots"])):
        if any(v is not None and v < 0 for v in (track_delay_ms,note_shift_ms)):
            result["warning"] = "Earlier offsets stack with Attack Compensation. Use target_advance_ms for a total."
        elif track_delay_ms is None or note_shift_ms is None:
            result["warning"] = "Check existing track delay and manual note shifts before adding compensation."
    return result
