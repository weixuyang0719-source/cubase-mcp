"""Check registration and audition gain with synthetic signals. No host or tap."""
from array import array
import importlib.util
import math
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, patch


ROOT = Path(__file__).resolve().parents[1]


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


class Pair(unittest.TestCase):
    def setUp(self):
        self.match = module("matching", ROOT / "gpt/matching.py").match

    def test_gain_is_attenuation_only_and_does_not_change_pins(self):
        tone = [math.sin(2 * math.pi * 440 * i / 8000) for i in range(8000) for _ in range(2)]
        a = array("f", (s * 0.4 for s in tone)).tobytes()
        b = array("f", (s * 0.1 for s in tone)).tobytes()
        x, y, info = self.match(a, b, 8000)
        self.assertTrue(info["matched"])
        self.assertLessEqual(max(info["gain_db"]), 0.0)
        self.assertAlmostEqual(info["gain_db"][0], -12.0412, places=3)
        self.assertEqual((x, y), (b, b))
        self.assertNotEqual(a, x)

    def test_silence_is_not_amplified(self):
        zero = bytes(8000 * 8)
        a, b, info = self.match(zero, zero, 8000)
        self.assertEqual((a, b), (zero, zero))
        self.assertFalse(info["matched"])


class OptionalTool(unittest.IsolatedAsyncioTestCase):
    async def test_only_full_profile_can_attach(self):
        from cubase_mcp import server
        with patch.dict(sys.modules), patch.object(server, "_STUDIOS", []):
            sys.modules["preview_optional"] = module("preview_optional", ROOT / "gpt/__init__.py")
            ext = module("preview_optional.extension", ROOT / "gpt/extension.py")
            for profile in ("core", "full", "maintenance"):
                studio = Mock()
                srv = server.create_server(studio, profile=profile)
                self.assertNotIn("audio_listen", {t.name for t in await srv.list_tools()})
                ext.attach(srv, studio)
                tools = {t.name: t for t in await srv.list_tools()}
                self.assertEqual("audio_listen" in tools, profile == "full")
                if profile == "full":
                    self.assertIn("match_loudness", tools["audio_listen"].input_schema["properties"])
                self.assertFalse(studio.mock_calls)
