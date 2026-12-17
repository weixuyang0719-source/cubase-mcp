"""Regression tests for first-run creation. No connection to Cubase."""
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch
from PIL import Image, ImageDraw

from cubase_mcp.adapters import empty_project as hub, project_templates as templates
from cubase_mcp.core import project_save as save
from cubase_mcp.core.mailbox import BridgeError


class NewProjectTests(unittest.TestCase):
    def test_recent_project_text_is_not_a_button(self):
        label = dict(text="Create Empty Project", x=110, y=50, r=336, h=20)
        image = Image.new("RGB", (500, 320), "grey")
        self.assertIsNone(hub._button(image, [label], 1))
        draw = ImageDraw.Draw(image)
        draw.line([(45, 60), (75, 60)], "black", width=5)
        draw.line([(60, 45), (60, 75)], "black", width=5)
        self.assertTrue(hub._button(image, [label], 1))
        self.assertIsNone(hub._button(image, [label, label], 1))

    def test_foreign_picker_untouched(self):
        dialog = dict(handle="b", owner="someone else")
        lane = Mock()
        with patch.object(hub.time, "sleep"), patch.object(hub.ui_ops, "windows", return_value=[dialog]), \
                patch.object(hub.ui_ops, "_lifecycle_windows", return_value=[dialog]), \
                patch.object(hub.ui_ops, "classify", return_value=("select_project_folder", [])):
            with self.assertRaisesRegex(BridgeError, "unrelated"):
                hub._wait_for_project(Mock(), lane, dict(handle="hub"), Path("new"), 4)
        lane.call.assert_not_called()

    def test_manual_location_change_not_confirmed(self):
        lane = Mock()
        dlg = dict(handle="d", edits=[dict(handle="edit", text="manual")])
        with patch.object(hub.ui_ops, "windows", return_value=[dlg]), \
                patch.object(hub.ui_ops, "_lifecycle_windows", return_value=[dlg]):
            with self.assertRaises(hub.ui_ops._DialogChanged):
                hub._FolderLane(lane, dlg, "planned").call("ui_press:d:button")
        lane.call.assert_not_called()

    def test_manual_filename_change_not_confirmed(self):
        lane = Mock()
        field, button = dict(handle="f"), dict(handle="b")
        dialog = dict(handle="f00")
        with patch.object(save, "visible_dialog_windows", return_value=[dialog]), \
                patch.object(save, "_is_save_dialog", return_value=True), \
                patch.object(save, "file_dialog_controls", side_effect=[
                    (field, button), (dict(field, text="manual.cpr"), button)]), \
                patch.object(save, "_active_single_document"), \
                patch("cubase_mcp.core.host.checked", return_value=dict(readback_ok=True)):
            result = save._submit_save_dialog(lane, SimpleNamespace(pid=40), "abc", "f00", Path("new.cpr"), {})
        self.assertIn("destination changed", result["error"])
        lane.call.assert_not_called()

    def test_cleanup_never_removes_replacement(self):
        with tempfile.TemporaryDirectory() as td:
            seed = Path(td)/"seed.cpr"
            seed.write_bytes(b"RIF2"+bytes(8)+b"NUND")
            target = Path(td)/"new.cpr"
            staged = templates.stage_new_project_file(target, seed)
            backup = target.with_suffix(".bak")
            target.rename(backup)
            target.write_bytes(b"user project")
            templates.discard_staged(target, staged)
            self.assertEqual(target.read_bytes(), b"user project")

    def test_active_session_is_not_idle(self):
        studio = Mock()
        studio.status.return_value = dict(connected=True, open_project_count=1, cubase_pid=88,
                                          active_project=True, pending_receipts=0)
        with self.assertRaises(ValueError):
            hub._idle(studio)
        studio._ui_lane.assert_not_called()
