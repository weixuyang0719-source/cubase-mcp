"""P0 unified Kontakt 8 sound resolution, content checking, drop lifecycle, and session ledger.

Fixes the path vs sound_id vs name split:
- Absolute `preset_path`, `sound_id`, and exact `name` for `.nki`, `.nksn`, `.nkm` all pass through
  ONE canonical resolver (`resolve_kontakt_target`) and ONE routing verdict (`route_for` +
  `check_kontakt_content` + `inspect_kontakt_file`).
- Multi-library duplicate names NEVER silently pick a namesake substitute; they return
  `status="ambiguous"` with full candidate disambiguation.
- Reuses `plugin_file_drop`, `drop_recovery`, and Progress/finish_load semantics without
  auto-dismissing dialogs, without replaying unknown writes, and without claiming target identity
  from plugin class or byte length alone.
"""

from __future__ import annotations

from dataclasses import dataclass, field
import os
from pathlib import Path
import time
from typing import Any

from .kontakt_codec import (
    KONTAKT_CLASS_ID,
    KONTAKT_EXTS,
    KontaktContentVerdict,
    KontaktFileInfo,
    check_kontakt_content,
    inspect_kontakt_file,
)


def is_kontakt_ext(ext: str | None) -> bool:
    return (ext or "").lower() in KONTAKT_EXTS


def is_kontakt_path(path: str | os.PathLike | None) -> bool:
    if not path:
        return False
    return Path(path).suffix.lower() in KONTAKT_EXTS


def is_kontakt_class(class_id: str | None) -> bool:
    return (class_id or "").strip().upper() == KONTAKT_CLASS_ID


def infer_library_name(path: str | Path, file_info: KontaktFileInfo | None = None) -> str:
    """Best-effort human library label from DSIN(0x6c) metadata or `<Library>/Instruments/...` path."""
    if file_info:
        from .kontakt_profiles import match_library_profile
        family = match_library_profile(snpid=file_info.snpid)
        if family:
            return family.library_name
    if file_info and file_info.metadata.get("library") and not str(file_info.metadata["library"]).startswith(("\\@", "@")):
        return str(file_info.metadata["library"])
    p = Path(path)
    for anc in p.parents:
        if anc.name.casefold() in ("instruments", "snapshots", "multis", "patches"):
            if anc.parent.name:
                return anc.parent.name
    return p.parent.name or "Unknown Library"


# ---- Session Rack Ledger (in-memory observed context per CubaseStudio instance) ------------------------------

@dataclass
class ObservedSlotEntry:
    slot_index: int  # 1-based Rack slot index
    slot_uid: str
    instrument_name: str
    path: str | None = None
    sound_id: str | None = None
    library: str | None = None
    snpid: str | None = None
    active_snapshot: str | None = None
    active_snapshot_path: str | None = None
    midi_port: str = "unknown"
    midi_channel: int | str = "unknown"  # 1..16 | "omni" | "unknown"
    output: str = "unknown"
    key_range: dict[str, Any] | str = "unknown"
    nks_pages: list[str] = field(default_factory=list)
    nks_parameters: list[dict[str, Any]] = field(default_factory=list)
    custom_bindings: list[dict[str, Any]] = field(default_factory=list)
    loaded_at: float = field(default_factory=time.time)
    provenance: str = "observed"

    def to_dict(self) -> dict[str, Any]:
        return {
            "slot_index": self.slot_index,
            "slot_uid": self.slot_uid,
            "instrument_name": self.instrument_name,
            "path": self.path,
            "sound_id": self.sound_id,
            "library": self.library,
            "snpid": self.snpid,
            "active_snapshot": self.active_snapshot,
            "active_snapshot_path": self.active_snapshot_path,
            "midi_port": self.midi_port,
            "midi_channel": self.midi_channel,
            "output": self.output,
            "key_range": self.key_range,
            "empty": False,
            "provenance": self.provenance,
        }


@dataclass
class TrackRackLedger:
    project_id: str
    track_ref: str
    plugin_id: str | None = None
    slots: list[ObservedSlotEntry] = field(default_factory=list)
    last_fingerprint: str | None = None
    last_multi_path: str | None = None
    single_from_load: bool = False
    updated_at: float = field(default_factory=time.time)

    def next_uid(self, base_name: str) -> str:
        existing = {s.slot_uid for s in self.slots}
        slug = "".join(c if c.isalnum() else "_" for c in base_name.strip().lower()).strip("_")[:24] or "inst"
        n = 1
        while f"{slug}#{n}" in existing:
            n += 1
        return f"{slug}#{n}"

    def get_slot(self, slot_index: int) -> ObservedSlotEntry | None:
        return next((s for s in self.slots if s.slot_index == slot_index), None)


def get_ledger(studio: Any, project_id: str, track_ref: str) -> TrackRackLedger:
    store = getattr(studio, "_kontakt_rack_ledger", None)
    if store is None:
        store = {}
        setattr(studio, "_kontakt_rack_ledger", store)
    key = (project_id, track_ref)
    ledger = store.get(key)
    if ledger is None:
        ledger = TrackRackLedger(project_id=project_id, track_ref=track_ref)
        store[key] = ledger
    return ledger


def ledger_for_instance(studio,project_id,track_ref,plugin_id):
    ledger=get_ledger(studio,project_id,track_ref)
    if plugin_id and ledger.plugin_id and plugin_id!=ledger.plugin_id:
        ledger=TrackRackLedger(project_id=project_id,track_ref=track_ref)
        studio._kontakt_rack_ledger[project_id,track_ref]=ledger
    if plugin_id:
        ledger.plugin_id=plugin_id
    return ledger


def record_loaded_kontakt(
    studio: Any,
    *,
    project_id: str,
    track_ref: str,
    plugin_id: str | None,
    path: str,
    sound_id: str | None,
    file_info: KontaktFileInfo | None,
    mode: str = "replace_slot",
    slot_index: int = 1,
    midi_channel: int | str | None = None,
    output: str | None = None,
    fingerprint: str | None = None,
) -> TrackRackLedger:
    """Update the in-memory observed Rack ledger after a verified load."""
    ledger=ledger_for_instance(studio,project_id,track_ref,plugin_id)
    ledger.last_fingerprint = fingerprint
    ledger.updated_at = time.time()

    ext = Path(path).suffix.lower()
    title = (file_info.metadata.get("title") if file_info else None) or Path(path).stem
    library = infer_library_name(path, file_info)
    snpid = file_info.snpid if file_info else None
    nks_pages = list(file_info.nks_pages) if file_info else []
    nks_params = [p.to_dict() for p in file_info.nks_parameters] if file_info else []

    if ext == ".nksn":
        target = ledger.get_slot(slot_index)
        if target is not None:
            target.active_snapshot = title
            target.active_snapshot_path = str(path)
            if nks_params:
                target.nks_pages = nks_pages
                target.nks_parameters = nks_params
            target.loaded_at = time.time()
        return ledger

    ledger.single_from_load = False
    if ext == ".nkm":
        ledger.last_multi_path = str(path)
        if mode == "replace_multi":
            ledger.slots.clear()
        # Stored IDs identify destinations only on a whole-rack replace.
        # Kontakt owns the addresses assigned by a merge.
        if mode == "replace_multi" and file_info and file_info.slot_list_complete and file_info.rack_slots:
            for rs in file_info.rack_slots:
                idx = rs.slot_index + 1
                entry = ObservedSlotEntry(
                    slot_index=idx,
                    slot_uid=ledger.next_uid(rs.instrument_name),
                    instrument_name=rs.instrument_name,
                    path=str(path),
                    sound_id=sound_id,
                    library=library,
                    snpid=snpid,
                    midi_port=rs.midi_port or "unknown",
                    midi_channel=rs.midi_channel if rs.midi_channel is not None else "unknown",
                    output=rs.output or "unknown",
                    key_range=rs.to_dict().get("key_range", "unknown"),
                    provenance="file_metadata",
                )
                ledger.slots.append(entry)
        # A Multi container with no readable program records cannot identify individual slots.
        return ledger

    # .nki single Instrument slot load
    if type(slot_index) is not int or slot_index < 1:
        return ledger
    target_idx = slot_index
    if mode == "append_slot":
        # Reusing a hole means any earlier ledger entry for that ID was removed.
        ledger.slots[:] = [s for s in ledger.slots if s.slot_index != target_idx]
    existing = ledger.get_slot(target_idx)

    # Preserve existing slot routing unless caller explicitly overrides it
    eff_ch = midi_channel if midi_channel is not None else (existing.midi_channel if existing else "unknown")
    eff_out = output if output is not None else (existing.output if existing else "unknown")
    entry = ObservedSlotEntry(
        slot_index=target_idx,
        slot_uid=existing.slot_uid if existing else ledger.next_uid(title),
        instrument_name=title,
        path=str(path),
        sound_id=sound_id,
        library=library,
        snpid=snpid,
        midi_channel=eff_ch,
        output=eff_out,
        nks_pages=nks_pages,
        nks_parameters=nks_params,
        provenance="observed",
    )
    if existing is not None:
        ledger.slots = [entry if s.slot_index == target_idx else s for s in ledger.slots]
    else:
        ledger.slots.append(entry)
        ledger.slots.sort(key=lambda s: s.slot_index)
    return ledger


# ---- Canonical resolution across sound_id, preset_path, and exact name ---------------------------------------

@dataclass
class ResolvedKontaktTarget:
    ok: bool
    status: str  # ready | not_loadable | ambiguous | not_found
    sound: dict[str, Any] | None = None
    public: dict[str, Any] | None = None
    route: str | None = None
    why_not: str | None = None
    issue_kind: str | None = None
    content: KontaktContentVerdict | None = None
    file_info: KontaktFileInfo | None = None
    candidates: list[dict[str, Any]] = field(default_factory=list)

    def to_refusal_dict(self) -> dict[str, Any]:
        out: dict[str, Any] = {
            "status": self.status,
            "written": False,
            "plugin": "Kontakt 8",
        }
        if self.public:
            out["sound"] = self.public
        if self.route:
            out["route"] = self.route
        if self.issue_kind:
            out["issue_kind"] = self.issue_kind
        if self.why_not:
            out["why_not"] = self.why_not
            out["error"] = self.why_not
        if self.content and self.content.advisory:
            out["advisory"] = self.content.advisory
        if self.candidates:
            out["candidates"] = self.candidates
        return out


def _build_sound_record_for_path(path: Path, *, existing: dict[str, Any] | None = None) -> tuple[dict[str, Any], dict[str, Any]]:
    from .core.sound_library import route_for, sound_id_for
    ext = path.suffix.lower()
    resolved = str(path.resolve()) if path.exists() else str(path)
    sid = (existing or {}).get("sound_id") or sound_id_for(resolved)
    name = (existing or {}).get("name") or path.stem
    r = route_for("preset", ext, "Kontakt 8", KONTAKT_CLASS_ID, None, resolved)
    sound = {
        "sound_id": sid,
        "name": name,
        "sound_type": "preset",
        "format": ext.lstrip("."),
        "plugin": "Kontakt 8",
        "path": resolved,
        "auto_loadable": r.auto_loadable,
        "why_not": r.why_not,
        "_route": r.route,
        "_class_id": KONTAKT_CLASS_ID,
    }
    public = {k: sound[k] for k in ("sound_id", "name", "sound_type", "format", "plugin", "path")}
    return sound, public


def resolve_kontakt_target(
    studio: Any,
    *,
    sound_id: str | None = None,
    preset_path: str | None = None,
    name: str | None = None,
    library: str | None = None,
    allowed_exts: tuple[str, ...] = KONTAKT_EXTS,
) -> ResolvedKontaktTarget:
    """Resolve `sound_id`, `preset_path`, or exact `name` through ONE canonical Kontakt pipeline.

    Guarantees:
    - Identical `.nki`/`.nksn`/`.nkm` produces the exact same route & content verdict regardless of
      whether the caller passed `sound_id`, `preset_path`, or an unambiguous `name`.
    - Multiple libraries sharing the same patch name ALWAYS return `status="ambiguous"` with full
      candidates (never silently substituting a namesake!).
    """
    existing: dict[str, Any] | None = None
    target_path: Path | None = None

    if sum(v is not None for v in (sound_id,preset_path,name))!=1:
        return ResolvedKontaktTarget(ok=False,status="not_loadable",issue_kind="target_conflict",why_not="Use one of sound_id, preset_path or name.")
    if sound_id is not None:
        sid = sound_id.strip()
        existing = studio.sounds.get(sid) if hasattr(studio, "sounds") else None
        if existing is None:
            return ResolvedKontaktTarget(
                ok=False,
                status="not_found",
                issue_kind="unknown_sound_id",
                why_not=f"Unknown sound_id {sound_id!r}: search with media_search(plugin='Kontakt 8') first.",
            )
        target_path = Path(existing["path"])

    elif preset_path is not None:
        raw_p = preset_path.strip()
        target_path = Path(raw_p)
        # A file path already identifies the instrument. Avoid a cold full-index scan.

    elif name is not None:
        needle = name.strip()
        if not needle:
            return ResolvedKontaktTarget(
                ok=False,
                status="not_found",
                issue_kind="empty_name",
                why_not="Provide a non-empty Kontakt instrument, snapshot, or multi name.",
            )
        if not hasattr(studio, "sounds"):
            return ResolvedKontaktTarget(
                ok=False,
                status="not_found",
                issue_kind="no_index",
                why_not="Sound index is unavailable to resolve a Kontakt sound by name; pass preset_path or sound_id.",
            )
        matches = _search_kontakt_by_name(studio.sounds, needle, library=library, allowed_exts=allowed_exts)
        if not matches:
            return ResolvedKontaktTarget(
                ok=False,
                status="not_found",
                issue_kind="no_match",
                why_not=(
                    f"No indexed Kontakt sound matched name {name!r}"
                    + (f" in library {library!r}" if library else "")
                    + ". Search with media_search(query=..., plugin='Kontakt 8') or pass preset_path."
                ),
            )
        # Separate exact stem/filename matches from fuzzy hits; enforce zero silent substitution on duplicates!
        explicit_ext=Path(needle).suffix.casefold()
        if explicit_ext in KONTAKT_EXTS:
            matches=[item for item in matches if Path(item["path"]).suffix.casefold()==explicit_ext]
        norm_needle = (Path(needle).stem if explicit_ext in KONTAKT_EXTS else needle).casefold()
        exact = [
            m for m in matches
            if Path(m["path"]).stem.casefold() == norm_needle or str(m.get("name") or "").casefold() == needle.casefold()
        ]
        if not exact:
            return ResolvedKontaktTarget(ok=False,status="not_found",issue_kind="no_exact_name",
                candidates=[{k:item.get(k)for k in ("name","sound_id","path")}for item in matches[:12]],
                why_not="No exact Kontakt name. Pick a matching suggestion by sound_id.")
        pool = exact
        # Deduplicate identical canonical paths only
        by_path: dict[str, dict[str, Any]] = {}
        for m in pool:
            k = os.path.normcase(str(Path(m["path"])))
            by_path.setdefault(k, m)
        unique_pool = list(by_path.values())
        if len(unique_pool) > 1:
            cands = [
                {
                    "sound_id": m.get("sound_id"),
                    "name": m.get("name"),
                    "library": infer_library_name(m["path"]),
                    "format": m.get("format"),
                    "path": m.get("path"),
                    "auto_loadable": m.get("auto_loadable"),
                }
                for m in unique_pool
            ]
            return ResolvedKontaktTarget(
                ok=False,
                status="ambiguous",
                issue_kind="duplicate_name_multiple_libraries",
                why_not=(
                    f"Multiple Kontakt sounds match {name!r} ({len(unique_pool)} candidates across libraries). "
                    "Never auto-substituting a namesake: choose one by sound_id, preset_path, or add library=..."
                ),
                candidates=cands,
            )
        existing = unique_pool[0]
        target_path = Path(existing["path"])

    else:
        return ResolvedKontaktTarget(
            ok=False,
            status="not_found",
            issue_kind="missing_target",
            why_not="Provide sound_id, preset_path, or name.",
        )

    ext = target_path.suffix.lower()
    if ext not in allowed_exts:
        return ResolvedKontaktTarget(
            ok=False,
            status="not_loadable",
            issue_kind="unsupported_extension",
            why_not=f"Unsupported Kontakt file extension {ext!r}; expected one of {', '.join(allowed_exts)}.",
        )

    verdict = check_kontakt_content(target_path)
    sound, public = _build_sound_record_for_path(target_path, existing=existing)
    if not verdict.ok:
        return ResolvedKontaktTarget(
            ok=False,
            status="not_loadable",
            sound=sound,
            public=public,
            route=None,
            why_not=verdict.why_not,
            issue_kind=verdict.issue_kind,
            content=verdict,
        )

    finfo = inspect_kontakt_file(target_path, decompress_payload=(ext in (".nksn", ".nkm")))
    if not finfo.format_valid:
        return ResolvedKontaktTarget(
            ok=False,
            status="not_loadable",
            sound=sound,
            public=public,
            route=None,
            why_not=finfo.parse_error or f"{target_path.name!r} is not a valid Kontakt file.",
            issue_kind="unreadable_format",
            content=verdict,
            file_info=finfo,
        )

    return ResolvedKontaktTarget(
        ok=True,
        status="ready",
        sound=sound,
        public=public,
        route=sound["_route"] or "plugin_file_drop",
        content=verdict,
        file_info=finfo,
    )


def _search_kontakt_by_name(
    sound_lib: Any,
    name: str,
    *,
    library: str | None = None,
    allowed_exts: tuple[str, ...] = KONTAKT_EXTS,
) -> list[dict[str, Any]]:
    """Query the SoundLibrary index directly for exact or close Kontakt name matches across all libraries."""
    results: list[dict[str, Any]] = []
    # Prefer direct SQLite lookup if sound_lib exposes db_path so duplicate names past limit=20 are never hidden
    db_path = getattr(sound_lib, "db_path", None)
    if db_path and Path(db_path).is_file():
        import sqlite3
        con = sqlite3.connect(Path(db_path).as_uri() + "?mode=ro", uri=True, timeout=0.5)
        con.row_factory = sqlite3.Row
        try:
            stem = Path(name).stem if Path(name).suffix.casefold() in KONTAKT_EXTS else name
            placeholders = ",".join("?" * len(allowed_exts))
            sql = (
                f"SELECT * FROM sounds WHERE ext IN ({placeholders}) "
                "AND (lower(name) = lower(?) OR lower(name) = lower(?) OR lower(path) LIKE lower(?)) "
                "ORDER BY path"
            )
            rows = con.execute(sql, [*allowed_exts, name, stem, f"%\\{stem}.%"]).fetchall()
            if not rows:
                rows = con.execute(
                    f"SELECT * FROM sounds WHERE ext IN ({placeholders}) AND lower(name) LIKE lower(?) LIMIT 40",
                    [*allowed_exts, f"%{stem}%"],
                ).fetchall()
            for r in rows:
                item = sound_lib._public(dict(r)) if hasattr(sound_lib, "_public") else dict(r)
                if library:
                    lib_q = library.strip().casefold()
                    if lib_q not in str(item.get("path", "")).casefold() and lib_q not in infer_library_name(item["path"]).casefold():
                        continue
                results.append(item)
            return results
        except sqlite3.Error:
            pass
        finally:
            con.close()
    # Fallback to SoundLibrary.search() (works cleanly with mocked SoundLibrary in offline tests)
    res = sound_lib.search(name, plugin="Kontakt 8", limit=20)
    for item in res.get("results") or []:
        ext = "." + str(item.get("format") or "").lstrip(".").lower()
        if ext not in allowed_exts:
            continue
        if library:
            lib_q = library.strip().casefold()
            if lib_q not in str(item.get("path", "")).casefold() and lib_q not in infer_library_name(item["path"]).casefold():
                continue
        results.append(item)
    return results


# ---- Dialog classification & honest drop-phase enrichment -----------------------------------------------------

def classify_dialog_titles(dialogs: list[str] | None) -> str | None:
    """Classify Kontakt/Cubase modal dialog titles without ever dismissing them."""
    if not dialogs:
        return None
    joined = " | ".join(str(d) for d in dialogs).casefold()
    if any(k in joined for k in ("content missing", "samples missing", "locate", "browse for folder")):
        return "content_missing"
    if any(k in joined for k in ("activate", "demo", "native access", "serial", "license", "unregistered")):
        return "authorization_required"
    if any(k in joined for k in ("replace multi", "replace current multi", "replace instrument")):
        return "replace_confirmation"
    if any(k in joined for k in ("progress", "loading", "进度")):
        return "loading_progress"
    if any(k in joined for k in ("open", "save", "choose", "select file")):
        return "file_chooser"
    return "modal_dialog"


def classify_drop_phase(res: dict[str, Any]) -> str:
    """Map raw drop/finish result into explicit, non-deceptive lifecycle phases."""
    if res.get("outcome") == "unknown" or res.get("reason") == "drop_submission_unconfirmed":
        return "unknown"
    status = res.get("status")
    if status == "loaded":
        ver = (res.get("kontakt_identity") or {}).get("verification")
        return "loaded_verified" if ver == "nks_host_parameters_matched" else "loaded_state_changed"
    if status == "pending" and res.get("reason") == "drop_in_progress":
        return "loading_progress"
    if status == "needs_user":
        reason = str(res.get("reason") or "")
        dkind = classify_dialog_titles(res.get("dialog"))
        if reason == "drop_in_progress" or dkind == "loading_progress":
            return "loading_progress"
        if reason in ("state_not_confirmed", "observation_timeout"):
            return "queued"
        return "needs_user"
    if status in ("not_loadable", "ambiguous", "not_found"):
        return "not_submitted"
    if res.get("written") is False and not res.get("drop_request_id"):
        return "not_submitted"
    return str(status or "unknown")


def verify_nks_against_host_params(
    studio: Any,
    plugin_id: str | None,
    file_info: KontaktFileInfo | None,
    prior_controls: dict | None = None,
) -> dict[str, Any]:
    """Best-effort host parameter check to strengthen identity verification (zero knob spinning!)."""
    if not plugin_id or not file_info or not file_info.nks_parameters:
        return {"verification": "state_changed_only", "matched_nks_labels": []}
    expected = {
        p.host_automation_id: p.label
        for p in file_info.nks_parameters
        if 0 <= p.host_automation_id and (p.label or prior_controls)
    }
    if not expected:
        return {"verification": "state_changed_only", "matched_nks_labels": []}
    try:
        rows=[]
        for start in sorted({pid//200*200 for pid in expected}):
            stop=min(200,max(expected)-start+1)
            page=studio.plugin_parameters_read(plugin_id=plugin_id,offset=start,limit=stop)
            if page.get('plugin_id',plugin_id)!=plugin_id:
                return {"verification":"state_changed_only","matched_nks_labels":[]}
            rows.extend(page.get("parameters")or[])
    except Exception:
        return {"verification": "state_changed_only", "matched_nks_labels": []}

    matched: list[str] = []
    for row in rows:
        pid = row.get("parameter_id")
        title = str(row.get("name") or row.get("title") or "").strip()
        if pid in expected and title and not title.startswith("#"):
            if expected[pid].strip().casefold() == title.casefold():
                matched.append(title)
    result = {"verification": "nks_host_parameters_matched" if matched else "state_changed_only",
              "matched_nks_labels": matched[:8]}
    if prior_controls:
        from .kontakt_rack import _changed_controls
        after = {row["parameter_id"]: (row.get("title") or row.get("name"), row.get("normalized"), row.get("display"))
                 for row in rows if row.get("parameter_id") in prior_controls
                 and not row.get("read_only") and isinstance(row.get("normalized"), (int, float))}
        result["observed_changes"] = _changed_controls(prior_controls, after)
    return result


def enrich_kontakt_drop_result(
    studio: Any,
    res: dict[str, Any],
    target: ResolvedKontaktTarget,
    *,
    track: str | None,
    mode: str = "replace_slot",
    slot_index: int | None = 1,
    project_id: str | None = None,
    track_ref: str | None = None,
    plugin_id: str | None = None,
    prior_controls: dict | None = None,
) -> dict[str, Any]:
    """Attach honest Kontakt identity, dialog kind, drop_phase, and update session ledger on verified load."""
    out = dict(res)
    finfo = target.file_info
    if target.content and target.content.advisory and "content_advisory" not in out:
        out["content_advisory"] = target.content.advisory
    if target.content:
        out["content_status"] = target.content.status

    if out.get("dialog"):
        dkind = classify_dialog_titles(out.get("dialog"))
        if dkind:
            out["dialog_kind"] = dkind
            if dkind == "content_missing":
                out["issue_kind"] = "relocation_or_authorization_required"
            elif dkind == "authorization_required":
                out["issue_kind"] = "authorization_required"
            elif dkind == "replace_confirmation":
                out["issue_kind"] = "replace_confirmation_dialog"

    if out.get("status") == "loaded" and target.sound:
        if out.get("observed_changes"):
            nks_check = dict(verification="host_displays_changed", matched_nks_labels=[])
        else:
            nks_check = verify_nks_against_host_params(studio, plugin_id, finfo, prior_controls=prior_controls)
        if nks_check.get("observed_changes"):
            out["observed_changes"] = nks_check["observed_changes"]
            nks_check["verification"] = "host_displays_changed"
        if out.get("observed_changes"):
            out.update(verification_basis="The target Kontakt instance accepted the file and changed published displays.",
                       preset_identity_confirmed=False)
        elif out.get("verification_basis") and not (out.get("rack_after") or {}).get("title_matches_file"):
            out["verification_basis"] = "Kontakt state changed. The requested file identifies the source."
            out["preset_identity_confirmed"] = False
        out["kontakt_identity"] = {
            "title": (finfo.metadata.get("title") if finfo else None) or target.sound.get("name"),
            "library": infer_library_name(target.sound["path"], finfo),
            "snpid": finfo.snpid if finfo else None,
            "kind": finfo.kind if finfo else target.sound.get("format"),
            "nks_pages": list(finfo.nks_pages) if finfo else [],
            "verification": nks_check["verification"],
            "identity_basis": "requested_file",
            "matched_nks_labels": nks_check["matched_nks_labels"],
        }
        if project_id and track_ref and plugin_id and slot_index is not None:
            observed = record_loaded_kontakt(
                studio,
                project_id=project_id,
                track_ref=track_ref,
                plugin_id=plugin_id,
                path=target.sound["path"],
                sound_id=target.sound.get("sound_id"),
                file_info=finfo,
                mode=mode,
                slot_index=slot_index,
            )
            if Path(target.sound["path"]).suffix.lower() == ".nki" and (
                    out.get("created_track") or (out.get("plugin_load") or {}).get("status") == "applied"):
                observed.single_from_load = len(observed.slots) == 1

    out["drop_phase"] = classify_drop_phase(out)
    if track and "track" not in out:
        out["track"] = track
    return out


# ---- Unified entry helper called by facade.py (path, sound_id, and name) -------------------------------------

def load_kontakt_file_unified(
    studio: Any,
    *,
    track: str | None,
    preset_path: str | None = None,
    sound_id: str | None = None,
    name: str | None = None,
    library: str | None = None,
    mode: str = "auto",
    slot: int = 1,
    checkpoint: Any = None,
) -> dict[str, Any]:
    """Single canonical load path for Kontakt `.nki`, `.nksn`, `.nkm` across path / sound_id / name."""
    target = resolve_kontakt_target(
        studio,
        sound_id=sound_id,
        preset_path=preset_path,
        name=name,
        library=library,
    )
    if not target.ok or target.sound is None or target.public is None:
        return target.to_refusal_dict()

    ext = Path(target.sound["path"]).suffix.lower()
    # Guard .nksn snapshot and .nkm multi semantics cleanly when invoked via generic instrument_preset_load
    if ext == ".nksn" and mode == "auto":
        parent = target.file_info.parent_nki_hint if target.file_info else None
        # Check whether the track already has Kontakt loaded; if no track, refuse creating a blank track for a snapshot!
        if track is None:
            return {
                "status": "not_loadable",
                "written": False,
                "plugin": "Kontakt 8",
                "sound": target.public,
                "issue_kind": "snapshot_needs_parent_nki",
                "parent_nki_hint": parent,
                "why_not": (
                    f"Snapshot {Path(target.sound['path']).name!r} (.nksn) modifies an already-loaded parent Instrument"
                    + (f" ({parent})" if parent else "")
                    + "; pass the Kontakt track or use kontakt_rack(action='load_snapshot', track=..., ...)."
                ),
            }
    if track is not None and mode == "auto" and ext in (".nksn", ".nkm"):
        # An explicit file path, library ID and exact name must have the same
        # parent/merge handling. No second index search or implicit whole-rack drop.
        from .kontakt_rack import run_kontakt_rack
        return run_kontakt_rack(studio, "load_snapshot" if ext == ".nksn" else "load_multi",
                                 track=track, slot=slot, preset_path=target.sound["path"],
                                 checkpoint=checkpoint)

    res = studio._load_sound_by_drop(target.sound, target.public, track, checkpoint)

    # Best-effort context for ledger & NKS host-parameter identity enrichment (never causes failure on normal load!)
    proj_id: str | None = None
    track_ref: str | None = None
    plugin_id: str | None = None
    eff_track = res.get("track") or track
    if eff_track and res.get("status") == "loaded":
        try:
            inst_slots = (studio.plugins_read_slots(channel=eff_track, kind="instruments").get("instruments") or {}).get("slots") or []
            if inst_slots:
                plugin_id = inst_slots[0].get("plugin_id")
            if hasattr(studio, "_drop_target"):
                proj, _nat, tref, _cid = studio._drop_target(eff_track, slot=inst_slots[0] if inst_slots else None)
                proj_id, track_ref = proj.id, tref
        except Exception:
            pass

    return enrich_kontakt_drop_result(
        studio,
        res,
        target,
        track=eff_track,
        mode=("replace_multi" if ext == ".nkm" and mode == "auto" else mode),
        slot_index=slot,
        project_id=proj_id,
        track_ref=track_ref,
        plugin_id=plugin_id,
    )
