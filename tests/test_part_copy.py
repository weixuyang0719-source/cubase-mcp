"""Receipt checks for MIDI copies, using a scripted in-memory destination."""

import unittest
from contextlib import nullcontext
from types import SimpleNamespace
from unittest.mock import patch

from cubase_mcp.core import part_duplicate as copy
from cubase_mcp.core.mailbox import BridgeError


class PartCopyTests(unittest.TestCase):
    def setUp(self):
        self.project = SimpleNamespace(id="project")
        target = SimpleNamespace(project=self.project, node={"parent_event_ref": "track"})
        # The source starts at bar 2. Moving it one bar must preserve all offsets.
        source = copy.Music(
            start=1920, end=3840,
            notes=[(60, 95, 1, 1920, 240), (64, 79, 2, 2160, 120)],
            controls=[(64, 127, 1, 1920), (64, 0, 1, 2580.125)],
        )
        self.plan = source.at(3840)
        self.observed = copy.Music(
            start=3840, end=5760,
            notes=[(64, 79, 2, 4080, 120), (60, 95, 1, 3840, 240)],
            controls=[(64, 0, 1, 4500.125), (64, 127, 1, 3840)],
        )
        self.studio = SimpleNamespace(mailbox=SimpleNamespace(session=nullcontext))
        self.active = self.enterContext(patch.object(copy, "active_project", return_value=self.project))
        self.enterContext(patch.object(copy, "current_midi_parts", return_value=(self.project, [target])))
        self.enterContext(patch.object(copy, "choose_part", return_value=target))
        self.write = self.enterContext(patch.object(copy, "_mixed", return_value={
            "status": "applied", "new_event_ids": ["1", "2", "3", "4"],
        }))
        self.read = self.enterContext(patch.object(copy, "read_music", return_value=self.observed))

    def populate(self):
        return copy.populate(
            self.studio,
            {"status": "applied", "part_id": "copy"},
            {"target_track_id": "project.track"},
            self.plan, include_controls=True, checkpoint=None,
        )

    def test_reverse_host_order_preserves_pedal_release_and_note_lengths(self):
        result = self.populate()
        self.assertTrue(result["events_verified"])
        self.assertEqual((result["notes_copied"], result["controls_copied"]), (2, 2))
        self.write.assert_called_once()
        self.read.assert_called_once()

    def test_positive_write_receipt_cannot_hide_dropped_pedal_release(self):
        self.observed.controls.pop(0)
        result = self.populate()
        self.assertEqual((result["status"], result["failed_stage"]), ("incomplete", "readback"))
        self.assertEqual(result["controls_copied"], 1)
        self.assertEqual(result["new_part_id"], "copy")
        self.write.assert_called_once()

    def test_duplicated_pedal_press_is_not_a_release(self):
        self.observed.controls[0] = self.observed.controls[1]
        self.assertEqual(self.populate()["status"], "incomplete")

    def test_switch_before_readback_cannot_verify_another_project(self):
        self.active.return_value = SimpleNamespace(id="other")
        self.assertEqual(self.populate()["status"], "incomplete")
        self.write.assert_called_once()
        self.read.assert_not_called()

    def test_lost_write_reply_is_not_replayed(self):
        self.write.side_effect = BridgeError("unknown outcome", outcome="unknown", request_id=42)
        result = self.populate()
        self.assertTrue(result["result_unknown"])
        self.assertEqual(result["request_id"], "42")
        self.assertEqual(result["new_part_id"], "copy")
        self.write.assert_called_once()
