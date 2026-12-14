"""Exercise public MCP schemas and route identities without a running host."""

import asyncio
import itertools
import unittest
from unittest.mock import Mock, patch

from cubase_mcp import server
from cubase_mcp.adapters.preset_outputs import identify


class ToolCatalogTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        studio = Mock(name="offline_studio")
        cls.catalogs = {}
        with patch.object(server, "_STUDIOS", []), asyncio.Runner() as runner:
            for profile in ("core", "full"):
                tools = runner.run(server.create_server(studio, profile=profile).list_tools())
                cls.catalogs[profile] = {tool.name: tool for tool in tools}
                if len(tools) != len(cls.catalogs[profile]):
                    raise AssertionError(f"Duplicate tool name in {profile}")
        if studio.mock_calls:
            raise AssertionError("Enumerating tools must not call the host")

    def test_read_tools_are_declared_in_both_profiles(self):
        core, full = self.catalogs["core"], self.catalogs["full"]
        self.assertLess(core.keys(), full.keys())
        for name in ("cubase_status", "project_overview", "arrangement_read", "midi_read_notes"):
            for catalog in (core, full):
                self.assertTrue(catalog[name].annotations.read_only_hint)

    def test_arrangement_page_size_does_not_cap_a_client_request_at_one_native_chunk(self):
        for catalog in self.catalogs.values():
            size = catalog["arrangement_read"].input_schema["properties"]["limit"]
            self.assertEqual(size["default"], 32)
            self.assertEqual(size["minimum"], 1)
            self.assertNotIn("maximum", size)

    def test_batch_and_scope_inputs_survive_schema_compaction(self):
        def fields(name):
            return self.catalogs["full"][name].input_schema["properties"]

        scope = fields("track_organize")["scope"]
        self.assertEqual(set(scope["enum"]), {"selection", "tracks", "all"})
        self.assertIn("edit_points", fields("automation_edit")["action"]["enum"])
        self.assertIn("edits", fields("automation_edit"))
        for name, prop in (("midi_routing_read", "track"), ("midi_routing_set", "track"),
                           ("track_preset", "preset")):
            kinds = {v["type"] for v in fields(name)[prop]["anyOf"]}
            self.assertTrue({"string", "array"} <= kinds, name)


def menu(*ids, state="complete"):
    return {
        "menu": state,
        "choices": [
            {"name": "编组 - Keys", "destination_id": f"test/output/outputBus/{n}"}
            for n in ids
        ],
    }


class GroupIdentityTests(unittest.TestCase):
    # The target's output menu omits itself. The source menu includes all groups.
    def test_same_name_is_resolved_independent_of_menu_order(self):
        for order in itertools.permutations((11, 22, 33)):
            self.assertEqual(identify(menu(*order), menu(33, 11), {"name": "Keys"}, 3), "22")

    def test_ambiguous_or_unavailable_destinations_are_never_guessed(self):
        for source, group in (
            (menu(11, 22, state="incomplete"), menu(11)),
            (menu(11, 22), menu(11, state="unprepared")),
            (menu(11, 22), menu(33)),
            (menu(11, 11), menu(11)),
            (menu(11, 0), menu(11)),
            (menu(11), menu(11)),
        ):
            with self.subTest(source=source, group=group):
                self.assertIsNone(identify(source, group, {"name": "Keys"}, 2))
