"""Offline musical coordinates. No project and no sampled tempo data needed."""

import unittest
from unittest.mock import patch

from cubase_mcp.core import tick_inputs
from cubase_mcp.core.music import Meter, ScoreGrid, resolve_tick
from cubase_mcp.facade import AgentAutomationPointInput
from cubase_mcp.musical_notation import (
    compact_position,
    format_tick_position,
    midi_to_note_name,
    parse_pitch,
    parse_position,
    tick_literal,
)


class MusicalTimeTests(unittest.TestCase):
    def setUp(self):
        # Two bars of 4/4 followed by 6/8. Simulate the default display.
        self.grid = ScoreGrid(480, (Meter(0, 0, 4, 4), Meter(2, 3840, 6, 8)))
        self.enterContext(patch.dict(tick_inputs._DISPLAY, per16=120, read=True))

    def test_middle_c_and_all_midi_names_round_trip(self):
        self.assertEqual(parse_pitch("C3"), 60)
        self.assertEqual(parse_pitch("B♭2"), 58)
        for n in range(128):
            with self.subTest(midi=n):
                self.assertEqual(parse_pitch(midi_to_note_name(n)), n)

    def test_bar_beat_tick_and_four_field_display(self):
        for value in ("2:1:240", "2.1.3.0", "tick:2160"):
            self.assertEqual(resolve_tick(parse_position(value), self.grid), 2160)

    def test_tick_at_end_of_beat_carries_before_formatting(self):
        for raw, label, tick in (
            (479.9998, "1.2.1.0", 480),
            (3839.9998, "3.1.1.0", 3840),
            (4079.9998, "3.2.1.0", 4080),
            (5279.9998, "4.1.1.0", 5280),
        ):
            with self.subTest(raw=raw):
                shown = format_tick_position(self.grid, raw)["formatted"]
                self.assertEqual(shown, label)
                self.assertEqual(resolve_tick(parse_position(shown), self.grid), tick)

    def test_fractional_position_survives_display_rounding(self):
        # Edits can use the exact tick, even when the display crosses a beat.
        for tick in (479.9998, 2880.0550038, 0.00000025):
            packed = compact_position(self.grid, tick=tick)
            self.assertEqual(packed["tick"], tick)
            literal = tick_literal(packed["tick"])
            self.assertEqual(resolve_tick(parse_position(literal), self.grid), tick)

    def test_nondefault_display_does_not_change_absolute_tick(self):
        tick_inputs.set_display_resolution(60, read=True)
        shown = format_tick_position(self.grid, 240 + 10)
        self.assertEqual(shown["formatted"], "1.1.3.5")
        self.assertEqual(resolve_tick(parse_position(shown["formatted"]), self.grid), 250)

    def test_automation_accepts_seconds_and_absolute_tick(self):
        for kwargs, field, expected in (
            ({"position": "1.875s"}, "project_seconds", 1.875),
            ({"project_seconds": 1.875}, "project_seconds", 1.875),
            ({"project_tick": 901.125}, "project_tick", 901.125),
        ):
            point = AgentAutomationPointInput(**kwargs, normalized=0.25)
            parsed = parse_position(point.position, allow_seconds=True)
            self.assertEqual(getattr(parsed, field), expected)

    def test_conflicting_coordinates_are_rejected(self):
        with self.assertRaises(ValueError):
            AgentAutomationPointInput(position="1:1", project_seconds=2.5, db=-6)
