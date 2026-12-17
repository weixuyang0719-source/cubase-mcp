"""Nexus native ARP presets. Standard file handling only, no bank decoding, DAW or plug-in."""

from __future__ import annotations

import ntpath
import os
import stat
from hashlib import sha256
from pathlib import Path, PureWindowsPath

_HEADER = b"NEXUS4.0 ArpPres"
_HINT = (
    "To load a visible User preset, use edit or apply with edits=[{'op':'arp','layer':1,'preset':'<name>'}]. "
    "The private NEXUS editor handles the double-click. "
    "A file outside that library must first be copied there, for example with install_as. "
    "This operation does not open Nexus or load a preset."
)
_ERRORS = (ValueError, TypeError, OSError, OverflowError, RuntimeError)


def _library():
    from .synth_paths import folder

    return folder("PublicDocuments") / "reFX" / "User Content" / "nexus" / "User presets"


def _reserved(s):
    if hasattr(ntpath, "isreserved"):
        return ntpath.isreserved(s)
    return (
        PureWindowsPath(s).is_reserved()
        or s.endswith((" ", "."))
        or any(c in '<>:"/\\|?*' or ord(c) < 32 for c in s)
    )


def _filename(value, *, optional_suffix=False):
    raw = os.fspath(value)
    if (
        not isinstance(raw, str)
        or not raw.strip()
        or raw in (".", "..")
        or "/" in raw
        or "\\" in raw
        or _reserved(raw)
    ):
        raise ValueError("Use a single valid Windows filename for a Nexus .nap")
    if optional_suffix and not PureWindowsPath(raw).suffix and not raw.casefold().endswith(".nap"):
        raw += ".nap"
    if not raw.casefold().endswith(".nap") or not raw[:-4].strip(". ") or _reserved(raw):
        raise ValueError("Expected a .nap file with a nonempty name")
    return raw


def _path(value):
    # Reject relative drive names, ADS/device/UNC forms and parent traversal
    # before any call that could follow a link or consult a remote filesystem.
    text = os.fspath(value)
    if not isinstance(text, str) or not text.strip() or "\x00" in text:
        raise ValueError("Expected a local .nap path")
    windows = PureWindowsPath(text)
    if (
        windows.drive.startswith("\\\\")
        or (windows.drive and not windows.is_absolute())
        or (os.name == "nt" and windows.root and not windows.drive)
    ):
        raise ValueError("Use a local absolute file path or a relative .nap name")
    names = windows.parts[1:] if windows.anchor else windows.parts
    if not names or any(n in (".", "..") or _reserved(n) for n in names):
        raise ValueError("Invalid local path or parent traversal in .nap path")
    if text.endswith(("/", "\\")):
        raise ValueError("Expected a .nap file, not a folder")
    return Path(text)


def _link(st):
    return stat.S_ISLNK(st.st_mode) or bool(
        getattr(st, "st_file_attributes", 0) & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
    )


def _no_links(path):
    current = Path(path.anchor)
    for piece in path.parts[1:]:
        current = current / piece
        try:
            if _link(current.lstat()):
                raise ValueError(f"Symlink, junction or reparse point in preset path: {current}")
        except FileNotFoundError:
            break


def _strict_path(path, root, *, inside):
    path = path.absolute()
    _no_links(path)
    # Resolve the parent, not a potentially dangling final filename.
    full = path.parent.resolve() / path.name
    if inside and not full.is_relative_to(root):
        raise ValueError("Preset path escapes the native library")
    if not inside and full.is_relative_to(root):
        raise ValueError("Writing under User presets requires install_as with a new filename")
    return full


def _source(value, root):
    p = _path(value)
    absolute = p.is_absolute()
    name = _filename(p.name, optional_suffix=not absolute)
    if absolute:
        _no_links(p)
        return p.parent.resolve() / name
    return _strict_path(root / p.with_name(name), root, inside=True)


def _destination(key, value, root):
    if key == "install_as":
        p = root / _filename(value, optional_suffix=True)
        dest = _strict_path(p, root, inside=True)
        if dest.parent != root:
            raise ValueError("install_as accepts only a new library filename")
        return dest
    p = _path(value)
    _filename(p.name)
    return _strict_path(p, root, inside=False)


def _inspect(p, root, check, *, copy=False):
    _no_links(p)
    if not p.is_file():
        raise ValueError(f"Preset file not found: {p}")
    digest = sha256()
    chunks = []
    with p.open("rb") as stream:
        before = os.fstat(stream.fileno())
        head = stream.read(len(_HEADER))
        if head != _HEADER or before.st_size <= len(_HEADER):
            raise ValueError(f"Unrecognized or empty Nexus ARP preset: {p.name}")
        digest.update(head)
        while True:
            check()
            block = stream.read(1 << 20)
            if not block:
                break
            digest.update(block)
            if copy:
                chunks.append(block)
        after = os.fstat(stream.fileno())
    if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
        raise ValueError(f"Preset changed while reading: {p}")
    local = p.is_relative_to(root)
    meta = dict(
        name=p.stem,
        filename=p.name,
        path=str(p),
        in_library=local,
        relative=p.relative_to(root).as_posix() if local else None,
        bytes=before.st_size,
        mtime_ns=before.st_mtime_ns,
        sha256=digest.hexdigest(),
        header=_HEADER.decode("ascii"),
        available=True,
    )
    return meta, head + b"".join(chunks) if copy else None


def _count(value, key):
    try:
        result = int(value)
        if isinstance(value, bool) or result < 0 or (not isinstance(value, str) and result != value):
            raise ValueError
        return result
    except (TypeError, ValueError, OverflowError) as e:
        raise ValueError(f"{key} must be a nonnegative integer") from e


def _search(j, root, check):
    query = j.get("query", "")
    if not isinstance(query, str):
        raise ValueError("query must be text")
    needle = query.casefold().replace("\\", "/")
    offset = _count(j.get("offset", 0), "offset")
    limit = j.get("limit", 40)
    if limit is not None:
        limit = _count(limit, "limit")
    exists = root.is_dir()
    if root.exists() and not exists:
        raise ValueError("Nexus User presets is not a directory")
    folders = [root] if exists else []
    paths = []
    skipped = []
    while folders:
        check()
        folder = folders.pop()
        _no_links(folder)
        try:
            with os.scandir(folder) as entries:
                for index, item in enumerate(entries):
                    if not index % 64:
                        check()
                    try:
                        st = item.stat(follow_symlinks=False)
                        if _link(st):
                            skipped.append(dict(path=item.path, reason="link_or_reparse_point"))
                        elif stat.S_ISDIR(st.st_mode):
                            folders.append(Path(item.path))
                        elif stat.S_ISREG(st.st_mode) and item.name.casefold().endswith(".nap"):
                            p = Path(item.path)
                            if needle in p.relative_to(root).as_posix().casefold():
                                paths.append(p)
                    except OSError as exc:
                        skipped.append(dict(path=item.path, reason=str(exc)))
        except PermissionError as exc:
            skipped.append(dict(path=str(folder), reason=str(exc)))
    paths.sort(
        key=lambda p: (needle not in (p.stem.casefold(), p.name.casefold()), str(p).casefold(), str(p))
    )
    page = paths[offset : None if limit is None else offset + limit]
    rows = []
    for p in page:
        check()
        try:
            _filename(p.name)
            row, _ = _inspect(p, root, check)
        except _ERRORS as exc:
            row = dict(
                name=p.stem,
                filename=p.name,
                path=str(p),
                relative=p.relative_to(root).as_posix(),
                in_library=True,
                available=False,
                error=str(exc),
            )
        rows.append(row)
    nxt = offset + len(rows)
    return dict(
        status="ok",
        query=query,
        total=len(paths),
        limit=limit,
        offset=offset,
        presets=rows,
        skipped=skipped,
        root_exists=exists,
        next_offset=nxt if rows and nxt < len(paths) else None,
    )


def _context(root):
    return dict(
        native_file=True,
        format="nap",
        root=str(root),
        native_imported=False,
        loaded=False,
        cubase_changed=False,
        host_state="not_submitted",
        hint=_HINT,
    )


# No editing of the opaque preset payload. Keep read-only jobs free of
# directory creation and fail closed on requests mixing .mid and .nap.
_FIELDS = {
    "action",
    "plugin",
    "synth",
    "detail",
    "include_capabilities",
    "native",
    "layer",
    "mode",
    "query",
    "offset",
    "limit",
    "source",
    "source_sha256",
    "output",
    "install_as",
}


def _one(j, root, check, *, allow_search):
    check()
    unsupported = set(j) - _FIELDS
    if unsupported:
        raise ValueError("Unsupported .nap fields: " + ", ".join(sorted(map(str, unsupported))))
    if j.get("action", "arp") != "arp" or j.get("native", True) is not True:
        raise ValueError("Use action='arp', native=true for a native Nexus .nap")
    result = dict(_context(root), layer=j.get("layer"), mode_intent=j.get("mode"))
    requests = {k: j[k] for k in ("output", "install_as") if j.get(k) is not None}
    if j.get("source") is None:
        if requests or not allow_search or j.get("source_sha256") is not None:
            raise ValueError("Supply an explicit .nap source. Search results are never auto-selected.")
        return {**result, **_search(j, root, check)}
    if any(k in j for k in ("query", "offset", "limit")):
        raise ValueError("Use query/offset/limit for searching or an explicit source for a file")
    src = _source(j["source"], root)
    meta, data = _inspect(src, root, check, copy=bool(requests))
    digest = meta["sha256"]
    if j.get("source_sha256") is not None and str(j["source_sha256"]).casefold() != digest:
        raise ValueError("The requested source_sha256 does not match the current file")
    result.update(
        status="ok", source=str(src), file=meta, sha256=digest, source_sha256=digest, bytes=meta["bytes"]
    )
    if not requests:
        return result
    # Preflight all names without touching the destinations. Mode xb is the
    # actual no-overwrite guarantee, including concurrent creators.
    targets = {key: _destination(key, v, root) for key, v in requests.items()}
    for path in targets.values():
        if path.exists():
            raise FileExistsError(f"Preset destination already exists: {path}")
    check()
    result.update(copies={}, installed=False)
    for key, path in targets.items():
        try:
            if _destination(key, requests[key], root) != path:
                raise ValueError("Preset destination changed during the operation")
            path.parent.mkdir(parents=True, exist_ok=True)
            if _destination(key, requests[key], root) != path:
                raise ValueError("Preset destination changed during directory creation")
            with path.open("xb") as file:
                result["copies"][key] = dict(path=str(path), verified=False)
                if file.write(data) != len(data):
                    raise OSError("Short write creating preset")
            actual, _ = _inspect(path, root, lambda: None)
            if actual["sha256"] != digest:
                raise OSError("New preset does not match the source bytes")
            result["copies"][key] = dict(actual, verified=True)
            if key == "install_as":
                result.update(install_as=path.name, installed_path=str(path), installed=True)
            else:
                result.update(output=str(path))
        except _ERRORS as exc:
            result.update(status="incomplete", failed_field=key, error=str(exc) or type(exc).__name__)
            return result
    result["status"] = "saved"
    return result


class _Interrupted(Exception):
    pass


def arp(j=None, cp=None, **kwargs):
    """Find, inspect or copy original .nap files. No plug-in side effects."""
    if j is not None and not isinstance(j, dict):
        raise ValueError("Expected a native arp job")
    args = {**(j or {}), **kwargs}

    def check():
        if cp:
            try:
                cp()
            except Exception as exc:
                raise _Interrupted() from exc

    try:
        check()
        root = _path(_library())
        _no_links(root)
        root = root.resolve()
        layers = args.pop("layers", None)
        if layers is None:
            return _one(args, root, check, allow_search=True)
        if not isinstance(layers, dict) or not layers:
            raise ValueError("layers expects a mapping of layer labels to file jobs")
        if len(layers) > 1 and any(k in args for k in ("output", "install_as")):
            raise ValueError("Use a separate output/installation filename for each layer")
        out = {}
        for label, spec in layers.items():
            check()
            try:
                if isinstance(spec, str):
                    spec = {"source": spec}
                if not isinstance(spec, dict):
                    raise ValueError("Expected a layer object or a source name")
                out[label] = _one({**args, **spec, "layer": label}, root, check, allow_search=False)
            except _ERRORS as exc:
                out[label] = dict(
                    _context(root), layer=label, status="incomplete", error=str(exc) or type(exc).__name__
                )
        ok = all(row["status"] in ("ok", "saved") for row in out.values())
        return dict(_context(root), status="ok" if ok else "incomplete", layers=out)
    except _Interrupted as stop:
        raise stop.__cause__ from None
