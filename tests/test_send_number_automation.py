"""Offline tests for MixConsole numbering through the real MCP dispatch paths."""
import unittest
from unittest.mock import patch

from mcp.server.mcpserver.exceptions import ToolError

from cubase_mcp import server
from cubase_mcp.facade import CubaseStudio


class SendNumberTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.studio = CubaseStudio(None)
        self.addCleanup(self.studio.media.close)
        self.enterContext(patch.object(server, "_STUDIOS", []))
        self.api = server.create_server(self.studio)

        def lane(*args, parameter_key, **kwargs):
            return {"parameter_key": parameter_key, "channel_id": "ch", "frame": "F",
                    "points": [{"point_id": "p", "shape_vtable": "raw", "linear_gain": 1.0}]}

        def edit(*args, **kwargs):
            return {"status": "applied", "automation_read_write": {"read": True}}

        self.read = self.enterContext(patch.object(CubaseStudio, "_automation_read", side_effect=lane))
        self.edit = self.enterContext(patch.object(CubaseStudio, "_automation_edit", side_effect=edit))

    async def invoke(self, name, **args):
        response = await self.api.call_tool(name, args)
        self.assertFalse(response.is_error, response.content)
        return response.structured_content

    async def test_full_and_core_contracts(self):
        for api in (self.api, server.create_server(self.studio, profile="core")):
            tools = {t.name: t.input_schema for t in await api.list_tools()}
            for name in ("automation_read", "automation_edit"):
                schema = tools[name]
                self.assertNotIn("target", schema.get("required", []))
                self.assertEqual(schema["properties"]["target"]["default"], "channel_lane")
                send = schema["properties"]["send_number"]
                self.assertEqual((send["minimum"], send["maximum"]), (1, 8))
                self.assertEqual(schema["properties"]["detail"]["default"], False)
            self.assertIn("action", tools["automation_edit"]["required"])

    async def test_all_sends_both_directions_and_original_detail(self):
        for number in range(1, 9):
            key = f"send{number - 1}_level"
            read = await self.invoke("automation_read", channel="Tail", send_number=number)
            self.assertEqual(self.read.call_args.kwargs["parameter_key"], key)
            self.assertEqual((read["send_number"], read["parameter_key"]), (number, key))
            self.assertNotIn("shape_vtable", read["points"][0])
            raw = await self.invoke("automation_read", target="channel_lane", channel="Tail",
                                    parameter_key=key, detail=True)
            self.assertEqual(raw["send_number"], number)
            self.assertEqual(raw["points"][0]["shape_vtable"], "raw")
            old = self.studio.automation_edit("channel_lane", "ensure_lane", channel="Tail", parameter_key=key)
            self.assertEqual((old["send_number"], old["parameter_key"]), (number, key))
        nonsend = await self.invoke("automation_read", channel="Tail", parameter_key="pan")
        self.assertNotIn("send_number", nonsend)

    async def test_single_point_and_shape_writes_map_to_same_lane(self):
        for action, args in (
            ("ensure_lane", {}),
            ("add_points", {"points": [{"position": "3.1.1.0", "db": -6}]}),
            ("edit_point", {"point_id": "p", "db": -9, "project_seconds": 3.75}),
            ("set_curve", {"point_id": "p", "curve_shape": "linear"}),
            ("delete_points", {"point_ids": ["p"]}),
        ):
            result = await self.invoke("automation_edit", channel="Tail", action=action,
                                       send_number=2, expected_revision="F", **args)
            self.assertEqual((result["send_number"], result["parameter_key"]), (2, "send1_level"))
            self.assertEqual(self.edit.call_args.kwargs["parameter_key"], "send1_level")
            self.assertEqual(self.edit.call_args.kwargs["expected_revision"], "F")
        self.assertEqual(self.edit.call_count, 5)

    async def test_bulk_edits_offsets_and_repeat(self):
        for method, action, args in (
            ("_automation_values", "edit_points", {"edits": [{"point_id": "p", "db": -6},
                                                             {"point_id": "q", "db": -12}]}),
            ("_automation_offset", "offset_points", {"delta": -2}),
            ("_automation_pattern", "add_points", {"points": [{"offset": 0, "db": -6}],
                                                   "position": "1:1", "repeat": {"every": "1 bar", "count": 2}}),
        ):
            with patch.object(CubaseStudio, method, return_value={"status": "applied"}) as op:
                result = await self.invoke("automation_edit", action=action, channel="Tail", send_number=8, **args)
                self.assertEqual(op.call_args.kwargs["parameter_key"], "send7_level")
                self.assertEqual(result["send_number"], 8)

    async def test_wrong_lane_and_invalid_index_fail_before_dispatch(self):
        for args in ({"send_number": 2, "parameter_key": "send2_level"},
                     {"send_number": 2, "target": "channel_volume"},
                     {"send_number": 2, "target": "plugin_parameter"},
                     {"send_number": 2, "parameter_key": "mute"},
                     {"send_number": 0}, {"send_number": 9}, {"send_number": True}):
            with self.assertRaisesRegex(ToolError, "send_number"):
                await self.api.call_tool("automation_edit", {"action": "ensure_lane", "channel": "Tail", **args})
        with self.assertRaisesRegex(ValueError, "send1_level"):
            self.studio.automation_read(channel="Tail", parameter_key="send2_level", send_number=2)
        self.read.assert_not_called()
        self.edit.assert_not_called()

    async def test_static_batch_conflict_rejected_before_first_write(self):
        args = {"channel": "Tail", "action": "ensure_lane", "send_number": 2}
        result = await self.invoke("cubase_batch", steps=[
            {"tool": "automation_edit", "args": args},
            {"tool": "automation_edit", "args": dict(args, parameter_key="send2_level")},
        ])
        self.assertTrue(result["nothing_ran"])
        self.assertIn("send1_level", result["error"])
        self.edit.assert_not_called()

    async def test_refs_for_each_and_script_use_public_number(self):
        batch = await self.invoke("cubase_batch", steps=[
            {"tool": "automation_read", "id": "lane", "args": {"channel": "Tail", "send_number": 2}},
            {"tool": "automation_edit", "args": {"channel": "Tail", "action": "ensure_lane",
                                                 "send_number": "${lane.send_number}",
                                                 "parameter_key": "${lane.parameter_key}"}},
            {"tool": "automation_edit", "args": {"channel": "Tail", "action": "ensure_lane"},
             "for_each": {"send_number": [1, 8]}},
        ])
        self.assertEqual(batch["calls_ok"], 4, batch)
        script = await self.invoke("cubase_batch", code=(
            "return automation_edit(channel='Tail', action='ensure_lane', send_number=3)['send_number']"))
        self.assertEqual(script["status"], "completed", script)
        self.assertEqual([call.kwargs["parameter_key"] for call in self.edit.call_args_list],
                         ["send1_level", "send0_level", "send7_level", "send2_level"])
