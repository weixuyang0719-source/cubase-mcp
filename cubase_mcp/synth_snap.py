"""Capture exactly one known instrument. Do not index a read-only observation."""

from pathlib import Path
from tempfile import TemporaryDirectory

from .synth_codec import PP, phase_read, sha, split


def observe(studio, track, checkpoint):
    from .adapters.sound_ops import capture_instrument_snapshot
    from .core.mailbox import BridgeError
    from .facade import active_project

    folder = TemporaryDirectory(prefix="synth-read-", delete=False)
    tmp = Path(folder.name)
    final = tmp / "current.vstpreset"
    # On a protocol failure retain the directory for native receipt recovery.
    release = True
    try:
        with studio.mailbox.session() as session:
            project = active_project(session)
            if not track.startswith(project.id + "."):
                raise ValueError("Track now belongs to a different project")
            release = False
            got = capture_instrument_snapshot(
                session,
                project,
                track.removeprefix(project.id + "."),
                tmp,
                final,
                checkpoint=checkpoint,
            )
            release = got.get("status") == "saved" or not got.get("receipt_id")
        if not release:
            raise BridgeError(
                f"Snapshot release not confirmed. No setters run. {got.get('error')} Recovery folder {tmp}."
            )
        if got.get("status") != "saved":
            raise ValueError(got.get("error", "Current preset unavailable"))
        raw = final.read_bytes()
        return raw, dict(
            capture_request_id=got["capture_request_id"],
            persisted=False,
            component_sha256=got["snapshot"]["component_sha256"],
            **got.get("plugin_state", {}),
        )
    finally:
        if release:
            folder.cleanup()


def expected(raw, info):
    cid, chunks = split(raw)
    return dict(
        class_id=cid,
        component=sha(chunks[b"Comp"]),
        controller=sha(chunks[b"Cont"]) if b"Cont" in chunks else None,
        unstable=info.get("state_unstable", False),
        phase_members=phase_members(chunks[b"Comp"]) if cid == PP else None,
    )


def registry_version(cid, evidence=None):
    """Installed class metadata, not a claim about the currently loaded binary."""
    from .synth_paths import folder
    from .core.plugins import _scan_file

    try:
        home = folder("APPDATA")
        index = _scan_file(home / "Steinberg/Cubase 15_64/Cubase Pro VST3 Cache/vst3plugins.xml")
    except (OSError, ValueError):
        return None
    matches = [
        (c.findtext("version", "").strip(), p.findtext("path", ""))
        for p in index.findall("plugin")
        for c in p.findall("class")
        if c.findtext("cid", "").strip().upper() == cid
    ]
    if len(matches) != 1:
        return None
    version, path = matches[0]
    if evidence is not None:
        from .synth_codec import SPIRE

        if cid == SPIRE:
            from . import synth_spire

            evidence.update(
                panel_version=synth_spire.VERSION,
                installed_file_match=synth_spire.file_profile(path),
                basis="registered file fingerprint, not dynamic module inspection",
            )
    return version or None


def phase_members(component):
    """Ignore only the ZIP envelope. Every path and every payload byte matter."""
    head, entries, _ = phase_read(component)
    return {
        "wrapped": bool(head),
        "items": [(name, sha(data)) for name, data in entries.items()],
    }


def phase_unchanged(observation, folder, rid, expected):
    from .core.state_snapshot import first_archive_file, parse_state_archive

    if expected.get("class_id") != PP or not expected.get("phase_members"):
        return False
    archive = parse_state_archive(first_archive_file(folder, rid).read_bytes())
    original = archive.original
    return bool(
        archive.receipt == rid
        and original.complete
        and original.processor_fuid == PP
        and original.component_sha256 == observation.get("original_component_sha256")
        and phase_members(original.component) == expected["phase_members"]
    )


def _public_binding(studio, track):
    result = studio.plugins_read_slots(channel=track, kind="instruments")
    slots = [s for s in (result.get("instruments") or {}).get("slots", ()) if s.get("plugin_id")]
    if len(slots) != 1 or not track.startswith(str(result.get("project_id")) + "."):
        raise ValueError("Need one loaded instrument on the original track")
    slot = slots[0]
    return dict(
        track=track,
        project_id=result["project_id"],
        plugin_id=slot["plugin_id"],
        class_id=str(slot.get("class_id") or "").upper(),
        name=slot.get("name"),
        version=slot.get("version"),
    )


def _joined_channel(reply, project, ref):
    from .adapters.removal_reads import _check_host
    from .core.mailbox import BridgeError
    from .core.plugins import _channel_address

    _check_host(reply, project)
    native = reply.get("channel_track_id")
    if (
        not all(
            reply.get(key) is True
            for key in ("ok", "read_only", "join_is_native_identity", "channel_handle_verified")
        )
        or reply.get("track_ref", ref) != ref
        or reply.get("project_root_token", project.root) != project.root
        or reply.get("truncated")
        or reply.get("reply_truncated")
        or not isinstance(native, str)
    ):
        raise BridgeError("Track-to-mixer identity unavailable or changed.", request_id=reply.get("id"))
    return _channel_address(project, f"{project.id}.{native}")


class _JoinedPacket:
    """Never fill a hole in an identity proof with a reply from a different packet.

    removal_reads.packet normally retries partial items one at a time. That is
    useful for inventory, but an instrument and its controller must agree at a
    single observation boundary. No second attempt or cached reply on conflict.
    """

    def __init__(self, session, project):
        self.project = project
        self.session = session
        self.capabilities = session.capabilities
        self.first = None

    def call(self, command, **kwargs):
        from .core.mailbox import BridgeError

        if self.first is not None:
            # A partial result must retain the request identifier and reason.
            items = self.first.get("items")
            bad = (
                next((q for q in items if isinstance(q, dict) and q.get("error")), {})
                if isinstance(items, list)
                else {}
            )
            reason = bad.get("error") or self.first.get("error") or "missing or incomplete reply"
            raise BridgeError(
                f"Incomplete instrument identity packet: {reason}.",
                request_id=bad.get("id") or self.first.get("id"),
            )
        reply = self.first = self.session.call(command, **kwargs)
        if reply.get("ok") is False or reply.get("reply_truncated"):
            from .adapters.removal_reads import _check_host

            _check_host(reply, self.project)
            raise BridgeError(
                reply.get("error") or "The instrument identity packet was not completed.",
                request_id=reply.get("id"),
            )
        return reply


def _instrument_binding(session, project, track, prior):
    from .adapters import removal_reads
    from .adapters.track_ops import _HANDLE
    from .core import instruments, plugins, transaction
    from .core.mailbox import BridgeError

    prefix = project.id + "."
    if not isinstance(track, str) or not track.startswith(prefix):
        raise ValueError("The original track is no longer in the active project")
    ref = track[len(prefix) :]
    operations = (
        "inspect_project_track_mixer_identity",
        "inspect_instrument_load",
        "inspect_mixer_automation_parameter_bindings",
    )
    if (
        not _HANDLE.fullmatch(ref)
        or not removal_reads.enabled(session)
        or not all(project.supports(k) and transaction.read_batchable(k) for k in operations)
    ):
        return None
    join = f"inspect_project_track_mixer_identity:{project.wire}:track_ref={ref}"
    if prior is None:
        # The channel address is not encoded in a project TrackID. Learn it,
        # then re-read the join alongside BOTH pieces of instrument identity.
        native, serial = _joined_channel(session.call(join, defer=False), project, ref)
    else:
        if prior.get("track") != track or prior.get("project_id") != project.id:
            raise ValueError("The requested track changed during the instrument operation")
        native, section, _, _, _ = plugins._parameter_address(project, prior["plugin_id"])
        if section != "Instrument":
            raise ValueError("Expected the original instrument instance")
        _, serial = plugins._channel_address(project, prefix + native)
    load = f"inspect_instrument_load:{serial}"
    page = plugins._page_wire(native, 0, 0, 1, "Instrument")
    packet = removal_reads.packet(_JoinedPacket(session, project), project, [join, load, page])
    if _joined_channel(packet.call(join), project, ref) != (native, serial):
        raise BridgeError("The instrument track now belongs to a different mixer channel.")
    frame = packet.call(load)
    rows, _, _ = instruments._instrument_rows(frame, project, native)
    if (
        type(rows[0].get("serial")) is not int
        or rows[0]["serial"] != serial
        or frame.get("truncated")
        or frame.get("reply_truncated")
    ):
        raise BridgeError("The instrument slot changed during the read.", request_id=frame.get("id"))
    slot = instruments._slot(dict(id=prefix + native, name=None), rows[0])
    if slot["state"] != "loaded":
        raise ValueError("Need one loaded instrument on the original track")
    page_reply, ctx = plugins._parameter_page(packet, project, native, 0, 0, 1, section="Instrument")
    if page_reply.get("reply_truncated"):
        raise BridgeError("Incomplete plugin controller identity.", request_id=page_reply.get("id"))
    plugin_id = f"{slot['slot_id']}.0.{ctx['node_identity_token']}.{ctx['controller_identity_token']}"
    return dict(
        track=track,
        project_id=project.id,
        plugin_id=plugin_id,
        class_id=slot["class_id"].upper(),
        name=slot.get("name"),
        version=slot.get("version"),
    )


def local_binding(studio, track, prior=None):
    """Return a fresh, complete primary instrument binding, including inside cubase_batch.

    Prior is an addressing hint only. The caller must compare the entire returned
    binding before write and after readback, exactly as with plugins_read_slots.
    """
    from .core.batch_scope import fresh_reads
    from .core.host import active_project
    from .facade import CubaseStudio

    with fresh_reads():
        if isinstance(studio, CubaseStudio) and getattr(studio, "mailbox", None) is not None:
            with studio.mailbox.session() as session:
                result = _instrument_binding(session, active_project(session), track, prior)
            if result is not None:
                return result
        # Public fallback opens its own session; never nest the mailbox lock.
        return _public_binding(studio, track)
