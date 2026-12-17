"""File-side discovery and optional metadata hints for Cubase track presets.

No host session, content index or decoded plug-in state. A path is sufficient
for native loading even when this version of the preview cannot read it.
"""
from __future__ import annotations

from collections import defaultdict
from collections.abc import Iterable
import os
from ..system_paths import folder as system_folder
from pathlib import Path
import re
import unicodedata
import xml.etree.ElementTree as ET

_SUFFIX = ".trackpreset"
_Path = str | os.PathLike[str]
_Paths = _Path | Iterable[_Path]


def _paths(values: _Paths):
    if isinstance(values, (str, os.PathLike)):
        values = [values]
    for value in values:
        raw = os.fspath(value)
        if not raw.strip():
            raise ValueError("Supply a nonempty track preset name or path.")
        path = Path(raw)
        # Expand only the documented directory shorthand. Other environment
        # variables and dollar signs may be literal parts of a preset name.
        if len(path.parts) > 1 and path.parts[0].casefold() == "%appdata%" and os.environ.get("APPDATA"):
            path = Path(os.environ["APPDATA"], *path.parts[1:])
        yield path.expanduser() if len(path.parts) > 1 and path.parts[0] == "~" else path


def _fold(text: str) -> str:
    return unicodedata.normalize("NFC", text).casefold()


def _catalog(roots: _Paths | None):
    roaming = system_folder("APPDATA")
    default = Path(roaming) / "Steinberg" / "Track Presets" / "Multi"
    directories = [default]
    if roots is not None:
        directories.extend(_paths(roots))
    files = defaultdict(set)
    warnings = []
    for root in dict.fromkeys(p.absolute() for p in directories):
        def on_error(error):
            if not (root == default and isinstance(error, FileNotFoundError)):
                warnings.append(str(error))

        for folder, subdirs, names in root.walk(on_error=on_error):
            # Path.walk skips symlinks. Do not recurse through Windows junctions either.
            subdirs[:] = [name for name in subdirs if not (folder / name).is_junction()]
            for name in names:
                if name.casefold().endswith(_SUFFIX):
                    path = folder / name
                    files[path].add(path.relative_to(root).as_posix())
    return files, warnings


def search_track_presets(query: str = "", *, roots: _Paths | None = None, offset: int = 0,
                         limit: int | None = 20, preview: bool = False) -> dict:
    """Match all words in any order in names/subfolders. Open only requested page previews."""
    if offset < 0 or (limit is not None and limit < 1):
        raise ValueError("Use offset >= 0 and a positive page size.")
    files, warnings = _catalog(roots)
    phrase = _fold(query.strip()).removesuffix(_SUFFIX)
    words = re.findall(r"[^\W_]+", phrase) or [phrase]
    def matches_words(relative):
        name = _fold(relative[:-len(_SUFFIX)])
        return all(word in name for word in words)

    matches = [p for p, relatives in files.items() if any(map(matches_words, relatives))]
    matches.sort(key=lambda p: (_fold(p.stem) != phrase, _fold(p.stem), _fold(str(p))))
    results = []
    for path in matches[offset:None if limit is None else offset + limit]:
        row = {"path": str(path), "name": path.stem}
        if preview:
            row["preview"] = preview_track_preset(path)
        results.append(row)
    end = offset + len(results)
    page = dict(total=len(matches), offset=offset, results=results,
                next_offset=end if end < len(matches) else None)
    if warnings:
        page["warnings"] = warnings
    return page


def resolve_track_presets(presets: _Paths, *, roots: _Paths | None = None) -> list[str]:
    """Keep order and repeated instances. Scan at most once, never for full paths alone."""
    by_name = None
    paths = []
    for path in _paths(presets):
        if not path.is_absolute():
            if by_name is None:
                files, warnings = _catalog(roots)
                if warnings:
                    raise ValueError("Cannot check for duplicate names. Supply the full .trackpreset path. "
                                     + " ".join(warnings))
                by_name = defaultdict(list)
                for file, relatives in files.items():
                    for key in {_fold(name) for name in (file.name, *relatives)}:
                        by_name[key].append(file)
            key = _fold(path.as_posix()).removesuffix(_SUFFIX) + _SUFFIX
            candidates = by_name.get(key, [])
            if len(candidates) > 1:
                raise ValueError(f"Ambiguous track preset {str(path)!r}. Supply one full path from "
                                 + ", ".join(sorted(map(str, candidates))))
            if not candidates:
                raise ValueError(f"Track preset {str(path)!r} not found. Search by words or supply its full .trackpreset path.")
            path = candidates[0]
        if path.suffix.casefold() != _SUFFIX or not path.is_file():
            raise ValueError(f"Supply an existing .trackpreset file. Got {str(path)!r}.")
        paths.append(str(path))
    return paths


def resolve_track_preset(preset: _Path, *, roots: _Paths | None = None) -> str:
    return resolve_track_presets([preset], roots=roots)[0]


class _Metadata(ET.TreeBuilder):
    # Cubase stores metadata in attributes, and large plug-in blobs in text.
    def data(self, data):
        pass

    def doctype(self, *args):
        raise ValueError("A DTD is outside the supported metadata format.")


def _value(element, path: str) -> str | None:
    field = element.find(path) if element is not None else None
    return field.get("value") if field is not None else None


def _uid(element, path: str = "int[@name='Bus UID']") -> int | None:
    value = _value(element, path)
    return int(value) if value and value.isdecimal() else None


def _plugin(plugin) -> tuple[str | None, str | None]:
    name = (_value(plugin, "string[@name='Original Plugin Name']") or
            _value(plugin, "string[@name='Plugin Name']"))
    guid = _value(plugin, "member[@name='Plugin UID']/string[@name='GUID']")
    return name, guid.upper() if guid and re.fullmatch("[0-9a-fA-F]{32}", guid) else None


def _track(index: int, item, device) -> dict:
    kind = (_value(item, "string[@name='tracktype']") or "unknown").casefold()
    # Cubase also labels a group as 'Audio'. Use its device identifier, never its user name.
    device_id = _value(device, "string[@name='IDString']")
    kind = {"GroupChannel": "group", "FXChannel": "fx"}.get(device_id, kind)
    name = _value(device, "member[@name='Name']/string[@name='String']") or ""
    instrument, class_id = _plugin(device.find("member[@name='Synth Slot']/member[@name='Plugin']"))
    inserts = []
    # Only the main channel. Synth Slot/Output Channels can mirror the same inserts.
    slots = device.findall("member[@name='InsertFolder']/list[@name='Slot']/item")
    for slot, row in enumerate(slots, 1):
        plugin = row.find("member[@name='Plugin']")
        if plugin is not None:
            label, uid = _plugin(plugin)
            inserts.append(dict(slot=slot, name=label or "", class_id=uid))
    return dict(index=index, name=name, kind=kind, instrument=instrument,
                instrument_class_id=class_id, inserts=inserts)


def _metadata(root) -> dict:
    if root.tag != "trackpreset":
        raise ValueError("Unknown track preset format.")
    objects = {obj.get("ID"): obj for obj in root.findall("obj") if obj.get("ID")}
    refs = {ref.get("name"): objects.get(ref.get("ID")) for ref in root.findall("rootObjects/root")}
    data = refs.get("trackattributes")
    rows = data.findall("list[@name='trackdata']/item") if data is not None else []
    if not rows:
        raise ValueError("No recognized track list in this preset.")
    # Bus UIDs are local to the preset. Never reuse them as live track or routing IDs.
    buses = defaultdict(list)
    external = refs.get("externalrouting")
    if external is not None:
        for bus in external.findall("member[@name='Audio']/list[@name='Bus']/item"):
            if uid := _uid(bus):
                buses[uid].append(("external", None, _value(bus, "string[@name='Name']")))
    tracks = []
    devices = []
    for index, row in enumerate(rows, 1):
        device = row.find("obj[@name='Track Device']/member[@name='DeviceAttributes']")
        if device is None:
            device = ET.Element("missing")
        track = _track(index, row, device)
        tracks.append(track)
        devices.append(device)
        if uid := _uid(device.find("member[@name='OwnInputBus']")):
            buses[uid].append(("internal", index, track["name"]))

    for track, device in zip(tracks, devices):
        uid = _uid(device, "member[@name='OutputBusValue']/int[@name='Value']")
        track["output"] = None
        if uid is not None:
            matches = buses.get(uid, [])
            scope, target, name = matches[0] if len(matches) == 1 else ("unresolved", None, None)
            track["output"] = dict(bus_uid=uid, scope=scope, track_index=target, name=name)
    media = _value(refs.get("metadata"), "member[@name='Additional Attributes']/string[@name='MediaType']")
    return dict(status="available", media_type=media, track_count=len(tracks), tracks=tracks)


def preview_track_preset(path: _Path) -> dict:
    """Read best-effort file hints independently of resolution and host verification."""
    try:
        return _metadata(ET.parse(path, parser=ET.XMLParser(target=_Metadata())).getroot())
    except (OSError, ET.ParseError, LookupError, ValueError, OverflowError) as exc:
        return dict(status="unavailable", track_count=None, tracks=[], reason=str(exc))
