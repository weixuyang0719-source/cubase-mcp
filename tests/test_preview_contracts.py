"""Release contracts for collaboration, preset routing and minimal MCP environments."""
from pathlib import Path
from types import SimpleNamespace
import os
import tempfile
import unittest
from unittest.mock import patch

from cubase_mcp import facade, kontakt_profiles, kontakt_rack
from cubase_mcp.adapters import win_ocr
from cubase_mcp.core import instance_identity as identity, sound_library, target_guard as guard
from cubase_mcp.core.mailbox import BridgeError


class Collaboration(unittest.TestCase):
    project = SimpleNamespace(pid=77, root="ab", capabilities=frozenset({guard.FLAG}))

    def test_guard_negotiates_capability(self):
        self.assertIsNone(guard.suffix(SimpleNamespace(capabilities=frozenset()), "a", "b"))
        self.assertEqual(guard.suffix(self.project, "cc", "da"),
                         "expected_pid=77:expected_root=ab:node=cc:controller=da")
        with self.assertRaises(BridgeError) as error:
            guard.suffix(self.project, "", "da")
        self.assertEqual(error.exception.outcome, "not_submitted")

    def test_native_refusal_keeps_evidence(self):
        evidence = {"requested": "aa", "observed": "bb"}
        with self.assertRaises(BridgeError) as error:
            guard.raise_if_refused(dict(error=guard.INSTANCE_CHANGED, id=12, target_guard=evidence))
        self.assertEqual(error.exception.outcome, "not_submitted")
        self.assertTrue(error.exception.target_changed)
        self.assertEqual(error.exception.target_guard, evidence)

    def test_only_native_join_can_reissue_after_project_switch(self):
        identity.reset()
        self.addCleanup(identity.reset)
        old = "77.88.ab.cd-1"
        new = "77.88.ab.ef-2"
        now = [dict(id=new, name="Keys", role="Synth")]
        identity.note_channels([dict(id=old, name="Keys", role="Synth")])
        self.assertEqual(identity.reissue_track(old, now), (None, identity.NOT_REACTIVATED))
        identity.note_project_deactivated("77.88.ab")
        self.assertEqual(identity.name_candidate(old, "Keys", now), (new, identity.NAME_CANDIDATE))
        self.assertIsNone(identity.proven_reissue(old))
        self.assertEqual(identity.reissue_track(old, now), (None, identity.NO_TRACK_EVIDENCE))

    def test_controller_and_class_are_distinct(self):
        self.assertIsNone(identity.instance_conflict("a", "b", "a", "b"))
        self.assertIsNotNone(identity.instance_conflict("a", "b", "a", "c"))
        self.assertIsNotNone(identity.instance_conflict("a", "b", "a", "b",
                                                        old_class="a"*32, new_class="b"*32))


class Rack(unittest.TestCase):
    def test_slot_ids_survive_reordering_and_repeated_names(self):
        rows = [SimpleNamespace(slot_index=i, display_order=1-i, instrument_name="Test")
                for i in range(2)]
        info = SimpleNamespace(rack_slots=rows)
        self.assertEqual(kontakt_rack._address(info, 2, "Test"), (None, None))
        slot, target = kontakt_rack._address(info, 2, 1)
        self.assertEqual((slot, target["index"]), (1, 1))

    def test_short_notes_and_unknown_library(self):
        strings = kontakt_profiles.match_library_profile(library="Cinematic Studio Strings")
        self.assertEqual(strings.to_summary()["provenance"], "library_profile")
        self.assertTrue(strings.to_summary(instrument_name="Long")["cc1_is_dynamics"])
        self.assertFalse(strings.to_summary(instrument_name="Staccato")["cc1_is_dynamics"])
        self.assertIsNone(kontakt_profiles.generic_unknown_profile()["cc1_is_dynamics"])

    def test_placeholder_hidden(self):
        self.assertTrue(kontakt_rack.is_unbound_kontakt_host_param("#2047"))
        self.assertFalse(kontakt_rack.is_unbound_kontakt_host_param("Expression"))


class MinimalEnvironment(unittest.TestCase):
    def test_no_eager_home_lookup(self):
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {"LOCALAPPDATA": tmp}, clear=True):
            with patch.object(Path, "home", side_effect=RuntimeError("No user profile in stdio")):
                self.assertEqual(sound_library.sound_index_path(), Path(tmp) / "Cubase MCP/sound-index.sqlite")
                self.assertEqual(facade.discover_default_mailbox(), Path(tmp) / "Cubase MCP/cubase-internals")

    def test_ocr_does_not_search_working_directory(self):
        with patch.dict(os.environ, {}, clear=True), self.assertRaises(OSError):
            win_ocr.windows_powershell()
