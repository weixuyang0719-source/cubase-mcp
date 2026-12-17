"""Find WAV tables from the configured read-only catalog. Explicit roots bypass the catalog."""

import os
import sqlite3
from contextlib import closing
from pathlib import Path

from . import synth_wave, synth_paths
from .core.sound_library import sound_index_path


def library(studio, query="", offset=0, limit=40):
    # Do not initialize the host, rescan the sample folders or create a database.
    sounds = getattr(studio, "__dict__", {}).get("sounds")
    db = Path(getattr(sounds, "db_path", None) or sound_index_path())
    roots = []
    rows = {}
    issue = None
    if db.is_file():
        try:
            with closing(
                sqlite3.connect(db.resolve().as_uri() + "?mode=ro", uri=True, timeout=0.3)
            ) as con:
                sql = r"""select path,sound_id,root from sounds where ext='.wav'
                 and (path like '%\Tables\%' or path like '%/Tables/%' or path like '%wavetable%')"""
                for path, sid, base in con.execute(sql):
                    p = Path(path)
                    root = next(
                        (
                            k
                            for k in p.parents
                            if k.name.casefold() in ("tables", "wavetables", "wavetable")
                        ),
                        None,
                    )
                    if root is None and not any("wavetable" in k.name.casefold() for k in p.parents):
                        continue
                    if root is None:
                        root = Path(base) if base and p.is_relative_to(Path(base)) else p.parent
                    if root not in roots:
                        roots.append(root)
                    if query.casefold() not in p.relative_to(root).as_posix().casefold():
                        continue
                    rows[os.path.normcase(str(p))] = (p, root, sid)
        except sqlite3.Error as exc:
            issue = str(exc)
    doc = synth_paths.folder("Documents")
    for k in (
        doc / "Xfer/Serum 2 Presets/Tables",
        doc / "Xfer/Serum Presets/Tables",
        doc / "Vital/User/Wavetables",
    ):
        if k in roots or not k.is_dir():
            continue
        roots.append(k)
        for p in k.rglob("*.wav"):
            if query.casefold() in p.relative_to(k).as_posix().casefold():
                rows.setdefault(os.path.normcase(str(p)), (p, k, None))
    found = sorted(
        rows.values(),
        key=lambda row: (row[0].stem.casefold() != query.casefold(), str(row[0]).casefold()),
    )
    page = found[offset : None if limit is None else offset + limit]
    data = []
    for p, root, sid in page:
        row = dict(
            name=p.stem,
            path=str(p),
            relative=p.relative_to(root).as_posix(),
            root=str(root),
            sound_id=sid,
        )
        try:
            row.update(bytes=p.stat().st_size, available=p.is_file())
        except OSError:
            row["available"] = False
        data.append(row)
    info = dict(
        status="ok",
        scope="indexed_tables_and_user_wavetable_folders",
        roots=list(map(str, roots)),
        total=len(rows),
        offset=offset,
        next_offset=offset + len(page) if page and offset + len(page) < len(rows) else None,
        tables=data,
    )
    if issue:
        info["catalog_error"] = issue
    if not data:
        info["hint"] = "Pass roots=[...] to search a known folder directly, or use the full WAV path."
    return info


def search(studio, j):
    if (
        type(j.get("offset", 0)) != int
        or j.get("offset", 0) < 0
        or (j.get("limit") is not None and (type(j["limit"]) != int or j["limit"] <= 0))
    ):
        raise ValueError("Choose a nonnegative offset and positive page size")
    if not isinstance(j.get("query", ""), str):
        raise ValueError("query must be a name or fragment")
    if "roots" not in j:
        return library(studio, j.get("query", ""), j.get("offset", 0), j.get("limit", 40))
    if not isinstance(j["roots"], list):
        raise ValueError("roots is a list of folders")
    r = synth_wave.search(j["roots"], j.get("query", ""), j.get("offset", 0), j.get("limit"))
    offset = j.get("offset", 0)
    n = offset + len(r["tables"])
    r.update(scope="explicit_roots", offset=offset, next_offset=n if n < r["total"] else None)
    return r


def resolve(studio, e):
    if e.get("op") != "wave" or e.get("path"):
        return e
    if not e.get("query"):
        raise ValueError("wave takes a WAV path or a unique table query")
    row = search(
        studio, dict(query=e["query"], limit=None, **({"roots": e["roots"]} if "roots" in e else {}))
    )
    candidates = row["tables"]
    exact = [x for x in candidates if x["name"].casefold() == e["query"].casefold()]
    hits = exact or candidates
    if len(hits) != 1:
        raise ValueError(
            f"{len(hits)} possible WAV tables for {e['query']!r}. "
            + ("Examples: " + " | ".join(str(q["path"]) for q in hits[:4]) + ". " if hits else "")
            + "Use search, then supply the desired path."
        )
    hit = hits[0]
    resolved = dict(e, path=hit["path"])
    # Serum stores paths relative to Tables. Never guess a link from an unrelated WAV root.
    root = Path(hit["root"])
    if e.get("embed") is False and "root" not in e and root.name.casefold() == "tables":
        resolved["root"] = str(root)
    return resolved
