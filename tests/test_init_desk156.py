"""Offline Patch Desk startup tests. No plugin, Cubase or audio device required."""

from pathlib import Path
import os
from tempfile import TemporaryDirectory
from unittest import TestCase
from unittest.mock import patch

from cubase_mcp import synth_codec as codec, synth_desk as desk, synth_wire_sdk as wire, system_paths


class InitDesk(TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory())).resolve()
        self.enterContext(patch.object(desk, "_home", return_value=self.root))
        self.start = self.enterContext(patch.object(desk, "_start", side_effect=self.worker))
        self.finished = self.enterContext(patch.object(desk, "_finished"))
        self.wrong_class = False

    def worker(self, path, cid, command):
        self.assertEqual(command, "init")
        self.assertFalse((path / "input.comp").exists())
        seen = codec.VITAL if self.wrong_class else cid
        (path / "plugin").write_text(f"{seen}\n{codec.FAMILIES[seen]}\n1.2.3\n", encoding="utf8")
        (path / "final.comp").write_bytes(b"sound")
        (path / "final.ok").write_bytes(b"5 0 0 0 0 0")

    def test_identity_and_component_are_from_one_worker(self):
        for cid in codec.FAMILIES:
            with self.subTest(plugin=cid):
                self.start.reset_mock()
                raw, evidence = desk._template_capture(cid, None)
                self.start.assert_called_once()
                self.assertEqual(evidence["module"], dict(name=codec.FAMILIES[cid], class_id=cid, version="1.2.3"))
                self.assertEqual(codec.split(raw), (cid, {b"Comp": b"sound"}))

    def test_template_compatibility_and_independent_requests(self):
        for _ in range(2):
            data = desk._template(codec.SERUM, None)
            self.assertIsInstance(data, bytes)
            self.assertEqual(codec.split(data)[0], codec.SERUM)
        self.assertEqual(self.start.call_count, 2)
        self.assertNotEqual(self.start.call_args_list[0].args[0], self.start.call_args_list[1].args[0])

    def test_wrong_class_does_not_return_preset(self):
        self.wrong_class = True
        with self.assertRaisesRegex(ValueError, "class changed"):
            desk._template_capture(codec.SERUM, None)

    def test_cancel_before_worker(self):
        def cancelled():
            raise RuntimeError("cancelled")

        with self.assertRaisesRegex(RuntimeError, "cancelled"):
            desk._template(codec.SERUM, cancelled)
        self.start.assert_not_called()


class MinimalEnvironment(TestCase):
    def test_known_folders_for_all_modules_and_archive_root(self):
        with TemporaryDirectory() as tmp, patch.dict(os.environ, {"DUMMY_SECRET": "omit"}, clear=True):
            root = Path(tmp).resolve()
            with patch.object(system_paths, "_shell_folder", side_effect=lambda key: root / key):
                self.assertEqual(desk._home(), root / "LOCALAPPDATA" / "Cubase MCP" / "PatchDesk")
                vst = root / "CommonProgramFiles" / "VST3"
                for cid, relative in desk._MODULES.items():
                    p = vst / (relative + ".vst3")
                    p.mkdir(parents=True, exist_ok=True)
                    self.assertEqual(desk._plugin(cid), p)
                heap = vst / "kiloHearts" / "Snap Heap.vst3"
                heap.mkdir(parents=True, exist_ok=True)
                self.assertEqual(wire._module(wire.HEAP), heap)
                self.assertNotIn("DUMMY_SECRET", desk._env())
                if os.name == "nt":
                    self.assertEqual(Path(desk._env()["CommonProgramFiles"]), vst.parent)

    def test_absent_windows_folder_has_actionable_error(self):
        with patch.dict(os.environ, {}, clear=True), patch.object(system_paths, "_shell_folder", return_value=None):
            with self.assertRaisesRegex(ValueError, "CommonProgramFiles"):
                desk._plugin(codec.SERUM)
