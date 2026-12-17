"""Offline project bootstrap tests. No real template, mailbox, UI or Cubase process."""
from __future__ import annotations

from contextlib import nullcontext
from copy import deepcopy
from datetime import datetime, timezone
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from cubase_mcp import facade
from cubase_mcp.adapters import project_templates as templates


def seed(path, payload=b"fixture", *, classic=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    prefix = b"RIFF" if classic else b"RIF2" + bytes(4)
    path.write_bytes(prefix + len(payload).to_bytes(4, "big") + b"NUND" + payload)
    return path


class ProjectBootstrap(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(TemporaryDirectory())).resolve()
        self.root = root
        self.base = root / "LocalAppData" / "Cubase MCP"
        self.local = self.base / "templates"
        self.builtin = root / "package" / "data" / "templates"
        self.extra = root / "Custom"
        self.live = self.base / "LiveClient"
        self.rev = "a" * 64
        self.active = self.live / "releases" / self.rev / "cubase_mcp" / "data" / "templates"
        self.user = root / "Roaming" / "Steinberg" / "Cubase 15_64" / "Project Templates"
        self.enterContext(patch.dict(os.environ, CUBASE_MCP_EMPTY_TEMPLATE="",
                                     APPDATA=str(root / "Roaming"), ProgramFiles=str(root / "Programs")))
        self.enterContext(patch.object(templates, "system_folder", return_value=self.base.parent))
        self.enterContext(patch.object(templates, "__file__", str(root / "package" / "adapters" / "file.py")))

    def pointer(self, rev, **kwargs):
        self.live.mkdir(parents=True, exist_ok=True)
        (self.live / "active.json").write_text(
            json.dumps({"format": 1, "active": rev, **kwargs}), encoding="utf-8")

    def test_ordered_dedicated_seeds_and_active_release_only(self):
        self.pointer(self.rev)
        candidate = seed(self.active / "empty.cpr")
        seed(self.active / "Other Song.cpr")
        self.assertEqual(templates.resolve_template(), (candidate, "empty"))
        self.assertEqual([t["name"] for t in templates.discover_project_templates()], ["empty"])
        for directory in (self.builtin, self.local, self.extra):
            chosen = seed(directory / "empty.cpr")
            self.assertEqual(templates.resolve_template(extra_dirs=[self.extra]), (chosen, "empty"))

    @unittest.skipUnless(os.name == "nt", "explicit paths use Windows semantics")
    def test_explicit_path_then_environment_then_automatic_sources(self):
        seed(self.local / "empty.cpr")
        env = seed(self.root / "空白种子.cpr", classic=True)
        explicit = seed(self.root / "chosen.cpr")
        os.environ["CUBASE_MCP_EMPTY_TEMPLATE"] = str(env)
        self.assertEqual(templates.resolve_template(), (env, env.stem))
        self.assertEqual(templates.resolve_template(template_path=str(explicit)), (explicit, explicit.stem))

    def test_never_auto_select_user_song_or_similarly_named_user_template(self):
        song = seed(self.user / "Illumination.cpr")
        seed(self.user / "empty.cpr")
        seed(self.extra / "Piano.cpr")
        for alias in (None, "", " BLANK ", "empty", "default", "minimal"):
            with self.subTest(alias=alias), self.assertRaises(templates.EmptyTemplateUnavailable):
                templates.resolve_template(alias, extra_dirs=[self.extra])
        self.assertEqual(templates.resolve_template("Illumination"), (song, song.stem))
        with self.assertRaisesRegex(ValueError, "Unknown project template"):
            templates.resolve_template("Not Here")

    def test_empty_catalog_and_invalid_live_pointer_do_not_search_old_versions(self):
        with self.assertRaises(templates.EmptyTemplateUnavailable):
            templates.resolve_template()
        seed(self.active / "empty.cpr")
        for rev in ("b" * 64, "../" + self.rev, self.rev + "/..", None):
            self.pointer(rev, previous=self.rev)
            with self.subTest(rev=rev), self.assertRaises(templates.EmptyTemplateUnavailable):
                templates.resolve_template()
        (self.live / "active.json").write_bytes(b"{bad")
        with self.assertRaises(templates.EmptyTemplateUnavailable):
            templates.resolve_template()

    def test_corrupt_and_modal_candidates_are_not_headless_seeds(self):
        broken = seed(self.local / "empty.cpr")
        broken.write_bytes(broken.read_bytes()[:-1])
        seed(self.builtin / "blank.cpr", b"MediaTemplateCategory")
        with self.assertRaises(templates.EmptyTemplateUnavailable):
            templates.resolve_template()
        valid = seed(self.local / "empty_cubase15.cpr", classic=True)
        self.assertEqual(templates.resolve_template(), (valid, valid.stem))
        target = self.root / "untouched" / "project.cpr"
        with self.assertRaises(ValueError):
            templates.stage_new_project_file(target, broken)
        self.assertFalse(target.parent.exists())

    def test_invalid_explicit_override_never_falls_through_to_other_templates(self):
        seed(self.local / "empty.cpr")
        bad = self.root / "corrupt.cpr"
        bad.write_bytes(b"not a CPR")
        for path in (bad, self.root / "missing.cpr", seed(self.root / "dialog.cpr", b"MediaTemplateCategory")):
            os.environ["CUBASE_MCP_EMPTY_TEMPLATE"] = str(path)
            with self.subTest(path=path), self.assertRaises(ValueError):
                templates.resolve_template()

    def test_stage_preserves_existing_project_and_unrelated_staging_file(self):
        source = seed(self.local / "empty.cpr")
        target = self.root / "Demo" / "Demo.cpr"
        target.parent.mkdir()
        unrelated = target.with_suffix(".staging")
        unrelated.write_bytes(b"owned elsewhere")
        result = templates.stage_new_project_file(target, source)
        self.assertEqual(target.read_bytes(), source.read_bytes())
        self.assertTrue(Path(result["audio_dir"]).is_dir())
        target.write_bytes(b"existing work")
        with self.assertRaisesRegex(ValueError, "target_exists_overwrite_refused"):
            templates.stage_new_project_file(target, source)
        self.assertEqual(target.read_bytes(), b"existing work")
        self.assertEqual(unrelated.read_bytes(), b"owned elsewhere")
        self.assertFalse(list(target.parent.glob(".cubase-create-*")))

    def test_stage_refuses_destination_created_during_copy(self):
        source = seed(self.local / "empty.cpr")
        target = self.root / "racing" / "project.cpr"
        copyfile = templates.shutil.copyfile

        def race(src, dst):
            copyfile(src, dst)
            target.write_bytes(b"other process")

        with patch.object(templates.shutil, "copyfile", side_effect=race):
            with self.assertRaisesRegex(ValueError, "target_exists_overwrite_refused"):
                templates.stage_new_project_file(target, source)
        self.assertEqual(target.read_bytes(), b"other process")
        self.assertFalse(list(target.parent.glob(".cubase-create-*")))


class CreateReceiptTests(unittest.TestCase):
    def setUp(self):
        self.node = dict(index=0, payload_valid=True, bpm_native_getter_semantics=96,
                         position_native_coordinate=0, curve_type_raw=1, primary="private")
        self.mapping = dict(complete=True, count=1, nodes=[self.node], debug="native")
        self.after = dict(mode="track", fixed_bpm=120, tempo_map=self.mapping)
        self.result = dict(status="created", project_id="P", warning="keep",
                           tracks_created={"tracks": [{"id": "track", "channel_configuration": "Stereo"}]},
                           save={"status": "saved"}, tempo=dict(status="applied", request_id="42", after=self.after))

    def test_short_receipt_preserves_setup_and_full_detail_without_mutation(self):
        before = deepcopy(self.result)
        compact = templates.create_receipt(self.result)
        self.assertEqual(self.result, before)
        self.assertEqual(templates.create_receipt(self.result, detail=True), before)
        for key in ("warning", "project_id", "tracks_created", "save"):
            self.assertEqual(compact[key], before[key])
        self.assertEqual(compact["tempo"]["request_id"], "42")
        self.assertEqual(compact["tempo"]["bpm"], 96)
        self.assertEqual(compact["tempo"]["after"]["tempo_map"], {
            "complete": True, "count": 1, "nodes": [{"index": 0, "position_native_coordinate": 0,
                "bpm_native_getter_semantics": 96, "curve_type_raw": 1}]})

    def test_fixed_and_variable_tempo_never_confuse_fixed_bpm_and_map(self):
        self.result["tempo"]["status"] = "no_change"
        self.after["mode"] = "fixed"
        self.assertEqual(templates.create_receipt(self.result)["tempo"]["bpm"], 120)
        self.after["mode"] = "track"
        self.mapping.update(count=2, nodes=[self.node, dict(self.node, index=1, bpm_native_getter_semantics=130)])
        tempo = templates.create_receipt(self.result)["tempo"]
        self.assertNotIn("bpm", tempo)
        self.assertEqual([n["bpm_native_getter_semantics"] for n in tempo["after"]["tempo_map"]["nodes"]],
                         [96, 130])

    def test_incomplete_or_unverified_receipts_keep_diagnostics(self):
        for obj, changes in ((self.result, {"status": "incomplete"}),
                             (self.result["tempo"], {"status": "failed"}),
                             (self.mapping, {"complete": False}), (self.node, {"payload_valid": False})):
            with self.subTest(changes=changes), patch.dict(obj, changes):
                before = deepcopy(self.result)
                self.assertEqual(templates.create_receipt(self.result), before)


class SaveAliasTests(unittest.TestCase):
    def setUp(self):
        self.session = SimpleNamespace(timeout=6)
        self.mailbox = Mock()
        self.mailbox.session.side_effect = lambda: nullcontext(self.session)
        self.studio = facade.CubaseStudio(self.mailbox)
        self.addCleanup(self.studio.media.close)
        self.project = SimpleNamespace(id="P")
        self.enterContext(patch.object(facade, "active_project", return_value=self.project))
        self.save = self.enterContext(patch.object(facade, "save_project_inplace_native",
                                                  return_value={"status": "saved", "request_id": "r"}))

    def test_save_and_legacy_save_delegate_once_to_same_native_writer(self):
        checkpoint = Mock()
        for mode in ("save", "headless_save"):
            self.save.reset_mock()
            actual = self.studio.project_save(mode=mode, project_id="P", checkpoint=checkpoint)
            self.save.assert_called_once_with(self.session, self.project, checkpoint)
            self.assertEqual(actual, {"status": "saved", "request_id": "r"})

    def test_copy_and_backup_arguments_rejected_before_session(self):
        for args in ({"name": "Copy"}, {"target_path": "Copy.cpr"}, {"after_utc": datetime.now(timezone.utc)}):
            with self.subTest(args=args), self.assertRaisesRegex(ValueError, "save_copy"):
                self.studio.project_save(mode="save", **args)
        self.mailbox.session.assert_not_called()
        self.save.assert_not_called()

    def test_wrong_project_never_saved(self):
        with self.assertRaisesRegex(facade.BridgeError, "active project changed"):
            self.studio.project_save(mode="save", project_id="another")
        self.save.assert_not_called()
