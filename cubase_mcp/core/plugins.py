"""Current insert slots, exact SDK parameter pages, and verified empty-slot loading."""

from __future__ import annotations

from collections import defaultdict
from collections.abc import Callable
import os
from ..system_paths import folder as system_folder
from pathlib import Path
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict
from xml.etree import ElementTree

from . import batch_scope, transaction
from .mailbox import BridgeError, MailboxSession
from .mixer import MixerChannel, MixerState, _NATIVE_ID, read_mixer_state

if TYPE_CHECKING:
    from .host import Project


_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_RECEIPT = re.compile(r"([1-9a-f][0-9a-f]{0,15})-([1-9][0-9]{0,19})")
_CID = re.compile(r"[0-9A-F]{32}")
_INSERT_SLOTS = 16
_SELECTOR_CHANNELS = 8  # Return to the UI between packets. No plug-in pages in these packets.
_GROUP_CHANNELS = 5  # 5 x 16 x 64 fits the scope reader's 5200-unit budget.
_MAX_CACHE_BYTES = 16 * 1024 * 1024
_INSERT_PREFLIGHT_FAILURES = frozenset((
    "invalid_plugin_request", "plugin_receipt_capacity_reached", "stale_session_track_id",
    "no_current_project_identity", "track_no_longer_present", "channel_identity_unavailable",
    "plugin_journal_unavailable", "plugin_journal_commit_failed", "project_or_channel_changed",
    "invalid_slot_or_cid", "unsupported_effect_type_parameter", "plugin_selection_service_unavailable",
    "require_empty_insert_slot",
))


class InsertSlot(TypedDict):
    slot_index: int
    state: Literal["empty", "occupied", "unknown"]
    name: str | None
    plugin_id: str | None


class ChannelInserts(TypedDict):
    channel_id: str
    channel_name: str | None
    slots: list[InsertSlot]
    complete: bool


class InsertSlots(TypedDict):
    project_id: str
    complete: bool
    channels: list[ChannelInserts]
    source: Literal["native_insert_effect_selectors"]


class PluginParameter(TypedDict):
    index: int
    parameter_id: int
    title: str | None
    units: str | None
    step_count: int
    normalized: float
    default_normalized: float | None
    can_automate: bool
    read_only: bool
    hidden: bool
    unit_id: NotRequired[int]
    unit_name: NotRequired[str]


class PluginParameters(TypedDict):
    plugin_id: str
    parameter_count: int
    offset: int
    next_offset: int | None
    parameters: list[PluginParameter]


class CatalogEffect(TypedDict):
    name: str
    vendor: str
    class_id: str
    load_candidate: bool


class PluginCatalog(TypedDict):
    source: Literal["cubase_vst3_scan_cache"]
    blocklist_available: bool
    total_matches: int
    next_offset: int | None
    effects: list[CatalogEffect]


class PluginInsertResult(TypedDict):
    channel_id: str
    slot_index: int
    class_id: str
    status: Literal["applied", "incomplete"]
    outcome: Literal["not_submitted", "unknown", "applied_pending", "retained"]
    receipt: NotRequired[str]
    insert_request_id: NotRequired[str]
    retain_request_id: NotRequired[str]
    receipt_released: NotRequired[bool]
    error: NotRequired[str]


def _handle(value: object) -> bool:
    return isinstance(value, str) and _HANDLE.fullmatch(value) is not None


def _integer(value: object, lo: int, hi: int) -> bool:
    return type(value) is int and lo <= value <= hi


def _normalized(value: object) -> bool:
    return type(value) in (int, float) and 0 <= value <= 1


def _channel_address(project: Project, channel_id: str) -> tuple[str, int]:
    prefix = f"{project.id}."
    native = channel_id[len(prefix):] if isinstance(channel_id, str) and channel_id.startswith(prefix) else ""
    match = _NATIVE_ID.fullmatch(native)
    if match is None or int(match[1]) > 0xffff_ffff:
        raise ValueError("Pass a current mixer channel ID from mixer_state.")
    return native, int(match[1])


def _plugin_address(project: Project, plugin_id: str) -> tuple[str, int, str, str]:
    if not isinstance(plugin_id, str):
        raise ValueError("Pass a current plugin_id from read_insert_slots.")
    channel_id, separator, selector = plugin_id.partition(".insert.")
    match = re.fullmatch(r"([0-9]|1[0-5])\.([1-9a-f][0-9a-f]{0,15})\.([1-9a-f][0-9a-f]{0,15})", selector)
    if not separator or match is None:
        raise ValueError("Pass a current plugin_id from read_insert_slots.")
    native, _ = _channel_address(project, channel_id)
    return native, int(match[1]), match[2], match[3]


PluginSection = Literal["Inserts", "Instrument", "Strips"]


def _parameter_address(project: Project, plugin_id: str) -> tuple[str, PluginSection, int, str, str]:
    if isinstance(plugin_id, str) and ".strip." in plugin_id:
        # Channel Strip module ids (<channel>.strip.<slot 0..5>.<node>.<controller>) from channel_strip_read.
        channel_id, _, selector = plugin_id.partition(".strip.")
        fields = selector.split(".")
        if len(fields) != 3 or fields[0] not in "012345" or len(fields[0]) != 1 or not all(_handle(t) for t in fields[1:]):
            raise ValueError("Pass a current Channel Strip plugin_id from channel_strip_read.")
        native, _ = _channel_address(project, channel_id)
        return native, "Strips", int(fields[0]), fields[1], fields[2]
    if isinstance(plugin_id, str) and ".instrument." in plugin_id:
        channel_id, _, selector = plugin_id.partition(".instrument.")
        fields = selector.split(".")
        if len(fields) != 3 or fields[0] != "0" or not all(_handle(token) for token in fields[1:]):
            raise ValueError("Pass a current instrument plugin_id from plugins_read_slots.")
        native, _ = _channel_address(project, channel_id)
        return native, "Instrument", 0, fields[1], fields[2]
    native, slot, node, controller = _plugin_address(project, plugin_id)
    return native, "Inserts", slot, node, controller


def _selectors_wire(serial: int | list[int], indexes: range | tuple[int, ...]) -> str:
    names = ",".join(f"inserts_slot{index + 1}_effectType" for index in indexes)
    target = "serials=" + ",".join(map(str, serial)) if isinstance(serial, list) else f"serial={serial}"
    return f"inspect_mixer_scopes:{target}:channel=1:names={names}"


def _slot_selectors(session: MailboxSession, serial: int, indexes: range | tuple[int, ...]) -> dict[int, dict]:
    return _parse_selectors(session.call(_selectors_wire(serial, indexes)), serial, indexes)


def _parse_selectors(reply: dict, serial: int, indexes: range | tuple[int, ...]) -> dict[int, dict]:
    rows = _scope_rows(reply)
    if len(rows) != 1:
        raise BridgeError(f"Cubase did not return one insert scope for channel {serial}.", request_id=reply.get("id"))
    return _channel_selectors(rows[0], serial, indexes, reply.get("id"))


def _scope_rows(reply: dict) -> list[dict]:
    rows = reply.get("channels")
    if (reply.get("ok") is not True or reply.get("error") or reply.get("read_only") is not True
            or reply.get("truncated") is not False or reply.get("reply_truncated") or reply.get("host_fault")
            or reply.get("executed") in (False, "unknown") or not isinstance(rows, list)):
        detail = reply.get("error") or "incomplete or truncated scope"
        raise BridgeError(f"Cubase could not read insert scopes: {detail}.", request_id=reply.get("id"))
    return rows


def _channel_selectors(row: dict, serial: int, indexes: range | tuple[int, ...],
                       request_id: int | None) -> dict[int, dict]:
    # Direct keys avoid the generic scope walk's per-channel reply budget. Zero is
    # the selector's None value. The native loader also checks the slot's child count and CID.
    if (not isinstance(row, dict) or type(row.get("serial")) is not int or row["serial"] != serial
            or row.get("channel_only") is not True or not isinstance(row.get("channel_candidates"), list)):
        raise BridgeError(f"Incomplete or mismatched insert scope for channel {serial}.", request_id=request_id)
    values = row["channel_candidates"]
    result = {}
    seen, repeated = set(), set()
    for item in values:
        if not isinstance(item, dict):
            continue
        key, raw = item.get("key"), item.get("raw")
        match = re.fullmatch(r"inserts:slot([1-9]|1[0-6]):effectType", key) if isinstance(key, str) else None
        if not match:
            continue
        index = int(match[1]) - 1
        if index not in indexes:
            continue
        if index in seen:
            repeated.add(index)
        seen.add(index)
        if _normalized(raw):
            result[index] = item
    return {index: value for index, value in result.items() if index not in repeated}


def _check_scope_host(reply: dict, project: Project, request_id: int | None) -> None:
    if reply.get("host_fault") or reply.get("executed") == "unknown":
        raise BridgeError("Cubase reported a host fault or unknown execution during the insert inventory.",
                          request_id=request_id, outcome="unknown")
    for key, expected in (("pid", project.pid), ("thread", project.thread), ("active_root", project.root),
                          ("build_id", project.build_id), ("id", request_id)):
        if key in reply and reply[key] != expected:
            raise BridgeError("The Cubase project or request changed during the insert inventory.",
                              request_id=request_id)


def _selector_group(session: MailboxSession, project: Project, serials: list[int]) -> list[dict[int, dict]]:
    """One native mixer traversal. The host enumerates mixer order, not request order."""
    indexes = range(_INSERT_SLOTS)
    reply = session.call(_selectors_wire(serials, indexes), defer=False)
    rid = reply.get("id")
    _check_scope_host(reply, project, rid)
    rows = _scope_rows(reply)
    if reply.get("group_selected") is not True:
        raise BridgeError("Cubase did not confirm the requested mixer channel group.", request_id=rid)
    by_serial = {}
    for row in rows:
        serial = row.get("serial") if isinstance(row, dict) else None
        if type(serial) is not int or serial not in serials or serial in by_serial:
            raise BridgeError("Unexpected or duplicate mixer channel in the insert inventory.", request_id=rid)
        by_serial[serial] = _channel_selectors(row, serial, indexes, rid)
    if len(by_serial) != len(serials):
        raise BridgeError("Cubase omitted a mixer channel from the insert inventory.", request_id=rid)
    return [by_serial[serial] for serial in serials]


def _selector_packet(session: MailboxSession, project: Project,
                     channels: list[MixerChannel]) -> list[dict[int, dict]] | None:
    """One ordered selector vector. Only an explicit pre-dispatch refusal permits the old path."""
    indexes = range(_INSERT_SLOTS)
    serials = [_channel_address(project, ch["id"])[1] for ch in channels]
    wires = [_selectors_wire(serial, indexes) for serial in serials]
    reply = session.call(transaction.encode_read_batch(wires), defer=False)
    rid = reply.get("id")
    _check_scope_host(reply, project, rid)
    items = reply.get("items")
    if (reply.get("ok") is False and "read_batch" not in reply and items is None
            and not reply.get("run") and not reply.get("executed")
            and reply.get("error") in ("unsupported_operation",
                                      "read_batch_item_is_not_a_read_only_op_send_writes_in_a_transaction")):
        return None
    if (reply.get("read_batch") is not True or reply.get("read_only") is not True or reply.get("ok") is not True
            or reply.get("error") or reply.get("reply_truncated") or reply.get("truncated") or not isinstance(items, list)
            or len(items) != len(wires) or any(not isinstance(i, dict) for i in items)
            or any(reply.get(k, len(wires)) != len(wires) for k in ("count", "run", "ok_count"))):
        detail = reply.get("error") or "incomplete read batch"
        raise BridgeError(f"Cubase could not read the insert inventory: {detail}.", request_id=rid)
    # Validate the whole packet before issuing any more reads, including the optional controller identities.
    selectors = []
    for serial, item in zip(serials, items):
        _check_scope_host(item, project, rid)
        if (item.get("reply_truncated") is True and item.get("ok") is True
                and item.get("executed") is not False and not item.get("error")):
            # The bridge can replace an otherwise successful reply at its aggregate byte budget.
            selectors.append(None)
        else:
            selectors.append(_parse_selectors(item, serial, indexes))
    for i, values in enumerate(selectors):
        if values is None:
            single = session.call(wires[i], defer=False)
            _check_scope_host(single, project, single.get("id"))
            selectors[i] = _parse_selectors(single, serials[i], indexes)
    return selectors


@batch_scope.fresh_reads()
def strip_plugin_id(session: MailboxSession, project: Project, channel_id: str, slot: int) -> str | None:
    """plugin_id of the loaded Channel Strip module in `slot` (0..5), or None when the slot cannot be verified."""
    native, _ = _channel_address(project, channel_id)
    try:
        _, context = _parameter_page(session, project, native, slot, 0, 1, section="Strips")
    except BridgeError:
        return None
    return f"{channel_id}.strip.{slot}.{context['node_identity_token']}.{context['controller_identity_token']}"


def _parameter_page(session: MailboxSession, project: Project, native: str, slot: int,
                    offset: int, limit: int, *, section: PluginSection = "Inserts") -> tuple[dict, dict]:
    return _check_page(session.call(_page_wire(native, slot, offset, limit, section)), project, native, slot, section)


def _page_wire(native: str, slot: int, offset: int, limit: int, section: PluginSection = "Inserts") -> str:
    return (f"inspect_mixer_automation_parameter_bindings:{native}:section={section}:slot={slot}:child=0:"
            f"offset={offset}:limit={limit}:metadata_only=1")


def _check_page(reply: dict, project: Project, native: str, slot: int, section: PluginSection) -> tuple[dict, dict]:
    context = reply.get("context")
    expected = {"pid": project.pid, "project_root_token": project.root, "track_id": native,
                "section": section, "slot": slot, "child": 0}
    if (reply.get("ok") is not True or not isinstance(context, dict)
            or any(context.get(field) != value for field, value in expected.items())
            or any(reply.get(flag) is not True for flag in ("read_only_project", "metadata_only",
                                                           "controlled_page_state_unchanged", "project_root_unchanged"))
            or not _handle(context.get("node_identity_token")) or not _handle(context.get("controller_identity_token"))
            or reply.get("section") != section or reply.get("slot") != slot or reply.get("child") != 0
            or section == "Instrument" and context.get("controller_source") != "formal_Instrument_receiver_standard_IEditController"):
        detail = reply.get("error") or "instance or controller identity unavailable"
        raise BridgeError(f"Cubase could not verify the {section} plugin and its controller: {detail}.", request_id=reply.get("id"))
    return reply, context


def _read_channel_inserts(session: MailboxSession, project: Project, channel: MixerChannel,
                          *, identities: bool = True, selectors: dict[int, dict] | None = None) -> ChannelInserts:
    channel_id = channel["id"]
    native, serial = _channel_address(project, channel_id)
    if selectors is None:
        selectors = _slot_selectors(session, serial, range(_INSERT_SLOTS))
    slots = []
    # g7: the identity pages of all occupied slots in ONE exchange (read_batch), not one exchange per slot.
    occupied = [i for i in range(_INSERT_SLOTS) if selectors and selectors.get(i) is not None and selectors[i]["raw"] != 0]
    pages: dict[int, dict] = {}
    if identities and len(occupied) > 1:
        from . import transaction as _txn
        try:
            _reply, items = _txn.read_items(session, [_page_wire(native, i, 0, 1) for i in occupied])
        except BridgeError:
            items = None
        if items is not None:
            pages = {i: r for i, r in zip(occupied, items) if isinstance(r, dict)}
    for index in range(_INSERT_SLOTS) if selectors else ():
        row = selectors.get(index)
        state = "unknown" if row is None else "empty" if row["raw"] == 0 else "occupied"
        name, plugin_id = None, None
        if state == "occupied":
            title = row.get("display")
            if isinstance(title, str):
                name = title.strip() or None
        if identities and state == "occupied":
            try:
                if index in pages:
                    _, context = _check_page(pages[index], project, native, index, "Inserts")
                else:
                    _, context = _parameter_page(session, project, native, index, 0, 1)
            except BridgeError:
                pass
            else:
                plugin_id = (f"{channel_id}.insert.{index}.{context['node_identity_token']}."
                             f"{context['controller_identity_token']}")
        slots.append(InsertSlot(slot_index=index, state=state, name=name, plugin_id=plugin_id))
    return ChannelInserts(channel_id=channel_id, channel_name=channel["name"], slots=slots,
                          complete=len(selectors) == _INSERT_SLOTS)


@batch_scope.fresh_reads()
def read_insert_slots(session: MailboxSession, project: Project, channel_id: str | None = None, *,
                      initial_mixer: MixerState | None = None,
                      mixer_reader: Callable[[MailboxSession, Project], MixerState] | None = None) -> InsertSlots:
    if channel_id is not None:
        _channel_address(project, channel_id)
    reader = mixer_reader or read_mixer_state
    mixer = initial_mixer if initial_mixer is not None else reader(session, project)
    selected = [channel for channel in mixer["channels"] if channel_id is None or channel["id"] == channel_id]
    if channel_id is not None and not selected:
        raise BridgeError("The mixer channel is stale or unavailable. Refresh mixer_state.")
    grouped = len(selected) > 1 and "mixer_serial_groups_v1" in project.capabilities
    if grouped:
        serials = [_channel_address(project, ch["id"])[1] for ch in selected]
        if len(set(serials)) != len(serials):
            raise BridgeError("Cubase returned duplicate mixer channel serials. Refresh mixer_state.")
    batched = (not grouped and len(selected) > 1 and transaction.READ_BATCH
               and "read_batch" in (getattr(session, "capabilities", None) or ())
               and transaction.read_batchable("inspect_mixer_scopes"))
    records = []
    width = _GROUP_CHANNELS if grouped else _SELECTOR_CHANNELS
    for start in range(0, len(selected), width):
        group = selected[start:start + width]
        packets = None
        if grouped and len(group) > 1:
            packets = _selector_group(session, project, serials[start:start + width])
        elif batched and len(group) > 1:
            packets = _selector_packet(session, project, group)
            batched = packets is not None
        for index, channel in enumerate(group):
            records.append(_read_channel_inserts(session, project, channel,
                                                  selectors=packets[index] if packets is not None else None))
    closing = reader(session, project)
    opening_ids = {row["id"] for row in mixer["channels"]}
    closing_ids = {row["id"] for row in closing["channels"]}
    if (channel_id is None and opening_ids != closing_ids) or (channel_id is not None and channel_id not in closing_ids):
        raise BridgeError("The current mixer channel identities changed during the insert inventory.")
    complete = (channel_id is not None or mixer["complete"] and closing["complete"]) and all(row["complete"] for row in records)
    return InsertSlots(project_id=project.id, complete=complete, channels=records, source="native_insert_effect_selectors")


@batch_scope.fresh_reads()
def read_plugin_parameters(session: MailboxSession, project: Project, plugin_id: str,
                           offset: int = 0, limit: int = 32) -> PluginParameters:
    if not _integer(offset, 0, 65536) or not _integer(limit, 1, 256):
        raise ValueError("Use an offset from 0 to 65536 and a page size from 1 to 256.")
    native, section, slot, node, controller = _parameter_address(project, plugin_id)
    reply, context = _parameter_page(session, project, native, slot, offset, limit, section=section)
    return _parameters_from_page(reply, context, plugin_id, offset, limit, node, controller)


@batch_scope.fresh_reads()
def read_plugin_parameter_pages(session: MailboxSession, project: Project, plugin_id: str,
                                offsets: list[int], limit: int = 256) -> list[PluginParameters]:
    """d53c (HALion 7: 9,793 parameters, ~70 ms native per page whatever its size, 256 rows at most): several pages in
    ONE exchange (read_batch), each checked exactly as read_plugin_parameters checks one; page by page otherwise."""
    if not offsets:
        return []
    if not _integer(limit, 1, 256) or not all(_integer(o, 0, 65536) for o in offsets):
        raise ValueError("Use offsets from 0 to 65536 and a page size from 1 to 256.")
    native, section, slot, node, controller = _parameter_address(project, plugin_id)
    items = None
    if len(offsets) > 1:
        from . import transaction as _txn
        _reply, items = _txn.read_items(session, [_page_wire(native, slot, o, limit, section) for o in offsets])
    if items is None:
        return [read_plugin_parameters(session, project, plugin_id, o, limit) for o in offsets]
    pages = []
    for o, item in zip(offsets, items):
        reply, context = _check_page(item if isinstance(item, dict) else {}, project, native, slot, section)
        pages.append(_parameters_from_page(reply, context, plugin_id, o, limit, node, controller))
    return pages


def _parameters_from_page(reply: dict, context: dict, plugin_id: str, offset: int, limit: int,
                          node: str, controller: str) -> PluginParameters:
    if context["node_identity_token"] != node or context["controller_identity_token"] != controller:
        raise BridgeError("The plugin instance changed. Refresh plugins_read_slots.", request_id=reply.get("id"))
    count, rows = reply.get("reported_parameter_count"), reply.get("parameters")
    if (not _integer(count, 0, 65536) or context.get("reported_parameter_count") != count
            or reply.get("offset") != offset or not isinstance(rows, list)
            or len(rows) != max(0, min(count - offset, limit))
            or reply.get("has_more") is not (offset + len(rows) < count)):
        raise BridgeError("Cubase returned an incomplete plugin parameter page.", request_id=reply.get("id"))
    parameters = []
    ids = set()
    for index, row in enumerate(rows, start=offset):
        if (not isinstance(row, dict) or row.get("published_parameter_readable") is not True
                or row.get("sdk_index") != index or not _integer(row.get("parameter_id"), 0, 0xffff_ffff)
                or row["parameter_id"] in ids or not _normalized(row.get("normalized"))
                or not _integer(row.get("step_count"), 0, 0x7fff_ffff)
                or any(type(row.get(flag)) is not bool for flag in ("can_automate", "read_only", "hidden"))):
            raise BridgeError("Cubase returned an invalid SDK parameter identity or value.", request_id=reply.get("id"))
        ids.add(row["parameter_id"])
        p_row = PluginParameter(index=index, parameter_id=row["parameter_id"],
            title=row.get("title") if row.get("title_complete") is True and isinstance(row.get("title"), str) else None,
            units=row.get("units") if row.get("units_complete") is True and isinstance(row.get("units"), str) else None,
            step_count=row["step_count"], normalized=row["normalized"],
            default_normalized=row.get("default_normalized") if _normalized(row.get("default_normalized")) else None,
            can_automate=row["can_automate"], read_only=row["read_only"], hidden=row["hidden"])
        if type(row.get("unit_id")) is int:
            p_row["unit_id"] = row["unit_id"]
        parameters.append(p_row)
    return PluginParameters(plugin_id=plugin_id, parameter_count=count, offset=offset,
                            next_offset=offset + len(rows) if reply["has_more"] else None, parameters=parameters)


class _ScanTree(ElementTree.TreeBuilder):
    def doctype(self, name, public_id, system_id):
        raise ValueError("Cubase's VST3 scan cache contains an unexpected document type.")


def _scan_file(path: Path, *, optional: bool = False) -> ElementTree.Element | None:
    try:
        with path.open("rb") as stream:
            before = os.fstat(stream.fileno())
            payload = stream.read(_MAX_CACHE_BYTES + 1)
            after = os.fstat(stream.fileno())
    except FileNotFoundError as exc:
        if optional:
            return None
        raise ValueError("Cubase's VST3 scan cache is unavailable.") from exc
    except OSError as exc:
        raise ValueError("Cubase's VST3 scan cache could not be opened.") from exc
    if len(payload) > _MAX_CACHE_BYTES or (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
        raise ValueError("Cubase's VST3 scan cache changed during reading or exceeded its supported size.")
    try:
        parsed = ElementTree.fromstring(payload, parser=ElementTree.XMLParser(target=_ScanTree()))
    except ElementTree.ParseError as exc:
        raise ValueError("Cubase's VST3 scan cache is unreadable.") from exc
    if parsed.tag != "plugins":
        raise ValueError("Cubase's VST3 scan cache has an unsupported layout.")
    return parsed


def _scan_cache(cache_dir: Path | None, *,
                kind: Literal["effect", "instrument"] = "effect") -> tuple[list[CatalogEffect], bool]:
    if cache_dir is None:
        roaming = system_folder("APPDATA")
        cache_dir = roaming / "Steinberg" / "Cubase 15_64" / "Cubase Pro VST3 Cache"
    cache = _scan_file(cache_dir / "vst3plugins.xml")
    blocklist = _scan_file(cache_dir / "vst3blocklist.xml", optional=True)
    blocked_paths = set() if blocklist is None else {_module_key(row.text or "") for row in blocklist.iter("path")}
    blocked_classes = set() if blocklist is None else {(row.text or "").strip().upper() for row in blocklist.iter("cid")}
    classes = defaultdict(dict)
    for plugin in cache.findall("plugin"):
        module = plugin.findtext("path", "").strip()
        if not module or not Path(module).is_absolute():
            continue
        module_key = _module_key(module)
        for item in plugin.findall("class"):
            cid = item.findtext("cid", "").strip().upper()
            if item.findtext("category") != "Audio Module Class" or not _CID.fullmatch(cid) or cid == "0" * 32:
                continue
            categories = set(item.findtext("subCategories", "").split("|"))
            instrument = "Instrument" in categories
            matches_kind = instrument if kind == "instrument" else "Fx" in categories and not instrument
            name = item.findtext("name", "").strip()
            vendor = (item.findtext("vendor") or plugin.findtext("vendor", "")).strip()
            variants = classes[cid].setdefault(module_key, set())
            variants.add((module, name, vendor, matches_kind))
    entries = []
    for cid, modules in classes.items():
        variants = [row for rows in modules.values() for row in rows]
        eligible = (blocklist is not None and len(modules) == 1 and all(row[3] for row in variants)
                    and cid not in blocked_classes and next(iter(modules)) not in blocked_paths)
        for rows in modules.values():
            labels = sorted(row for row in rows if row[3] and row[1])
            if not labels:
                continue
            _, name, vendor, _ = labels[0]
            entries.append(CatalogEffect(name=name, vendor=vendor, class_id=cid,
                                        load_candidate=eligible and any(Path(row[0]).exists() for row in labels)))
    if kind == "effect":
        known = {row["class_id"] for row in entries} | set(classes)
        refused = STRIP_MODULE_CIDS | _INSERT_REFUSED
        entries = [row for row in entries if row["class_id"] not in refused]
        for name, cid in _builtin_effects(cache_dir.parent / "VstPlugInfoV4.xml"):
            if cid not in known and cid not in refused:
                known.add(cid)
                vendor = VST2_LIST_VENDOR if cid.startswith(_VST2_WRAPPED_PREFIX) else BUILTIN_VENDOR
                entries.append(CatalogEffect(name=name, vendor=vendor, class_id=cid,
                                            load_candidate=blocklist is not None and cid not in blocked_classes))
    entries.sort(key=lambda row: (row["name"].casefold(), row["vendor"].casefold(), row["class_id"]))
    return entries, blocklist is not None


BUILTIN_VENDOR = "Steinberg (Cubase built-in)"
VST2_LIST_VENDOR = "VST 2 plug-in (from Cubase's plug-in list)"
_VST2_WRAPPED_PREFIX = "ABCDEF019182FAEB"   # Cubase's class-id prefix for VST 2 plug-ins (e.g. A.O.M. Cyclic Panner)
_BUILTIN_FLAGS = 11   # VstPlugInfoV4 flags of Cubase's own audio effects (third-party VST2 rows: 9, instruments: 13)

# Live d53b (Cubase 15, build 53; all 53 flags-11 ids loaded into an audio track's Insert slot 0): Cubase's own
# plug-in registry refuses these in an Insert slot (slot_compatible_registered_CID_required, nothing written). They
# are the Channel Strip modules (edit them with channel_strip_edit) and the Standard Panner; VstPlugInfoV4 lists
# them exactly like insert effects (same flags and busses), so they are named here. The insert versions of the same
# processors load: Compressor, VintageCompressor E0E5..., Tube Compressor 80BD..., StudioEQ, Limiter.
STRIP_MODULE_CIDS = frozenset({
    "12597CCB1D564942AEE0817D1223C384",  # Tape Saturation
    "0F8B309075D044C0846CF8C4F703DB14",  # Magneto II
    "59131618D1BA4F12BE0DC717C765F214",  # Tube Saturation
    "E022B5972163463CBA2036708D5AF5A5",  # Standard Compressor
    "464DF4539C164C03869900DF86BD887F",  # DeEsser
    "051F2973F3B0488895948E8F6D51461D",  # EnvelopeShaper
    "C3B0615A2A444991B423673DEE2379A7",  # Noise Gate
    "76005C045DD848B993D3F39249C470C9",  # Standard Limiter
    "C7357C68564844EE8DF77B6E303819E1",  # Brickwall Limiter
    "D5376CF1351C4E45B3170016D89E4D70",  # Maximizer
    "2CA7A4D872A14FDD99B4932F2FD98854",  # VintageCompressor (strip module)
    "7186B3CC877647BAADD5EAC0785001DF",  # Tube Compressor (strip module)
    "297BA567D83144E1AE921DEF07B41156",  # EQ (Channel Strip EQ)
    "44E1149EDB3E4387BDD827FEA3A39EE7",  # Standard Panner
})
_INSERT_REFUSED: set[str] = set()   # ids Cubase refused for an Insert slot in this process (same native answer)


def note_insert_refused(class_id: str) -> None:
    """Cubase refused this class id for an Insert slot (slot_compatible_registered_CID_required): stop listing it."""
    if isinstance(class_id, str) and _CID.fullmatch(class_id.upper()):
        _INSERT_REFUSED.add(class_id.upper())


def _builtin_effects(path: Path) -> list[tuple[str, str]]:
    """Blind d5 (52.1, 'RoomWorks'): Cubase's built-in effects (RoomWorks, StudioEQ, Compressor, ...) are not in the
    VST3 scan cache; Cubase lists them in VstPlugInfoV4.xml. Live d52: RoomWorks loads by this class id through
    insert_plugin (verified, retained). [(name, class_id)] of audio effects (>= 1 input bus, built-in flags)."""
    try:
        root = ElementTree.parse(path).getroot()
    except (OSError, ElementTree.ParseError):
        return []
    out = []
    for obj in root.iter("obj"):
        if obj.get("class") != "VstPlugInfo":
            continue
        vals = {c.get("name"): c.get("value") for c in obj if c.get("name")}
        cid, name = (vals.get("uid") or "").strip().upper(), (vals.get("name") or "").strip()
        try:
            inputs, flags = int(vals.get("Number of Input Busses") or 0), int(vals.get("Flags") or 0)
        except ValueError:
            continue
        if name and _CID.fullmatch(cid) and cid != "0" * 32 and inputs >= 1 and flags == _BUILTIN_FLAGS:
            out.append((name, cid))
    return out


def _module_key(path: str) -> str:
    return path.replace("\\", "/").rstrip("/").casefold()


def search_plugin_catalog(query: str = "", offset: int = 0, limit: int = 32, *, cache_dir: Path | None = None) -> PluginCatalog:
    if type(query) is not str or len(query) > 128 or not _integer(offset, 0, 100000) or not _integer(limit, 1, 200):
        raise ValueError("Use a search string of up to 128 characters and a page size from 1 to 200.")
    effects, blocklist = _scan_cache(cache_dir)
    needle = query.casefold().strip()
    matches = [row for row in effects if needle in f"{row['name']} {row['vendor']} {row['class_id']}".casefold()]
    return PluginCatalog(source="cubase_vst3_scan_cache", blocklist_available=blocklist,
                         total_matches=len(matches), next_offset=offset + limit if offset + limit < len(matches) else None,
                         effects=matches[offset:offset + limit])


def insert_plugin(session: MailboxSession, project: Project, channel_id: str, slot_index: int,
                  class_id: str, checkpoint: Callable[[], None] | None = None, *,
                  cache_dir: Path | None = None) -> PluginInsertResult:
    native, serial = _channel_address(project, channel_id)
    cid = class_id.upper() if isinstance(class_id, str) else ""
    if not _CID.fullmatch(cid) or cid == "0" * 32 or not _integer(slot_index, 0, _INSERT_SLOTS - 1):
        raise ValueError("Choose a VST3 effect class_id and an insert slot index from 0 to 15.")
    effects, _ = _scan_cache(cache_dir)
    if not any(row["class_id"] == cid and row["load_candidate"] for row in effects):
        raise ValueError("Choose an unblocked, unambiguous VST3 effect from search_plugin_catalog.")
    if channel_id not in {row["id"] for row in read_mixer_state(session, project)["channels"]}:
        raise BridgeError("The mixer channel is stale. Refresh mixer_state.")
    selectors = _slot_selectors(session, serial, (slot_index,))
    if slot_index not in selectors or selectors[slot_index]["raw"] != 0:
        raise BridgeError("Choose an observed empty insert slot from read_insert_slots.")
    result = PluginInsertResult(channel_id=channel_id, slot_index=slot_index, class_id=cid,
                                status="incomplete", outcome="not_submitted")
    try:
        original = session.call(f"insert_plugin:{native}:{slot_index}:{cid}", writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result["error"] = str(exc)
        if exc.request_id is not None:
            result["insert_request_id"] = str(exc.request_id)
        if exc.outcome == "unknown":
            result["outcome"] = "unknown"
        return result
    result["insert_request_id"] = str(original["id"])
    receipt = original.get("receipt")
    match = _RECEIPT.fullmatch(receipt) if isinstance(receipt, str) else None
    qualified = match is not None and match[1] == native.split("-", 1)[0] and int(match[2]) <= 0xffff_ffff_ffff_ffff
    if qualified:
        result["receipt"] = receipt
    if original.get("ok") is not True or original.get("changed") is not True or not qualified:
        reason = original.get("error")
        refused = (original.get("executed") is False or receipt is None and original.get("changed") is False
                   and isinstance(reason, str) and reason in _INSERT_PREFLIGHT_FAILURES)
        result["outcome"] = "not_submitted" if refused else "unknown"
        result["error"] = "Cubase did not confirm the requested VST3 insert. Read the current slot before continuing."
        return result

    result["outcome"] = "applied_pending"
    try:
        kept = session.call(f"retain_tool_plugin:{receipt}:{project.wire}", writes=True)
    except BridgeError as exc:
        result["error"] = "Cubase loaded the VST3 effect. Its finalization is unconfirmed."
        if exc.request_id is not None:
            result["retain_request_id"] = str(exc.request_id)
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("original_receipt") == receipt and kept.get("slot_index") == slot_index:
        if type(kept.get("receipt_released")) is bool:
            result["receipt_released"] = kept["receipt_released"]
    if (kept.get("ok") is not True or kept.get("original_receipt") != receipt or kept.get("slot_index") != slot_index
            or kept.get("receipt_released") is not True or kept.get("same_instance_present") is not True
            or kept.get("plugin_changed") is not False or kept.get("plugin_removed") is not False
            or kept.get("native_submit_called") is not False or kept.get("native_undo_called") is not False):
        result["error"] = "Cubase loaded the VST3 effect. Its finalization is unconfirmed."
        return result
    result.update(status="applied", outcome="retained")
    return result
