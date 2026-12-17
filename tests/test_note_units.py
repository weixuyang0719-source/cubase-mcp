"""MIDI add/edit unit conversion. Synthetic notes and project frames only."""
import unittest
from types import SimpleNamespace
from unittest.mock import MagicMock, patch

from cubase_mcp import facade
from cubase_mcp.core.music import Meter, ScoreGrid, resolve_tick
from cubase_mcp.core.repeat import Repeat
from cubase_mcp.facade import AgentNoteEditInput as Edit, AgentNoteInput as Add, CubaseStudio
from cubase_mcp.musical_notation import midi_to_note_name, parse_pitch


class NoteUnits(unittest.TestCase):
    grid = ScoreGrid(480, (Meter(0, 0, 4, 4), Meter(1, 1920, 6, 8)))

    def test_explicit_scientific_preserves_default(self):
        self.assertEqual([parse_pitch(p) for p in ("D4", "sci:D4", "SCI: d4", 62)], [74, 62, 62, 62])
        self.assertEqual(parse_pitch("sci:B♭3"), parse_pitch("Bb2"))
        for midi in range(128):
            self.assertEqual(parse_pitch(midi_to_note_name(midi)), midi)
            letter = "C C# D D# E F F# G G# A A# B".split()[midi % 12]
            self.assertEqual(parse_pitch(f"sci:{letter}{midi // 12 - 1}"), midi)
        for invalid in ("sci:Ab9", "sci:B-2", "sci:", "sci:60"):
            with self.assertRaises(ValueError):
                parse_pitch(invalid)

    def test_six_eight_lengths_and_legacy_calls(self):
        rows = [dict(duration=d) for d in ("1/8", "1/8T", "1/8D", "240 ticks", "0.1.0.0",
                                           "1 bar", 1, "0.5", "240.25 ticks")]
        rows.extend([dict(duration_beats=1), dict(duration_ticks=75.25),
                     dict(duration_beats=0.5, duration_ticks=240), dict(end="2:3")])
        notes = CubaseStudio._core_notes([Add(pitch="sci:D4", start="2:1", **r) for r in rows], self.grid, 1, 99)
        self.assertTrue(all(n.pitch == 62 and n.velocity == 99 for n in notes))
        self.assertEqual([n.duration_ticks for n in notes[:-1]],
                         [240, 160, 360, 240, 240, 1440, 480, 240, 240.25, 480, 75.25, 240])
        self.assertEqual(resolve_tick(notes[-1].end, self.grid), 2400)

    def test_repeated_duration_follows_new_meter_with_no_tempo_read(self):
        rows = [Add(pitch="C3", start="1:1", duration=d) for d in ("1 bar", "0.1.0.0", 1)]
        with patch.object(facade, "read_grid_and_tempo") as read:
            self.assertIsNone(facade._note_tempo(None, None, None, rows))
            read.assert_not_called()
        notes = CubaseStudio._core_notes(rows, self.grid, 1, 90)
        out, at = CubaseStudio._repeat_notes(notes, self.grid, Repeat(every="1 bar", count=2), rows)
        self.assertEqual(at, [0, 1920])
        self.assertEqual([n.duration_ticks for n in out], [1920, 480, 480, 1440, 240, 480])

    def test_duration_seconds_uses_existing_tempo(self):
        rows = [Add(pitch=62, start="2:1", duration="0.25s")]
        tempo = facade._note_tempo(None, None, {"fast_path_bpm":120, "fast_path_mode":True}, rows)
        self.assertEqual(CubaseStudio._core_notes(rows, self.grid, 1, 100, tempo)[0].duration_ticks, 240)
        with self.assertRaisesRegex(ValueError, "tempo map"):
            CubaseStudio._core_notes(rows, self.grid, 1, 100)

    def test_errors_apply_to_add_and_edit(self):
        for spec in (dict(duration="1/8", duration_beats=1), dict(duration=1, end="2:1"),
                     dict(duration="1/8", duration_ticks=240), dict(duration=0), dict(duration="0.0.0.0"),
                     dict(duration=True), dict(duration="-1 bar"), dict(duration="1/0"), dict(duration="bad")):
            with self.subTest(spec=spec):
                with self.assertRaises(ValueError):
                    Add(pitch=60, start="1:1", **spec)
                with self.assertRaises(ValueError):
                    Edit(id="n", **spec)

    def test_mixed_edits_use_new_start_or_part_origin_and_preserve_other_fields(self):
        studio = object.__new__(CubaseStudio)
        studio.mailbox = MagicMock()
        studio._resolve_part = MagicMock(return_value=SimpleNamespace(id="p"))
        for key, value in (("active_project", object()), ("track_rows_wire", "rows"), ("midi_parts", []),
                           ("project_reads", [{}, {}])):
            self.enterContext(patch.object(facade, key, return_value=value))
        self.enterContext(patch.object(ScoreGrid, "from_native", return_value=self.grid))
        rows = [{"kind":1, "event_id":key, "stored_start_native":240, "stored_length_native":120,
                 "note_pitch":60, "note_velocity_projection":90} for key in ("one", "two", "three")]
        self.enterContext(patch("cubase_mcp.core.midi_fast.note_snapshot", return_value={
            "native_path":"read_midi_parts", "content_origin_tick":960, "payload":{"events":rows}}))
        apply = self.enterContext(patch("cubase_mcp.core.midi_fast.planned_note_ticks",
                                        return_value={"status":"applied"}))
        result = studio.midi_edit_notes([
            Edit(id="one", duration="1/8T"),
            Edit(id="two", pitch="sci:D4", start="2:1", duration="0.1.0.0", expected_pitch=60),
            Edit(id="three", velocity=81, duration_beats=1),
        ], part="p")
        self.assertEqual(result["status"], "applied")
        self.assertEqual(apply.call_args.args[2], [
            ("one", None, None, None, 1360, 1200),
            ("two", 62, None, 1920, 2160, 1200),
            ("three", None, 81, None, 1680, 1200)])
        self.assertEqual(apply.call_count, 1)


class NoteToolContract(unittest.IsolatedAsyncioTestCase):
    async def test_batch_accepts_new_and_legacy_units(self):
        from cubase_mcp import server
        studio = CubaseStudio(None)
        self.addCleanup(studio.media.close)
        self.enterContext(patch.object(server, "_STUDIOS", []))
        api = server.create_server(studio)
        add = self.enterContext(patch.object(studio, "midi_add_notes", return_value={"status":"applied"}))
        edit = self.enterContext(patch.object(studio, "midi_edit_notes", return_value={"status":"applied"}))
        tools = {t.name: t for t in await api.list_tools()}
        for name, key in (("midi_add_notes", "notes"), ("midi_edit_notes", "edits")):
            self.assertIn("sci:C4", tools[name].description)
            self.assertIn("duration", tools[name].input_schema["properties"][key]["items"]["properties"])
        result = await api.call_tool("cubase_batch", {"steps":[
            {"tool":"midi_add_notes", "args":{"part":"part", "notes":[
                {"pitch":"sci:D4", "start":"2:1", "duration":"1/8"},
                {"pitch":"D3", "start":"2:2", "duration_ticks":240}]}},
            {"tool":"midi_edit_notes", "args":{"part":"part", "edits":[
                {"id":"a", "duration":"1 bar"}, {"id":"b", "duration_beats":1}]}},
        ]})
        self.assertFalse(result.is_error, result.content)
        self.assertTrue(add.called and edit.called, result.content)
        notes = CubaseStudio._core_notes(add.call_args.args[0], NoteUnits.grid, 1, 100)
        self.assertEqual([(n.pitch, n.duration_ticks) for n in notes], [(62, 240), (62, 240)])
        self.assertEqual(edit.call_args.args[0][0].duration, "1 bar")
