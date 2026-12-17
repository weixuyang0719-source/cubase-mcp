"""P1 Kontakt 8 Rack performance inventory, slot/snapshot/multi operations, and control mapping.

Rack editing rules
- One cohesive entry point (`run_kontakt_rack`) covering single track, track list (batch), and
  native Cubase track selection (`track="@selected"` or `track=None`).
- A normal read asks only for the requested page. Live container parsing and native panel
  inspection are opt-in. Instrument controls are distinct from Kontakt's global parameters.
- Preserve the provenance of host, file, profile and session observations.
- Targeted loads use the native editor. The fallback for simple, self-contained states
  requires a complete program list. Never splice protected states or external references.
- Explicitly separates `.nksn` sound snapshots, `.vstpreset`/`.nkm` Rack states, and Cubase
  `.trackpreset` track presets.
"""

from __future__ import annotations

from pathlib import Path
import re
import tempfile
from typing import Any

from .core import batch_scope
from .core.mailbox import ModalDialogUp
from .kontakt_codec import (
    KONTAKT_CLASS_ID,
    BMultiSlotInfo,
    KontaktFileInfo,
    edit_unencrypted_bmulti_slots,
    program_chunks,
    inspect_kontakt_bytes,
    inspect_kontakt_file,
    midi_note_name,
    state_fingerprint,
)
from .kontakt_loader import (
    ObservedSlotEntry,
    TrackRackLedger,
    enrich_kontakt_drop_result,
    get_ledger,
    ledger_for_instance,
    infer_library_name,
    is_kontakt_class,
    record_loaded_kontakt,
    resolve_kontakt_target,
)
from .kontakt_profiles import generic_unknown_profile, match_library_profile

_UNBOUND_HOST_RE = re.compile(r"^#\d{3,4}$")

_PERSISTENCE_LAYERS = {
    "snapshot": {
        "extension": ".nksn",
        "scope": "Single Kontakt Instrument slot parameters (requires matching parent .nki).",
        "tool": "kontakt_rack(action='load_snapshot', track=..., slot=..., ...)",
    },
    "rack_state": {
        "extension": ".vstpreset / .nkm",
        "scope": "Entire Kontakt 8 Multi / Rack (all loaded slots, routing, outputs).",
        "tool": "instrument_preset_load(action='save_snapshot' / preset_path=...) or kontakt_rack(action='load_multi', ...)",
    },
    "track_preset": {
        "extension": ".trackpreset",
        "scope": "Cubase track wrapper (instrument + inserts + channel strip + track routing).",
        "tool": "track_preset(...)",
    },
}

_CONTROL_METHODS_GUIDE = {
    "direct_knob": {
        "tool": "plugin_parameters_set(plugin_id=..., parameters=[{parameter_id, normalized}])",
        "when": "Static one-shot setting on a published Host Automation parameter (respects track R automation curve priority).",
    },
    "host_automation": {
        "tool": "automation_edit(target='plugin_parameter', plugin_id=..., parameter_id=..., action='add_points', ...)",
        "when": "Time-varying automation curve on a published Host Automation parameter (keeps track R enabled and preserves other curves).",
    },
    "midi_cc": {
        "tool": "midi_add_controls / midi_edit_controls (cc=..., channel=slot_midi_channel)",
        "when": "Time-varying MIDI CC (e.g., CC1 Dynamics / CC11 Expression / CC64 Sustain) scoped to the target Instrument's MIDI channel.",
    },
    "velocity_and_keyswitch": {
        "tool": "midi_add_notes / midi_edit_notes (velocity / keyswitch pitch on slot_midi_channel)",
        "when": "Velocity-driven dynamics (NOIRE piano, CSS/SCS short bows) and keyswitch articulation changes.",
    },
}


def is_unbound_kontakt_host_param(name: str | None) -> bool:
    """Unnamed Kontakt host slots have numeric placeholder names, including #2047 on 8.4.1."""
    clean = (name or "").strip()
    return (not clean) or bool(_UNBOUND_HOST_RE.fullmatch(clean))


# ---- Target track resolution (single, list, or native @selected) ---------------------------------------------

def _resolve_target_tracks(studio: Any, track: str | list[str] | None,
                           tracks: list[str] | None) -> tuple[str, list[dict[str, Any]], bool]:
    """Resolve single track, batch list, or native Cubase selected tracks (`@selected` / omitted).

    Returns (project_id, list_of_track_descriptors, is_batch).
    """
    from .core.host import active_project, checked, track_rows_wire

    if track is not None and tracks is not None:
        raise ValueError("Choose track or tracks once.")
    if tracks == [] or track == [] or (isinstance(track,str) and not track.strip()):
        raise ValueError("Supply an Instrument track or use @selected.")
    raw_list: list[str] | None = None
    is_batch = False
    if tracks is not None:
        raw_list = list(tracks)
        is_batch = True
    elif isinstance(track, list):
        raw_list = list(track)
        is_batch = True
    elif isinstance(track, str) and track.strip():
        raw_list = [track.strip()]
        is_batch = track.strip().casefold() == "@selected"
    else:
        raw_list = ["@selected"]
        is_batch = True

    with studio.mailbox.session() as session:
        project = active_project(session)
        rows = checked(session, track_rows_wire(project, "tracks"))
        tree = rows.get("tree") or []
        by_ref = {str(n.get("event_ref")): n for n in tree if n.get("event_ref")}

        resolved_ids: list[str] = []
        for item in raw_list:
            if item.strip().casefold() == "@selected":
                if rows.get('selected_set_complete') is False:
                    raise ValueError("The selected track list is incomplete.")
                sel_refs = [r for r in (rows.get("selected_track_refs") or []) if isinstance(r, str)]
                if not sel_refs:
                    raise ValueError(
                        "No Cubase track is currently selected. Select a Kontakt track in Cubase or pass track='...'."
                    )
                for r in sel_refs:
                    node = by_ref.get(r) or {}
                    fam = str(node.get("native_class_family") or node.get("family") or "")
                    if node and fam.startswith(("native_instrument_track_event", "native_midi_track_event")):
                        resolved_ids.append(f"{project.id}.{r}")
                if not resolved_ids:
                    raise ValueError("Selected Cubase tracks contain no Instrument or MIDI tracks.")
            else:
                tid = studio._resolve_track_id(
                    project,
                    rows,
                    item,
                    allowed_families=("native_instrument_track_event", "native_midi_track_event"),
                )
                resolved_ids.append(tid)

        # Deduplicate preserving order
        seen: set[str] = set()
        out: list[dict[str, Any]] = []
        for tid in resolved_ids:
            if tid in seen:
                continue
            seen.add(tid)
            tref = tid.removeprefix(f"{project.id}.")
            node = by_ref.get(tref) or {}
            out.append({
                "track_id": tid,
                "track_ref": tref,
                "track_name": str(node.get("name") or tref),
                "family": str(node.get("native_class_family") or node.get("family") or "native_instrument_track_event"),
            })
        return project.id, out, is_batch


def _read_kontakt_instance(studio: Any, track_name_or_id: str) -> dict[str, Any]:
    """Read Instrument slot metadata for a track and check whether Kontakt 8 is loaded."""
    with batch_scope.fresh_reads():
        slots_res = studio.plugins_read_slots(channel=track_name_or_id, kind="instruments")
    if _requires_pause(slots_res):
        raise RuntimeError(slots_res.get("error") or "The instrument slot is busy.")
    slots = (slots_res.get("instruments") or {}).get("slots") or []
    slot = slots[0] if slots else {}
    cid = str(slot.get("class_id") or "").upper()
    loaded = slot.get("state") == "loaded"
    return {
        "loaded": loaded,
        "is_kontakt": loaded and is_kontakt_class(cid),
        "plugin_id": slot.get("plugin_id"),
        "plugin_name": slot.get("name"),
        "class_id": cid or None,
        "channel_id": slot.get("channel_id"),
        "raw_slot": slot,
        "parameter_read_error": slot.get("parameter_read_error"),
    }


def _capture_live_state_bytes(studio: Any, track_ref: str, checkpoint: Any = None, *, project_id=None, expected_plugin_id=None) -> tuple[bytes | None, dict[str, Any]]:
    """Opt-in live state capture using the bridge's read-only snapshot capture (never mutates the instrument)."""
    from .adapters.sound_ops import capture_instrument_snapshot
    from .core.host import active_project
    from .core.state_snapshot import parse_vstpreset

    with tempfile.TemporaryDirectory(prefix="kontakt-inspect-") as tmpdir:
        tmp = Path(tmpdir)
        out_preset = tmp / "state.vstpreset"
        with studio.mailbox.session() as session:
            project = active_project(session)
            if project_id is not None and project.id != project_id:
                raise RuntimeError("Active project changed before the Kontakt capture.")
            if expected_plugin_id:
                from .kontakt_routes import require_instance
                require_instance(session, project, expected_plugin_id)
            res = capture_instrument_snapshot(
                session, project, track_ref, tmp / "arc", out_preset, checkpoint=checkpoint
            )
        if res.get("status") != "saved" or not out_preset.is_file():
            return None, {
                "captured": False,
                "error": res.get("error") or res.get("native_error") or "capture_unavailable",
            }
        data = out_preset.read_bytes()
        _fuid, comp, _cont = parse_vstpreset(data)
        if _fuid != KONTAKT_CLASS_ID:
            return None, {"captured":False, "error":"The track no longer contains this Kontakt 8 instrument."}
        return comp, {
            "captured": True,
            "bytes": len(comp),
            "state_fingerprint": state_fingerprint(comp),
            "plugin_state": res.get("plugin_state") or {},
        }


def _read_host_parameters(
    studio: Any,
    plugin_id: str | None,
    *,
    query: str | None = None,
    limit: int = 64,
    include_unbound: bool = False,
    offset: int = 0,
    checkpoint: Any = None,
) -> dict[str, Any]:
    """Read live published VST3 Host Automation parameters on demand without ever spinning a knob."""
    if not plugin_id:
        return {
            "read": False,
            "total_published": 0,
            "scanned": 0,
            "bound": [],
            "unbound_placeholder_count": 0,
        }
    if type(limit) is not int or limit<1 or type(offset) is not int or offset<0:
        raise ValueError("param_limit must be positive and param_offset nonnegative.")
    cap=limit
    rows=[]
    next_off=offset
    total=None
    issue=None
    # Each read respects the native page size. No fixed Host Automation slot count.
    while next_off is not None and len(rows)<cap:
        if checkpoint: checkpoint()
        begin=next_off
        kwargs={"plugin_id":plugin_id,"offset":begin,"limit":min(200,cap-len(rows))}
        if query: kwargs["query"]=query
        try:
            page=studio.plugin_parameters_read(**kwargs)
        except (ValueError,RuntimeError,OSError) as exc:
            issue=str(exc)
            break
        if page.get("error") or page.get("plugin_id",plugin_id)!=plugin_id:
            issue=page.get("error") or "Kontakt instance changed during enumeration."
            break
        now=page.get("total_plugin_parameters")
        if total is not None and now is not None and total!=now:
            issue="Parameter list changed while reading."
            break
        total=now if now is not None else total
        segment=page.get("parameters") or []
        rows.extend(segment)
        next_off=page.get("next_offset")
        if next_off is not None and (not segment or int(next_off)<=begin):
            issue="Parameter page did not advance."
            next_off=None
            break
    if total is None: total=len(rows)

    bound: list[dict[str, Any]] = []
    unbound: list[dict[str, Any]] = []
    other=[]
    for r in rows[:cap]:
        pid = r.get("parameter_id")
        title = str(r.get("name") or r.get("title") or "").strip()
        is_ro = bool(r.get("read_only"))
        unassigned = is_unbound_kontakt_host_param(title)
        # Distinguish public MIDI controller proxies and internal parameters from the Host Auto list.
        proxy = r.get("can_automate") is False or r.get("hidden") or title=="NIKT0008"
        editable = not is_ro and not unassigned and not proxy
        entry = {
            "parameter_id": pid,
            "name": title,
            "current_normalized": r.get("normalized"),
            "formatter": r.get("formatter"),
            **({"display_basis": "plugin_current_value"}
               if r.get("formatter") == "current_only" else {}),
            "display": r.get("display"),
            "units": r.get("units") or "",
            "writable": bool(editable),
            "bound": not unassigned and not proxy,
            "control_path": ("plugin_parameters_set / automation_edit(target='plugin_parameter')" if editable
                             else "read_only" if is_ro else "unbound_placeholder" if unassigned else "other_published_parameter"),
            "provenance": "host",
        }
        if proxy:
            other.append(entry)
        elif entry["bound"]:
            bound.append(entry)
        else:
            unbound.append(entry)

    out: dict[str, Any] = {
        "read": not issue or bool(rows),
        "offset":offset,"next_offset":next_off,
        "total_published": total,
        "scanned": len(rows[:cap]),
        "truncated": next_off is not None or bool(issue),
        "bound": bound,
        "unbound_placeholder_count": len(unbound),
    }
    if issue:out["error"]=issue
    if other:out["other_published_parameters"]=other
    if include_unbound:
        out["unbound_placeholders"] = unbound
    return out


# ---- Inventory builder ("简单演奏清单") ----------------------------------------------------------------------

def _merge_slots_inventory(
    ledger: TrackRackLedger,
    live_info: KontaktFileInfo | None,
) -> tuple[list[dict[str, Any]], bool]:
    """Combine unencrypted live BMulti slots (when readable) with observed session ledger entries.

    Preserves duplicate-name disambiguation (`slot_uid`), display order after reorder, empty Rack
    state, active snapshots, and honest `"unknown"` fields where no evidence exists.
    """
    slots_out: list[dict[str, Any]] = []
    state_stale = False

    if live_info and live_info.fingerprint and ledger.last_fingerprint and live_info.fingerprint != ledger.last_fingerprint:
        state_stale = True

    if (live_info and len(live_info.rack_slots)<=1 and live_info.snpid and len(ledger.slots) == 1 and ledger.slots[0].snpid
            and live_info.snpid.casefold() != ledger.slots[0].snpid.casefold()):
        state_stale = True

    if live_info and live_info.encrypted is False and live_info.slot_list_complete:
        # The live list supplies the slot identities, names and display order.
        order_map = live_info.slot_order
        uid_counts: dict[str, int] = {}
        for rs in live_info.rack_slots:
            idx1 = rs.slot_index + 1
            obs = ledger.get_slot(idx1)
            if (obs and obs.instrument_name.casefold().strip() != rs.instrument_name.casefold().strip()
                    and not (ledger.last_fingerprint and ledger.last_fingerprint == live_info.fingerprint)):
                obs = None
            base_slug = "".join(c if c.isalnum() else "_" for c in rs.instrument_name.lower()).strip("_")[:24] or "inst"
            uid_counts[base_slug] = uid_counts.get(base_slug, 0) + 1
            slot_uid = f"{base_slug}#{uid_counts[base_slug]}"
            d = rs.to_dict()
            d["slot_index"] = idx1
            d["display_order"] = (order_map.index(rs.slot_index) + 1) if rs.slot_index in order_map else idx1
            d["slot_uid"] = slot_uid
            d["empty"] = False
            single = len(live_info.rack_slots)==1
            label = live_info.metadata.get("library") if single else None
            if label and str(label).startswith(("@","\\@")):
                label = None
            d["library"] = rs.library or (obs.library if obs and not state_stale else None) or label
            d["snpid"] = (obs.snpid if obs and not state_stale else None) or (live_info.snpid if single else None)
            d["active_snapshot"] = obs.active_snapshot if obs and not state_stale else None
            if obs and not state_stale and obs.midi_channel != "unknown" and d["midi_channel"] == "unknown":
                d["midi_channel"] = obs.midi_channel
            if obs and not state_stale and obs.output != "unknown" and d["output"] == "unknown":
                d["output"] = obs.output
            d["provenance"] = "plugin_state"
            d["nks_parameters"] = list(obs.nks_parameters) if obs and not state_stale else []
            d["custom_bindings"] = list(obs.custom_bindings) if obs and not state_stale else []
            slots_out.append(d)
        slots_out.sort(key=lambda s: s["display_order"])
        return slots_out, state_stale

    # Otherwise (live state not captured or encrypted enc=1): use observed ledger slots + outer live metadata
    for obs in sorted(ledger.slots, key=lambda s: s.slot_index):
        d = obs.to_dict()
        d["display_order"] = obs.slot_index
        d["observed_in_session"] = True
        d["current_state_confirmed"] = False
        d["nks_parameters"] = list(obs.nks_parameters)
        d["custom_bindings"] = list(obs.custom_bindings)
        if state_stale:
            d["stale_warning"] = "Kontakt state changed outside MCP since this slot was recorded; re-verify in Kontakt."
        slots_out.append(d)

    # A Multi title and SNPID identify the container and library, not Instrument 1.

    return slots_out, state_stale


def _build_shared_control_warnings(slots: list[dict[str, Any]]) -> list[str]:
    """Detect when multiple Instruments in one Rack share a MIDI channel (or Omni) so controls couple."""
    if len(slots) < 2:
        return []
    warnings: list[str] = []
    by_ch: dict[str, list[str]] = {}
    omni_slots: list[str] = []
    for s in slots:
        lbl = f"Slot {s['slot_index']} ({s['instrument_name']} [{s['slot_uid']}])"
        ch = s.get("midi_channel")
        if str(ch).lower() == "omni":
            omni_slots.append(lbl)
        elif isinstance(ch, int):
            by_ch.setdefault(str(ch), []).append(lbl)
    if omni_slots:
        warnings.append(
            f"Omni listening active on {', '.join(omni_slots)}: any MIDI notes or CC sent to this Kontakt "
            "instance will also trigger/modulate Omni slots."
        )
    for ch, members in by_ch.items():
        if len(members) > 1:
            warnings.append(
                f"MIDI Channel {ch} is shared by {', '.join(members)}: CC1/CC11/CC64 and keyswitches on Ch {ch} "
                "will affect all of them simultaneously."
            )
    return warnings


def _inspect_one_track(
    studio: Any,
    project_id: str,
    tinfo: dict[str, Any],
    *,
    read_state: bool = False,
    read_panel: bool = False,
    param_limit: int = 64,
    param_offset: int = 0,
    query: str | None = None,
    include_unbound: bool = False,
    slot_filter: int | None = None,
    kind_filter: str = "all",
    checkpoint: Any = None,
) -> dict[str, Any]:
    track_id = tinfo["track_id"]
    track_ref = tinfo["track_ref"]
    track_name = tinfo["track_name"]

    inst = tinfo.get("_instance") or _read_kontakt_instance(studio, track_id)
    if not inst["is_kontakt"]:
        return {
            "status": "not_kontakt",
            "track_id": track_id,
            "track_name": track_name,
            "loaded_plugin": inst.get("plugin_name"),
            "class_id": inst.get("class_id"),
            "note": (
                f"Track {track_name!r} does not hold Kontakt 8"
                + (f" (currently {inst.get('plugin_name')!r})" if inst.get("loaded") else " (instrument slot empty)")
                + "."
            ),
        }

    # Optional Cubase MIDI track routing summary (best-effort; Instrument tracks may not expose MIDI track I/O)
    cubase_midi: dict[str, Any] = {"output_channel": "unknown", "provenance": "unknown"}
    if tinfo.get("family") == "native_midi_track_event" and hasattr(studio, "midi_routing_read"):
        try:
            mr = studio.midi_routing_read(track_id)
            cubase_midi = {
                "output_channel": mr.get("output_channel", "unknown"),
                "input_port": mr.get("input_port"),
                "destinations": mr.get("destinations"),
                "provenance": "host",
            }
        except Exception:
            pass
    else:
        cubase_midi = {
            "output_channel": "per_midi_event_or_track_channel",
            "note": "Use Any on the instrument track for per-event MIDI channels. The actual track channel was not queried.",
            "provenance": "guidance",
        }

    # Optional opt-in live state capture (avoid capturing multi-MB blobs on every read!)
    live_info: KontaktFileInfo | None = None
    state_meta: dict[str, Any] = {"captured": False, "note": "Pass read_state=true to inspect live Kontakt binary state."}
    if read_state:
        comp, state_meta = _capture_live_state_bytes(studio, track_ref, checkpoint=checkpoint, project_id=project_id)
        if comp:
            live_info = inspect_kontakt_bytes(comp, ext="", decompress_payload=True)

    ledger = ledger_for_instance(studio, project_id, track_ref, inst.get("plugin_id"))
    slots, state_stale = _merge_slots_inventory(ledger, live_info)
    authoritative = bool(live_info and live_info.slot_list_complete and live_info.encrypted is False)
    if state_stale and not authoritative:
        slots = []
    reported_count = len(slots)
    if slot_filter is not None:
        slots = [s for s in slots if s["slot_index"] == slot_filter]

    # Attach curated library profile (CSS / SCS / NOIRE) OR explicit unknown per slot
    for s in slots:
        prof = match_library_profile(
            snpid=s.get("snpid"),
            library=s.get("library"),
            title=s.get("instrument_name"),
            path=s.get("path"),
        )
        if prof is not None:
            s["performance_profile"] = prof.to_summary(
                instrument_name=s.get("instrument_name"),
                midi_channel=s.get("midi_channel", "unknown"),
            )
        else:
            s["performance_profile"] = generic_unknown_profile()

    # Live Host Automation parameters (fast first page or query; zero knob spinning!)
    host_params = (
        _read_host_parameters(studio, inst.get("plugin_id"), query=query, limit=param_limit, offset=param_offset, include_unbound=include_unbound, checkpoint=checkpoint)
        if kind_filter in ("all", "host")
        else {"read": False, "bound": [], "unbound_placeholder_count": 0}
    )

    # Collect NKS file-metadata maps + MIDI CC / keyswitch controls per slot
    nks_controls: list[dict[str, Any]] = []
    midi_controls: list[dict[str, Any]] = []
    keyswitches: list[dict[str, Any]] = []
    host_by_id = {p["parameter_id"]: p for p in host_params.get("bound") or []}

    for s in slots:
        if kind_filter in ("all", "host"):
            for np in s.get("nks_parameters") or []:
                hid = np.get("host_automation_id")
                live_row = host_by_id.get(hid)
                item = {
                    "slot_index": s["slot_index"],
                    "slot_uid": s["slot_uid"],
                    "instrument_name": s["instrument_name"],
                    "page": np.get("page"),
                    "label": np.get("label") or (live_row or {}).get("name"),
                    "file_label": np.get("label"),
                    "host_title": (live_row or {}).get("name"),
                    "host_automation_id": hid,
                    "live_bound": True if live_row is not None else None,
                    "current_normalized": live_row.get("current_normalized") if live_row else None,
                    "display": live_row.get("display") if live_row else None,
                    "writable": bool(live_row.get("writable")) if live_row else None,
                    "control_path": "plugin_parameters_set / automation_edit(target='plugin_parameter')",
                    "provenance": "host+file_metadata" if live_row else "file_metadata",
                }
                if not query or any(query.casefold() in str(item.get(k) or "").casefold()
                                    for k in ("label", "page", "host_title")):
                    nks_controls.append(item)

        prof_summary = s.get("performance_profile") or {}
        for c in prof_summary.get("controls") or []:
            mech = c.get("mechanism")
            entry = dict(c)
            entry.update(slot_index=s["slot_index"], slot_uid=s["slot_uid"], instrument_name=s["instrument_name"])
            if query and query.casefold() not in str(entry.get("name") or "").casefold() and query.casefold() not in str(entry.get("role") or "").casefold():
                continue
            if mech == "keyswitch" and kind_filter in ("all", "keyswitch"):
                keyswitches.append(entry)
            elif mech in ("midi_cc", "velocity") and kind_filter in ("all", "midi_cc"):
                midi_controls.append(entry)

        # Custom explicit/observed bindings on this slot
        for b in s.get("custom_bindings") or []:
            if kind_filter == "all" or b.get("kind") == kind_filter:
                if not query or query.casefold() in str(b.get("name") or "").casefold():
                    if b.get("kind") == "midi_cc":
                        midi_controls.append(dict(b))
                    elif b.get("kind") == "host":
                        nks_controls.append(dict(b))

    # Strip internal scratch lists from public slot summary
    public_slots = [
        {k: v for k, v in s.items() if k not in ("nks_parameters", "custom_bindings")}
        for s in slots
    ]

    outputs = list(live_info.outputs) if live_info else []
    extra = {}
    if read_panel:
        from .kontakt_panel import inspect_panel, _label_key
        panel = inspect_panel(studio, project_id, tinfo, inst, checkpoint=checkpoint)
        # Visible titles and a live instrument ID are independent evidence.
        # Keep the UI's names on protected states even without a slot count.
        for row in panel.get("headers",[]):
            title = row["name"]
            hits = [v for v in slots if _label_key(v.get("instrument_name") or "")==_label_key(title)]
            if len(hits)==1 and authoritative:
                row["slot_index"] = hits[0]["slot_index"]
                if "midi_channel" in row and hits[0].get("midi_channel") in (None,"unknown"):
                    hits[0].update(midi_channel=row["midi_channel"],midi_channel_source="panel_ocr")
            prof = match_library_profile(title=title)
            if not prof and len(hits)==1:
                prof = match_library_profile(snpid=hits[0].get("snpid"),library=hits[0].get("library"))
            if (not prof and live_info and len(live_info.rack_slots)<=1 and live_info.snpid and len(panel["headers"])==1
                    and len(panel["navigator"])==1 and title==panel["navigator"][0]):
                prof = match_library_profile(snpid=live_info.snpid)
            if prof:
                row["profile_id"] = prof.profile_id
                row["performance_profile"] = prof.to_summary(
                    instrument_name=title, midi_channel=row.get("midi_channel","unknown"))
        extra["panel"] = panel
        if _requires_pause(panel):
            extra.update(automatic_retry_allowed=False, receipt_pending=bool(panel.get("cleanup_pending")),
                         busy=bool(panel.get("busy")))

    return {
        "status": "incomplete" if extra.get("receipt_pending") else "busy" if extra.get("busy") else "ok",
        **extra,
        "cubase_track": {
            "track_id": track_id,
            "track_ref": track_ref,
            "track_name": track_name,
            "family": tinfo.get("family"),
            "midi_routing": cubase_midi,
        },
        "kontakt_instance": {
            "plugin_id": inst.get("plugin_id"),
            "parameter_read_error":inst.get("parameter_read_error"),
            "class_id": inst.get("class_id"),
            "kontakt_version": live_info.kontakt_version if live_info else None,
            "snpid": (live_info.snpid if live_info else slots[0].get("snpid") if slots else None)
                     if reported_count<=1 else None,
            "container_snpid": live_info.snpid if live_info else None,
            "state_encrypted": live_info.encrypted if live_info else "not_inspected",
            "state_capture": state_meta,
            "ledger_stale": state_stale,
        },
        "rack_empty": not reported_count if authoritative else None,
        "slot_count": reported_count if authoritative else None,
        "slot_count_basis": "live_slot_list" if authoritative else "unknown",
        "slot_numbering": "slot_index is the 1-based instrument ID. display_order is its visible row.",
        "known_slots": len(slots),
        "rack_slots": public_slots,
        "controls": {
            "host_automation": host_params,
            "nks_mapped_controls": nks_controls,
            "midi_and_velocity_controls": midi_controls,
            "keyswitches": keyswitches,
            "shared_control_warnings": _build_shared_control_warnings(public_slots),
        },
        "outputs": outputs,
        "kontakt_outputs": list(live_info.main_outputs) if live_info else None,
        "control_methods": _CONTROL_METHODS_GUIDE,
        "persistence_layers": _PERSISTENCE_LAYERS,
    }


# ---- Slot / Snapshot / Multi operations -----------------------------------------------------------------------

def _ui_continuation_for_slot_edit(
    *,
    action_label: str,
    track_name: str,
    slot: int | None,
    file_path: str | None = None,
    snapshot_title: str | None = None,
    why: str,
) -> dict[str, Any]:
    """Return an honest, actionable UI continuation payload without killing the task or clobbering Slot 1."""
    steps: list[str] = []
    if snapshot_title:
        steps = [
            f"Open Kontakt 8 on Cubase track {track_name!r}.",
            f"Locate Instrument Slot {slot} in the Kontakt Rack.",
            "Click the Camera (Snapshots) icon in Slot " + str(slot) + "'s header bar.",
            f"Select snapshot {snapshot_title!r} from the dropdown.",
        ]
    elif file_path:
        fname = Path(file_path).name
        steps = [
            f"Open Kontakt 8 on Cubase track {track_name!r}.",
            (f"Drag {fname!r} to empty rack space to add a new instrument."
             if action_label == "append_slot"
             else f"Drop {fname!r} directly on the header of Slot {slot} to replace only that instrument."),
        ]
    return {
        "status": "ui_required",
        "written": False,
        "slot_1_protected": True,
        "why_ui_only": why,
        "ui_continuation": {
            "action": action_label,
            "track": track_name,
            "target_slot": slot,
            "file": file_path,
            "steps": steps,
        },
        "headless_alternative": (
            "If you want 100% headless loading and independent mixing/automation without UI interaction, "
            "create a dedicated Kontakt 8 Instrument track for the second instrument via tracks_create + instrument_preset_load."
        ),
    }


def _apply_unencrypted_vstpreset(studio, tinfo, original, new_comp, checkpoint=None):
    """Only literal, self-contained components may use this legacy file edit."""
    from hashlib import sha256
    from .core.state_snapshot import build_vstpreset
    plugin_id = tinfo["_instance"].get("plugin_id")
    if not plugin_id:
        return dict(status="incomplete", written=False, outcome="not_submitted",
                    error="The target Kontakt instance is not available.")
    expected = dict(class_id=KONTAKT_CLASS_ID, kontakt_plugin_id=plugin_id,
                    kontakt_exact_component=True, component=sha256(original).hexdigest())
    vst_bytes = build_vstpreset(KONTAKT_CLASS_ID, new_comp)
    with tempfile.TemporaryDirectory(prefix="kontakt-bmulti-") as tmpdir:
        tmp_preset = Path(tmpdir) / "kontakt-rack-edit.vstpreset"
        tmp_preset.write_bytes(vst_bytes)
        return studio._instrument_preset_file_load(tinfo["track_id"], str(tmp_preset),
                                                    expected_state=expected, checkpoint=checkpoint)


def _read_topology(studio, tinfo, checkpoint):
    """Inspect a targeted edit once. A missing or opaque state never proves emptiness."""
    instance = tinfo["_instance"]
    if not instance["is_kontakt"]:
        return None, None, 0 if (instance.get("raw_slot") or {}).get("state") == "empty" else None
    comp, _ = _capture_live_state_bytes(studio, tinfo["track_ref"], checkpoint=checkpoint,
                                      project_id=tinfo["track_id"].rsplit(".",1)[0])
    info = inspect_kontakt_bytes(comp, ext="", decompress_payload=True) if comp else None
    count = (len(info.rack_slots) if info and info.encrypted is False
             and info.slot_list_complete else None)
    return comp, info, count


def _load_with_routing(studio, project_id, tinfo, result, slot, midi_channel,
                       output, configure_track_channel, checkpoint):
    requested = midi_channel is not None or output is not None or configure_track_channel
    if result.get("status") != "loaded":
        return result
    if _requires_pause(result):
        return dict(result, status="incomplete", load_status="loaded", automatic_retry_allowed=False,
                    **({"routing":{"status":"not_attempted","written":False}} if requested else {}))
    if not requested:
        return result
    instance = tinfo.get("_instance") or {}
    observed = result.get("rack_after") or {}
    if (slot is None or not instance.get("is_kontakt") or not instance.get("plugin_id")
            or result.get("confirmed_plugin_id", instance["plugin_id"]) != instance["plugin_id"]
            or observed.get("title_matches_file") is False):
        receipt = dict(status="not_attempted", written=False, outcome="not_submitted",
                       reason="No matching instrument and slot address for this load. See rack_after.")
    else:
        try:
            title = observed.get("instrument_name") or result.get("expected_program")
            target = dict(tinfo, _expected_program=title, _expected_slot=slot)
            receipt = _set_routing_one_track(
                studio, project_id, target, slot=slot, midi_channel=midi_channel, output=output,
                configure_track_channel=configure_track_channel, checkpoint=checkpoint)
        except Exception as exc:
            receipt = _interrupted(exc) or dict(status="incomplete", result_unknown=True,
                                                error=str(exc), automatic_retry_allowed=False)
    result["routing"] = receipt
    if _requires_pause(receipt) or receipt.get("status") not in ("applied", "no_change", "unchanged"):
        result.update(status="incomplete" if _requires_pause(receipt) else "partial",
                      instrument_loaded=True, load_status="loaded", automatic_retry_allowed=False)
    return result


def _apply_issue(result):
    if _requires_pause(result):
        return dict(result, status="incomplete", route="kontakt_state_apply", automatic_retry_allowed=False)
    if result.get("status") in ("loaded", "applied"):
        return None
    return dict(result, route="kontakt_state_apply", automatic_retry_allowed=False)


def _apply_unknown(exc):
    return dict(status="incomplete", error=str(exc), result_unknown=True, written=None,
                automatic_retry_allowed=False, request_id=str(getattr(exc,"request_id","") or ""))


def _drop_rack_file(studio, tinfo, target, checkpoint, controls=None, *, panel=None):
    instance = tinfo["_instance"]
    address = {"plugin_id": instance.get("plugin_id"), "class_id": instance.get("class_id"),
               "state": (instance.get("raw_slot") or {}).get("state")}
    result = studio._load_sound_by_drop(dict(target.sound, _kontakt_target=address, _kontakt_before=controls, _kontakt_panel=panel), target.public,
                                        tinfo["track_id"], checkpoint)
    # Do not let a pending dialog or a post-read error swallow a submission receipt.
    if result.get("status") not in ("loaded", "finished"):
        return result, {}
    if _requires_pause(result):
        return dict(result, status="incomplete", load_status=result["status"],
                    automatic_retry_allowed=False), {}
    try:
        after = _read_kontakt_instance(studio, tinfo["track_id"])
    except Exception as exc:
        return dict(result, status="incomplete", load_status=result["status"], instance_read_error=str(exc),
                    post_read=_interrupted(exc), automatic_retry_allowed=False), {}
    expected_id = result.get("target_plugin_id") or instance.get("plugin_id")
    if (not after.get("is_kontakt") or not after.get("plugin_id")
            or (expected_id and expected_id != after["plugin_id"])):
        return dict(result, status="incomplete", load_status=result["status"], result_unknown=True,
                    automatic_retry_allowed=False, error="The instrument changed during the drop. No replay."), {}
    return dict(result, confirmed_plugin_id=after["plugin_id"]), after


def _snapshot_controls(studio, instance, finfo):
    """Read only the host page containing the snapshot's published controls."""
    if not instance.get("plugin_id") or not finfo:
        return {}
    ids = {p.host_automation_id for p in finfo.nks_parameters if p.host_automation_id >= 0}
    if not ids:
        return {}
    try:
        page = studio.plugin_parameters_read(plugin_id=instance["plugin_id"], offset=min(ids),
                                             limit=min(200, max(ids) - min(ids) + 1))
        if page.get("plugin_id", instance["plugin_id"]) != instance["plugin_id"]:
            return {}
        return {row["parameter_id"]: (row.get("title") or row.get("name"), row["normalized"], row.get("display"))
                for row in page.get("parameters") or []
                if row.get("parameter_id") in ids and not row.get("read_only")
                and not is_unbound_kontakt_host_param(row.get("title") or row.get("name"))
                and isinstance(row.get("normalized"), (float, int))}
    except (ValueError, RuntimeError, OSError):
        return {}


def _changed_controls(before, after):
    """Some patches update display strings while keeping the prior normalized value."""
    delta = []
    for param, (title, value, display) in after.items():
        if param not in before or before[param][0] != title:
            continue
        _, previous_value, previous_display = before[param]
        if not display or not previous_display or display == previous_display:
            continue
        delta.append(dict(parameter_id=param, title=title, before=previous_display, after=display,
                          previous_normalized=previous_value, normalized=value,
                          normalized_changed=previous_value != value))
    return delta


def observe_drop_controls(session, project, witness):
    """Reuse the in-flight session to read just this instrument and page."""
    from .adapters.plugin_ops import search_plugin_parameters
    plugin_id, before = witness
    if not plugin_id or not before:
        return []
    page = search_plugin_parameters(session, project, plugin_id, offset=min(before),
                                    limit=min(200, max(before)-min(before)+1))
    if page.get("plugin_id") != plugin_id:
        return []
    after = {row["parameter_id"]: (row.get("title") or row.get("name"), row["normalized"], row.get("display"))
             for row in page.get("parameters", ()) if row.get("parameter_id") in before
             and not row.get("read_only") and isinstance(row.get("normalized"), (int, float))}
    return _changed_controls(before, after)


def _address(info, count, slot):
    """Return the instrument ID and coordinates in the *current* native display order."""
    from .kontakt_panel import _key
    if count is None:
        return (None, dict(name=slot)) if isinstance(slot, str) else (None, None)
    rows = sorted(info.rack_slots, key=lambda r:r.display_order) if info and count else []
    matches = [(i, r) for i, r in enumerate(rows)
               if (_key(r.instrument_name) == _key(slot) if isinstance(slot,str)
                   else r.slot_index + 1 == slot)]
    if len(matches) != 1:
        return None, None
    index, row = matches[0]
    return row.slot_index+1, dict(name=row.instrument_name, index=index, order=[r.instrument_name for r in rows])


def _observed_rack(studio, tinfo, result, before, original_count, requested, mode, path, checkpoint):
    """Use the native ID delta, never a row number or the count of occupied slots."""
    if (result.get("status") not in ("loaded","finished") or _requires_pause(result)
            or original_count is None or before is None or not before.slot_list_complete):
        return None
    try:
        _, after, count = _read_topology(studio,tinfo,checkpoint)
    except (OSError, RuntimeError, ValueError) as exc:
        result.update(rack_read_error=str(exc), post_read=_interrupted(exc))
        return None
    if count is None or not after or not after.slot_list_complete:
        result["rack_read_error"] = "Kontakt did not expose a complete slot table after the drop."
        return None
    from .kontakt_panel import _key
    initial = {r.slot_index+1:r.instrument_name for r in before.rack_slots}
    now = {r.slot_index+1:r.instrument_name for r in after.rack_slots}
    added = set(now) - set(initial)
    appended = mode == "append_slot"
    slot = (next(iter(added)) if len(added)==1 else None) if appended else requested
    others = all(now.get(k) == v for k,v in initial.items() if appended or k != slot)
    actual = now.get(slot)
    result["rack_after"] = dict(slot_count=count, slot=slot, instrument_name=actual,
                                other_titles_preserved=others, titles_by_id=now)
    if not (others and original_count == len(initial) and count == len(now)
            and count == len(initial)+int(appended) and actual and (appended or slot in initial)):
        result.update(status="incomplete", load_status=result["status"], automatic_retry_allowed=False,
                      error="Kontakt returned a different rack layout. See rack_after. Do not repeat this load.")
        return None
    matched = _key(actual) == _key(Path(path).stem)
    result["rack_after"]["title_matches_file"] = matched
    if matched and (appended or actual != initial.get(slot)):
        result.update(status="loaded", state_changed=True, written=True,
                      verification_basis="The expected Kontakt instrument title appeared in the requested slot.")
    return slot


def _native_slot(studio, project_id, tinfo, target, info, count, slot_no, mode, address,
                 midi_channel, output, configure_track_channel, checkpoint):
    from .kontakt_panel import target as panel_target
    panel = panel_target(studio,checkpoint=checkpoint,**address)
    result, observed = _drop_rack_file(studio,tinfo,target,checkpoint,panel=panel)
    if result.get("status") == "ui_required":
        return dict(_ui_continuation_for_slot_edit(
            action_label=mode, track_name=tinfo["track_name"], slot=slot_no or address.get("name"),
            file_path=target.sound["path"], why=result["why_ui_only"]), **result)
    slot_no = (_observed_rack(studio,tinfo,result,info,count,slot_no,mode,target.sound["path"],checkpoint)
               if observed else None)
    # The file name can legitimately differ from the program name. Keep
    # the native name and ID but do not attach a guessed file to that slot.
    match = (result.get("rack_after") or {}).get("title_matches_file")
    out = enrich_kontakt_drop_result(
        studio,result,target,track=tinfo["track_name"],mode=mode,
        slot_index=slot_no if match is not False else None,
        project_id=project_id,track_ref=tinfo["track_ref"],plugin_id=observed.get("plugin_id"))
    out.update(mode=mode, slot=slot_no, target_instrument=address.get("name"))
    if (slot_no is None or match is False) and observed:
        ledger = get_ledger(studio, project_id,tinfo["track_ref"])
        ledger.single_from_load = False
        if mode == "replace_slot":
            if slot_no is None:
                ledger.slots.clear()
            else:
                ledger.slots[:] = [r for r in ledger.slots if r.slot_index != slot_no]
        if out.get("rack_read_error") and _requires_pause(out):
            out.update(status="incomplete", load_status=out["status"], automatic_retry_allowed=False)
    return _load_with_routing(studio, project_id,dict(tinfo,_instance=observed),out,slot_no,midi_channel,
                              output,configure_track_channel,checkpoint)


def _load_slot_one_track(
    studio: Any,
    project_id: str,
    tinfo: dict[str, Any],
    *,
    mode: str,  # replace_slot | append_slot
    slot: int | str,
    only_empty: bool = False,
    sound_id: str | None = None,
    preset_path: str | None = None,
    name: str | None = None,
    library: str | None = None,
    midi_channel: int | str | None = None,
    output: str | None = None,
    configure_track_channel: bool = False,
    checkpoint: Any = None,
) -> dict[str, Any]:
    track_id = tinfo["track_id"]
    track_ref = tinfo["track_ref"]
    track_name = tinfo["track_name"]

    target = resolve_kontakt_target(
        studio,
        sound_id=sound_id,
        preset_path=preset_path,
        name=name,
        library=library,
        allowed_exts=(".nki",),
    )
    if not target.ok or target.sound is None or target.public is None:
        return target.to_refusal_dict() | {"track": track_name}

    inst = tinfo["_instance"]
    comp, live_info, count = _read_topology(studio, tinfo, checkpoint)
    if only_empty and count != 0:
        return dict(status="rack_changed", written=False, track=track_name,
                    error="The destination is no longer empty. The parent was not loaded.")
    # Only a confirmed empty instrument can accept an unaddressed initial drop.
    target_slot = 1 if count == 0 and mode == "append_slot" else slot
    if target_slot == 1 and count == 0:
        res, inst_after = _drop_rack_file(studio, tinfo, target, checkpoint)
        out = enrich_kontakt_drop_result(
            studio,
            res,
            target,
            track=track_name,
            mode="replace_slot",
            slot_index=1,
            project_id=project_id,
            track_ref=track_ref,
            plugin_id=inst_after.get("plugin_id"),
        )
        if out.get("status") == "loaded":
            get_ledger(studio, project_id, track_ref).single_from_load = True
        out["mode"] = mode
        out["slot"] = target_slot
        out["expected_program"] = Path(target.sound["path"]).stem
        return _load_with_routing(studio, project_id, dict(tinfo,_instance=inst_after), out, target_slot, midi_channel,
                                  output, configure_track_channel, checkpoint)

    # Prefer Kontakt's actual editor, even for readable containers. The index in
    # the serialized list need not be the row displayed by the instrument.
    if mode == "append_slot":
        target_slot = None
        address = dict(append=True)
    else:
        target_slot, address = _address(live_info, count, slot)
    if address and inst["is_kontakt"] and callable(getattr(studio,"window_capture",None)):
        return _native_slot(studio,project_id,tinfo,target,live_info,count,target_slot,mode,address,
                            midi_channel,output,configure_track_channel,checkpoint)
    target_finfo = target.file_info
    if (target_finfo and live_info and live_info.self_contained_slots and target_finfo.encrypted is False):
        target_finfo = inspect_kontakt_file(Path(target.sound["path"]), decompress_payload=True)
        if mode == "append_slot" and count is not None and (
                {r.slot_index for r in live_info.rack_slots} == set(range(count))):
            # Only the self-contained codec generates slot IDs in file order.
            target_slot = count + 1
    if (count is not None and comp and live_info and live_info.self_contained_slots
            and target_finfo and target_finfo.self_contained_slots and len(target_finfo.rack_slots)==1
            and target_slot is not None and (mode == "append_slot" or
                any(row.slot_index + 1 == target_slot for row in live_info.rack_slots))):
        submitted = False
        try:
            slot_chunk, = program_chunks(Path(target.sound["path"]).read_bytes(),target_finfo)
            new_comp = edit_unencrypted_bmulti_slots(
                comp,
                operation="append_slot" if mode == "append_slot" else "replace_slot",
                slot_index=(next(i for i,r in enumerate(live_info.rack_slots) if r.slot_index+1==target_slot)
                            if mode == "replace_slot" else None),
                slot_chunk=slot_chunk,
            )
            submitted = True
            apply_res = _apply_unencrypted_vstpreset(studio, tinfo, comp, new_comp, checkpoint=checkpoint)
            if not _apply_issue(apply_res):
                record_loaded_kontakt(
                    studio,
                    project_id=project_id,
                    track_ref=track_ref,
                    plugin_id=inst.get("plugin_id"),
                    path=target.sound["path"],
                    sound_id=target.sound.get("sound_id"),
                    file_info=target_finfo,
                    mode=mode,
                    slot_index=target_slot,

                    fingerprint=state_fingerprint(new_comp),
                )
                out = {
                    "status": "loaded", "written": True, "route": "unencrypted_bmulti_slot_edit",
                    "live_status": "state_applied", "track": track_name, "mode": mode,
                    "slot": target_slot, "other_slots_targeted": False,
                    "expected_program": target_finfo.rack_slots[0].instrument_name,
                    "slot_1_untouched": target_slot != 1, "sound": target.public,
                    "apply": apply_res,
                }
                return _load_with_routing(studio, project_id, tinfo, out, target_slot, midi_channel,
                                          output, configure_track_channel, checkpoint)
            return _apply_issue(apply_res)
        except Exception as exc:
            if submitted:
                return _apply_unknown(exc)
            if not isinstance(exc, (ValueError, OSError, IndexError)):
                raise

    why = ("Use read_panel=true to see visible instruments, then pass an exact header name as slot."
           if count is None else "No unique matching instrument. Check read_state=true for current slot IDs.")
    res_ui = _ui_continuation_for_slot_edit(
        action_label=mode,
        track_name=track_name,
        slot=target_slot or slot,
        file_path=target.sound["path"],
        why=why,
    )
    res_ui["sound"] = target.public
    res_ui["encrypted"] = target_finfo.encrypted if target_finfo else None
    return res_ui


def _load_snapshot_one_track(
    studio: Any,
    project_id: str,
    tinfo: dict[str, Any],
    *,
    slot: int | str = 1,
    sound_id: str | None = None,
    preset_path: str | None = None,
    name: str | None = None,
    library: str | None = None,
    auto_load_parent: bool = False,
    checkpoint: Any = None,
) -> dict[str, Any]:
    """Load a `.nksn` sound snapshot onto its matching parent Instrument slot (separate from Rack/Track presets)."""
    track_id = tinfo["track_id"]
    track_ref = tinfo["track_ref"]
    track_name = tinfo["track_name"]

    target = resolve_kontakt_target(
        studio,
        sound_id=sound_id,
        preset_path=preset_path,
        name=name,
        library=library,
        allowed_exts=(".nksn",),
    )
    if not target.ok or target.sound is None or target.public is None:
        return target.to_refusal_dict() | {"track": track_name}

    finfo = target.file_info
    parent_hint = finfo.parent_nki_hint if finfo else None
    snap_title = (finfo.metadata.get("title") if finfo else None) or Path(target.sound["path"]).stem
    snap_snpid = finfo.snpid if finfo else None

    ledger = get_ledger(studio, project_id, track_ref)
    # File identities observed by a previous client do not prove the current
    # instrument. Prefer the live header, including on a fresh connection.
    from .kontakt_panel import _key, target as panel_target
    can_target = callable(getattr(studio,"window_capture",None))
    _, live_info, count = _read_topology(studio,tinfo,checkpoint)
    target_slot, address = _address(live_info,count,slot)
    if count == 0 and slot == 1:
        target_slot = 1
    if count is None and isinstance(slot,int):
        target_slot = slot
    loaded_slot = ledger.get_slot(target_slot) if count is None else None
    parent_title = Path(parent_hint).stem if parent_hint else None
    if address and parent_title and _key(address["name"]) != _key(parent_title):
        return dict(status="parent_instrument_mismatch",written=False,track=track_name,
                    expected_parent_nki=parent_hint,loaded_instrument=address["name"],slot=slot)
    if live_info and live_info.snpid and snap_snpid and count in (0,1) and live_info.snpid.casefold()!=snap_snpid.casefold():
        return dict(status="parent_instrument_mismatch",written=False,track=track_name,
                    expected_parent_nki=parent_hint, snapshot_snpid=snap_snpid, loaded_snpid=live_info.snpid)

    parent_res = None
    # Check parent .nki compatibility when we know what is loaded in target_slot
    if loaded_slot is not None:
        loaded_nki = Path(loaded_slot.path).name if loaded_slot.path else loaded_slot.instrument_name
        parent_matches = True
        if parent_hint:
            parent_matches = (
                Path(parent_hint).stem.casefold() == Path(loaded_nki).stem.casefold()
                or Path(parent_hint).stem.casefold() == loaded_slot.instrument_name.strip().casefold()
            )
        if snap_snpid and loaded_slot.snpid:
            parent_matches &= snap_snpid.casefold() == loaded_slot.snpid.casefold()
        if not parent_matches:
            return {
                "status": "parent_instrument_mismatch",
                "written": False,
                "track": track_name,
                "slot": target_slot,
                "snapshot": target.public,
                "expected_parent_nki": parent_hint,
                "snapshot_snpid": snap_snpid,
                "loaded_instrument": loaded_slot.instrument_name,
                "loaded_snpid": loaded_slot.snpid,
                "error": (
                    f"Snapshot {snap_title!r} (.nksn) belongs to {parent_hint or f'SNPID {snap_snpid}'}, "
                    f"but Slot {target_slot} currently holds {loaded_slot.instrument_name!r}. "
                    "Choose a matching snapshot or load its parent .nki first."
                ),
            }
    elif auto_load_parent and parent_hint and target_slot == 1 and count == 0:
        parent_res = _load_slot_one_track(
            studio, project_id, tinfo, mode="replace_slot", slot=1,
            name=Path(parent_hint).stem, library=library, checkpoint=checkpoint, only_empty=True,
        )
        if parent_res.get("status") != "loaded" or _requires_pause(parent_res):
            return {
                "status": "parent_load_failed",
                "written": parent_res.get("written", False),
                "track": track_name,
                "expected_parent_nki": parent_hint,
                "parent_result": parent_res,
                **({"automatic_retry_allowed": False} if _requires_pause(parent_res) else {}),
            }

        expected = parent_res.get("confirmed_plugin_id")
        try:
            current = _read_kontakt_instance(studio, track_id)
        except Exception as exc:
            return dict(status="incomplete", written=True, track=track_name, parent_loaded=True,
                        parent_result=parent_res, snapshot_submitted=False, automatic_retry_allowed=False,
                        post_read=_interrupted(exc), error=str(exc))
        ledger = get_ledger(studio, project_id, track_ref)
        loaded_slot = ledger.get_slot(1)
        if (not expected or not current.get("is_kontakt") or current.get("plugin_id") != expected
                or not loaded_slot or not ledger.single_from_load
                or _key(Path(loaded_slot.path or loaded_slot.instrument_name).stem) != _key(parent_title)):
            return dict(status="incomplete", written=True, track=track_name, parent_loaded=True,
                        parent_result=parent_res, snapshot_submitted=False, automatic_retry_allowed=False,
                        error="Kontakt or its parent slot changed after loading. No snapshot submitted.")
        tinfo = dict(tinfo, _instance=current)

    elif count == 0:
        return dict(status="not_loadable", issue_kind="snapshot_needs_parent_nki",
                    expected_parent_nki=parent_hint, written=False, track=track_name,
                    why_not="Load the parent .nki first, or use auto_load_parent=true.")
    # A newly installed parent is unambiguous. Otherwise address the actual
    # header rather than relying on the saved state of a previous request.
    panel = None
    known_parent = bool(parent_hint and loaded_slot and target_slot==1 and len(ledger.slots)==1
                        and ledger.single_from_load)
    if can_target and parent_res and parent_title:
        panel = panel_target(studio,checkpoint=checkpoint,name=parent_title,sole=True)
    elif can_target and parent_title:
        if not address and count is None and slot == 1:
            address = dict(name=parent_title, sole=True)
            if not known_parent:
                target_slot = None  # a visible parent name is not a program ID
        if address:
            panel = panel_target(studio,checkpoint=checkpoint,**address)
            known_parent = True
    elif not can_target and count == 1 and address and parent_title:
        known_parent = True
    if not known_parent:
        res_ui = _ui_continuation_for_slot_edit(
            action_label="load_snapshot",
            track_name=track_name,
            slot=target_slot,
            file_path=target.sound["path"],
            snapshot_title=snap_title,
            why="Cannot confirm one matching parent instrument for the snapshot. Use the slot Camera menu.",
        )
        res_ui["snapshot"] = target.public
        res_ui["parent_nki_hint"] = parent_hint
        return res_ui

    # Only obtain an additional witness for a snapshot with public controls.
    prior_controls = _snapshot_controls(studio, tinfo["_instance"], finfo)
    res, inst_after = _drop_rack_file(studio, tinfo, target, checkpoint, prior_controls, panel=panel)
    out = enrich_kontakt_drop_result(
        studio,
        res,
        target,
        track=track_name,
        mode="load_snapshot",
        prior_controls=prior_controls,
        slot_index=target_slot,
        project_id=project_id,
        track_ref=track_ref,
        plugin_id=inst_after.get("plugin_id"),
    )
    out["slot"] = target_slot
    out["persistence_layer"] = "snapshot"
    if prior_controls and out.get("status") == "finished" and out.get("plugin_accepted_file"):
        after_controls = _snapshot_controls(studio, inst_after, finfo)
        changed = _changed_controls(prior_controls, after_controls)
        if changed:
            out.update(status="loaded", state_changed=True, written=True, observed_changes=changed,
                       drop_phase="loaded_parameters_changed",
                       verification_basis="Kontakt accepted the snapshot and the same instance changed published parameters.")
            if target_slot is not None:
                record_loaded_kontakt(studio, project_id=project_id, track_ref=track_ref,
                                      plugin_id=inst_after.get("plugin_id"), file_info=finfo,
                                      path=target.sound["path"], sound_id=target.sound.get("sound_id"),
                                      mode="load_snapshot", slot_index=target_slot)
    out["parent_nki_hint"] = parent_hint
    if parent_res:
        out["parent_result"] = parent_res
        if out.get("status") != "loaded":
            out.update(written=True, parent_loaded=True, automatic_retry_allowed=False)
    return out


def _load_multi_one_track(
    studio: Any,
    project_id: str,
    tinfo: dict[str, Any],
    *,
    mode: str | None,  # replace_multi | append_multi
    sound_id: str | None = None,
    preset_path: str | None = None,
    name: str | None = None,
    library: str | None = None,
    checkpoint: Any = None,
) -> dict[str, Any]:
    """Load a `.nkm` Multi with explicit `replace_multi` vs `append_multi` semantics."""
    track_id = tinfo["track_id"]
    track_ref = tinfo["track_ref"]
    track_name = tinfo["track_name"]

    target = resolve_kontakt_target(
        studio,
        sound_id=sound_id,
        preset_path=preset_path,
        name=name,
        library=library,
        allowed_exts=(".nkm",),
    )
    if not target.ok or target.sound is None or target.public is None:
        return target.to_refusal_dict() | {"track": track_name}

    ledger = get_ledger(studio, project_id, track_ref)
    if mode not in (None, "replace_multi", "append_multi"):
        raise ValueError("Use replace_multi or append_multi.")
    if mode is None:
        count = None if ledger.slots else _read_topology(studio, tinfo, checkpoint)[2]
        if count != 0:
            return {
                "status": "mode_required",
                "written": False,
                "track": track_name,
                "multi": target.public,
                "occupied_slots": count,
                "error": (
                    f"Track {track_name!r} has an occupied or unconfirmed rack. "
                    "Specify mode='replace_multi' (replace entire Rack) or mode='append_multi' (merge/append slots)."
                ),
            }
        mode = "replace_multi"

    if mode == "append_multi":
        comp, live_info, count = _read_topology(studio,tinfo,checkpoint)
        finfo = target.file_info
        if count == 0:
            pass  # Into an empty rack the native drop is unambiguous.
        elif (count is not None and comp and live_info and live_info.self_contained_slots
              and finfo and finfo.self_contained_slots and finfo.rack_slots):
            try:
                chunks = program_chunks(Path(target.sound["path"]).read_bytes(),finfo)
                cur = comp
                for row,chunk in sorted(zip(finfo.rack_slots,chunks), key=lambda pair:pair[0].display_order):
                    cur = edit_unencrypted_bmulti_slots(
                        cur, operation="append_slot", slot_chunk=chunk)
            except (ValueError, OSError, IndexError) as exc:
                return dict(status="ui_required", written=False, track=track_name, mode=mode,
                            multi=target.public, why_ui_only=str(exc))
            try:
                result = _apply_unencrypted_vstpreset(studio,tinfo,comp,cur,checkpoint=checkpoint)
            except Exception as exc:
                return _apply_unknown(exc)
            if _apply_issue(result):
                return _apply_issue(result)
            # File order is not slot order after an append. Let the actual rack
            # identify those IDs on its next read, without guessed assignments.
            ledger.single_from_load = False
            ledger.last_fingerprint = state_fingerprint(cur)
            return dict(status="loaded", written=True, route="unencrypted_bmulti_append",
                        live_status="state_applied", track=track_name, mode=mode, apply=result,
                        appended_slots=len(chunks), multi=target.public)
        else:
            return dict(status="ui_required", written=False, slot_1_protected=True,
                        track=track_name, mode=mode, multi=target.public,
                        why_ui_only="Merge this Multi with Kontakt's native dialog to preserve the loaded instruments and file references.",
                        ui_continuation=dict(action=mode, track=track_name, file=target.sound["path"],
                            steps=["Load the Multi in Kontakt and choose its merge/append option if offered.",
                                   "Cancel if only replacement is offered."]))
    # replace_multi: drop .nkm via unified plugin_file_drop; if Kontakt shows 'Replace Multi?' dialog, pauses cleanly as needs_user!
    res, inst_after = _drop_rack_file(studio, tinfo, target, checkpoint)
    out = enrich_kontakt_drop_result(
        studio,
        res,
        target,
        track=track_name,
        mode="replace_multi",
        slot_index=1,
        project_id=project_id,
        track_ref=track_ref,
        plugin_id=inst_after.get("plugin_id"),
    )
    out["persistence_layer"] = "rack_state"
    out["mode"] = mode
    out["live_status"] = out.get("status")
    if out.get("dialog_kind") == "replace_confirmation":
        out["note"] = (
            "Kontakt displayed its native 'Replace Multi?' confirmation dialog. Choose Yes (Replace) or No (Merge) "
            "in Cubase, then call instrument_preset_load(action='finish_load', track=...)."
        )
    return out


# ---- Explicit Control Mapping / Unmapping & Slot Routing ------------------------------------------------------

def _map_or_unmap_control(
    studio: Any,
    project_id: str,
    tinfo: dict[str, Any],
    *,
    unmap: bool = False,
    slot: int = 1,
    control_name: str | None = None,
    host_automation_id: int | None = None,
    midi_cc: int | None = None,
    midi_channel: int | str | None = None,
    replace_existing: bool = False,
    record_observed: bool = False,
) -> dict[str, Any]:
    """Inspect, explicitly bind/unbind, or provide Kontakt Automation UI continuation without touching existing bindings."""
    track_id = tinfo["track_id"]
    track_ref = tinfo["track_ref"]
    track_name = tinfo["track_name"]

    if (host_automation_id is None) == (midi_cc is None):
        raise ValueError("Specify one of host_automation_id or midi_cc.")
    if host_automation_id is not None and (type(host_automation_id) is not int or host_automation_id < 0):
        raise ValueError("host_automation_id must be a nonnegative host parameter ID.")
    if midi_cc is not None and (type(midi_cc) is not int or not 0<=midi_cc<=127):
        raise ValueError("midi_cc must be 0..127.")

    inst = tinfo.get("_instance") or _read_kontakt_instance(studio, track_id)
    if not inst["is_kontakt"]:
        return {"status": "not_kontakt", "written": False, "track": track_name}

    ledger = get_ledger(studio, project_id, track_ref)
    target_slot = max(1, int(slot))
    obs_slot = ledger.get_slot(target_slot)

    # 1. Check live Host Automation state BEFORE doing anything (never silently overwrite an existing binding!)
    if host_automation_id is not None:
        hid = int(host_automation_id)
        # Kontakt publishes Host Automation IDs in slot order. Require the actual ID, not an array index guess.
        host_scan=_read_host_parameters(studio,inst.get("plugin_id"),offset=hid,limit=1,include_unbound=True)
        existing_bound=next((p for p in host_scan["bound"] if p.get("parameter_id")==hid),None)
        if existing_bound is None and not any(p.get("parameter_id")==hid for p in host_scan.get("unbound_placeholders",[])):
            return dict(status="unavailable",written=False,track=track_name,host_automation_id=hid,
                        error=host_scan.get("error") or "This instance did not publish a Host Automation assignment at this ID.",
                        total_published=host_scan.get("total_published"))
        if unmap:
            if existing_bound is None:
                # Also clear any observed ledger entry
                if obs_slot:
                    obs_slot.custom_bindings = [
                        b for b in obs_slot.custom_bindings
                        if not (b.get("kind") == "host" and b.get("host_automation_id") == hid)
                    ]
                return {
                    "status": "no_change",
                    "written": False,
                    "track": track_name,
                    "host_automation_id": hid,
                    "note": f"Host Automation slot #{hid:03d} is already unbound.",
                }
            return {
                "status": "ui_required",
                "written": False,
                "track": track_name,
                "slot": target_slot,
                "host_automation_id": hid,
                "currently_bound_to": existing_bound.get("name"),
                "why_ui_only": (
                    "VST3 does not expose an API to detach Kontakt's internal Host Automation slot assignment."
                ),
                "ui_continuation": {
                    "action": "unmap_host_automation",
                    "track": track_name,
                    "steps": [
                        f"Open Kontakt 8 on Cubase track {track_name!r}.",
                        "Open the left Side Pane -> click 'Auto' -> 'Host Automation'.",
                        f"Select slot #{hid:03d} ({existing_bound.get('name')!r}) -> click 'Remove'.",
                    ],
                },
            }

        # Map Host Automation slot
        if existing_bound is not None:
            same_name = control_name and re.fullmatch(re.escape(control_name.strip().casefold()) + r"(?:\s+vol(?:ume)?)?",str(existing_bound.get("name") or "").strip().casefold())
            if same_name:
                return {
                    "status": "already_mapped",
                    "written": False,
                    "track": track_name,
                    "slot": target_slot,
                    "host_automation_id": hid,
                    "parameter": existing_bound,
                    "control_path": "plugin_parameters_set / automation_edit(target='plugin_parameter')",
                }
            if not replace_existing:
                return {
                    "status": "conflict",
                    "written": False,
                    "track": track_name,
                    "host_automation_id": hid,
                    "currently_bound_to": existing_bound.get("name"),
                    "error": (
                        f"Host Automation slot #{hid:03d} is already bound to {existing_bound.get('name')!r}. "
                        "Existing mappings are never silently altered; pick an unbound slot or pass replace_existing=true."
                    ),
                }

        if record_observed and obs_slot is not None:
            obs_slot.custom_bindings = [
                b for b in obs_slot.custom_bindings
                if not (b.get("kind") == "host" and b.get("host_automation_id") == hid)
            ]
            obs_slot.custom_bindings.append({
                "kind": "host",
                "name": control_name or f"Host #{hid:03d}",
                "host_automation_id": hid,
                "control_path": "plugin_parameters_set / automation_edit(target='plugin_parameter')",
                "provenance": "observed",
            })
            return {
                "status": "recorded_observed",
                "written": False,
                "track": track_name,
                "slot": target_slot,
                "host_automation_id": hid,
                "name": control_name or f"Host #{hid:03d}",
            }

        return {
            "status": "ui_required",
            "written": False,
            "track": track_name,
            "slot": target_slot,
            "host_automation_id": hid,
            "control_name": control_name,
            "why_ui_only": (
                "Assigning an internal Kontakt knob to a VST3 Host Automation slot (use the published slot number) must be dragged "
                "inside Kontakt's Auto > Host Automation pane."
            ),
            "ui_continuation": {
                "action": "map_host_automation",
                "track": track_name,
                "steps": [
                    f"Open Kontakt 8 on Cubase track {track_name!r}.",
                    "Open the left Side Pane -> click 'Auto' -> 'Host Automation'.",
                    f"Drag slot #{hid:03d} onto knob {control_name or '(target control)'!r} inside Slot {target_slot}.",
                    "After binding, call kontakt_rack(action='inspect', track=...) to read the live published parameter.",
                ],
            },
        }

    # 2. MIDI CC mapping / unmapping
    cc_num = int(midi_cc)  # type: ignore[arg-type]
    eff_ch = midi_channel if midi_channel is not None else (obs_slot.midi_channel if obs_slot else "unknown")

    if unmap:
        # A UI handoff is not evidence of a change in the instrument.
        removed_obs = 0
        return {
            "status": "ui_required",
            "written": False,
            "track": track_name,
            "slot": target_slot,
            "midi_cc": cc_num,
            "cleared_observed_ledger_entries": removed_obs,
            "why_ui_only": "Removing a Kontakt internal MIDI CC Learn assignment happens in Kontakt's Auto > MIDI Automation pane.",
            "ui_continuation": {
                "action": "unmap_midi_cc",
                "track": track_name,
                "steps": [
                    f"Open Kontakt 8 on Cubase track {track_name!r}.",
                    "Open Side Pane -> 'Auto' -> 'MIDI Automation'.",
                    f"Select CC {cc_num} assignment for {control_name or f'Slot {target_slot}'!r} -> click 'Remove'.",
                ],
            },
        }

    # Check if already covered by curated library profile or existing custom binding
    if obs_slot is not None:
        existing_cc = next((b for b in obs_slot.custom_bindings if b.get("kind") == "midi_cc" and b.get("cc") == cc_num), None)
        if existing_cc and not replace_existing:
            if control_name and control_name.casefold() in str(existing_cc.get("name") or "").casefold():
                return {
                    "status": "already_mapped",
                    "written": False,
                    "track": track_name,
                    "slot": target_slot,
                    "binding": existing_cc,
                    "control_path": f"midi_add_controls / midi_edit_controls (cc={cc_num}, channel={eff_ch})",
                }
            return {
                "status": "conflict",
                "written": False,
                "track": track_name,
                "midi_cc": cc_num,
                "currently_bound_to": existing_cc.get("name"),
                "error": (
                    f"MIDI CC {cc_num} is already recorded for {existing_cc.get('name')!r} on Slot {target_slot}. "
                    "Pass replace_existing=true or pick another CC."
                ),
            }
        prof = match_library_profile(
            snpid=obs_slot.snpid, library=obs_slot.library,
            title=obs_slot.instrument_name, path=obs_slot.path,
        )
        if prof is not None:
            prof_cc = next((c for c in prof.controls if c.cc == cc_num), None)
            if prof_cc is not None and not replace_existing:
                if not control_name or control_name.casefold() in prof_cc.name.casefold() or control_name.casefold() == prof_cc.role.casefold():
                    return {
                        "status": "already_mapped",
                        "written": False,
                        "track": track_name,
                        "slot": target_slot,
                        "midi_cc": cc_num,
                        "midi_channel": eff_ch,
                        "control": prof_cc.to_dict(midi_channel=eff_ch),
                        "control_path": f"midi_add_controls / midi_edit_controls (cc={cc_num})",
                    }
                return {
                    "status": "conflict",
                    "written": False,
                    "track": track_name,
                    "midi_cc": cc_num,
                    "currently_bound_to": prof_cc.name,
                    "error": (
                        f"MIDI CC {cc_num} is already used by {prof.library_name} for {prof_cc.name!r}. "
                        "Avoid colliding with built-in expression CCs; choose an unused CC or pass replace_existing=true."
                    ),
                }

    if record_observed:
        if obs_slot is None:
            obs_slot = ObservedSlotEntry(
                slot_index=target_slot,
                slot_uid=ledger.next_uid(f"slot_{target_slot}"),
                instrument_name=f"Instrument {target_slot}",
                midi_channel=eff_ch,
            )
            ledger.slots.append(obs_slot)
        obs_slot.custom_bindings = [
            b for b in obs_slot.custom_bindings if not (b.get("kind") == "midi_cc" and b.get("cc") == cc_num)
        ]
        obs_slot.custom_bindings.append({
            "kind": "midi_cc",
            "name": control_name or f"CC {cc_num}",
            "cc": cc_num,
            "midi_channel": eff_ch,
            "control_path": f"midi_add_controls / midi_edit_controls (cc={cc_num})",
            "provenance": "observed",
        })
        return {
            "status": "recorded_observed",
            "written": False,
            "track": track_name,
            "slot": target_slot,
            "midi_cc": cc_num,
            "midi_channel": eff_ch,
            "name": control_name or f"CC {cc_num}",
        }

    return {
        "status": "ui_required",
        "written": False,
        "track": track_name,
        "slot": target_slot,
        "midi_cc": cc_num,
        "midi_channel": eff_ch,
        "control_name": control_name,
        "why_ui_only": (
            "Binding a new internal Kontakt knob to a MIDI CC uses Kontakt's MIDI Automation drag-and-drop "
            "or Right-click > 'Learn MIDI CC# Automation' inside the plugin UI."
        ),
        "ui_continuation": {
            "action": "map_midi_cc",
            "track": track_name,
            "steps": [
                f"Open Kontakt 8 on Cubase track {track_name!r}.",
                f"Locate knob {control_name or '(target control)'!r} inside Instrument Slot {target_slot}.",
                f"Either right-click the knob -> 'Learn MIDI CC# Automation' and send CC {cc_num}, "
                f"OR open Side Pane -> 'Auto' -> 'MIDI Automation' and drag CC {cc_num} onto the knob.",
                f"Then write the curve using midi_add_controls(cc={cc_num}, ...) on channel {eff_ch}.",
            ],
        },
    }


def _set_routing_one_track(
    studio: Any,
    project_id: str,
    tinfo: dict[str, Any],
    *,
    slot: int | str = 1,
    midi_channel: int | str | None = None,
    output: str | None = None,
    key_range: dict[str, int] | None = None,
    routes: list[dict] | None = None,
    configure_track_channel: bool = False,
    checkpoint: Any = None,
) -> dict[str, Any]:
    """Change Kontakt program routing. Cubase's track channel is independent and opt-in."""
    track_id = tinfo["track_id"]
    track_ref = tinfo["track_ref"]
    track_name = tinfo["track_name"]

    if midi_channel is not None:
        if isinstance(midi_channel, str):
            if midi_channel.strip().casefold() == "omni":
                midi_channel = "omni"
            elif midi_channel.strip().isdigit() and 1 <= int(midi_channel.strip()) <= 16:
                midi_channel = int(midi_channel.strip())
            else:
                raise ValueError("midi_channel must be 1..16 or 'omni'.")
        elif not (isinstance(midi_channel, int) and 1 <= midi_channel <= 16):
            raise ValueError("midi_channel must be 1..16 or 'omni'.")

    if key_range is not None:
        lo, hi = int(key_range.get("low", -1)), int(key_range.get("high", -1))
        if not (0 <= lo <= hi <= 127):
            raise ValueError("key_range must have 0 <= low <= high <= 127.")

    from .kontakt_routes import normalize_routes
    if routes is not None and (midi_channel is not None or output is not None):
        raise ValueError("Use routes or the single-slot midi_channel/output fields.")
    specs = (normalize_routes(routes) if routes is not None else
             normalize_routes([dict(slot=slot,midi_channel=midi_channel,output=output)])
             if midi_channel is not None or output is not None else [])
    contact = getattr(studio, "_kontakt_apply_routes", None)
    routed = None
    if specs and callable(contact):
        routed = contact(project_id, tinfo, specs, checkpoint=checkpoint)
        if _requires_pause(routed):
            return dict(routed, status="incomplete", automatic_retry_allowed=False)
        if routed["status"] not in ("applied","no_change"):
            return routed

    cubase_res = None
    cubase_written = False
    if configure_track_channel and hasattr(studio, "midi_routing_set"):
        target_track_ch = (midi_channel if type(midi_channel) is int and slot == 1 and routes is None else "any")
        try:
            cubase_res = studio.midi_routing_set(track_id, output_channel=target_track_ch, checkpoint=checkpoint)
            cubase_written = cubase_res.get("status") == "applied" and not _requires_pause(cubase_res)
        except Exception as exc:
            cubase_res = _interrupted(exc) or dict(status="not_applied", written=False, note=str(exc))
            if cubase_res["status"] == "not_applied" and tinfo.get("family") == "native_instrument_track_event":
                cubase_res["alternative"] = {
                    "tool":"midi_routing_set", "track":"<feeder MIDI track>",
                    "destinations":[track_name], "output_channel":target_track_ch}
    if configure_track_channel and cubase_res is None:
        cubase_res = dict(status="unavailable", written=False)
    if _requires_pause(cubase_res):
        result = routed if routed is not None else dict(track=track_name, slot=slot, written=None)
        result.update(status="incomplete", automatic_retry_allowed=False, cubase_midi_routing=cubase_res)
        return result
    if routed is not None:
        if configure_track_channel:
            routed["cubase_midi_routing"] = cubase_res
            if cubase_written:
                routed.update(status="applied", written=True)
            elif (cubase_res or {}).get("status") not in ("no_change","unchanged"):
                routed.update(status="incomplete" if _requires_pause(cubase_res or {}) else "partial",
                              automatic_retry_allowed=False)
        if key_range is not None:
            routed.update(status="partial" if routed["status"]!="incomplete" else "incomplete",
                          ui_continuation={"action":"set_key_range","target_slot":slot,"key_range":key_range})
        return routed
    if configure_track_channel and not specs and key_range is None:
        return dict(track=track_name, slot=slot, status=cubase_res["status"], written=cubase_written,
                    cubase_midi_routing=cubase_res)
    if routes is not None:
        return dict(status="ui_required", track=track_name, slot_routing_applied=False,
                    written=cubase_written, routes_requested=specs, cubase_midi_routing=cubase_res)

    ledger = get_ledger(studio, project_id, track_ref)
    target_slot = slot
    requested = {k: v for k, v in (
        ("midi_channel", midi_channel), ("output", output), ("key_range", key_range)
    ) if v is not None}

    ui_steps: list[str] = []
    if midi_channel is not None:
        ch_lbl = "Omni" if midi_channel == "omni" else f"[A] {midi_channel}"
        ui_steps.append(f"In Kontakt 8 on {track_name!r}, set Slot {target_slot} header 'MIDI Ch' -> {ch_lbl}.")
    if output is not None:
        ui_steps.append(f"In Kontakt 8 on {track_name!r}, set Slot {target_slot} header 'Output' -> {output!r}.")
    if key_range is not None:
        ui_steps.append(
            f"In Kontakt 8 Slot {target_slot} Instrument Options -> Key Range -> "
            f"{midi_note_name(int(key_range['low']))}..{midi_note_name(int(key_range['high']))}."
        )

    return {
        "status": "cubase_updated_kontakt_ui_needed" if cubase_written and ui_steps else ("ui_required" if ui_steps else "no_change"),
        "written": cubase_written,
        "track": track_name,
        "slot": target_slot,
        "slot_routing_requested": requested,
        "slot_routing_applied": False,
        "slot_routing_recorded": dict(requested, provenance="request_only", confirmed=False),
        "cubase_midi_routing": cubase_res,
        "shared_control_warnings": _build_shared_control_warnings([s.to_dict() for s in ledger.slots]),
        "ui_continuation": (
            {
                "action": "set_slot_routing",
                "track": track_name,
                "target_slot": target_slot,
                "steps": ui_steps,
                "why_ui_only": (
                    "Kontakt 8 does not publish per-slot MIDI channel, output bus, or key-range parameters over VST3; "
                    "The independent Cubase routing result is returned in cubase_midi_routing."
                ),
            }
            if ui_steps
            else None
        ),
    }


# ---- Top-level unified entry point ----------------------------------------------------------------------------

_PENDING = ("busy", "needs_user", "pending", "receipt_pending", "result_unknown", "unknown",
            "applied_pending", "restored_pending", "cleanup_pending", "submission_unconfirmed",
            "modal_dialog_open", "blocked_by_dialog")


def _requires_pause(row: Any) -> bool:
    """Stop on uncertain submissions or live UI ownership, including child operations."""
    if isinstance(row, (list, tuple)):
        return any(_requires_pause(v) for v in row)
    if not isinstance(row, dict):
        return False
    if (row.get("outcome") in _PENDING or row.get("status") in _PENDING
            or any(row.get(k) for k in _PENDING if k != "unknown")
            or row.get("editor_closed") is False or row.get("receipt_released") is False
            or row.get("automatic_retry_allowed") is False and row.get("status") == "incomplete"):
        return True
    return any(_requires_pause(v) for v in row.values() if isinstance(v, (dict, list, tuple)))


def _interrupted(exc):
    if isinstance(exc, ModalDialogUp):
        return dict(status="busy", busy=True, reason="modal_dialog_open", dialog=exc.dialogs,
                    needs_user="Finish the open dialog in Cubase.", written=None,
                    automatic_retry_allowed=False, error=str(exc))
    if getattr(exc, "outcome", None) in _PENDING:
        return _apply_unknown(exc)
    return None


def run_kontakt_rack(
    studio: Any,
    action: str = "inspect",
    *,
    track: str | list[str] | None = None,
    tracks: list[str] | None = None,
    slot: int | str = 1,
    mode: str | None = None,
    sound_id: str | None = None,
    preset_path: str | None = None,
    name: str | None = None,
    library: str | None = None,
    midi_channel: int | str | None = None,
    output: str | None = None,
    key_range: dict[str, int] | None = None,
    routes: list[dict] | None = None,
    control_name: str | None = None,
    host_automation_id: int | None = None,
    midi_cc: int | None = None,
    query: str | None = None,
    control_kind: str = "all",
    param_limit: int = 64,
    param_offset: int = 0,
    include_unbound: bool = False,
    read_state: bool = False,
    read_panel: bool = False,
    replace_existing: bool = False,
    record_observed: bool = False,
    auto_load_parent: bool = False,
    configure_track_channel: bool = False,
    checkpoint: Any = None,
) -> dict[str, Any]:
    """Unified Kontakt 8 Rack tool dispatcher (single track, batch list, or native @selected)."""
    valid_actions = ("inspect", "controls", "load_slot", "load_snapshot", "load_multi",
                     "map_control", "unmap_control", "set_routing")
    if action not in valid_actions:
        raise ValueError(f"Unsupported kontakt_rack action {action!r}; choose from {', '.join(valid_actions)}.")

    if routes is not None and action != "set_routing":
        raise ValueError("Use routes with action=set_routing.")
    project_id, target_tracks, is_batch = _resolve_target_tracks(studio, track, tracks)

    if isinstance(slot, str):
        slot = slot.strip()
        if slot.isdecimal():
            slot = int(slot)
        elif not slot or action not in ("load_slot", "load_snapshot","set_routing") or mode == "append_slot":
            raise ValueError("Use an exact title for replacement, snapshot or set_routing.")
    if not isinstance(slot, str) and (type(slot) is not int or slot < 1):
        raise ValueError("Use the one-based Kontakt slot number.")
    if action in ("load_slot", "map_control", "unmap_control", "set_routing") and midi_channel is not None:
        ch = str(midi_channel).strip().casefold()
        if ch == "omni":
            midi_channel = ch
        elif ch.isdigit() and 1 <= int(ch) <= 16:
            midi_channel = int(ch)
        else:
            raise ValueError("midi_channel must be 1..16 or 'omni'.")

    def _run_one(tinfo: dict[str, Any]) -> dict[str, Any]:
        if action not in ("inspect", "controls"):
            instance = _read_kontakt_instance(studio, tinfo["track_id"])
            tinfo = dict(tinfo, _instance=instance)
            empty = (instance.get("raw_slot") or {}).get("state") == "empty"
            if not instance["is_kontakt"] and not (
                empty and action in ("load_slot", "load_multi", "load_snapshot")
                and tinfo.get("family") == "native_instrument_track_event"
            ):
                return dict(status="not_kontakt", track=tinfo["track_name"], written=False,
                            loaded_plugin=instance.get("plugin_name"), class_id=instance.get("class_id"))
            if instance["is_kontakt"]:
                ledger_for_instance(studio, project_id, tinfo["track_ref"], instance.get("plugin_id"))
        if action == "inspect":
            return _inspect_one_track(
                studio, project_id, tinfo,
                read_state=read_state,
                read_panel=read_panel,
                param_limit=param_limit,
                param_offset=param_offset,
                query=query,
                include_unbound=include_unbound,
                slot_filter=slot if mode == "single_slot" else None,
                kind_filter=control_kind,
                checkpoint=checkpoint,
            )
        if action == "controls":
            inv = _inspect_one_track(
                studio, project_id, tinfo,
                read_state=read_state,
                read_panel=read_panel,
                param_limit=param_limit,
                param_offset=param_offset,
                query=query,
                include_unbound=include_unbound,
                slot_filter=slot if slot is not None and mode == "single_slot" else None,
                kind_filter=control_kind,
                checkpoint=checkpoint,
            )
            if inv.get("status") != "ok":
                return inv
            return {
                "status": "ok",
                "track": inv["cubase_track"]["track_name"],
                "rack_empty": inv["rack_empty"],
                "slot_count": inv["slot_count"],
                "known_slots": inv["known_slots"],
                "plugin_id": inv["kontakt_instance"]["plugin_id"],
                "rack_slots": [
                    {
                        "slot_index": s["slot_index"],
                        "slot_uid": s["slot_uid"],
                        "instrument_name": s["instrument_name"],
                        "midi_channel": s["midi_channel"],
                        "dynamics_control": (s.get("performance_profile") or {}).get("dynamics_control"),
                        "expression_control": (s.get("performance_profile") or {}).get("expression_control"),
                        "cc1_is_dynamics": (s.get("performance_profile") or {}).get("cc1_is_dynamics"),
                        "provenance": (s.get("performance_profile") or {}).get("provenance"),
                    }
                    for s in inv["rack_slots"]
                ],
                "controls": inv["controls"],
                **({"panel":inv["panel"]} if "panel" in inv else {}),
                "control_methods": _CONTROL_METHODS_GUIDE,
            }
        if action == "load_slot":
            eff_mode = mode or "replace_slot"
            if eff_mode not in ("replace_slot", "append_slot"):
                raise ValueError("load_slot mode must be 'replace_slot' or 'append_slot'.")
            return _load_slot_one_track(
                studio, project_id, tinfo,
                mode=eff_mode, slot=slot,
                sound_id=sound_id, preset_path=preset_path, name=name, library=library,
                midi_channel=midi_channel, output=output,
                configure_track_channel=configure_track_channel,
                checkpoint=checkpoint,
            )
        if action == "load_snapshot":
            return _load_snapshot_one_track(
                studio, project_id, tinfo,
                slot=slot, sound_id=sound_id, preset_path=preset_path, name=name, library=library,
                auto_load_parent=auto_load_parent, checkpoint=checkpoint,
            )
        if action == "load_multi":
            return _load_multi_one_track(
                studio, project_id, tinfo,
                mode=mode, sound_id=sound_id, preset_path=preset_path, name=name, library=library,
                checkpoint=checkpoint,
            )
        if action in ("map_control", "unmap_control"):
            return _map_or_unmap_control(
                studio, project_id, tinfo,
                unmap=(action == "unmap_control"),
                slot=slot, control_name=control_name,
                host_automation_id=host_automation_id, midi_cc=midi_cc, midi_channel=midi_channel,
                replace_existing=replace_existing, record_observed=record_observed,
            )
        if action == "set_routing":
            return _set_routing_one_track(
                studio, project_id, tinfo,
                slot=slot, midi_channel=midi_channel, output=output, key_range=key_range, routes=routes,
                configure_track_channel=configure_track_channel, checkpoint=checkpoint,
            )
        raise ValueError(f"Unhandled action {action!r}.")

    if not is_batch and len(target_tracks) == 1:
        return _run_one(target_tracks[0])

    # Batch mode: run sequentially, preserve per-track results and stop on unknown/modal writes
    results: list[dict[str, Any]] = []
    overall = "ok"
    for tinfo in target_tracks:
        try:
            item = _run_one(tinfo)
        except (ValueError, OSError, RuntimeError) as exc:
            # Individual parameter errors are reported with the target. Any
            # uncertain submission terminates the batch instead of replaying.
            unknown = getattr(exc, "outcome", None) == "unknown"
            item = _interrupted(exc) or dict(status="incomplete", error=str(exc),
                        request_id=str(getattr(exc, "request_id", "") or ""),
                        result_unknown=unknown, written=None if unknown else False)
            item["track"] = tinfo["track_name"]
            results.append(item)
            overall = "incomplete"
            break
        results.append(item)
        if _requires_pause(item):
            overall = "incomplete"
            break
        if item.get("status") not in ("ok", "loaded", "applied", "no_change", "already_mapped", "recorded_observed"):
            overall = "partial"
    return {
        "status": overall,
        "action": action,
        "project_id": project_id,
        "track_count": len(target_tracks),
        "results": results,
        **({"automatic_retry_allowed": False, "review_item": len(results)}
           if overall == "incomplete" and results and _requires_pause(results[-1]) else {}),
        "not_attempted": [t["track_name"] for t in target_tracks[len(results):]],
    }
