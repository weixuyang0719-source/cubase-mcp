"""Read and fill the current mixer channel's primary VST instrument slot."""

from collections.abc import Callable
from pathlib import Path
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from . import batch_scope
from .mailbox import BridgeError, MailboxSession
from .mixer import MixerChannel, read_mixer_state
from .plugins import _CID, _RECEIPT, _channel_address, _integer, _page_wire, _parameter_page, _scan_cache

if TYPE_CHECKING:
    from .host import Project


_EMPTY_CID = "0" * 32
_SLOT_SUFFIX = ".instrument"
_PREFLIGHT_ERRORS = {
    "invalid_instrument_request", "stale_session_track_id", "no_current_project_identity",
    "track_no_longer_present", "channel_identity_unavailable", "instrument_slot_key_absent",
    "unsupported_instrument_slot_parameter", "plugin_selection_service_unavailable",
    "require_empty_instrument_slot", "instrument_receipt_capacity_reached", "instrument_journal_unavailable",
    "instrument_journal_commit_failed", "project_or_channel_changed",
}


class CatalogInstrument(TypedDict):
    name: str
    vendor: str
    class_id: str
    load_candidate: bool


class InstrumentCatalog(TypedDict):
    source: Literal["cubase_vst3_scan_cache"]
    blocklist_available: bool
    total_matches: int
    next_offset: int | None
    instruments: list[CatalogInstrument]


class InstrumentSlot(TypedDict):
    slot_id: str
    channel_id: str
    channel_name: str | None
    state: Literal["empty", "loaded", "unknown"]
    class_id: str | None
    name: str | None
    plugin_id: NotRequired[str]
    parameter_read_error: NotRequired[str]
    slot_power_on: NotRequired[bool | None]


class InstrumentSlots(TypedDict):
    project_id: str
    complete: bool
    slots: list[InstrumentSlot]


class InstrumentLoadResult(TypedDict):
    slot_id: str
    channel_id: str
    class_id: str
    status: Literal["applied", "incomplete"]
    outcome: Literal["not_submitted", "not_loaded", "restored", "unknown", "applied_pending", "retained"]
    instrument: NotRequired[InstrumentSlot]
    receipt: NotRequired[str]
    load_request_id: NotRequired[str]
    retain_request_id: NotRequired[str]
    receipt_released: NotRequired[bool]
    same_CID_replacement_detectable: NotRequired[Literal[False]]
    error: NotRequired[str]


def search_instrument_catalog(query: str = "", offset: int = 0, limit: int = 32, *,
                              cache_dir: Path | None = None) -> InstrumentCatalog:
    if type(query) is not str or len(query) > 128 or not _integer(offset, 0, 100000) or not _integer(limit, 1, 200):
        raise ValueError("Use a search string of up to 128 characters and a page size from 1 to 200.")
    entries, blocklist = _scan_cache(cache_dir, kind="instrument")
    needle = query.casefold().strip()
    matches = [row for row in entries if needle in f"{row['name']} {row['vendor']} {row['class_id']}".casefold()]
    end = offset + limit
    return InstrumentCatalog(source="cubase_vst3_scan_cache", blocklist_available=blocklist,
                             total_matches=len(matches), next_offset=end if end < len(matches) else None,
                             instruments=[CatalogInstrument(**row) for row in matches[offset:end]])


def _raw_value(value: object) -> bool:
    return type(value) in (int, float) and -3.40282347e38 <= value <= 3.40282347e38


def _slot(channel: MixerChannel, row: dict) -> InstrumentSlot:
    result = InstrumentSlot(slot_id=channel["id"] + _SLOT_SUFFIX, channel_id=channel["id"],
                            channel_name=channel["name"], state="unknown", class_id=None, name=None)
    raw, cid, selection = row.get("current_raw"), row.get("current_uid"), row.get("selection_result")
    if (row.get("kind") != "Synth" or row.get("instrument_key") != "effectType"
            or row.get("key_resolved") is not True or row.get("parameter_class_is_the_selection_class") is not True
            or row.get("selection_service_available") is not True or row.get("current_raw_finite") is not True
            or not _raw_value(raw) or not isinstance(cid, str) or not _CID.fullmatch(cid)):
        return result
    if row.get("slot_is_empty") is True and cid == _EMPTY_CID and raw == 0:
        # The host can return a nonzero selection result for a genuinely empty slot.
        result["state"] = "empty"
    elif (row.get("slot_is_empty") is False and type(selection) is int and selection == 0
          and cid != _EMPTY_CID and raw != 0):
        result.update(state="loaded", class_id=cid)
        if row.get("current_display_whole") is True and isinstance(row.get("current_display"), str):
            result["name"] = row["current_display"]
    return result


def _instrument_rows(frame: dict, project: "Project", native: str | None) -> tuple[list[dict], int, int]:
    rows, reported, total = frame.get("channels"), frame.get("channels_reported"), frame.get("channels_total")
    if (frame.get("ok") is not True or frame.get("pid") != project.pid or frame.get("thread") != project.thread
            or frame.get("read_only") is not True or frame.get("commands_executed") is not False
            or frame.get("slot_index", False) is not None or frame.get("report_cap", False) is not None
            or not isinstance(rows, list) or any(not isinstance(row, dict) for row in rows)
            or type(reported) is not int or type(total) is not int or not len(rows) == reported <= total
            or native is not None and (reported != 1 or rows[0].get("track_id") != native)):
        raise BridgeError("Cubase could not verify the primary instrument slot snapshot.")
    return rows, reported, total


@batch_scope.fresh_reads()
def read_instrument_slots(session: MailboxSession, project: "Project",
                          channel_id: str | None = None, *, read_windows: Callable | None = None,
                          initial_mixer: dict | None = None, mixer_reader: Callable | None = None,
                          include_power: bool = False) -> InstrumentSlots:
    native, serial = _channel_address(project, channel_id) if channel_id is not None else (None, None)
    reader = mixer_reader or read_mixer_state
    before = initial_mixer if initial_mixer is not None else reader(session, project)
    candidates = {row["id"]: row for row in before["channels"] if row["role"] == "Synth"}
    if channel_id is not None and channel_id not in candidates:
        raise BridgeError("Choose a current Instrument mixer channel from mixer_state.")

    command = "inspect_instrument_load" if serial is None else f"inspect_instrument_load:{serial}"
    frame = session.call(command)
    rows, reported, total = _instrument_rows(frame, project, native)

    after = reader(session, project)
    channels = {row["id"]: row for row in after["channels"] if row["role"] == "Synth"}
    if channel_id is not None:
        if channel_id not in channels:
            raise BridgeError("The Instrument mixer channel changed during the slot read.")
        channels = {channel_id: channels[channel_id]}

    by_id = {}
    for row in rows:
        track_id = row.get("track_id")
        if not isinstance(track_id, str):
            continue
        key = f"{project.id}.{track_id}"
        # Duplicated or ill-formed rows cannot establish the current value.
        observed_serial = row.get("serial")
        by_id[key] = (row if key not in by_id and _integer(observed_serial, 1, 0xffff_ffff)
                      and track_id.partition("-")[2] == str(observed_serial) else {})
    slots = [_slot(channel, by_id.get(key, {}) if key in candidates else {}) for key, channel in channels.items()]
    # Inventory every occupied instrument through the same identity parser.
    # The facade supplies short, single-use read packets on capable bridges.
    loaded = [(slot, _channel_address(project, slot["channel_id"])[0])
              for slot in slots if slot["state"] == "loaded"]

    def identity_wire(item):
        return [_page_wire(item[1], 0, 0, 1, "Instrument")]

    groups = (read_windows(session, project, loaded, identity_wire)
              if read_windows is not None and len(loaded) > 1 else [(session, loaded)])
    for view, group in groups:
        for slot, channel_wire in group:
            try:
                verified_page, identity = _parameter_page(view, project, channel_wire, 0, 0, 1, section="Instrument")
            except BridgeError as exc:
                slot["parameter_read_error"] = str(exc)
                continue
            # The optional switch belongs to the same qualified identity page.
            # It is a point-in-time channel control, not a claim of DSP output.
            if include_power and type(verified_page.get("instrument_slot_power_on")) is bool:
                slot["slot_power_on"] = verified_page["instrument_slot_power_on"]
            slot["plugin_id"] = (
                f"{slot['slot_id']}.0.{identity['node_identity_token']}.{identity['controller_identity_token']}"
            )
    complete = channel_id is not None or (before["complete"] and after["complete"]
                                         and reported == before["total_channels"] == after["total_channels"] == total
                                         and candidates.keys() == channels.keys())
    return InstrumentSlots(project_id=project.id,
                           complete=complete and all(slot["state"] != "unknown" for slot in slots), slots=slots)


def _load_receipt(reply: dict, native: str, serial: int, cid: str) -> str | None:
    receipt = reply.get("receipt")
    match = _RECEIPT.fullmatch(receipt) if isinstance(receipt, str) else None
    if (match is not None and match[1] == native.partition("-")[0] and int(match[2]) <= 0xffff_ffff_ffff_ffff
            and _integer(reply.get("channel_serial"), serial, serial) and reply.get("requested_cid") == cid
            and reply.get("slot") == "instrument" and reply.get("instrument_key") == "effectType"
            and reply.get("slot_index", False) is None and reply.get("undo_kind") == "tool_compensating_clear"):
        return receipt
    return None


def load_instrument(session: MailboxSession, project: "Project", slot_id: str, class_id: str,
                    checkpoint: Callable[[], None] | None = None, *,
                    cache_dir: Path | None = None) -> InstrumentLoadResult:
    if not isinstance(slot_id, str) or not slot_id.endswith(_SLOT_SUFFIX):
        raise ValueError("Choose a primary instrument slot_id from read_instrument_slots.")
    channel_id = slot_id.removesuffix(_SLOT_SUFFIX)
    native, serial = _channel_address(project, channel_id)
    cid = class_id.upper() if isinstance(class_id, str) else ""
    if not _CID.fullmatch(cid) or cid == _EMPTY_CID:
        raise ValueError("Choose a VST3 instrument class_id from search_instrument_catalog.")
    catalog, _ = _scan_cache(cache_dir, kind="instrument")
    if not any(row["class_id"] == cid and row["load_candidate"] for row in catalog):
        raise ValueError("Choose a load_candidate instrument from search_instrument_catalog.")
    before = read_instrument_slots(session, project, channel_id)["slots"][0]
    if before["state"] != "empty":
        raise BridgeError("Choose a verified empty primary instrument slot from read_instrument_slots.")

    result = InstrumentLoadResult(slot_id=slot_id, channel_id=channel_id, class_id=cid,
                                  status="incomplete", outcome="not_submitted")
    try:
        reply = session.call(f"load_instrument:{native}:{cid}", writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result["error"] = str(exc)
        if exc.request_id is not None:
            result["load_request_id"] = str(exc.request_id)
        if exc.outcome == "unknown":
            result["outcome"] = "unknown"
        return result

    result["load_request_id"] = str(reply["id"])
    receipt = _load_receipt(reply, native, serial, cid)
    if receipt is not None:
        result["receipt"] = receipt
    reason = reply.get("error")
    refused = (isinstance(reason, str) and reason in _PREFLIGHT_ERRORS
               or (reply.get("write_attempted") is False and reply.get("mutation_submitted") is False
                   and reply.get("refusal_stage") == "not_submitted"))
    if (reply.get("ok") is False and reply.get("receipt") is None
            and reply.get("changed") is not True and refused):
        result["error"] = f"Cubase refused the load before changing the instrument slot ({reason})."
        return result

    result.update(outcome="unknown", error="The instrument load is unconfirmed. Read the current slot before continuing.")
    from ..adapters import load_progress
    from .mailbox import ModalDialogUp
    try:
        current = load_progress.read_metadata(session, read_instrument_slots, project, channel_id)["slots"][0]
    except ModalDialogUp as exc:
        return load_progress.blocked(result, exc, verified=False)
    except BridgeError:
        return result
    result["instrument"] = current
    if (current["state"] == "empty" and reply.get("ok") is False and reply.get("changed") is False
            and reply.get("receipt") is None):
        if reply.get("rolled_back") is True:
            result.update(outcome="restored", error="Cubase restored the empty instrument slot after its load failed.")
        elif reason == "instrument_load_verified_nothing_loaded" and reply.get("rolled_back") is False:
            result.update(outcome="not_loaded", error="Cubase reported a failed load. The instrument slot is empty.")
        return result

    raw_after = reply.get("raw_after")
    if (receipt is None or current["class_id"] != cid or reply.get("changed") is not True
            or not _integer(reply.get("get_result"), 0, 0) or reply.get("service_matches") is not True
            or reply.get("display_changed") is not True or reply.get("raw_changed") is not True
            or not _raw_value(reply.get("raw_before")) or reply["raw_before"] != 0
            or not _raw_value(raw_after) or raw_after == 0):
        return result
    result.update(outcome="applied_pending",
                  error="Cubase read back the requested instrument. Finalization is unconfirmed. Refresh the slot.")
    if reply.get("ok") is not True:
        return result

    try:
        kept = session.call(f"retain_tool_plugin:{receipt}:{project.wire}:location=instrument", writes=True)
    except BridgeError as exc:
        if exc.request_id is not None:
            result["retain_request_id"] = str(exc.request_id)
        return result
    result["retain_request_id"] = str(kept["id"])
    if (kept.get("original_receipt") != receipt or kept.get("location") != "instrument"
            or kept.get("receipt_namespace") != "instrument_load_retained_receipt"):
        return result
    if type(kept.get("receipt_released")) is bool:
        result["receipt_released"] = kept["receipt_released"]
    if kept.get("same_CID_replacement_detectable") is False:
        result["same_CID_replacement_detectable"] = False
    if (kept.get("ok") is not True or kept.get("receipt_released") is not True
            or kept.get("same_channel_CID_present") is not True or kept.get("result_unknown") is not False
            or kept.get("original_load_instance_identity_verified") is not False
            or kept.get("same_CID_replacement_detectable") is not False
            or kept.get("plugin_changed") is not False or kept.get("plugin_removed") is not False
            or kept.get("native_submit_called") is not False or kept.get("native_undo_called") is not False):
        return result

    result.update(status="applied", outcome="retained")
    del result["error"]
    return result
