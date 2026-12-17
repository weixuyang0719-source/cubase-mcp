"""Background-safe MIDI Track output routing (VST Instruments & MME) and Instrument Track .vstpreset loading."""

from __future__ import annotations

from collections.abc import Callable
from hashlib import sha256
from pathlib import Path
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict
import uuid

from ..core.mailbox import BridgeError, MailboxSession, ModalDialogUp
from ..core.prewrite_refusals import PreWriteRefusal
from .preset_comparison import unchanged_component_evidence, serum_after_refresh

if TYPE_CHECKING:
    from ..core.host import Project

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")


def _utf16be_hex(path_text: str) -> str:
    """Encode a Windows absolute path as 4-lowercase-hex-digits per UTF-16BE code unit (instrument-preset-state-operation.inc)."""
    if not re.match(r"^[A-Za-z]:[\\/]", path_text):
        raise ValueError(f"Path must be an absolute Windows drive path (e.g. C:\\...): {path_text!r}")
    return path_text.encode("utf-16-be").hex()


class MidiRoutingReadResult(TypedDict):
    track_id: str
    mode: Literal["vst_instrument", "mme"]
    snapshot_token: str
    current_destinations: list[dict]
    available_destinations: list[dict]
    catalog_complete: bool
    MME_owner_source: NotRequired[str]
    non_MME_current_output_count: NotRequired[int]
    insert_effect_catalog_qualified: NotRequired[bool]


class MidiRoutingSetResult(TypedDict):
    track_id: str
    mode: Literal["vst_instrument", "mme"]
    status: Literal["applied", "no_change", "incomplete"]
    request_id: NotRequired[str | None]
    after_destinations: NotRequired[list[dict]]
    error: NotRequired[str]
    result_unknown: NotRequired[bool]
    pending_batch: NotRequired[dict]


class InstrumentPresetResult(TypedDict):
    track_id: str
    preset_path: str
    status: Literal["applied", "incomplete"]
    receipt_id: NotRequired[int]
    receipt_pending: NotRequired[bool]
    result_unknown: NotRequired[bool]
    automatic_retry_allowed: NotRequired[bool]
    host_dirty_accepted: NotRequired[bool]
    post_notification: NotRequired[dict]
    request_id: NotRequired[str | None]
    settle_request_id: NotRequired[str | None]
    inspect_request_id: NotRequired[str]
    verification: NotRequired[dict]
    error: NotRequired[str]
    instrument_left_changed: NotRequired[bool]
    receipt_released: NotRequired[str]
    match_basis: NotRequired[str]
    plugin_state: NotRequired[dict]


def _routing_connections(snapshot: object) -> list[dict] | None:
    if not isinstance(snapshot, dict):
        return None
    routing = snapshot.get("current_output_routing")
    if isinstance(routing, dict):
        if routing.get("complete") is False:
            return None
        routing = routing.get("connections")
    if isinstance(routing, list) and all(isinstance(connection, dict) for connection in routing):
        return routing
    return None


def midi_insert_labels(session: MailboxSession, project: Project, effects: list[dict]) -> dict | None:
    """Find names for live MIDI input instances without paging every occupied effect on every channel.

    channel_device_ref is not a mixer serial. Keep the same bracketed mixer and verified plug-in IDs
    as read_insert_slots. Only slot numbers actually present in the native port list can match.
    """
    from ..core import plugins
    from ..core.mixer import read_mixer_state
    from .removal_reads import enabled, windows

    if not project.supports("read_batch") or not enabled(session):
        return None
    indices = [row.get("insert_slot_index") for row in effects]
    if not all(type(index) is int and 0 <= index < plugins._INSERT_SLOTS for index in indices):
        return None
    indexes = tuple(sorted(set(indices)))
    opening = read_mixer_state(session, project)
    channels = opening["channels"]

    def selectors(ch):
        _, serial = plugins._channel_address(project, ch["id"])
        return [plugins._selectors_wire(serial, indexes)]

    occupied = []
    for view, chunk in windows(session, project, channels, selectors):
        for ch in chunk:
            native, serial = plugins._channel_address(project, ch["id"])
            for index, row in plugins._slot_selectors(view, serial, indexes).items():
                name = row.get("display")
                if row["raw"] != 0 and isinstance(name, str) and name.strip():
                    occupied.append((ch, native, index, name.strip()))

    records = {}
    for view, chunk in windows(session, project, occupied, lambda item: [plugins._page_wire(item[1], item[2], 0, 1)]):
        for ch, native, index, name in chunk:
            try:
                _, context = plugins._parameter_page(view, project, native, index, 0, 1)
            except BridgeError:
                continue  # as in read_insert_slots, without a verified identity the name is unavailable
            channel_id = ch["id"]
            plugin_id = (f"{channel_id}.insert.{index}.{context['node_identity_token']}."
                         f"{context['controller_identity_token']}")
            record = records.setdefault(channel_id, {"channel_id": channel_id, "channel_name": ch["name"], "slots": []})
            record["slots"].append({"slot_index": index, "name": name, "plugin_id": plugin_id})
    closing = read_mixer_state(session, project)
    if {ch["id"] for ch in channels} != {ch["id"] for ch in closing["channels"]}:
        raise BridgeError("The mixer channels changed during the MIDI insert inventory.")
    return {"channels": list(records.values())}


def read_midi_output_routing(
    session: MailboxSession,
    project: Project,
    track_ref: str,
    *,
    mode: Literal["vst_instrument", "mme"] = "vst_instrument",
) -> MidiRoutingReadResult:
    """Read current and available output destinations (Project VST Instruments or MME ports) for a MIDI track."""
    if not _HANDLE.fullmatch(track_ref):
        raise ValueError(f"Invalid MIDI track ref: {track_ref!r}.")
    op = "vst_instrument_output_routing" if mode == "vst_instrument" else "midi_output_routing"
    reply = session.call(f"{op}:{project.wire}:track_ref={track_ref}")
    if (reply.get("ok") is not True or reply.get("two_full_snapshots_equal") is not True
            or reply.get("track_ref", track_ref) != track_ref):
        raise BridgeError(
            reply.get("error") or f"Cubase could not read {mode} output routing for this MIDI track.",
            request_id=reply.get("id"),
        )
    token = reply.get("snapshot_token")
    if not isinstance(token, str) or not token:
        raise BridgeError("Cubase did not return a valid routing snapshot token.", request_id=reply.get("id"))
    current = _routing_connections(reply)
    if current is None:
        raise BridgeError("Cubase did not return readable MIDI output connections.", request_id=reply.get("id"))
    result = MidiRoutingReadResult(
        track_id=f"{project.id}.{track_ref}",
        mode=mode,
        snapshot_token=token,
        current_destinations=current,
        available_destinations=reply.get("destinations") or [],
        catalog_complete=bool(reply.get("catalog_complete")),
    )
    # Build 88320ebe+ reports where the MME catalog owner came from and how many current
    # outputs are not MME sockets (e.g. a VST instrument input), so callers can tell why an
    # MME read lists a non-MME current destination.
    if isinstance(reply.get("MME_owner_source"), str):
        result["MME_owner_source"] = reply["MME_owner_source"]
    if type(reply.get("non_MME_current_output_count")) is int:
        result["non_MME_current_output_count"] = reply["non_MME_current_output_count"]
    if isinstance(reply.get("insert_effect_catalog_qualified"), bool):
        result["insert_effect_catalog_qualified"] = reply["insert_effect_catalog_qualified"]
    return result


def set_midi_output_routing(
    session: MailboxSession,
    project: Project,
    track_ref: str,
    destination_refs: list[str],
    *,
    mode: Literal["vst_instrument", "mme"] = "vst_instrument",
    checkpoint: Callable[[], None] | None = None,
    snapshot: MidiRoutingReadResult | None = None,
) -> MidiRoutingSetResult:
    """Assign output destinations (or empty list for 'none') on a MIDI track via CAS snapshot. The count is not capped
    here: the bridge answers for itself (pass 3, owner rule)."""
    for ref in destination_refs:
        if not _HANDLE.fullmatch(ref):
            raise ValueError(f"Invalid destination ref: {ref!r}.")
    snap = snapshot if snapshot is not None else read_midi_output_routing(session, project, track_ref, mode=mode)
    op = "vst_instrument_output_routing" if mode == "vst_instrument" else "midi_output_routing"
    dest_wire = ",".join(destination_refs) if destination_refs else "none"
    wire = f"{op}:{project.wire}:track_ref={track_ref}:snapshot={snap['snapshot_token']}:destinations={dest_wire}"
    result: MidiRoutingSetResult = {"track_id": f"{project.id}.{track_ref}", "mode": mode, "status": "incomplete"}
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        if exc.outcome == "unknown":
            result["result_unknown"] = True
        if exc.pending_batch is not None:
            result["pending_batch"] = exc.pending_batch
        return result
    result["request_id"] = str(reply["id"])
    if reply.get("ok") is True and reply.get("noop") is True:
        result.update(status="no_change", after_destinations=snap["current_destinations"])
        return result
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        result["error"] = reply.get("error") or "Cubase did not verify the MIDI output routing change."
        return result
    after_dests = _routing_connections(reply.get("after_snapshot"))
    if after_dests is None:
        result["error"] = "Cubase reported the MIDI routing change but returned no readable output connections. Read the current routing before retrying."
        return result
    result.update(status="applied", after_destinations=after_dests)
    return result


def _track_io_state(project: Project, track_ref: str, reply: dict) -> dict:
    return {
        "track_id": f"{project.id}.{track_ref}",
        "midi_input": reply.get("MIDI_input_routing"),
        "midi_output": reply.get("MIDI_output_routing"),
        "output_channel": reply.get("output_channel"),
        "available_input_ports": reply.get("available_input_ports") or [],
    }


def read_midi_track_io(session: MailboxSession, project: Project, track_ref: str) -> dict:
    reply = session.call(f"inspect_midi_track_io:{project.wire}:track_ref={track_ref}", defer=False)
    if reply.get("ok") is not True or reply.get("track_ref") != track_ref:
        raise BridgeError(reply.get("error") or "Cubase did not return the MIDI track I/O.",
                          request_id=reply.get("id"))
    return _track_io_state(project, track_ref, reply)


def set_midi_track_io(
    session: MailboxSession, project: Project, track_ref: str, *, input_port: str | None,
    output_channel: int | str | None, checkpoint: Callable[[], None] | None = None,
) -> dict:
    port = input_port if input_port is not None else "keep"
    channel = str(output_channel).lower() if output_channel is not None else "keep"
    reply = session.call(f"set_midi_track_io:{project.wire}:track_ref={track_ref}:input={port}:channel={channel}",
                         writes=True, checkpoint=checkpoint)
    result = _track_io_state(project, track_ref, reply)
    result["request_id"] = str(reply["id"]) if reply.get("id") is not None else None
    if reply.get("ok") is True and reply.get("effect_verified") is True and reply.get("track_ref") == track_ref:
        result["status"] = "no_change" if reply.get("noop") is True else "applied"
    else:
        result.update(status="incomplete", error=reply.get("error") or "Cubase did not verify the MIDI track I/O edit.")
    return result


def _release_unsubmitted_capture(session, project, track_ref, cap, result):
    """Release only the original untouched capture, without a second cancellation checkpoint."""
    receipt = cap["receipt_id"]
    tail = f"{project.wire}:track_ref={track_ref}:receipt={receipt}:path_hex=-:file_sha256=-:archive_hex=-"
    recovery = result["verification"]["recovery"] = {}
    try:
        # The native untouched fast path only checks the serial. Serials restart
        # at 1. Inspect through the same session first to check the original
        # process, project and instrument. Transition 0 must still be the only
        # archive entry. The plug-in itself may have moved since capture.
        seen = session.call(f"instrument_preset_state:action=inspect:{tail}:keep=0", writes=False)
        recovery["inspect_request_id"] = str(seen.get("id"))
        if (seen.get("ok") is not True or seen.get("receipt_id") != receipt
                or seen.get("receipt_pending") is not True or seen.get("phase") != 0
                or seen.get("archive_transition_count") != 1 or seen.get("expected_state_known") is not True
                or any(seen.get(key) != cap[key] for key in (
                    "processor_FUID_ASCII", "original_component_sha256", "original_controller_sha256") if key in cap)):
            recovery["error"] = seen.get("error") or "Could not verify this untouched capture."
            return
        settled = session.call(f"instrument_preset_state:action=settle:{tail}:keep=1", writes=True)
        result["settle_request_id"] = str(settled.get("id"))
        released = (settled.get("ok") is True and settled.get("receipt_settled") is True
                    and settled.get("settled_receipt_id") == receipt and settled.get("released_untouched") is True
                    and settled.get("receipt_pending") is False)
        recovery["receipt_settled"] = released
        if released:
            result.update(receipt_pending=False, receipt_released="released untouched capture")
        else:
            recovery["error"] = settled.get("error") or "Untouched capture release unconfirmed."
    except (BridgeError, ModalDialogUp, PreWriteRefusal) as exc:
        recovery["error"] = str(exc)


def load_instrument_preset(
    session: MailboxSession,
    project: Project,
    track_ref: str,
    preset_path: Path,
    archive_root: Path,
    *,
    checkpoint: Callable[[], None] | None = None,
    expected_state: dict | None = None,
    from_capture: Callable | None = None,
) -> InstrumentPresetResult:
    """Load a .vstpreset file onto an Instrument Track (capture -> apply_dirty -> settle keep=1)."""
    if not _HANDLE.fullmatch(track_ref):
        raise ValueError(f"Invalid Instrument track ref: {track_ref!r}.")
    resolved = preset_path.resolve()
    if from_capture is None:
        if not resolved.is_file() or resolved.suffix.lower() != ".vstpreset":
            raise ValueError(f"Preset path must be an existing .vstpreset file: {resolved}")
        file_digest = sha256(resolved.read_bytes()).hexdigest()
    elif resolved.exists() or resolved.suffix.lower() != ".vstpreset":
        raise ValueError("A capture edit needs a new private preset path.")

    # Use a fresh subdirectory per call so DurableArchive's exclusive 'wbx' never collides across restarts!
    run_archive = (archive_root / f"preset-{uuid.uuid4().hex[:12]}").resolve()
    run_archive.mkdir(parents=True, exist_ok=True)
    archive_hex = _utf16be_hex(str(run_archive))
    path_hex = _utf16be_hex(str(resolved))

    result: InstrumentPresetResult = {
        "track_id": f"{project.id}.{track_ref}",
        "preset_path": str(resolved),
        "status": "incomplete",
    }

    kontakt_edit = bool(expected_state and expected_state.get("kontakt_plugin_id"))

    def blocked(stage, exc):
        # A modal refused this request only. Retain prior work and its receipt.
        result.update(status="incomplete", busy=True, reason="modal_dialog_open",
                      dialog=exc.dialogs, failed_stage=stage, automatic_retry_allowed=False,
                      blocked_request_id=str(exc.request_id), error=str(exc))
        if stage in ("apply_dirty", "identity"):
            result.update(outcome="not_submitted", written=False)
        return result

    def settled_ok(row):
        return (row.get("ok") is True and row.get("receipt_settled") is True
                and row.get("receipt_pending", None if kontakt_edit else False) is False
                and row.get("settled_receipt_id", None if kontakt_edit else receipt_id) == receipt_id)

    # 1) Capture baseline + acquire receipt
    cap_wire = (
        f"instrument_preset_state:action=capture:{project.wire}:track_ref={track_ref}"
        f":receipt=0:path_hex=-:file_sha256=-:archive_hex={archive_hex}:keep=0"
    )
    cap = session.call(cap_wire, writes=True, checkpoint=checkpoint)
    receipt_id = cap.get("receipt_id")
    if cap.get("ok") is not True or type(receipt_id) is not int or receipt_id <= 0:
        result.update(
            request_id=str(cap.get("id")),
            error=cap.get("error") or "Cubase could not capture Instrument Track baseline preset state.",
        )
        if cap.get("receipt_pending") or "receipt_pending" in str(cap.get("error") or ""):
            result.update(outcome="not_submitted", busy=True, written=False, receipt_pending=True,
                          automatic_retry_allowed=False, failed_stage="capture")
        return result
    result.update(receipt_id=receipt_id, receipt_pending=True, automatic_retry_allowed=False)

    # D112. Compare the native before-frame ALREADY held by this load to
    # the synth's edit base. A user can have changed the same instrument
    # while we built a graph. No rescans, owner takeover or dummy gestures.
    if expected_state:
        check = {"class_id": cap.get("processor_FUID_ASCII")}
        if (expected_state.get("kontakt_exact_component")
                or cap.get("state_unstable") is not True and not expected_state.get("unstable")):
            if expected_state.get("component"):
                check["component"] = cap.get("original_component_sha256")
            if expected_state.get("controller") and cap.get("controller_state") != "absent":
                check["controller"] = cap.get("original_controller_sha256")
        changed = [k for k, v in check.items() if v != expected_state.get(k)]
        result["edit_base_check"] = {"compared": list(check), "changed": changed,
                                     "state_stable": cap.get("state_unstable") is not True}
        if changed == ["component"] and expected_state.get("phase_members"):
            # This receipt already has the exact native state on disk. A Phase
            # Plant ZIP timestamp rolls every two seconds. Never skip comparing
            # state.json or a single embedded resource, even if the CRC agrees.
            from ..synth_snap import phase_unchanged
            try:
                identical = phase_unchanged(cap, run_archive, receipt_id, expected_state)
            except Exception as exc:
                # Preserve the rejection and release our own untouched receipt.
                identical = False
                result["edit_base_check"]["member_read_error"] = str(exc)
            if identical:
                changed.clear()
                result["edit_base_check"]["component_basis"] = "all_phase_plant_archive_members_sha256"
        if changed:
            result.update(request_id=str(cap.get("id")), outcome="not_submitted",
                          error="The instrument changed since the patch was read. No preset setter was called.",
                          verification={"independent_readback_attempted": False, "state_setter_called": False})
            _release_unsubmitted_capture(session, project, track_ref, cap, result)
            return result

    if kontakt_edit:
        # Verify the exact node/controller once, inside the existing capture.
        from ..kontakt_routes import require_instance
        try:
            require_instance(session, project, expected_state["kontakt_plugin_id"])
        except (OSError, RuntimeError, ValueError) as exc:
            result.update(request_id=str(cap.get("id")), outcome="not_submitted", written=False,
                          error=str(exc), verification={"state_setter_called": False})
            if isinstance(exc, ModalDialogUp):
                return blocked("identity", exc)
            _release_unsubmitted_capture(session, project, track_ref, cap, result)
            return result
        result["edit_base_check"]["instance_confirmed"] = True

    if from_capture is not None:
        # Internal callers may derive a preset from the one, already owned
        # before-frame. Never touch a supplied file or publish a placeholder.
        result.pop("preset_path", None)
        try:
            data = from_capture(cap, run_archive, receipt_id)
            unchanged = data is None
            if not unchanged:
                with resolved.open("xb") as stream:
                    stream.write(data)
                file_digest = sha256(data).hexdigest()
                del data
        except BaseException as exc:
            result.update(request_id=str(cap.get("id")), outcome="not_submitted", written=False,
                          error=str(exc), verification={"state_setter_called":False})
            _release_unsubmitted_capture(session, project, track_ref, cap, result)
            if not isinstance(exc, (ValueError, OSError, RuntimeError)):
                raise
            if not result["receipt_pending"]:
                result["status"] = "unavailable" if isinstance(exc, ValueError) else "incomplete"
            return result
        else:
            if unchanged:
                result.update(request_id=str(cap.get("id")), outcome="not_submitted", written=False,
                              verification={"state_setter_called":False})
                _release_unsubmitted_capture(session, project, track_ref, cap, result)
                if not result["receipt_pending"]:
                    result["status"] = "no_change"
                return result

    # 2) Apply preset with dirty notification
    apply_wire = (
        f"instrument_preset_state:action=apply_dirty:{project.wire}:track_ref={track_ref}"
        f":receipt={receipt_id}:path_hex={path_hex}:file_sha256={file_digest}:archive_hex=-:keep=0"
    )
    cancelled_before_publish = False

    def before_publish():
        nonlocal cancelled_before_publish
        try:
            checkpoint()
        except BaseException:
            # MailboxSession invokes this immediately before publishing the request.
            cancelled_before_publish = True
            raise

    try:
        applied = session.call(apply_wire, writes=True, checkpoint=before_publish if checkpoint is not None else None)
    except BaseException as exc:
        result["verification"] = {"independent_readback_attempted": False, "independent_readback_matches": None}
        not_sent = (cancelled_before_publish or isinstance(exc, (ModalDialogUp, PreWriteRefusal))
                    or (isinstance(exc, BridgeError) and exc.outcome == "not_submitted"))
        if isinstance(exc, ModalDialogUp) and not cancelled_before_publish:
            return blocked("apply_dirty", exc)
        if not_sent:
            _release_unsubmitted_capture(session, project, track_ref, cap, result)
        else:
            result["result_unknown"] = True
        note = (f"Instrument preset receipt {receipt_id} may still be pending. Do not replay the load."
                if result["receipt_pending"] else f"Released untouched instrument preset receipt {receipt_id}.")
        if isinstance(exc, BridgeError) and not cancelled_before_publish:
            result.update(request_id=str(exc.request_id) if exc.request_id is not None else None,
                          error=f"{exc} {note}")
            return result
        exc.add_note(note)
        raise
    result["request_id"] = str(applied["id"])
    needs_reinspect = applied.get("post_notify_reinspect_required") is True
    if needs_reinspect:
        result["post_notification"] = {k.removeprefix("post_notify_"): v for k, v in applied.items()
                                       if k.startswith("post_notify_")}
    if "parameter_cache_refresh" in applied:
        result["parameter_cache_refresh"] = applied["parameter_cache_refresh"]
    # A plug-in re-serializes the state it accepted (Retrologue's own Comp chunk differs from the
    # factory file's), so byte equality with the file is informational only. Acceptance: every SDK
    # setter returned kResultOk, the native double-capture was stable, the state actually moved away
    # from the captured original (or already equals the file), and an independent `inspect`
    # readback still matches the state the bridge owns.
    byte_identical = applied.get("preset_component_serialized_bytes_match") is True
    original_sha = applied.get("original_component_sha256")
    after_sha = applied.get("last_owned_component_sha256")
    comparable = isinstance(original_sha, str) and bool(original_sha) and isinstance(after_sha, str) and bool(after_sha)
    state_changed = comparable and after_sha != original_sha
    has_controller = (applied.get("controller_state")=="present"
                      and isinstance(applied.get("last_owned_controller_sha256"), str)
                      and isinstance(applied.get("original_controller_sha256"), str))
    controller_moved = has_controller and applied["original_controller_sha256"]!=applied["last_owned_controller_sha256"]
    sdk_ok = (
        applied.get("ok") is True
        and applied.get("result_unknown") is not True
        and (applied.get("component_result") == 0 or (byte_identical and "component_result" not in applied))
        and (applied.get("controller_component_result", 0) in (0, -1)
             # Build 29: a component-only plug-in (Vital) answering kNotImplemented/kNotInitialized to the
             # controller's setComponentState is accepted by the native side and reported as not supported.
             or applied.get("controller_setComponentState_not_supported") is True)
    )
    readback_ok = None
    inspect_error = None
    comparison = None
    if sdk_ok and comparable and not state_changed and not byte_identical:
        comparison = unchanged_component_evidence(resolved, file_digest, run_archive, receipt_id, applied)
    date_only = bool(comparison and comparison.get("difference") == "pianoteq_xftp_date_only"
                     and applied.get("controller_state") == "absent"
                     and applied.get("preset_controller_chunk_ignored") is False
                     and applied.get("state_unstable") is False)
    fields_match = bool(comparison and comparison.get("difference")=="serum_processor_and_controller_fields_match")
    verify = sdk_ok and (state_changed or byte_identical or date_only or fields_match or needs_reinspect
                         or kontakt_edit and from_capture is not None)
    seen = {}
    if verify:
        try:
            seen = session.call(
                f"instrument_preset_state:action=inspect:{project.wire}:track_ref={track_ref}"
                f":receipt={receipt_id}:path_hex=-:file_sha256=-:archive_hex=-:keep=0",
                writes=False,
            )
            fresh = seen.get("fresh_component_sha256")
            # Build 28: a plug-in whose state differs between two reads (Kontakt, Battery) is matched by identity;
            # byte equality is only required when the native matched on exact bytes.
            unstable = seen.get("match_basis") == "identity_only_state_unstable" or applied.get("state_unstable") is True
            # A clock-only difference is established by the native full frame
            # comparison on the same instance and receipt. No inference from a
            # stable length or from the plugin name. Retain both raw digests.
            zip_clock = (
                seen.get("match_basis") == "phase_plant_zip_clock_only"
                and seen.get("receipt_id") == receipt_id and seen.get("phase") == 2
                and seen.get("receipt_pending") is True
                and seen.get("processor_FUID_ASCII") == cap.get("processor_FUID_ASCII")
                == "EEB4229B003247D2007429F2006DAB52"
                and isinstance(after_sha, str) and isinstance(fresh, str)
                and len(after_sha) == len(fresh) == 64 and fresh != after_sha
                and seen.get("last_owned_component_sha256") == after_sha
                and seen.get("state_unstable") is False
                and seen.get("current_state_matches_owned_expected") is True
                and seen.get("ok") is True
            )
            if zip_clock:
                result["clock_observation"] = {"applied_sha256":after_sha,"readback_sha256":fresh}
            readback_ok = (
                seen.get("ok") is True
                and seen.get("current_state_matches_owned_expected") is True
                and (unstable or zip_clock or not isinstance(after_sha, str) or not isinstance(fresh, str) or fresh == after_sha)
            )
            if kontakt_edit:
                readback_ok = (readback_ok and seen.get("receipt_id") == receipt_id
                               and seen.get("phase") == 2 and seen.get("receipt_pending") is True
                               and seen.get("processor_FUID_ASCII") == cap.get("processor_FUID_ASCII"))
            if date_only or fields_match:
                readback_ok = readback_ok and not unstable and fresh == after_sha
            if fields_match:
                readback_ok = (readback_ok and seen.get("fresh_controller_sha256")==comparison["observed_controller_sha256"]
                               and seen.get("receipt_id")==receipt_id and seen.get("phase")==2
                               and seen.get("match_basis")=="exact_bytes")
            if seen.get("match_basis"):
                result["match_basis"] = seen.get("match_basis")
            result["inspect_request_id"] = str(seen.get("id"))
            if not readback_ok:
                inspect_error = seen.get("error") or "independent state readback did not match the applied preset state"
        except ModalDialogUp as exc:
            blocked("inspect", exc)
            inspect_error = str(exc)
        except (BridgeError, OSError) as exc:
            result.update(failed_stage="inspect", inspect_request_id=str(getattr(exc, "request_id", "") or ""))
            inspect_error = str(exc)
    for key in ("controller_state", "state_unstable", "preset_controller_chunk_ignored",
                "controller_setComponentState_not_supported"):
        if key in applied:
            result.setdefault("plugin_state", {})[key] = applied[key]
    result["verification"] = {
        "sdk_setters_ok": sdk_ok,
        "state_changed_from_original": (state_changed or controller_moved) if comparable else None,
        "component_changed_from_original": state_changed if comparable else None,
        "controller_changed_from_original": controller_moved if has_controller else None,
        "byte_identical_to_file": byte_identical,
        "controller_bytes_match_file": applied.get("preset_controller_serialized_bytes_match"),
        "independent_readback_attempted": verify,
        "independent_readback_matches": readback_ok,
        "basis": "SDK results, serialized component state and independent readback where attempted.",
        "audible_equivalence_verified": False,
    }
    verification = result["verification"]
    if from_capture is not None and readback_ok:
        verification["observed_component_sha256"] = seen.get("fresh_component_sha256")
    if comparison is not None:
        verification["component_comparison"] = comparison
    if applied.get("result_unknown") is True:
        result.update(result_unknown=True, error=(applied.get("error") or "Preset apply outcome unknown.")
                      + f" Receipt {receipt_id} may still be pending. Do not replay the load.")
        return result
    if applied.get("state_setter_called") is False and applied.get("mutation_submitted") is False:
        _release_unsubmitted_capture(session, project, track_ref, cap, result)
        result["error"] = applied.get("error") or "The instrument preset setter was not called."
        return result
    if result.get("busy"):
        return result
    if verify and not readback_ok and seen.get("ok") is True and seen.get("observed_pair_sha256"):
        # The SDK write was completed but a later stable frame differs. Do not
        # apply the old preset over a user edit. Native settle_seen can only
        # consume our exact receipt on that observed frame. It calls no setter.
        result.update(error=inspect_error or "Instrument changed after load; no replay.",
                      outcome="changed_after_load", instrument_left_changed=None)
        verification["observed_component_sha256"] = seen.get("fresh_component_sha256")
        verification["applied_component_sha256"] = after_sha
        token = seen["observed_pair_sha256"]
        if (seen.get("receipt_id") != receipt_id or seen.get("receipt_pending") is not True
                or seen.get("current_state_matches_owned_expected") is not False
                or seen.get("phase") != 2 or seen.get("state_unstable") is not False
                or seen.get("processor_FUID_ASCII") != cap.get("processor_FUID_ASCII")
                or seen.get("last_owned_component_sha256") != after_sha
                or seen.get("original_component_sha256") != original_sha
                or not isinstance(token, str) or len(token) != 64 or any(c not in "0123456789abcdef" for c in token)):
            return result
        try:
            kept = session.call(
                f"instrument_preset_state:action=settle_seen:{project.wire}:track_ref={track_ref}"
                f":receipt={receipt_id}:path_hex=-:file_sha256={token}:archive_hex=-:keep=1", writes=True)
        except ModalDialogUp as exc:
            return blocked("settle_seen", exc)
        except BridgeError as exc:
            result["settlement_error"] = str(exc)
            return result
        result["settle_request_id"] = str(kept.get("id"))
        if (kept.get("ok") is True and kept.get("receipt_settled") is True
                and kept.get("settled_receipt_id") == receipt_id and kept.get("receipt_pending") is False
                and kept.get("released_observed_state") is True and kept.get("state_setter_called") is False):
            result.update(receipt_pending=False, receipt_released="kept independently observed current state",
                          instrument_left_changed=seen.get("fresh_component_sha256") != original_sha or
                          (has_controller and seen.get("fresh_controller_sha256") != applied["original_controller_sha256"]))
            proof = serum_after_refresh(resolved, file_digest, run_archive, receipt_id, applied, seen, kept)
            if proof:
                verification["post_refresh_comparison"] = proof
                if proof.get("difference") == "serum_2_0_20_explicit_sub_default":
                    verification.update(independent_fields_match=True,
                                        basis="Full archived processor fields except the exact Sub level default and hash. Controller bytes equal.")
                    result.update(status="applied", outcome="confirmed_after_refresh", host_dirty_accepted=True,
                                  match_basis=proof["difference"])
                    result.pop("error", None)
        else:
            result["settlement_error"] = kept.get("error") or "Current state changed again; receipt remains open."
        return result
    if kontakt_edit and not (verify and readback_ok):
        # A routing setter may have been accepted even when the next read
        # timed out. Kontakt can reserialize on each read. Restoring a prior
        # component on identity alone could overwrite someone else's edit.
        result.update(status="incomplete", outcome="unconfirmed_after_apply", written=None,
                      failed_stage="inspect" if verify else "apply_dirty", automatic_retry_allowed=False,
                      error=inspect_error or applied.get("error") or "Kontakt state unconfirmed. Do not replay or restore.")
        return result
    if needs_reinspect and not (verify and readback_ok):
        # Failed independent witness is not authorization to replace a later state.
        result.update(status="incomplete", outcome="unconfirmed_after_refresh", automatic_retry_allowed=False,
                      error=inspect_error or "No independent post-refresh frame. Do not replay or restore.")
        return result
    if not (verify and readback_ok):
        # Attempt clean restore + settle keep=0 so receipt doesn't stay pending
        restored = False
        recovery = verification["recovery"] = {}
        try:
            rest = session.call(
                f"instrument_preset_state:action=restore:{project.wire}:track_ref={track_ref}"
                f":receipt={receipt_id}:path_hex=-:file_sha256=-:archive_hex=-:keep=0",
                writes=True,
            )
            recovery.update(restore_ok=rest.get("ok") is True, restore_verdict=rest.get("restore_verdict"),
                            original_bytes_restored=rest.get("full_original_state_bytes_restored"))
            if rest.get("ok") is True:
                restored = True
                released = session.call(
                    f"instrument_preset_state:action=settle:{project.wire}:track_ref={track_ref}"
                    f":receipt={receipt_id}:path_hex=-:file_sha256=-:archive_hex=-:keep=0",
                    writes=True,
                )
                recovery["receipt_settled"] = settled_ok(released)
                if not recovery["receipt_settled"]:
                    recovery["error"] = released.get("error") or "Receipt release was not confirmed."
        except BridgeError as exc:
            recovery["error"] = str(exc)
            if exc.outcome == "unknown":
                result["result_unknown"] = True
        if not restored and not result.get("result_unknown"):
            # Deploy 28: the single native restore attempt failed (Vital: the controller answers kNotImplemented
            # to setComponentState, so apply and restore both stop half-way). Release the receipt on the state
            # the bridge observed (settle keep=1 calls no setter and is refused unless the current state is
            # exactly that observed frame) so the track is not blocked, and say so plainly.
            try:
                seen = session.call(
                    f"instrument_preset_state:action=inspect:{project.wire}:track_ref={track_ref}"
                    f":receipt={receipt_id}:path_hex=-:file_sha256=-:archive_hex=-:keep=0",
                    writes=False,
                )
                if seen.get("ok") is True and seen.get("current_state_matches_owned_expected") is True:
                    kept = session.call(
                        f"instrument_preset_state:action=settle:{project.wire}:track_ref={track_ref}"
                        f":receipt={receipt_id}:path_hex=-:file_sha256=-:archive_hex=-:keep=1",
                        writes=True,
                    )
                    if settled_ok(kept):
                        recovery["receipt_settled"] = True
                        result["instrument_left_changed"] = (
                            seen.get("fresh_component_sha256") != seen.get("original_component_sha256"))
                        result["receipt_released"] = "kept the observed state (restore was not possible)"
            except BridgeError:
                pass
        if inspect_error:
            reason = inspect_error
        elif sdk_ok and not state_changed:
            reason = ("SDK setters succeeded. The captured component bytes did not change. "
                      "This does not establish whether the target was already active or the plug-in ignored it."
                      if comparable else "SDK setters succeeded. Comparable component hashes were unavailable.")
            if verification.get("component_comparison", {}).get("difference") == "within_one_labeled_date":
                reason += " Only a labeled date differs in the compared component bytes. Sound equivalence is unverified."
            if recovery.get("original_bytes_restored") is True:
                reason += " Original state bytes were restored."
        else:
            reason = applied.get("error") or "Cubase did not verify loading the .vstpreset onto the instrument."
            if applied.get("controller_component_result") == -2147467263:
                reason = ("This plug-in's controller does not implement setComponentState (kNotImplemented), so a "
                          ".vstpreset cannot be applied to it through the VST3 state interface; load the plug-in's own "
                          f"preset file instead (native: {applied.get('error')}).")
        if result.get("instrument_left_changed"):
            reason += (" The instrument's sound engine was partly changed and could not be put back; its parameters "
                       "may not show the change. Reload the plug-in or load a preset to get a known state.")
        if restored and recovery.get("receipt_settled") is not True:
            reason += " Restore returned success. Receipt release is unconfirmed."
        result["receipt_pending"] = recovery.get("receipt_settled") is not True
        result["error"] = reason
        return result

    # 3) Settle keep=1 to release pending receipt cleanly
    try:
        settled = session.call(
            f"instrument_preset_state:action=settle:{project.wire}:track_ref={track_ref}"
            f":receipt={receipt_id}:path_hex=-:file_sha256=-:archive_hex=-:keep=1",
            writes=True,
        )
    except ModalDialogUp as exc:
        return blocked("settle", exc)
    except (BridgeError, OSError) as exc:
        result.update(
            failed_stage="settle", settle_request_id=str(getattr(exc, "request_id", "") or ""),
            error=f"Preset applied (request {result['request_id']}), but settling receipt failed: {exc}",
        )
        if getattr(exc, "outcome", None) == "unknown":
            result["result_unknown"] = True
        return result
    result["settle_request_id"] = str(settled.get("id"))
    if not settled_ok(settled):
        result["failed_stage"] = "settle"
        result["error"] = settled.get("error") or "Preset applied, but Cubase did not release the preset receipt."
        return result

    if date_only:
        result["outcome"] = "already_current_except_serialization_date"
    elif fields_match:
        result["outcome"] = "controller_fields_applied" if controller_moved else "already_current_serum_fields"
    result.update(
        status="applied",
        receipt_pending=False,
        host_dirty_accepted=bool(applied.get("host_dirty_notification_accepted")),
    )
    return result
