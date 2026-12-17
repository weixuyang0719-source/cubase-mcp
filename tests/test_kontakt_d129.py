"""Offline regression tests for D129 Kontakt 8 P0 & P1 implementation.

Strictly offline (no Cubase, no mailbox, no paid sample content, no private library names).
All Kontakt binary fixtures (.nki, .nksn, .nkm, VST3 Comp) are synthesized in memory / temp dirs.
"""

from __future__ import annotations

import json
import os
from pathlib import Path
import struct
import tempfile
import types
import unittest

from cubase_mcp.core.sound_library import Route, SoundLibrary, kontakt_content_check, route_for, sound_id_for
from cubase_mcp.core.state_snapshot import build_vstpreset
from cubase_mcp.facade import CubaseStudio
from cubase_mcp.kontakt_codec import (
    KONTAKT_CLASS_ID,
    check_kontakt_content,
    clear_content_cache,
    edit_unencrypted_bmulti_slots,
    fastlz_compress_literal,
    fastlz_decompress,
    inspect_kontakt_bytes,
    inspect_kontakt_file,
    state_fingerprint,
)
from cubase_mcp.kontakt_loader import (
    classify_dialog_titles,
    classify_drop_phase,
    get_ledger,
    load_kontakt_file_unified,
    record_loaded_kontakt,
    resolve_kontakt_target,
)
from cubase_mcp.kontakt_profiles import generic_unknown_profile, match_library_profile
from cubase_mcp.kontakt_rack import is_unbound_kontakt_host_param, run_kontakt_rack


# ---- Pure-synthetic Kontakt binary builders (ZERO paid sample data!) ------------------------------------------

def _u16str(text: str) -> bytes:
    enc = text.encode("utf-16-le")
    return struct.pack("<I", len(text)) + enc


def _make_dsin(ver: int, body: bytes) -> bytes:
    # Header: u64 total_size (includes 20-byte header), 'DSIN', u32 ver, u32 1
    total = 20 + len(body)
    return struct.pack("<Q", total) + b"DSIN" + struct.pack("<II", ver, 1) + body


def _make_dsin1() -> bytes:
    return _make_dsin(1, struct.pack("<I", 1))


def _make_hsin(uuid16: bytes, inner: bytes) -> bytes:
    # u32(1) + 'hsin' + u64(1) + 16B uuid + inner
    return struct.pack("<I", 1) + b"hsin" + struct.pack("<Q", 1) + uuid16 + inner


def _make_dsin_6c(title: str, library: str, vendor: str = "Synthetic Audio") -> bytes:
    body = _make_dsin1() + struct.pack("<I", 1) + _u16str(title) + _u16str(library) + _u16str(vendor)
    return _make_dsin(0x6C, body)


def _make_dsin_79(pages: list[tuple[str, list[tuple[str, int, float, float]]]]) -> bytes:
    buf = bytearray(_make_dsin1())
    buf += struct.pack("<III", 1, 1, len(pages))
    for pname, params in pages:
        buf += struct.pack("<II", 1, len(params)) + _u16str(pname)
        for slot_i, (lbl, host_id, lo, hi) in enumerate(params):
            buf += struct.pack("<I", 1) + _u16str(lbl) + struct.pack("<ffiI", lo, hi, host_id, slot_i)
    return _make_dsin(0x79, bytes(buf))


def _make_bprogram_slot(inst_name: str, low_key: int = 24, high_key: int = 96) -> bytes:
    # 0x0036 BProgramContainer -> header + u16str(name) + volume 1.0 + key range marker `01 hi lo 7f`
    p36_body = (
        struct.pack("<I", 1)
        + b"\x01\xac\x00"
        + struct.pack("<I", 32)
        + (b"\x00" * 16)
        + _u16str(inst_name)
        + (b"\x00" * 12)
        + b"\x00\x00\x80\x3f"
        + bytes([0x01, high_key, low_key, 0x7F])
        + (b"\x00" * 8)
    )
    chunk36 = struct.pack("<HI", 0x0036, len(p36_body)) + p36_body
    # 0x0029 BProgramSlot wrapper
    slot_body = b"\x01" + struct.pack("<HI", 0x002B, 4) + b"\x00\x60\x00\x00" + chunk36
    return struct.pack("<HI", 0x0029, len(slot_body)) + slot_body


def _make_bmulti_raw6d(
    slots: list[tuple[str, int, int]],
    *,
    outputs: list[str] | None = None,
    slot_order: list[int] | None = None,
) -> bytes:
    outs = outputs or ["st. 1", "Aux 1"]
    b3e = b"".join(_u16str(o) for o in outs)
    c3e = struct.pack("<HI", 0x003E, len(b3e)) + b3e

    mask = (1 << len(slots)) - 1 if slots else 0
    slot_blobs = b"".join(_make_bprogram_slot(nm, lo, hi) for nm, lo, hi in slots)
    b37 = struct.pack("<II", mask, 0) + slot_blobs
    c37 = struct.pack("<HI", 0x0037, len(b37)) + b37

    c48 = struct.pack("<HI", 0x0048, 32) + (b"\x00" * 32)

    order = slot_order if slot_order is not None else list(range(len(slots)))
    b49 = struct.pack("<I", len(order)) + struct.pack(f"<{len(order)}I", *order)
    c49 = struct.pack("<HI", 0x0049, len(b49)) + b49

    bm_body = b"\x01\x00" + c3e + c37 + c48 + c49
    c03 = struct.pack("<HI", 0x0003, len(bm_body)) + bm_body
    return _make_hsin(b"\x11" * 16, _make_dsin1() + _make_dsin(0x6D, c03))


def _make_kontakt_container(
    *,
    title: str = "Synth Strings",
    library: str = "Synthetic Library",
    snpid: str | None = None,
    version: str = "8.4.1.0",
    nks_pages: list[tuple[str, list[tuple[str, int, float, float]]]] | None = None,
    encrypted: bool = False,
    raw6d: bytes | None = None,
    uuid16: bytes = b"\xAA" * 16,
    compress: bool = True,
) -> bytes:
    # Build 4KIN(0x3) header bytes carrying version & optional 3-char SNPID
    hdr_4kin = b"4KIN" + struct.pack("<I", 3) + (b"\x00" * 16) + version.encode("ascii") + b"\x00"
    if snpid:
        hdr_4kin += b"\x00" + snpid.encode("ascii") + b"\x00"
    else:
        hdr_4kin += b"\x00\x00\x00\x00"

    c6c = _make_dsin_6c(title, library)
    c79 = _make_dsin_79(nks_pages) if nks_pages else b""

    payload = raw6d if raw6d is not None else _make_bmulti_raw6d([(title, 24, 96)])
    if encrypted:
        encoded = b"\xDE\xAD\xBE\xEF" * 16
        comp_flag = 1
        uncomp_sz = len(payload)
    else:
        comp_flag = 1 if compress else 0
        encoded = fastlz_compress_literal(payload) if compress else payload
        uncomp_sz = len(payload)

    b73_body = _make_dsin1() + struct.pack("<I", 1) + bytes([comp_flag]) + struct.pack("<II", uncomp_sz, len(encoded)) + encoded
    c73 = _make_dsin(0x73, b73_body)
    tail74 = struct.pack("<I", 1) + bytes([1 if encrypted else 0])
    c74 = _make_dsin(0x74, c73 + tail74)

    inner = hdr_4kin + c6c + c79 + c74
    outer = _make_hsin(uuid16, _make_dsin(0x75, inner))
    return struct.pack("<Q", 8 + len(outer)) + outer


def _make_nksn_bytes(*, title: str, library: str, parent_nki: str, snpid: str | None = None) -> bytes:
    raw6d = _make_dsin(0x6D, _u16str(library) + _u16str("Instruments") + _u16str(parent_nki))
    return _make_kontakt_container(
        title=title,
        library=library,
        snpid=snpid,
        encrypted=False,
        raw6d=raw6d,
        compress=True,
    )


# ---- Lightweight Mock Studio for offline P0/P1 behavioral tests -----------------------------------------------

_TEST_PID = 1001
_TEST_THREAD = 1
_TEST_ROOT = "1000"
_TEST_PROJ_ID = f"{_TEST_PID}.{_TEST_THREAD}.{_TEST_ROOT}"


class _MockSession:
    def __init__(self, tracks_tree: list[dict], selected_refs: list[str] | None = None):
        self.tracks_tree = tracks_tree
        self.selected_refs = selected_refs or []
        self.calls: list[str] = []
        self.identity = None

    def __enter__(self):
        return self

    def __exit__(self, *args):
        return False

    def call(self, wire: str, **_kwargs):
        self.calls.append(wire)
        if wire == "status":
            return {
                "ok": True,
                "bridge_variant": "multi_candidate_v1",
                "build_id": "deadbeef12345678",
                "pid": _TEST_PID,
                "thread": _TEST_THREAD,
                "diagnostic_operations": [],
            }
        if wire == "inspect_native_project_activation_gate":
            return {
                "ok": True,
                "pid": _TEST_PID,
                "thread": _TEST_THREAD,
                "registry_stable": True,
                "broker_matches_active_root": True,
                "broker_project_root": _TEST_ROOT,
                "registry": {"active_project_root": _TEST_ROOT, "available": True, "busy": False, "blocked": False},
            }
        if "track" in wire:
            return {"ok": True, "tree": self.tracks_tree, "selected_track_refs": self.selected_refs}
        return {"ok": True}


class _MockMailbox:
    def __init__(self, session: _MockSession):
        self._session = session

    def session(self):
        return self._session


class _MockStudio:
    """Minimal CubaseStudio double exercising real kontakt_loader / kontakt_rack / facade logic offline."""

    def __init__(self, sound_lib: SoundLibrary, *, tracks: list[dict] | None = None,
                 selected_refs: list[str] | None = None, plugin_params: list[dict] | None = None,
                 live_comp: bytes | None = None):
        self.sounds = sound_lib
        self.tracks_tree = tracks or [
            {"event_ref": "t1", "name": "Strings", "family": "native_instrument_track_event"},
            {"event_ref": "t2", "name": "Piano", "family": "native_instrument_track_event"},
        ]
        self._session = _MockSession(self.tracks_tree, selected_refs=selected_refs)
        self.mailbox = _MockMailbox(self._session)
        self.slot_class_by_track: dict[str, str] = {
            "Strings": KONTAKT_CLASS_ID,
            f"{_TEST_PROJ_ID}.t1": KONTAKT_CLASS_ID,
            "Piano": KONTAKT_CLASS_ID,
            f"{_TEST_PROJ_ID}.t2": KONTAKT_CLASS_ID,
        }
        self.plugin_params = plugin_params if plugin_params is not None else [
            {"parameter_id": 0, "name": "Spot 1 vol", "normalized": 0.75, "display": "-2.5 dB", "units": "dB", "read_only": False},
            {"parameter_id": 1, "name": "Main vol", "normalized": 0.80, "display": "0.0 dB", "units": "dB", "read_only": False},
            {"parameter_id": 2, "name": "#002", "normalized": 0.0, "display": "0%", "units": "", "read_only": False},
            {"parameter_id": 3, "name": "#003", "normalized": 0.0, "display": "0%", "units": "", "read_only": False},
        ]
        self.live_comp = live_comp
        self.drop_calls: list[dict] = []
        self.param_set_calls: list[dict] = []
        self.preset_apply_calls: list[bytes] = []
        self.midi_routing_calls: list[dict] = []
        self.next_drop_response: dict | None = None

    def _resolve_track_id(self, project, rows, name, allowed_families=()):
        for n in rows.get("tree") or []:
            tid = f"{project.id}.{n['event_ref']}"
            if name in (n["name"], n["event_ref"], tid):
                return tid
        raise ValueError(f"Unknown track {name!r}")

    def plugins_read_slots(self, channel: str, kind: str = "instruments"):
        cid = self.slot_class_by_track.get(channel, KONTAKT_CLASS_ID)
        # Cubase returns the same instance ID via either identifier.
        channel = next((t["name"] for t in self.tracks_tree
                        if channel == f"{_TEST_PROJ_ID}.{t['event_ref']}"), channel)
        return {
            "instruments": {
                "slots": [
                    {
                        "state": "loaded" if cid else "empty",
                        "class_id": cid,
                        "name": "Kontakt 8" if cid == KONTAKT_CLASS_ID else "OtherSynth",
                        "plugin_id": f"{_TEST_PROJ_ID}.inst.{channel}",
                        "channel_id": f"{_TEST_PROJ_ID}.ch.{channel}",
                    }
                ]
            }
        }

    def _drop_target(self, track: str, *, slot=None):
        proj = types.SimpleNamespace(id=_TEST_PROJ_ID, wire=f"expected_pid={_TEST_PID}:expected_root={_TEST_ROOT}")
        tref = "t2" if "piano" in track.lower() or track.endswith("t2") else "t1"
        cid = self.slot_class_by_track.get(track, KONTAKT_CLASS_ID)
        return proj, "native_1", tref, cid

    def _load_sound_by_drop(self, sound: dict, public: dict, track: str | None, checkpoint):
        self.drop_calls.append({"sound": sound, "track": track})
        if self.next_drop_response is not None:
            return dict(self.next_drop_response)
        return {
            "status": "loaded",
            "written": True,
            "route": "plugin_file_drop",
            "track": track or "NewTrack",
            "sound": public,
            "state_changed": True,
        }

    def plugin_parameters_read(self, plugin_id: str, offset: int = 0, limit: int = 256, query: str | None = None):
        rows = list(self.plugin_params)
        if query:
            rows = [r for r in rows if query.casefold() in r["name"].casefold()]
        chunk = rows[offset:offset + limit]
        return {
            "plugin_id": plugin_id,
            "total_plugin_parameters": len(rows),
            "offset": offset,
            "next_offset": (offset + limit) if (offset + limit) < len(rows) else None,
            "parameters": chunk,
        }

    def plugin_parameters_set(self, **kwargs):
        self.param_set_calls.append(kwargs)
        return {"status": "applied"}

    def _instrument_preset_file_load(self, track: str, preset_path: str, checkpoint=None, *, expected_state=None):
        from hashlib import sha256
        assert expected_state['class_id']==KONTAKT_CLASS_ID
        assert expected_state['kontakt_plugin_id']==f"{_TEST_PROJ_ID}.inst.Strings"
        assert expected_state['kontakt_exact_component']
        assert expected_state['component']==sha256(self.live_comp).hexdigest()
        data = Path(preset_path).read_bytes()
        self.preset_apply_calls.append(data)
        from cubase_mcp.core.state_snapshot import parse_vstpreset
        _fuid, comp, _cont = parse_vstpreset(data)
        self.live_comp = comp
        return {"status": "applied", "track": track}

    def midi_routing_set(self, track: str, destinations=None, *, output_channel=None, checkpoint=None):
        self.midi_routing_calls.append({"track": track, "output_channel": output_channel})
        return {"status": "applied", "track_id": track, "output_channel": output_channel}


# ---- Test Suite -----------------------------------------------------------------------------------------------

class TestKontaktD129Offline(unittest.TestCase):
    def setUp(self) -> None:
        clear_content_cache()
        self._tmp = tempfile.TemporaryDirectory(prefix="kontakt-d129-test-")
        self.tmp = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()
        clear_content_cache()

    def _build_index(self, root: Path) -> SoundLibrary:
        db = self.tmp / "index.sqlite"
        lib = SoundLibrary(db, [root])
        lib.refresh()
        return lib

    # ---- 1. Codec, FastLZ roundtrip, hsin UUID normalization ----

    def test_fastlz_roundtrip_and_state_fingerprint_ignores_hsin_uuid(self):
        raw = b"Hello Kontakt 8 BMulti " * 40 + bytes(range(64))
        comp = fastlz_compress_literal(raw)
        self.assertEqual(fastlz_decompress(comp), raw)

        c1 = _make_kontakt_container(title="Test Patch", library="TestLib", snpid="079", uuid16=b"\x01" * 16)
        c2 = _make_kontakt_container(title="Test Patch", library="TestLib", snpid="079", uuid16=b"\xFF" * 16)
        c3 = _make_kontakt_container(title="Other Patch", library="TestLib", snpid="079", uuid16=b"\x01" * 16)
        self.assertNotEqual(c1, c2)  # raw bytes differ due to random UUID
        self.assertEqual(state_fingerprint(c1), state_fingerprint(c2))
        self.assertNotEqual(state_fingerprint(c1), state_fingerprint(c3))

    def test_inspect_nki_nksn_and_bmulti_metadata_and_nks_pages(self):
        nki = _make_kontakt_container(
            title="Synth 1st Violins",
            library="Cinematic Studio Strings",
            snpid="079",
            nks_pages=[("Main", [("Spot 1 vol", 0, 0.0, 1.0), ("Main vol", 1, 0.0, 1.0)])],
            encrypted=True,
        )
        info = inspect_kontakt_bytes(nki, ext=".nki")
        self.assertTrue(info.format_valid)
        self.assertTrue(info.encrypted)
        self.assertEqual(info.snpid, "079")
        self.assertEqual(info.kontakt_version, "8.4.1.0")
        self.assertEqual(info.metadata.get("title"), "Synth 1st Violins")
        self.assertEqual(info.nks_pages, ["Main"])
        self.assertEqual(len(info.nks_parameters), 2)
        self.assertEqual(info.nks_parameters[0].host_automation_id, 0)

        nksn = _make_nksn_bytes(
            title="Warm Felt",
            library="NOIRE",
            parent_nki="NOIRE Felt.nki",
            snpid="K07",
        )
        sinfo = inspect_kontakt_bytes(nksn, ext=".nksn")
        self.assertTrue(sinfo.format_valid)
        self.assertFalse(sinfo.encrypted)
        self.assertEqual(sinfo.snpid, "K07")
        self.assertEqual(sinfo.parent_nki_hint, "NOIRE Felt.nki")

    # ---- 2. Content check accuracy (fixing false blocks while catching genuine defects) ----

    def test_content_check_valid_variants_and_genuine_failures(self):
        valid_ni = _make_kontakt_container(title="Valid", library="Synthetic")

        # (a) Nested Samples/Orchestral/*.nkx (Factory Library 2 layout)
        lib_nested = self.tmp / "Factory2"
        (lib_nested / "Instruments" / "Strings").mkdir(parents=True)
        (lib_nested / "Samples" / "Orchestral").mkdir(parents=True)
        (lib_nested / "Samples" / "Orchestral" / "Orch_001.nkx").write_bytes(b"NKX" * 100)
        p_nested = lib_nested / "Instruments" / "Strings" / "Violas.nki"
        p_nested.write_bytes(valid_ni)
        v = check_kontakt_content(p_nested)
        self.assertTrue(v.ok)
        self.assertEqual(v.status, "monolith_verified")

        # (b) 1-based multi-part .nkx monolith (_001, _002, _003)
        lib_1based = self.tmp / "OneBasedLib"
        (lib_1based / "Instruments").mkdir(parents=True)
        (lib_1based / "Samples").mkdir(parents=True)
        (lib_1based / "Samples" / "Pack_001.nkx").write_bytes(b"A" * 1000)
        (lib_1based / "Samples" / "Pack_002.nkx").write_bytes(b"B" * 1000)
        (lib_1based / "Samples" / "Pack_003.nkx").write_bytes(b"C" * 400)
        p_1b = lib_1based / "Instruments" / "Patch.nki"
        p_1b.write_bytes(valid_ni)
        v = check_kontakt_content(p_1b)
        self.assertTrue(v.ok)
        self.assertEqual(v.status, "monolith_verified")

        # (c) Single file literally ending in _2.nkx
        lib_s2 = self.tmp / "SingleSuffix2"
        (lib_s2 / "Instruments").mkdir(parents=True)
        (lib_s2 / "Samples").mkdir(parents=True)
        (lib_s2 / "Samples" / "Brass_2.nkx").write_bytes(b"X" * 500)
        p_s2 = lib_s2 / "Instruments" / "Horn.nki"
        p_s2.write_bytes(valid_ni)
        self.assertTrue(check_kontakt_content(p_s2).ok)

        # (d) Loose samples present (allowed with advisory, NOT falsely blocked!)
        lib_loose = self.tmp / "LooseLib"
        (lib_loose / "Instruments").mkdir(parents=True)
        (lib_loose / "Samples" / "Cello").mkdir(parents=True)
        (lib_loose / "Samples" / "Cello" / "C3.ncw").write_bytes(b"NCW" * 50)
        p_loose = lib_loose / "Instruments" / "Cello.nki"
        p_loose.write_bytes(valid_ni)
        v_loose = check_kontakt_content(p_loose)
        self.assertTrue(v_loose.ok)
        self.assertEqual(v_loose.status, "loose_samples_present")
        self.assertIsNotNone(v_loose.advisory)

        # (e) Classic K4 standalone outside Instruments/
        p_k4 = self.tmp / "Standalone" / "OldK4.nki"
        p_k4.parent.mkdir(parents=True)
        p_k4.write_bytes(b"\x12\x90\xa8\x7f" + b"\x00" * 128)
        v_k4 = check_kontakt_content(p_k4)
        self.assertTrue(v_k4.ok)
        self.assertEqual(v_k4.status, "embedded_or_classic")

        # (f) Genuinely missing split volume (_001 and _003 without _002) -> MUST FAIL
        lib_gap = self.tmp / "GappedLib"
        (lib_gap / "Instruments").mkdir(parents=True)
        (lib_gap / "Samples").mkdir(parents=True)
        (lib_gap / "Samples" / "Gap_001.nkx").write_bytes(b"A" * 1000)
        (lib_gap / "Samples" / "Gap_003.nkx").write_bytes(b"C" * 400)
        p_gap = lib_gap / "Instruments" / "Gap.nki"
        p_gap.write_bytes(valid_ni)
        v_gap = check_kontakt_content(p_gap)
        self.assertFalse(v_gap.ok)
        self.assertEqual(v_gap.issue_kind, "monolith_incomplete")

        # (g) Genuinely empty Samples/ folder -> MUST FAIL
        lib_empty = self.tmp / "EmptySamplesLib"
        (lib_empty / "Instruments").mkdir(parents=True)
        (lib_empty / "Samples").mkdir(parents=True)
        p_empty = lib_empty / "Instruments" / "Missing.nki"
        p_empty.write_bytes(valid_ni)
        v_empty = check_kontakt_content(p_empty)
        self.assertFalse(v_empty.ok)
        self.assertEqual(v_empty.issue_kind, "samples_missing")

        # (h) Missing file on disk -> MUST FAIL
        v_miss = check_kontakt_content(self.tmp / "does_not_exist.nki")
        self.assertFalse(v_miss.ok)
        self.assertEqual(v_miss.issue_kind, "file_missing")

        # (i) Invalid non-Kontakt header -> MUST FAIL
        p_bad = lib_nested / "Instruments" / "Strings" / "Junk.nki"
        p_bad.write_bytes(b"NOT_A_KONTAKT_FILE_AT_ALL_123456")
        v_bad = check_kontakt_content(p_bad)
        self.assertFalse(v_bad.ok)
        self.assertEqual(v_bad.issue_kind, "unreadable_format")

    # ---- 3. P0 Path vs sound_id vs exact name parity + duplicate-name disambiguation ----

    def test_path_sound_id_and_name_parity_and_duplicate_disambiguation(self):
        root = self.tmp / "libs"
        nki_bytes = _make_kontakt_container(
            title="Synthetic Solo Piano",
            library="NOIRE",
            snpid="K07",
            nks_pages=[("Tone", [("Spot 1 vol", 0, 0.0, 1.0)])],
            encrypted=True,
        )
        # Library A (unique + duplicate)
        lib_a = root / "LibAlpha"
        (lib_a / "Instruments").mkdir(parents=True)
        (lib_a / "Samples").mkdir(parents=True)
        (lib_a / "Samples" / "LibAlpha_001.nkx").write_bytes(b"X" * 512)
        p_unique = lib_a / "Instruments" / "NOIRE Pure.nki"
        p_unique.write_bytes(nki_bytes)
        p_dup_a = lib_a / "Instruments" / "Violas.nki"
        p_dup_a.write_bytes(nki_bytes)

        # Library B (duplicate name 'Violas.nki')
        lib_b = root / "LibBeta"
        (lib_b / "Instruments").mkdir(parents=True)
        (lib_b / "Samples").mkdir(parents=True)
        (lib_b / "Samples" / "LibBeta_001.nkx").write_bytes(b"Y" * 512)
        p_dup_b = lib_b / "Instruments" / "Violas.nki"
        p_dup_b.write_bytes(nki_bytes)

        slib = self._build_index(root)
        studio = _MockStudio(slib)
        sid = sound_id_for(str(p_unique.resolve()))

        # All 3 entry points resolve identically
        t_path = resolve_kontakt_target(studio, preset_path=str(p_unique))
        t_id = resolve_kontakt_target(studio, sound_id=sid)
        t_name = resolve_kontakt_target(studio, name="NOIRE Pure")
        self.assertTrue(t_path.ok and t_id.ok and t_name.ok)
        self.assertEqual(t_path.sound["path"], t_id.sound["path"])
        self.assertEqual(t_id.sound["path"], t_name.sound["path"])
        self.assertEqual(t_path.route, "plugin_file_drop")
        self.assertEqual(t_id.route, "plugin_file_drop")

        # Blind direct-path test from probe.py MUST NOT return not_loadable!
        with self.assertRaises(AttributeError):
            CubaseStudio._instrument_preset_file_load(object(), "offline", str(p_unique))

        # Load via unified loader -> verifies NKS host param match -> drop_phase = loaded_verified!
        r_load = load_kontakt_file_unified(studio, track="Strings", preset_path=str(p_unique))
        self.assertEqual(r_load["status"], "loaded")
        self.assertEqual(r_load["drop_phase"], "loaded_verified")
        self.assertEqual(r_load["kontakt_identity"]["verification"], "nks_host_parameters_matched")

        # Duplicate name across 2 libraries MUST return status="ambiguous" (never silently substitute!)
        t_dup = resolve_kontakt_target(studio, name="Violas")
        self.assertFalse(t_dup.ok)
        self.assertEqual(t_dup.status, "ambiguous")
        self.assertEqual(len(t_dup.candidates), 2)
        r_dup = load_kontakt_file_unified(studio, track="Strings", name="Violas")
        self.assertEqual(r_dup["status"], "ambiguous")
        self.assertFalse(r_dup["written"])

        # Specifying library disambiguates cleanly
        t_dis = resolve_kontakt_target(studio, name="Violas", library="LibBeta")
        self.assertTrue(t_dis.ok)
        self.assertEqual(Path(t_dis.sound["path"]), p_dup_b.resolve())

    # ---- 4. Dialog classification, Progress, unknown write, no auto-Esc ----

    def test_dialog_classification_and_unknown_drop_phase(self):
        self.assertEqual(classify_dialog_titles(["Content Missing - Locate Samples"]), "content_missing")
        self.assertEqual(classify_dialog_titles(["Replace Multi?"]), "replace_confirmation")
        self.assertEqual(classify_dialog_titles(["Native Access - Activate Library"]), "authorization_required")
        self.assertEqual(classify_dialog_titles(["Progress"]), "loading_progress")

        self.assertEqual(classify_drop_phase({"outcome": "unknown", "status": "needs_user"}), "unknown")
        self.assertEqual(classify_drop_phase({"status": "needs_user", "reason": "drop_in_progress"}), "loading_progress")
        self.assertEqual(
            classify_drop_phase({"status": "loaded", "kontakt_identity": {"verification": "state_changed_only"}}),
            "loaded_state_changed",
        )

    # ---- 5. P1 Performance Inventory, Duplicate Slot Names, Reorder, Omni Warning, @selected & Batch ----

    def test_p1_inventory_duplicate_names_reorder_omni_and_selected_batch(self):
        root = self.tmp / "inv_libs"
        root.mkdir()
        slib = self._build_index(root)

        # Unencrypted 2-slot Multi with TWO identically-named Instruments & reordered display [1, 0]
        raw6d = _make_bmulti_raw6d(
            [("Violas", 48, 84), ("Violas", 48, 84)],
            outputs=["st. 1", "st. 2", "Aux 1"],
            slot_order=[1, 0],
        )
        comp = _make_kontakt_container(title="Test Multi", library="Generic", encrypted=False, raw6d=raw6d)
        studio = _MockStudio(slib, selected_refs=["t1", "t2"], live_comp=comp)

        # Monkeypatch _capture_live_state_bytes for offline state test
        import cubase_mcp.kontakt_rack as kr
        orig_cap = kr._capture_live_state_bytes
        kr._capture_live_state_bytes = lambda _st, _tref, checkpoint=None, *, project_id=None: (
            studio.live_comp, {"captured": True, "state_fingerprint": state_fingerprint(studio.live_comp)}
        )
        try:
            # Record slot 1 as Omni and slot 2 as Ch 2 in ledger -> must warn about Omni coupling!
            record_loaded_kontakt(
                studio, project_id=_TEST_PROJ_ID, track_ref="t1", plugin_id=f"{_TEST_PROJ_ID}.inst.Strings",
                path=str(self.tmp / "v1.nki"), sound_id="s1", file_info=None,
                mode="replace_slot", slot_index=1, midi_channel="omni", output="st. 1",
                fingerprint=state_fingerprint(comp),
            )
            record_loaded_kontakt(
                studio, project_id=_TEST_PROJ_ID, track_ref="t1", plugin_id=f"{_TEST_PROJ_ID}.inst.Strings",
                path=str(self.tmp / "v2.nki"), sound_id="s2", file_info=None,
                mode="append_slot", slot_index=2, midi_channel=2, output="st. 2",
                fingerprint=state_fingerprint(comp),
            )

            inv = run_kontakt_rack(studio, "inspect", track="Strings", read_state=True)
            self.assertEqual(inv["status"], "ok")
            self.assertEqual(inv["slot_count"], 2)
            # Display order swapped: Slot 2 comes first visually, distinct slot_uids!
            self.assertEqual([s["slot_index"] for s in inv["rack_slots"]], [2, 1])
            self.assertEqual(len({s["slot_uid"] for s in inv["rack_slots"]}), 2)
            # Key range decoded in Cubase C3=60 notation (MIDI 48 = C2, MIDI 84 = C5)
            self.assertEqual(inv["rack_slots"][0]["key_range"]["low_note"], "C2")
            self.assertEqual(inv["rack_slots"][0]["key_range"]["high_note"], "C5")
            # Outputs parsed
            self.assertIn("st. 2", inv["outputs"])
            # Omni coupling warning present
            self.assertTrue(any("Omni" in w for w in inv["controls"]["shared_control_warnings"]))
            # Host Automation filters out #002/#003 placeholders and NEVER spins knobs!
            ha = inv["controls"]["host_automation"]
            self.assertEqual(len(ha["bound"]), 2)
            self.assertEqual(ha["unbound_placeholder_count"], 2)
            self.assertEqual(len(studio.param_set_calls), 0)

            # @selected batch mode inspects both selected tracks!
            batch_inv = run_kontakt_rack(studio, "inspect", track="@selected")
            self.assertEqual(batch_inv["track_count"], 2)
            self.assertEqual(len(batch_inv["results"]), 2)
        finally:
            kr._capture_live_state_bytes = orig_cap

    # ---- 6. P1 Two-Instrument Rack: Replace Slot 2 without touching Slot 1 (enc=0 vs enc=1) ----

    def test_p1_replace_slot_2_protects_slot_1(self):
        root = self.tmp / "rack_libs"
        (root / "SynthOrch" / "Instruments").mkdir(parents=True)
        (root / "SynthOrch" / "Samples").mkdir(parents=True)
        (root / "SynthOrch" / "Samples" / "Orch_001.nkx").write_bytes(b"Z" * 512)

        # Unencrypted replacement .nki for Slot 2
        short_nki = _make_kontakt_container(
            title="Short Staccato",
            library="SynthOrch",
            encrypted=False,
            raw6d=_make_bmulti_raw6d([("Short Staccato", 48, 84)]),
        )
        p_short = root / "SynthOrch" / "Instruments" / "Short Staccato.nki"
        p_short.write_bytes(short_nki)

        # Encrypted replacement .nki
        enc_nki = _make_kontakt_container(title="Encrypted Short", library="SynthOrch", encrypted=True)
        p_enc = root / "SynthOrch" / "Instruments" / "Encrypted Short.nki"
        p_enc.write_bytes(enc_nki)

        slib = self._build_index(root)

        # (a) Unencrypted 2-slot Rack: Slot 1 = Long Strings, Slot 2 = Old Patch -> replace Slot 2 surgically!
        initial_comp = _make_kontakt_container(
            title="TwoSlot",
            library="SynthOrch",
            encrypted=False,
            raw6d=_make_bmulti_raw6d([("Long Strings", 36, 96), ("Old Patch", 48, 84)]),
        )
        studio = _MockStudio(slib, live_comp=initial_comp)
        record_loaded_kontakt(
            studio, project_id=_TEST_PROJ_ID, track_ref="t1", plugin_id=f"{_TEST_PROJ_ID}.inst.Strings",
            path=str(root / "Long.nki"), sound_id="long1", file_info=None,
            mode="replace_slot", slot_index=1, midi_channel=1,
        )
        record_loaded_kontakt(
            studio, project_id=_TEST_PROJ_ID, track_ref="t1", plugin_id=f"{_TEST_PROJ_ID}.inst.Strings",
            path=str(root / "Old.nki"), sound_id="old2", file_info=None,
            mode="append_slot", slot_index=2, midi_channel=2,
        )

        import cubase_mcp.kontakt_rack as kr
        orig_cap = kr._capture_live_state_bytes
        kr._capture_live_state_bytes = lambda _st, _tref, checkpoint=None, *, project_id=None: (
            studio.live_comp, {"captured": True}
        )
        try:
            res = run_kontakt_rack(
                studio, "load_slot", track="Strings", mode="replace_slot", slot=2,
                preset_path=str(p_short), midi_channel=2, configure_track_channel=True,
            )
            self.assertEqual(res["load_status"], "loaded")
            self.assertTrue(res["instrument_loaded"])
            self.assertEqual(res["status"], "partial")
            self.assertEqual(res["routing"]["status"], "cubase_updated_kontakt_ui_needed")
            self.assertFalse(res["routing"]["slot_routing_applied"])
            self.assertTrue(res["slot_1_untouched"])
            # Verify resulting binary BMulti still has Slot 1 == "Long Strings" and Slot 2 == "Short Staccato"!
            after_info = inspect_kontakt_bytes(studio.live_comp, ext="")
            self.assertEqual([s.instrument_name for s in after_info.rack_slots], ["Long Strings", "Short Staccato"])
            # Cubase MIDI routing set to 'any' for multi-channel Rack
            self.assertEqual(studio.midi_routing_calls[-1]["output_channel"], "any")

            # (b) Encrypted target .nki -> NEVER clobbers Slot 1; returns actionable UI continuation!
            res_enc = run_kontakt_rack(
                studio, "load_slot", track="Strings", mode="replace_slot", slot=2,
                preset_path=str(p_enc),
            )
            self.assertEqual(res_enc["status"], "ui_required")
            self.assertFalse(res_enc["written"])
            self.assertTrue(res_enc["slot_1_protected"])
            self.assertIn("ui_continuation", res_enc)
        finally:
            kr._capture_live_state_bytes = orig_cap

    # ---- 7. P1 Snapshot (.nksn) parent check + Multi (.nkm) replace vs append semantics ----

    def test_p1_snapshot_parent_mismatch_and_multi_mode_semantics(self):
        root = self.tmp / "snap_libs"
        (root / "NOIRE" / "Snapshots").mkdir(parents=True)
        (root / "NOIRE" / "Multis").mkdir(parents=True)

        p_snap = root / "NOIRE" / "Snapshots" / "Warm Felt.nksn"
        p_snap.write_bytes(_make_nksn_bytes(title="Warm Felt", library="NOIRE", parent_nki="NOIRE Felt.nki", snpid="K07"))

        p_multi = root / "NOIRE" / "Multis" / "Duo.nkm"
        p_multi.write_bytes(_make_kontakt_container(
            title="Duo", library="NOIRE", encrypted=False,
            raw6d=_make_bmulti_raw6d([("Part A", 24, 96), ("Part B", 24, 96)]),
        ))

        slib = self._build_index(root)
        studio = _MockStudio(slib)

        # Load NOIRE Pure in Slot 1 -> trying to apply NOIRE Felt snapshot MUST refuse with parent_instrument_mismatch!
        record_loaded_kontakt(
            studio, project_id=_TEST_PROJ_ID, track_ref="t2", plugin_id=f"{_TEST_PROJ_ID}.inst.Piano",
            path=str(root / "NOIRE" / "Instruments" / "NOIRE Pure.nki"), sound_id="pure1",
            file_info=None, mode="replace_slot", slot_index=1,
        )
        r_mis = run_kontakt_rack(studio, "load_snapshot", track="Piano", slot=1, preset_path=str(p_snap))
        self.assertEqual(r_mis["status"], "parent_instrument_mismatch")
        self.assertFalse(r_mis["written"])
        self.assertEqual(r_mis["expected_parent_nki"], "NOIRE Felt.nki")

        # .nkm on occupied Rack without explicit mode MUST refuse as mode_required!
        r_no_mode = run_kontakt_rack(studio, "load_multi", track="Piano", preset_path=str(p_multi))
        self.assertEqual(r_no_mode["status"], "mode_required")
        self.assertFalse(r_no_mode["written"])

        # Explicit mode="replace_multi" submits cleanly
        r_rep = run_kontakt_rack(studio, "load_multi", track="Piano", mode="replace_multi", preset_path=str(p_multi))
        self.assertEqual(r_rep["status"], "loaded")
        self.assertEqual(r_rep["persistence_layer"], "rack_state")

    # ---- 8. P1 Library Profiles: CSS, SCS (long vs short), NOIRE (no CC1!), Generic (unknown!) ----

    def test_p1_library_profiles_and_no_forced_cc1_for_unknown(self):
        # CSS Longs -> CC1 dynamics, CC11 expression
        css = match_library_profile(snpid="079", title="CSS 1st Violins")
        self.assertIsNotNone(css)
        css_sum = css.to_summary(instrument_name="CSS 1st Violins", midi_channel=1)
        self.assertTrue(css_sum["cc1_is_dynamics"])
        self.assertEqual(css_sum["provenance"], "library_profile")

        # SCS Short Staccato -> Velocity dynamics (cc1_is_dynamics=False!), SCS Long -> CC1 dynamics!
        scs = match_library_profile(title="SCS c - Violas - Short Staccato")
        self.assertIsNotNone(scs)
        scs_short = scs.to_summary(instrument_name="SCS c - Violas - Short Staccato", midi_channel=2)
        self.assertFalse(scs_short["cc1_is_dynamics"])
        self.assertIn("Velocity", scs_short["dynamics_control"])
        scs_long = scs.to_summary(instrument_name="SCS a - Violins 1 - Long", midi_channel=1)
        self.assertTrue(scs_long["cc1_is_dynamics"])

        # NOIRE -> Velocity dynamics, NEVER CC1!
        noire = match_library_profile(snpid="K07", title="NOIRE Pure")
        self.assertIsNotNone(noire)
        noire_sum = noire.to_summary(instrument_name="NOIRE Pure", midi_channel=1)
        self.assertFalse(noire_sum["cc1_is_dynamics"])
        self.assertIn("NOT dynamics", noire_sum["dynamics_control"])

        # Generic unknown second-class library -> explicitly unknown, NEVER forces CC1!
        self.assertIsNone(match_library_profile(title="Boutique Kalimba Deluxe", library="IndieSamples"))
        unk = generic_unknown_profile()
        self.assertEqual(unk["dynamics_control"], "unknown")
        self.assertEqual(unk["expression_control"], "unknown")
        self.assertIsNone(unk["cc1_is_dynamics"])

    # ---- 9. P1 Control Mapping protection (never silently alter existing bindings) & set_routing ----

    def test_p1_map_control_conflict_protection_and_routing(self):
        root = self.tmp / "map_libs"
        root.mkdir()
        slib = self._build_index(root)
        studio = _MockStudio(slib)

        record_loaded_kontakt(
            studio, project_id=_TEST_PROJ_ID, track_ref="t1", plugin_id=f"{_TEST_PROJ_ID}.inst.Strings",
            path=str(root / "CSS 1st Violins.nki"), sound_id="css1",
            file_info=inspect_kontakt_bytes(_make_kontakt_container(title="CSS 1st Violins", library="CSS", snpid="079"), ext=".nki"),
            mode="replace_slot", slot_index=1, midi_channel=1,
        )

        # Already mapped Host Automation #000 ('Spot 1 vol') -> matching name returns already_mapped
        r_ok = run_kontakt_rack(studio, "map_control", track="Strings", host_automation_id=0, control_name="Spot 1")
        self.assertEqual(r_ok["status"], "already_mapped")

        # Different control on already-occupied #000 -> MUST refuse as conflict (never overwrite existing mapping!)
        r_conf = run_kontakt_rack(studio, "map_control", track="Strings", host_automation_id=0, control_name="Reverb Mix")
        self.assertEqual(r_conf["status"], "conflict")
        self.assertFalse(r_conf["written"])

        # Unbound Host Automation #002 -> returns actionable Kontakt UI continuation
        r_ui = run_kontakt_rack(studio, "map_control", track="Strings", host_automation_id=2, control_name="Reverb Mix")
        self.assertEqual(r_ui["status"], "ui_required")
        self.assertIn("Auto", " ".join(r_ui["ui_continuation"]["steps"]))

        # Built-in CSS CC1 colliding with unrelated control -> conflict!
        r_cc_conf = run_kontakt_rack(studio, "map_control", track="Strings", midi_cc=1, control_name="Reverb Mix")
        self.assertEqual(r_cc_conf["status"], "conflict")

        # Unused CC20 with record_observed=True -> recorded cleanly and visible in controls!
        r_rec = run_kontakt_rack(studio, "map_control", track="Strings", midi_cc=20, control_name="Room Mic", record_observed=True)
        self.assertEqual(r_rec["status"], "recorded_observed")
        ctrl = run_kontakt_rack(studio, "controls", track="Strings", control_kind="midi_cc", query="Room Mic")
        self.assertEqual(len(ctrl["controls"]["midi_and_velocity_controls"]), 1)

        # Unbound placeholder detection check
        self.assertTrue(is_unbound_kontakt_host_param("#000"))
        self.assertTrue(is_unbound_kontakt_host_param("#511"))
        self.assertFalse(is_unbound_kontakt_host_param("Spot 1 vol"))

        # set_routing updates Cubase channel and reports Kontakt slot header UI step
        r_rt = run_kontakt_rack(studio, "set_routing", track="Strings", slot=2, midi_channel=2, configure_track_channel=True)
        self.assertEqual(r_rt["slot_routing_recorded"]["midi_channel"], 2)
        self.assertEqual(studio.midi_routing_calls[-1]["output_channel"], "any")
        self.assertIsNotNone(r_rt["ui_continuation"])

    # ---- 10. P0 Drop lifecycle: needs_user (Content Missing / Replace Multi), unknown write, track-switch guard ----

    def test_p0_drop_needs_user_unknown_and_track_switch_guards(self):
        root = self.tmp / "drop_libs"
        (root / "DemoLib" / "Instruments").mkdir(parents=True)
        (root / "DemoLib" / "Samples").mkdir(parents=True)
        (root / "DemoLib" / "Samples" / "DemoLib_001.nkx").write_bytes(b"D" * 512)
        p_nki = root / "DemoLib" / "Instruments" / "Cellos.nki"
        p_nki.write_bytes(_make_kontakt_container(title="Cellos", library="DemoLib", encrypted=True))

        slib = self._build_index(root)
        studio = _MockStudio(slib)

        # (a) Content Missing dialog -> paused as needs_user, dialog_kind=content_missing, NO auto-Esc / retry
        studio.next_drop_response = {
            "status": "needs_user",
            "written": True,
            "ok": False,
            "busy": True,
            "reason": "modal_dialog_open",
            "dialog": ["Content Missing"],
        }
        r_cm = load_kontakt_file_unified(studio, track="Strings", preset_path=str(p_nki))
        self.assertEqual(r_cm["status"], "needs_user")
        self.assertEqual(r_cm["dialog_kind"], "content_missing")
        self.assertEqual(r_cm["issue_kind"], "relocation_or_authorization_required")
        self.assertEqual(r_cm["drop_phase"], "needs_user")
        self.assertEqual(len(studio.drop_calls), 1)

        # (b) outcome="unknown" -> drop_phase="unknown", NEVER auto-replayed
        studio.next_drop_response = {
            "status": "needs_user",
            "ok": False,
            "written": None,
            "outcome": "unknown",
            "reason": "drop_submission_unconfirmed",
        }
        r_unk = load_kontakt_file_unified(studio, track="Strings", preset_path=str(p_nki))
        self.assertEqual(r_unk["drop_phase"], "unknown")
        self.assertEqual(r_unk["outcome"], "unknown")
        self.assertEqual(len(studio.drop_calls), 2)

        # (c) Empty Kontakt Rack vs already-loaded Kontakt track: non-Kontakt track refuses cleanly on inspect
        studio.slot_class_by_track[f"{_TEST_PROJ_ID}.t2"] = "56534558667350736572756D20320000"  # Serum 2
        r_notk = run_kontakt_rack(studio, "inspect", track="Piano")
        self.assertEqual(r_notk["status"], "not_kontakt")

        # (d) Real CubaseStudio._instrument_preset_file_load parity on missing file: returns not_loadable (no Cubase touch!)
        r_miss = CubaseStudio._instrument_preset_file_load(object(), "Strings", str(root / "Missing.nki"))
        self.assertEqual(r_miss["status"], "not_loadable")
        self.assertFalse(r_miss["written"])
        self.assertEqual(r_miss["issue_kind"], "file_missing")

        # (e) Unencrypted BMulti edit refuses encrypted container immediately
        enc_comp = _make_kontakt_container(title="Encrypted", library="DemoLib", encrypted=True)
        with self.assertRaises(ValueError):
            edit_unencrypted_bmulti_slots(enc_comp, operation="remove_slot", slot_index=0)

    # ---- 11. P0 Route distinction (.nki vs .nksn vs .nkm vs .nkb) & loadable_only ----

    def test_p0_nksn_nkm_nki_route_distinction_and_loadable_only(self):
        root = self.tmp / "routes_lib"
        (root / "SynthLib" / "Instruments").mkdir(parents=True)
        (root / "SynthLib" / "Snapshots").mkdir(parents=True)
        (root / "SynthLib" / "Multis").mkdir(parents=True)
        (root / "SynthLib" / "Samples").mkdir(parents=True)
        (root / "SynthLib" / "Samples" / "SynthLib_001.nkx").write_bytes(b"S" * 512)

        p_nki = root / "SynthLib" / "Instruments" / "Main.nki"
        p_nki.write_bytes(_make_kontakt_container(title="Main", library="SynthLib"))
        p_nksn = root / "SynthLib" / "Snapshots" / "Bright.nksn"
        p_nksn.write_bytes(_make_nksn_bytes(title="Bright", library="SynthLib", parent_nki="Main.nki"))
        p_nkm = root / "SynthLib" / "Multis" / "Full.nkm"
        p_nkm.write_bytes(_make_kontakt_container(title="Full", library="SynthLib"))

        r_nki = route_for("patch", ".nki", "Kontakt 8", KONTAKT_CLASS_ID, None, str(p_nki))
        r_nksn = route_for("patch", ".nksn", "Kontakt 8", KONTAKT_CLASS_ID, None, str(p_nksn))
        r_nkm = route_for("patch", ".nkm", "Kontakt 8", KONTAKT_CLASS_ID, None, str(p_nkm))
        r_nkb = route_for("preset", ".nkb", "Kontakt 8", KONTAKT_CLASS_ID, None, str(root / "bank.nkb"))

        self.assertEqual((r_nki.auto_loadable, r_nki.route), (True, "plugin_file_drop"))
        self.assertEqual((r_nksn.auto_loadable, r_nksn.route), (False, "kontakt_rack_snapshot"))
        self.assertEqual((r_nkm.auto_loadable, r_nkm.route), (True, "kontakt_rack_multi"))
        self.assertEqual((r_nkb.auto_loadable, r_nkb.route), (False, None))

        slib = self._build_index(root)
        res_loadable = slib.search("", plugin="Kontakt 8", loadable_only=True, limit=20)
        fmts = {r["format"] for r in res_loadable["results"]}
        self.assertIn("nki", fmts)
        self.assertIn("nkm", fmts)
        self.assertNotIn("nksn", fmts)  # snapshots never claim standalone blank-track loadability

        # Trying to load .nksn with track=None refuses with snapshot_needs_parent_nki
        studio = _MockStudio(slib)
        r_blank = load_kontakt_file_unified(studio, track=None, preset_path=str(p_nksn))
        self.assertEqual(r_blank["status"], "not_loadable")
        self.assertEqual(r_blank["issue_kind"], "snapshot_needs_parent_nki")
        self.assertEqual(r_blank["parent_nki_hint"], "Main.nki")

    # ---- 12. P0 Already-loaded plugin, mid-batch instrument swap, and cross-process finish_load reconnect ----

    def test_p0_already_loaded_instrument_swap_and_finish_load_reconnect(self):
        from unittest.mock import patch
        from cubase_mcp.adapters.plugin_file_drop import PendingDrop

        root = self.tmp / "reconn_lib"
        (root / "Lib" / "Instruments").mkdir(parents=True)
        (root / "Lib" / "Samples").mkdir(parents=True)
        (root / "Lib" / "Samples" / "Lib_001.nkx").write_bytes(b"R" * 512)
        p_nki = root / "Lib" / "Instruments" / "Lead.nki"
        p_nki.write_bytes(_make_kontakt_container(title="Lead", library="Lib"))

        slib = self._build_index(root)
        proj = types.SimpleNamespace(id=_TEST_PROJ_ID, wire=f"expected_pid={_TEST_PID}:expected_root={_TEST_ROOT}")

        # Build a bare CubaseStudio instance without touching real mailbox/Cubase
        cs = object.__new__(CubaseStudio)
        cs._sound_library = slib
        cs._pending_drops = {}
        cs.mailbox = _MockMailbox(_MockSession([{"event_ref": "t1", "name": "Strings", "family": "native_instrument_track_event"}]))

        plugin_load_calls = []
        drop_calls = []
        cs.plugin_load = lambda *a, **kw: (plugin_load_calls.append((a, kw)) or {"status": "applied", "class_id": KONTAKT_CLASS_ID})
        cs.plugins_read_slots = lambda channel, kind="instruments": {
            "instruments": {"slots": [{"state": "loaded", "class_id": KONTAKT_CLASS_ID, "name": "Kontakt 8", "plugin_id": "p.i.1"}]}
        }

        # (a) Plugin already loaded -> plugin_load NOT called!
        cs._drop_target = lambda track, slot=None: (proj, "nat1", "t1", KONTAKT_CLASS_ID)
        with patch("cubase_mcp.adapters.plugin_file_drop.drop_plugin_file") as m_drop:
            m_drop.side_effect = lambda *a, **kw: (drop_calls.append(a) or ({"status": "loaded", "written": True}, None))
            r_ok = cs._load_sound_by_drop(
                {"sound_id": sound_id_for(str(p_nki)), "name": "Lead", "plugin": "Kontakt 8", "path": str(p_nki)},
                {"sound_id": sound_id_for(str(p_nki)), "name": "Lead"},
                "Strings",
                None,
            )
        self.assertEqual(r_ok["status"], "loaded")
        self.assertEqual(len(plugin_load_calls), 0)
        self.assertEqual(len(drop_calls), 1)

        # (b) Instrument changed between read and drop (mid-batch switch) -> refuses WITHOUT dropping!
        cs._drop_target = lambda track, slot=None: (proj, "nat1", "t1", "56534558667350736572756D20320000")
        with patch("cubase_mcp.adapters.plugin_file_drop.drop_plugin_file") as m_drop2:
            r_sw = cs._load_sound_by_drop(
                {"sound_id": sound_id_for(str(p_nki)), "name": "Lead", "plugin": "Kontakt 8", "path": str(p_nki)},
                {"sound_id": sound_id_for(str(p_nki)), "name": "Lead"},
                "Strings",
                None,
            )
            m_drop2.assert_not_called()
        self.assertEqual(r_sw["status"], "failed")
        self.assertIn("instrument changed", r_sw["error"].lower())

        # (c) Cross-process finish_load reconnect: empty _pending_drops -> recovers via drop_recovery.recover!
        cs._pending_drops.clear()
        cs._drop_target = lambda track, slot=None: (proj, "nat1", "t1", KONTAKT_CLASS_ID)
        recovered_pend = PendingDrop(_TEST_PROJ_ID, "t1", "nat1", KONTAKT_CLASS_ID, 7, "w1", 99, str(p_nki), drop_id=501)
        with patch("cubase_mcp.adapters.drop_recovery.recover", return_value=recovered_pend), \
             patch("cubase_mcp.adapters.drop_recovery.forget"), \
             patch("cubase_mcp.adapters.plugin_file_drop.finish_drop", return_value={"status": "loaded", "written": True, "state_changed": True}):
            r_fin = cs._finish_sound_drop("Strings")
        self.assertEqual(r_fin["status"], "loaded")
        self.assertEqual(r_fin["recovered_drop_request_id"], "501")
        self.assertEqual(r_fin["drop_phase"], "loaded_state_changed")

        # (d) Reconnect on wrong native_track -> refuses cleanly!
        wrong_pend = PendingDrop(_TEST_PROJ_ID, "t1", "nat_OTHER", KONTAKT_CLASS_ID, 7, "w1", 99, str(p_nki), drop_id=502)
        with patch("cubase_mcp.adapters.drop_recovery.recover", return_value=wrong_pend):
            with self.assertRaises(ValueError):
                cs._finish_sound_drop("Strings")

    # ---- 13. P1 Batch stop-on-modal & MCP Server schema serialization ----

    def test_p1_batch_stops_on_unknown_and_server_schemas_valid(self):
        import asyncio
        from cubase_mcp.server import create_server

        async def _check():
            core_tools = await create_server(object(), profile="core").list_tools()
            full_tools = await create_server(object(), profile="full").list_tools()
            self.assertEqual(len(core_tools), 49)
            self.assertNotIn("kontakt_rack", [t.name for t in core_tools])
            full_names = [t.name for t in full_tools]
            self.assertIn("kontakt_rack", full_names)
            kt = next(t for t in full_tools if t.name == "kontakt_rack")
            schema = getattr(kt, "input_schema", None) or getattr(kt, "parameters", {})
            json.dumps(schema)  # must serialize cleanly

        asyncio.run(_check())

        # Batch load stops immediately on outcome="unknown" without touching remaining tracks
        root = self.tmp / "batch_lib"
        (root / "Lib" / "Instruments").mkdir(parents=True)
        (root / "Lib" / "Samples").mkdir(parents=True)
        (root / "Lib" / "Samples" / "Lib_001.nkx").write_bytes(b"B" * 512)
        p_nki = root / "Lib" / "Instruments" / "Solo.nki"
        p_nki.write_bytes(_make_kontakt_container(title="Solo", library="Lib"))

        slib = self._build_index(root)
        studio = _MockStudio(slib)
        # Exercise a first load by returning an empty Instrument slot, not an
        # existing rack with unreadable topology. The following assertion checks
        # the uncertain submission, not the prior occupancy of this test track.
        studio.slot_class_by_track[f"{_TEST_PROJ_ID}.t1"] = ""
        studio.slot_class_by_track[f"{_TEST_PROJ_ID}.t2"] = ""
        studio.next_drop_response = {"status": "needs_user", "ok": False, "written": None, "outcome": "unknown"}
        b_res = run_kontakt_rack(studio, "load_slot", tracks=["Strings", "Piano"], mode="replace_slot", slot=1, preset_path=str(p_nki))
        self.assertEqual(b_res["status"], "incomplete")
        self.assertEqual(len(b_res["results"]), 1)
        self.assertEqual(b_res["not_attempted"], ["Piano"])


if __name__ == "__main__":
    unittest.main()
