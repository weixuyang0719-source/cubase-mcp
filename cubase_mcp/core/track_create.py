"""Create project tracks through one native factory with explicit type and names."""

from collections.abc import Callable, Iterator
from itertools import groupby
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from pydantic import BaseModel, ConfigDict, Field, field_validator, model_validator

from . import transaction as _txn
from .mailbox import BridgeError, MailboxSession

if TYPE_CHECKING:
    from .host import Project


TrackKind = Literal["audio", "midi", "instrument", "folder", "group", "fx", "marker"]
ChannelConfiguration = Literal["mono", "stereo"]
_NATIVE_BATCH = 64  # build 32: 64 tracks per exchange (the name list is still bounded by the wire)
# The native Marker Track Class factory is driven one track per native call (count=1).
_NATIVE_BATCH_BY_KIND: dict[str, int] = {"marker": 1}
_NATIVE_COMMAND_BYTES = 2800
_REF = re.compile(r"[1-9a-f][0-9a-f]{0,15}")


class TrackSpec(BaseModel):
    model_config = ConfigDict(extra="forbid")

    kind: TrackKind
    name: str
    channel_configuration: ChannelConfiguration | None = Field(
        default=None, description="Audio (host default), Group/FX (stereo).")

    @model_validator(mode="after")
    def valid_configuration(self) -> "TrackSpec":
        if self.channel_configuration is not None and self.kind not in ("audio", "group", "fx"):
            raise ValueError("channel_configuration applies to Audio, Group or FX channels.")
        return self

    @field_validator("name")
    @classmethod
    def native_name(cls, value: str) -> str:
        if not value.strip() or any(ord(char) < 32 or ord(char) == 127 for char in value):
            raise ValueError("Use a nonempty track name without control characters.")
        if len(value.encode("utf-16-le")) // 2 > 127:
            raise ValueError("Cubase accepts a track name of up to 127 UTF-16 code units.")
        return value


class CreatedTrack(TypedDict):
    id: str
    name: str
    requested_kind: TrackKind
    native_kind: NotRequired[str]
    channel_configuration: NotRequired[Literal["Mono", "Stereo", "unverified"]]


class TrackCreationBatch(TypedDict):
    request_id: str
    track_ids: list[str]
    can_undo: bool


class CreateTracksResult(TypedDict):
    status: Literal["applied", "incomplete"]
    project_id: str
    requested_count: int
    tracks: list[CreatedTrack]
    batches: list[TrackCreationBatch]
    failed_request_id: NotRequired[str]
    outcome: NotRequired[Literal["not_submitted", "unknown"]]
    error: NotRequired[str]
    warning: NotRequired[str]


class UndoTrackCreationResult(TypedDict):
    status: Literal["applied", "refused", "unconfirmed"]
    creation_request_id: str
    track_ids: list[str]
    request_id: NotRequired[str]
    other_removed_track_ids: NotRequired[list[str]]
    error: NotRequired[str]


def _wire(project: "Project", kind: str, names: list[str], settings: str = "", kinds: list[str] | None = None) -> str:
    encoded = ",".join(name.encode("utf-8").hex() for name in names)
    mixed = f":kinds={','.join(kinds)}" if kind == "mixed" and kinds else ""
    return (f"create_tracks:expected_pid={project.pid}:expected_root={project.root}:kind={kind}"
            f":count={len(names)}{mixed}:name_hex={encoded}:configuration=native_default:output=native_default"
            f":parent=project_root{settings}")


# Build 46: kind=mixed creates several kinds in one aggregate (one History entry, request order kept). Only kinds that
# need no settings: Marker tracks and channel settings are refused in a mixed request, and a Group/FX bus without its
# Stereo settings passes no audio (deploy 21), so buses keep their own batch.
MIXED_KINDS = ("audio", "midi", "instrument", "folder")
# Cubase's class family per requested kind (formal track read-back; review R61: the bridge does not check it).
_FAMILY = {"audio": "native_audio_track", "midi": "native_midi_track", "instrument": "native_instrument_track",
           "folder": "native_folder_track"}


def _mixed_supported(project: "Project") -> bool:
    supports = getattr(project, "supports", None)
    return bool(supports and supports("inspect_mixconsole_history"))


# Group/FX buses. Measured on 1294b253 (deploy21 NOTES, v21_speaker*): a Group/FX made with configuration=native_default
# gets an EMPTY bus speaker arrangement (0 channels), so nothing passes it — realtime and export alike. With the
# registered Stereo arrangement (the bridge's token-checked settings suffix) the same buses render exactly.
BUS_KINDS = ("group", "fx")
# Deploy 21 bisect (v21_corrupt): explicit-Stereo creation with or without the activation cycle saves cleanly (a, c, e);
# the 'project damaged' saves came from Edit|Undo after plugin_remove (f, g, h), now refused in undo_edit. Kept as a
# switch so the creation path can be held again without a code change elsewhere.
BUS_STEREO_ON_CREATE = True
_SETTINGS_RESERVE = 200  # bytes the speaker settings suffix adds to a bus wire


def _speaker_settings(speaker_id: int, token: str) -> str:
    return (f":speaker_id={speaker_id}:speaker_token={token}:output_anchor=0-0:output_id=0"
            ":output_tree=0000000000000000:output_path=none:placement=native_default")


def _speaker_choice(catalog: dict, kind: str, layout: ChannelConfiguration) -> tuple[str, int]:
    """Match the registered layout, not an arbitrary two-channel surround pair."""
    count = 1 if layout == "mono" else 2
    token = catalog.get("configuration_token")
    choices = [c for c in catalog.get("choices") or []
               if isinstance(c, dict) and c.get("selectable") is True and c.get("channel_count") == count
               and type(c.get("speaker_arrangement_id")) is int and c["speaker_arrangement_id"] >= 0]
    matching = [c for c in choices if c.get("registered_native_label") == layout.title()]
    if not matching and kind in BUS_KINDS and layout == "stereo":
        # Existing Group/FX providers can label their registered Stereo layout in another language.
        matching = [c for c in choices if c["speaker_arrangement_id"] == 1
                    and c.get("native_speaker_position_codes", [1, 2]) == [1, 2]]
    if (catalog.get("ok") is not True or not isinstance(token, str)
            or not re.fullmatch(r"[0-9a-f]{16}", token) or len(matching) != 1):
        why = f" ({catalog['error']})" if catalog.get("error") else ""
        raise BridgeError(f"The bridge did not expose a unique {layout.title()} configuration for "
                          f"{kind} tracks{why}. Nothing was created.")
    speaker_id = matching[0]["speaker_arrangement_id"]
    return _speaker_settings(speaker_id, token), speaker_id


def stereo_bus_settings(session: MailboxSession, project: "Project", kind: str) -> tuple[str, int]:
    """Settings suffix selecting Cubase's registered Stereo arrangement for a new Group/FX."""
    catalog = session.call(f"inspect_track_creation_configurations:{project.wire}:kind={kind}")
    return _speaker_choice(catalog, kind, "stereo")


def _configuration_result(reply: dict, ref: str, kind: str) -> dict:
    if isinstance(reply, dict) and reply.get("track_ref", ref) == ref and reply.get("ok") is False:
        return {"state": "unknown", "error": reply.get("error") or "Channel configuration unavailable."}
    if (not isinstance(reply, dict) or reply.get("track_ref", ref) != ref
            or reply.get("two_reads_stable") is False):
        return {"state": "unknown", "error": "Unstable or mismatched track configuration read."}
    actual_kind = reply.get("kind", kind)
    if actual_kind not in ("audio", "group", "fx") or (kind != "auto" and actual_kind != kind):
        return {"state": "unknown", "error": reply.get("error") or "Unconfirmed native track kind."}
    identity = {"kind": actual_kind} if "kind" in reply else {}
    positions = reply.get("native_speaker_position_codes")
    if (reply.get("ok") is True and reply.get("speaker_available") is True
            and isinstance(positions, list) and positions and all(type(n) is int for n in positions)):
        count = len(positions)
        speaker = reply.get("speaker_arrangement_id")
        label = reply.get("registered_native_label")
        layout = None
        if reply.get("channel_count", count) != count:
            return {**identity, "state": "unknown", "error": "Inconsistent speaker count."}
        if count == 1 and (label == "Mono" or (not label and speaker == 0 and positions == [0])):
            layout = "mono"
        elif count == 2 and (label == "Stereo" or (speaker == 1 and positions == [1, 2])):
            layout = "stereo"
        result = {**identity, "state": "configured", "speaker_arrangement_id": speaker, "channel_count": count,
                  "channel_configuration": layout, "native_speaker_position_codes": positions}
        for field in ("registered_native_label", "speaker_reader_source"):
            if reply.get(field) is not None:
                result[field] = reply[field]
        return result
    if reply.get("ok") is True and reply.get("native_bus_speaker_model_empty") is True:
        return {**identity, "state": "empty", "channel_count": 0}
    return {**identity, "state": "unknown", "error": reply.get("speaker_reader_error") or reply.get("error")
            or "The native speaker arrangement is unavailable."}


def read_track_configurations(session: MailboxSession, project: "Project", refs: list[str], kind: str = "audio") -> dict[str, dict]:
    """Get current layout per distinct native track ref. Never infer it from an imported clip or output bus."""
    if kind not in ("audio", "group", "fx", "auto") or any(not isinstance(ref, str) or not _REF.fullmatch(ref) for ref in refs):
        raise ValueError("Use Audio, Group or FX track references from the current project.")
    unique = list(dict.fromkeys(refs))
    result = {}
    caps = set(getattr(session, "capabilities", ()) or ())
    try:
        batch_layout = "inspect_project_track_channel_settings_batch" in caps
        # Bound work on each host turn, not the number of tracks a user can request.
        size = 32 if batch_layout else 4
        for start in range(0, len(unique), size):
            page = unique[start:start + size]
            if batch_layout and len(page) > 1:
                envelope = session.call(f"inspect_project_track_channel_settings_batch:{project.wire}"
                                        f":tracks={','.join(page)}:kind={kind}", defer=False)
                items = envelope.get("items")
                if (envelope.get("ok") is not True or not isinstance(items, list) or len(items) != len(page)
                        or any(not isinstance(item, dict) or item.get("track_ref") != ref
                               for ref, item in zip(page, items))):
                    raise BridgeError(envelope.get("error") or "The host track layout snapshot changed.",
                                      request_id=envelope.get("id"))
                for ref, item in zip(page, items):
                    result[ref] = _configuration_result(item, ref, kind)
                continue
            wires = [f"inspect_project_track_channel_settings:{project.wire}:track_ref={ref}:kind={kind}" for ref in page]
            batch = _txn.READ_BATCH and "read_batch" in caps and _txn.read_batchable(wires[0])
            if len(page) > 1 and (batch or "transaction" in caps):
                envelope, items = _txn.read_items(session, wires)
                if items is None or len(items) != len(page):
                    raise BridgeError(envelope.get("error") or "Incomplete channel layout read.",
                                      outcome="unknown", request_id=envelope.get("id"))
                for ref, item in zip(page, items):
                    result[ref] = _configuration_result(item, ref, kind)
            else:
                for ref, wire in zip(page, wires):
                    result[ref] = _configuration_result(session.call(wire), ref, kind)
    except BridgeError as exc:
        # A read timeout can still be reported as not_submitted. Keep it distinct
        # from a valid reply that says this particular track has no layout.
        issue = {"state": "unknown", "error": str(exc), "outcome": exc.outcome, "bridge_error": True}
        if exc.request_id is not None:
            issue["request_id"] = str(exc.request_id)
        for ref in unique:
            if ref not in result:
                result[ref] = dict(issue)
    return result


def read_track_configuration(session: MailboxSession, project: "Project", ref: str, kind: str = "audio") -> dict:
    return read_track_configurations(session, project, [ref], kind)[ref]


def read_bus_configuration(session: MailboxSession, project: "Project", ref: str, kind: str) -> dict:
    """Existing Group/FX callers still receive configured, empty or unknown."""
    return read_track_configuration(session, project, ref, kind)


def _mixed_batches(project: "Project", tracks: list[TrackSpec]) -> Iterator[tuple[str, list[str], list[str]]]:
    names: list[str] = []
    kinds: list[str] = []
    for track in tracks:
        if names and (len(names) == _NATIVE_BATCH
                      or len(_wire(project, "mixed", [*names, track.name], kinds=[*kinds, track.kind])) > _NATIVE_COMMAND_BYTES):
            yield "mixed", names, kinds
            names, kinds = [], []
        names.append(track.name)
        kinds.append(track.kind)
    if names:
        yield "mixed", names, kinds


def _batches(project: "Project", tracks: list[TrackSpec]) -> Iterator[tuple[TrackKind, list[str]]]:
    for (kind, layout), group in groupby(tracks, key=lambda track: (track.kind, track.channel_configuration)):
        names: list[str] = []
        limit = _NATIVE_COMMAND_BYTES - (_SETTINGS_RESERVE if kind in BUS_KINDS or layout else 0)
        for track in group:
            if names and (len(names) == _NATIVE_BATCH_BY_KIND.get(kind, _NATIVE_BATCH)
                          or len(_wire(project, kind, [*names, track.name])) > limit):
                yield kind, names
                names = []
            names.append(track.name)
        if names:
            yield kind, names


def _creation_batches(project: "Project", tracks: list[TrackSpec]):
    """An explicit speaker choice is shared by one homogeneous native request only."""
    mixed = _mixed_supported(project)

    def key(track: TrackSpec):
        if mixed and track.kind in MIXED_KINDS and track.channel_configuration is None:
            return "mixed", None
        return track.kind, track.channel_configuration

    for (mode, layout), group in groupby(tracks, key=key):
        run = list(group)
        if mode == "mixed" and len({t.kind for t in run}) > 1:
            for kind, names, kinds in _mixed_batches(project, run):
                yield kind, names, kinds, None
        else:
            for kind, names in _batches(project, run):
                yield kind, names, None, layout


def _current_tracks(session: MailboxSession, project: "Project") -> dict[str, dict]:
    from .host import TRACK_ROWS, checked

    frame = checked(session, f"{TRACK_ROWS}:{project.wire}")
    if (frame.get("active_root") != project.root or not isinstance(frame.get("tree"), list)
            or not all(frame.get(flag) is True for flag in ("formal_track_traversal_complete",
                "active_root_unchanged", "two_track_snapshots_stable", "history_unchanged"))):
        raise BridgeError("Cubase could not verify the project's current track tree.")
    rows = [node for node in frame["tree"] if node.get("formal_track_compatible") is True]
    by_ref = {node.get("event_ref"): node for node in rows}
    if len(by_ref) != len(rows) or any(not isinstance(ref, str) or not _REF.fullmatch(ref) for ref in by_ref):
        raise BridgeError("Cubase did not expose unique track identities.")
    return by_ref


def _undo_label(reply: dict, pid: int) -> str | None:
    label = reply.get("undo_label")
    if (reply.get("history_label_verified") is True and isinstance(label, str)
            and re.fullmatch(rf"Codex [a-z]+ track creation proof {pid} {reply['id']}", label)):
        return label
    return None


def create_tracks(session: MailboxSession, project: "Project", tracks: list[TrackSpec],
                  checkpoint: Callable[[], None] | None = None) -> CreateTracksResult:
    if not tracks:
        raise ValueError("Provide at least one track to create.")
    result: CreateTracksResult = {"status": "incomplete", "project_id": project.id,
                                  "requested_count": len(tracks), "tracks": [], "batches": []}
    # Deploy 33 (build 32): duplicate track names are allowed, as in Cubase; the bridge verifies the new tracks by
    # identity (exactly N new refs). No track-tree read before the first batch; one read after the last batch.
    seen: set[str] = set()
    # Pass 4: every kind's batch is queued first (they go as ONE transaction, one History entry, when the bridge has
    # transactions; each waits for the previous one), then each reply is verified in order as before.
    plans = []
    catalogs = {}  # Only for this creation call. The bridge checks the catalog token on every submit.
    for kind, names, kinds, explicit in _creation_batches(project, tracks):
        settings, speaker_id = "", None
        layout = explicit or ("stereo" if kind in BUS_KINDS and BUS_STEREO_ON_CREATE else None)
        if layout:
            if project.supports("inspect_track_creation_configurations"):
                try:
                    if kind not in catalogs:
                        catalogs[kind] = session.call(f"inspect_track_creation_configurations:{project.wire}:kind={kind}")
                    settings, speaker_id = _speaker_choice(catalogs[kind], kind, layout)
                except BridgeError as exc:
                    result.update(outcome="not_submitted", error=str(exc))
                    return result
            elif explicit:
                result.update(outcome="not_submitted",
                              error=f"This bridge cannot request a {explicit} {kind} track. Nothing was created.")
                return result
            else:
                result["warning"] = ("This bridge cannot set a Group/FX channel configuration: new Group/FX channels may "
                                     "have no channels and pass no audio. Check them with mixer_read before routing.")
        plans.append((kind, names, kinds, settings, speaker_id, layout))
    use_mixed = any(plan[0] == "mixed" for plan in plans)
    queued, failure, prev = [], None, None
    for kind, names, kinds, settings, _, _ in plans:
        try:
            prev = _txn.queued_write(session, _wire(project, kind, names, settings, kinds), checkpoint, after=prev)
        except BridgeError as exc:
            failure = exc
            break
        queued.append(prev)
    if failure is None and queued:
        from .batch_scope import prefetch
        from .host import TRACK_ROWS
        prefetch(session, f"{TRACK_ROWS}:{project.wire}")  # build 52: the read-back rides in the creation transaction
    read_interrupted = False
    for (kind, names, kinds, _, speaker_id, layout), reply in zip(plans, queued):
        kinds = kinds or [kind] * len(names)
        try:
            _txn.force(reply)
        except BridgeError as exc:
            failure = exc
            break
        request_id = str(reply["id"])
        settled = _txn.settled_text(reply)
        if settled:
            result.update(failed_request_id=request_id, error=settled,
                          outcome="unknown" if _txn.outcome_unknown(reply) else "not_submitted")
            if _txn.rolled_back(reply):
                result["tracks"], result["batches"] = [], []  # the whole call was rolled back: nothing stayed
            return result
        refs = reply.get("created_track_refs")
        if (reply.get("ok") is not True or reply.get("submitted") is not True
                or reply.get("operation") != "create_tracks" or reply.get("kind") != kind
                or (kind == "mixed" and reply.get("kinds") != kinds)
                or reply.get("created") is not True or reply.get("observed_created_count_complete") is not True
                or reply.get("observed_created_count") != len(names) or reply.get("created_track_names") != names
                or not isinstance(refs, list) or len(refs) != len(names)
                or not all(isinstance(ref, str) and _REF.fullmatch(ref) and ref not in seen for ref in refs)
                or len(set(refs)) != len(refs)):
            result.update(failed_request_id=request_id,
                          outcome="not_submitted" if reply.get("submitted") is False else "unknown",
                          error=reply.get("error") or "Cubase did not verify all requested tracks.")
            return result
        seen.update(refs)
        created = [{"id": f"{project.id}.{ref}", "name": name, "requested_kind": k, "_ref": ref}
                   for ref, name, k in zip(refs, names, kinds)]
        if speaker_id is not None:
            # The native creation reply verifies every new speaker model after Submit.
            # Older replies without that evidence can use the existing read-only lookup.
            config = reply.get("configuration") or {}
            submitted = reply.get("requested_channel_settings") or {}
            confirmed = (isinstance(config, dict) and isinstance(submitted, dict)
                         and submitted.get("post_Submit_native_readback_verified") is True
                         and config.get("available") is True and type(config.get("observed")) is int
                         and config["observed"] == speaker_id)
            observed = {}
            if not confirmed and not read_interrupted:
                observed = read_track_configurations(session, project, refs, kind)
                read_interrupted = any(row.get("bridge_error") for row in observed.values())
            for track, ref in zip(created, refs):
                actual = observed.get(ref, {})
                matched = (actual.get("state") == "configured" and actual.get("speaker_arrangement_id") == speaker_id
                           and actual.get("channel_configuration") == layout)
                track["channel_configuration"] = layout.title() if confirmed or matched else "unverified"
            if any(track["channel_configuration"] == "unverified" for track in created):
                detail = f"Cubase did not confirm {layout.title()} on every new {kind} track."
                if kind in BUS_KINDS:
                    detail += " A Group/FX bus without channels passes no audio."
                result["warning"] = (result.get("warning", "") + " " + detail).strip()
        batch: TrackCreationBatch = {"request_id": request_id, "track_ids": [track["id"] for track in created],
                                     "can_undo": _undo_label(reply, project.pid) is not None}
        result["tracks"].extend(created)
        result["batches"].append(batch)
    if failure is not None:
        result.update(outcome="unknown" if failure.outcome == "unknown" else "not_submitted", error=str(failure))
        if failure.request_id is not None:
            result["failed_request_id"] = str(failure.request_id)
        for track in result["tracks"]:
            track.pop("_ref", None)
        return result
    # One read-back of the tree after all batches: Cubase's own class family per new track (omitted for Marker tracks).
    try:
        after = {} if read_interrupted else _current_tracks(session, project)
    except BridgeError:
        after = {}
    wrong = []
    for track in result["tracks"]:
        family = (after.get(track.pop("_ref")) or {}).get("native_class_family")
        if family:
            track["native_kind"] = family
        want = _FAMILY.get(track["requested_kind"])
        if use_mixed and want and after and not str(family or "").startswith(want):
            wrong.append(f"{track['name']!r}: asked {track['requested_kind']}, Cubase made {family or 'unknown'}")
    result["status"] = "applied"
    if use_mixed:
        if len(plans) == 1:
            result["created_as"] = "one mixed-kind request (one Cubase History entry)"
        if wrong:
            # review R61: the bridge does not check each new track's class against its kind; this read-back does
            result.update(status="incomplete", error="Cubase made a different track type than asked: " + "; ".join(wrong))
    return result


def undo_track_creation(session: MailboxSession, project: "Project", creation_request_id: str,
                        checkpoint: Callable[[], None] | None = None) -> UndoTrackCreationResult:
    if not re.fullmatch(r"[1-9][0-9]{0,19}", creation_request_id):
        raise ValueError("Use a creation batch's request ID from create_tracks.")
    original = session.archived_result(int(creation_request_id))
    if (original.get("pid") != project.pid or original.get("thread") != project.thread
            or original.get("operation") != "create_tracks" or original.get("ok") is not True
            or original.get("submitted") is not True or original.get("created") is not True
            or original.get("observed_created_count_complete") is not True):
        raise BridgeError("No verified creation batch with that request ID is available in this Cubase session.")
    label, refs = _undo_label(original, project.pid), original.get("created_track_refs")
    names = original.get("created_track_names")
    if (label is None or not isinstance(refs, list) or not refs or not isinstance(names, list)
            or len(refs) != len(names) or len(refs) != original.get("observed_created_count")
            or any(not isinstance(ref, str) or not _REF.fullmatch(ref) for ref in refs)
            or len(refs) != len(set(refs))):
        raise BridgeError("Cubase did not record an exact history label and track set for the batch.")
    before = _current_tracks(session, project)
    if any(ref not in before or before[ref].get("name") != name for ref, name in zip(refs, names)):
        raise BridgeError("The created tracks no longer match this batch in the active project.")
    result: UndoTrackCreationResult = {"status": "unconfirmed", "creation_request_id": creation_request_id,
                                        "track_ids": [f"{project.id}.{ref}" for ref in refs]}
    wire = (f"undo_created_tracks:expected_pid={project.pid}:expected_root={project.root}"
            f":undo_label_hex={label.encode('ascii').hex()}")
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        if exc.request_id is not None:
            result["request_id"] = str(exc.request_id)
        result.update(status="unconfirmed" if exc.outcome == "unknown" else "refused", error=str(exc))
        return result
    result["request_id"] = str(reply["id"])
    if reply.get("top_is_bridge_owned") is False and reply.get("undo_performed") is False:
        result.update(status="refused", error="Another edit is at the top of the project's native history.")
        return result
    if not all(reply.get(flag) is True for flag in ("ok", "top_is_bridge_owned", "undo_called", "undo_result",
                                                    "history_top_moved", "redo_entry_is_the_undone_entry")):
        result["error"] = reply.get("error") or "Cubase did not confirm the original track creation was undone."
        return result
    try:
        after = _current_tracks(session, project)
    except BridgeError as exc:
        result["error"] = str(exc)
        return result
    if not set(refs).intersection(after):
        result["status"] = "applied"
        others = set(before).difference(after, refs)
        if others:
            result["other_removed_track_ids"] = [f"{project.id}.{ref}" for ref in before if ref in others]
    else:
        result["error"] = "Cubase still reports some of the tracks from the original creation."
    return result
