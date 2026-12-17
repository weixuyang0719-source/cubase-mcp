"""Synthetic files only. No installed synthesizers, external binaries or Cubase required."""

import hashlib
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
import wave

from cubase_mcp import system_paths, synth_catalog, synth_codec as codec, synth_desk, synth_patch, synth_paths, synth_spire


class SynthPreviewTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory())).resolve()
        self.manifest = self.root / "host.json"
        self.enterContext(patch.dict(os.environ, {
            "CUBASE_MCP_SYNTH_HOST": str(self.manifest),
            "CUBASE_MCP_NEXUS_BANK": "",
            "CUBASE_MCP_IRIS_BANK": "",
            "LOCALAPPDATA": str(self.root),
        }))
        self.enterContext(patch("subprocess.Popen", side_effect=AssertionError("Unexpected worker launch")))

    def submit(self, *jobs):
        return synth_patch.run(object(), list(jobs))

    def vital(self):
        source = self.root / "input.vital"
        source.write_bytes(codec.compact({
            "synth_version": "1.5.5",
            "settings": {"modulations": [], "wavetables": [], "env_1_release": 0.0,
                         "effect_chain_order": 0, "other_setting": 42},
        }))
        return source

    def test_guide_and_capabilities_need_no_helper(self):
        for name in codec.FAMILIES.values():
            with self.subTest(name=name):
                info, guide = self.submit(
                    dict(action="capabilities", plugin=name),
                    dict(action="guide", plugin=name),
                )["results"]
                self.assertEqual(list(info["plugins"]), [name])
                self.assertEqual(list(guide["examples"]), [name])
                self.assertFalse(info["attempted"])
        self.assertEqual(self.submit(dict(action="capabilities", plugin="unknown"))["status"], "incomplete")

    def test_vital_edits_preserve_original_and_report_missing_optional_reload(self):
        source = self.vital()
        original = source.read_bytes()
        dest = self.root / "edited.vital"
        edits = [dict(op="set", params={"env_1_release": "85ms"})]
        before, plan, saved, delta, after = self.submit(
            dict(action="inspect", source=str(source)),
            dict(action="plan", source=str(source), edits=edits),
            dict(action="edit", source=str(source), output=str(dest), edits=edits, reload=True),
            dict(action="compare", source=str(source), against=str(dest)),
            dict(action="inspect", source=str(dest), fields=["env_times_ms"]),
        )["results"]
        self.assertEqual(before["state"]["env_times_ms"]["env_1_release"], 0)
        self.assertFalse(plan["file_written"])
        self.assertEqual(saved["status"], "saved", saved)
        self.assertTrue(saved["file_roundtrip"])
        self.assertFalse(saved["plugin_verified"])
        self.assertEqual(saved["reload"]["status"], "unverified")
        self.assertIn("PatchDesk.exe", saved["reload"]["error"])
        self.assertAlmostEqual(after["state"]["env_times_ms"]["env_1_release"], 85)
        self.assertEqual(json.loads(dest.read_bytes())["settings"]["other_setting"], 42)
        self.assertFalse(delta["byte_identical"])
        self.assertEqual(source.read_bytes(), original)

    def test_stale_revision_and_overwrite_are_rejected(self):
        source = self.vital()
        original = source.read_bytes()
        dest = self.root / "reject.vital"
        job = dict(action="edit", source=str(source), edits=[dict(op="set", params={"env_1_release": "85ms"})])
        a, b = self.submit(
            dict(job, output=str(dest), revision="stale"), dict(job, output=str(source))
        )["results"]
        self.assertIn("revision", a["error"])
        self.assertEqual(b["status"], "incomplete")
        self.assertFalse(dest.exists())
        self.assertEqual(source.read_bytes(), original)

    def test_serum_structure_edit_and_zstd_roundtrip(self):
        source = self.root / "source.SerumPreset"
        dest = self.root / "edit.SerumPreset"
        state = {"product": "Serum2", "Env0": {"plainParams": "default"}, "other": {"value": 23}}
        state.update({f"FXRack{i}": {"FX": []} for i in range(3)})
        source.write_bytes(codec.encode_xfer({}, state))
        saved = self.submit(dict(
            action="edit", source=str(source), output=str(dest),
            edits=[dict(op="set", target="ENV 1", params={"Release": "85ms"})],
        ))["results"][0]
        self.assertEqual(saved["status"], "saved", saved)
        reread = codec.xfer(dest.read_bytes())[1]
        self.assertAlmostEqual(reread["Env0"]["plainParams"]["kParamRelease"], 0.085)
        self.assertEqual(reread["other"], state["other"])

    def test_phase_plant_resource_integrity(self):
        data = codec.phase_write(b"", {"state.json": b"", "sample": b"test"}, {"value": 1})
        cid, state, emit = codec.decode(data)
        self.assertEqual(cid, codec.PP)
        state["value"] = 2
        _, resources, reread = codec.phase_read(emit(state))
        self.assertEqual((reread, resources["sample"]), ({"value": 2}, b"test"))
        state["_resources"]["sample"] = "mismatch"
        with self.assertRaisesRegex(ValueError, "resource"):
            emit(state)

    def test_spire_conversion_requires_a_matching_unit(self):
        param = synth_spire.convert(dict(parameter_id="osc1_ucnt", voices=6))
        self.assertAlmostEqual(param["normalized"], 5 / 999)
        self.assertEqual(synth_spire.describe(param["parameter_id"], param["normalized"])["voices"], 6)
        with self.assertRaises(ValueError):
            synth_spire.convert(dict(parameter_id="osc1_ucnt", voices=4, normalized=0.1))

    def test_user_wavetable_search_resolve_and_preview(self):
        tables = self.root / "Tables"
        tables.mkdir()
        source = tables / "Example.wav"
        output = self.root / "scan.wav"
        with wave.open(str(source), "wb") as file:
            file.setparams((1, 2, 44100, 2048, "NONE", "pcm"))
            file.writeframes(b"\x00\x20\x00\xe0" * 1024)
        query = dict(roots=[str(tables)], query="Example")
        match = synth_catalog.resolve(object(), dict(op="wave", embed=False, **query))
        self.assertEqual(Path(match["root"]), tables)
        self.assertEqual(Path(match["path"]), source)
        report = self.submit(dict(action="preview", output=str(output), seconds=0.01, **query))
        self.assertEqual(report["results"][0]["preview"], "raw_wavetable_scan")
        with wave.open(str(output), "rb") as scan:
            self.assertEqual(scan.getnframes(), 441)
        (tables / "sub").mkdir()
        (tables / "sub" / source.name).write_bytes(source.read_bytes())
        with self.assertRaisesRegex(ValueError, "2 possible WAV"):
            synth_catalog.resolve(object(), dict(op="wave", **query))

    def test_nexus_arp_midi_is_independent_of_the_optional_bank(self):
        path = self.root / "arp.mid"
        reply = self.submit(
            dict(action="inspect", rack_from="Example"),
            dict(action="arp", layers={"layer:1": dict(rate="1/8", mode="Up", steps="xxxx", output=str(path))}),
        )
        missing, rendered = reply["results"]
        self.assertIn("rack_bank", missing["error"])
        self.assertEqual(path.read_bytes()[:4], b"MThd")
        layer = rendered["layers"]["layer:1"]
        self.assertEqual(layer["note_count"], 4)
        self.assertFalse(layer["native_imported"])

    def test_missing_folder_variable_has_system_fallback_without_mutating_process(self):
        with patch.dict(os.environ, {"CommonProgramFiles": ""}):
            with patch.object(system_paths, "_shell_folder", return_value=self.root):
                self.assertEqual(synth_paths.folder("CommonProgramFiles"), self.root)
            with patch.object(system_paths, "_shell_folder", return_value=None):
                with self.assertRaisesRegex(ValueError, "CommonProgramFiles"):
                    synth_paths.folder("CommonProgramFiles")
        self.assertNotIn("cubase_mcp_synth_host", {k.casefold() for k in synth_desk._env()})

    def test_manifest_accepts_only_fixed_names_and_matching_hashes(self):
        hosts = ("PatchDesk.exe", "Wire.exe", "NexusGraph.exe")
        digests = {}
        for name in hosts:
            data = ("inert test bytes " + name).encode()
            (self.root / name).write_bytes(data)
            digests[name] = hashlib.sha256(data).hexdigest()
        self.manifest.write_text(json.dumps({"schema": 1, "sha256": digests}), encoding="utf-8-sig")
        for name in hosts:
            self.assertEqual(synth_paths._checked_file(name, "unused", None), (self.root / name, digests[name]))
        with self.assertRaisesRegex(ValueError, "Unknown helper"):
            synth_paths._checked_file("Other.exe", "", None)
        (self.root / hosts[0]).write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            synth_paths._checked_file(hosts[0], "", None)

    def test_manifest_never_falls_back_on_bad_configuration(self):
        content = b"inert"
        build = hashlib.sha256(content).hexdigest()
        default = self.root / "bin" / build / "Wire.exe"
        default.parent.mkdir(parents=True)
        default.write_bytes(content)
        for bad in ({"schema": 2}, {"schema": 1, "sha256": {}}, {"schema": True, "sha256": {}}):
            self.manifest.write_text(json.dumps(bad))
            with self.assertRaises(ValueError):
                synth_paths._checked_file("Wire.exe", build, lambda: self.root)
        os.environ["CUBASE_MCP_SYNTH_HOST"] = "relative.json"
        with self.assertRaisesRegex(ValueError, "absolute"):
            synth_paths._checked_file("Wire.exe", build, lambda: self.root)
        del os.environ["CUBASE_MCP_SYNTH_HOST"]
        self.assertEqual(synth_paths._checked_file("Wire.exe", build, lambda: self.root)[0], default)


if __name__ == "__main__":
    unittest.main()
