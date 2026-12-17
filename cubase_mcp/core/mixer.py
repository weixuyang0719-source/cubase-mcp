"""Read the current project's native mixer channels and their observed controls."""

from math import isfinite
import re
from weakref import ref
from typing import TYPE_CHECKING, Literal, TypedDict

from .mailbox import BridgeError, MailboxSession

if TYPE_CHECKING:
    from .host import Project


class MixerChannel(TypedDict):
    id: str
    name: str | None
    role: str | None
    volume_db: float | Literal["negative_infinity"] | None
    pan_normalized: float | None
    mute: bool | None
    solo: bool | None
    solo_defeat: bool | None
    automation_read: bool | None
    automation_write: bool | None
    record_enable: bool | None
    monitor: bool | None


class MixerState(TypedDict):
    project_id: str
    total_channels: int
    complete: bool
    channels: list[MixerChannel]


_KEYS = {"volume_db": "volume", "pan_normalized": "panner:panX", "mute": "mute", "solo": "solo",
         "solo_defeat": "soloDefeat", "automation_read": "readEnable", "automation_write": "writeEnable",
         "record_enable": "recordEnable", "monitor": "monitor"}
_NATIVE_ID = re.compile(r"[1-9a-f][0-9a-f]{0,15}-([1-9][0-9]{0,9})")
_AUDIO_FADER_ROLES = {"InputChannel", "OutputChannel", "AudioChannel", "Synth", "FxChannel", "GroupChannel"}  # Group: blind r27


def _volume_db(cell: dict, role: str | None) -> float | Literal["negative_infinity"] | None:
    # The parameter's raw value is a fader position; Cubase formats its musical dB value.
    text = cell.get("display")
    if not isinstance(text, str):
        return None
    text = text.strip().lower()
    if role not in _AUDIO_FADER_ROLES and not text.endswith("db"):
        return None
    text = text.removesuffix("db").strip().replace("−", "-")
    if text in ("-oo", "-∞", "-inf", "-infinity"):
        return "negative_infinity"
    if re.fullmatch(r"[+-]?[0-9]+(?:[.,][0-9]+)?", text):
        value = float(text.replace(",", "."))
        if isfinite(value):
            return value
    return None


def _channel(row: dict, project_id: str) -> MixerChannel:
    native_id = row.get("track_id")
    match = _NATIVE_ID.fullmatch(native_id) if isinstance(native_id, str) else None
    if match is None or type(row.get("serial")) is not int or row["serial"] != int(match[1]):
        raise BridgeError("Cubase returned a mixer channel without a verified identity.")
    cells = {}
    controls = row.get("controls")
    for cell in controls if isinstance(controls, list) else []:
        field = cell.get("field") if isinstance(cell, dict) else None
        if not isinstance(field, str) or field not in _KEYS:
            continue
        raw = cell.get("raw")
        # A duplicate observation has no unique binding for this control.
        known = (field not in cells and cell.get("key") == _KEYS[field] and cell.get("available") is True
                 and cell.get("display_whole") is True and type(raw) in (int, float) and isfinite(raw))
        cells[field] = cell if known else {}

    def switch(field: str) -> bool | None:
        value = cells.get(field, {}).get("raw")
        return bool(value) if value in (0, 1) else None

    pan = cells.get("pan_normalized", {}).get("raw")
    role = row.get("kind") if isinstance(row.get("kind"), str) else None
    return MixerChannel(id=f"{project_id}.{native_id}", name=row.get("name") if isinstance(row.get("name"), str) else None,
                        role=role, volume_db=_volume_db(cells.get("volume_db", {}), role),
                        pan_normalized=pan if pan is not None and 0 <= pan <= 1 else None,
                        mute=switch("mute"), solo=switch("solo"), solo_defeat=switch("solo_defeat"),
                        automation_read=switch("automation_read"), automation_write=switch("automation_write"),
                        record_enable=switch("record_enable"), monitor=switch("monitor"))


class _ObservedMixer(dict):
    """Weak-referenceable so the last raw frame dies with its public observation."""
    __slots__ = ("__weakref__",)


_LAST_READ = None


def _release(owner):
    global _LAST_READ
    if _LAST_READ is not None and _LAST_READ[0] is owner:
        _LAST_READ = None


def controls_wire(project: "Project") -> str:
    """All nine controls and solo context. Use a full frame if already fetched here."""
    from . import batch_scope
    full = "inspect_mixer_channel_state"
    reduced = "inspect_mixer_controls_state"
    if reduced not in getattr(project, "capabilities", ()) or batch_scope.has_cached_read(full):
        return full
    return reduced


def read_mixer_state(session: MailboxSession, project: "Project", *, controls_only=False) -> MixerState:
    global _LAST_READ
    _LAST_READ = None  # Release the earlier frame before reading a replacement.
    raw = session.call(controls_wire(project) if controls_only else "inspect_mixer_channel_state")
    state = _ObservedMixer(parse_mixer_state(raw, project))
    _LAST_READ = (ref(state, _release), raw)
    return state


def raw_of(state: MixerState) -> dict | None:
    """Only the exact still-live observation can supply a raw edit/restore frame."""
    last = _LAST_READ
    return last[1] if last is not None and last[0]() is state else None


def parse_mixer_state(frame: dict, project: "Project") -> MixerState:
    if (frame.get("ok") is not True or frame.get("read_only") is not True
            or type(frame.get("writes_performed")) is not int or frame["writes_performed"] != 0
            or frame.get("same_project_verified") is not True or frame.get("active_root") != project.root
            or frame.get("pid") != project.pid or frame.get("thread") != project.thread
            or frame.get("build_id") != project.build_id):
        raise BridgeError("Cubase could not verify the mixer for the active project.")
    rows, reported, total = frame.get("channels"), frame.get("channels_reported"), frame.get("channels_total")
    if (not isinstance(rows, list) or any(not isinstance(row, dict) for row in rows)
            or type(total) is not int or type(reported) is not int or not len(rows) == reported <= total):
        raise BridgeError("Cubase returned inconsistent mixer channel counts.")
    channels = [_channel(row, project.id) for row in rows]
    if len({channel["id"] for channel in channels}) != len(channels):
        raise BridgeError("Cubase returned duplicate mixer channel identities.")
    complete = (reported == total and frame.get("complete_channel_census") is True
                and frame.get("partial_observation") is False)
    return MixerState(project_id=project.id, total_channels=total, complete=complete, channels=channels)
