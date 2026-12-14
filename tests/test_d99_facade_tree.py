"""Offline D99 arrangement inventory tests. Real facade, bracketed project_reads and validators."""
from contextlib import nullcontext
from copy import deepcopy
import json
import unittest
from unittest.mock import patch

from cubase_mcp import facade as F
from cubase_mcp.core import batch_scope, host, transaction
from cubase_mcp.core.mailbox import BridgeError, HostIdentity

PID, THREAD, ROOT = 71, 72, "abc"
PROJECT = host.Project(PID, THREAD, ROOT, capabilities=frozenset({
    "read_batch", "inspect_project_history_tops", "audio_large_geometry",
}))
PREFIX = PROJECT.id + "."
ROWS = f"{host.TRACK_ROWS}:{PROJECT.wire}"
TREE = f"inspect_project_track_tree:{PROJECT.wire}"
GRID = dict(ok=True, ppq=480, fast_path_mode=True, fast_path_bpm=120,
            time_signature=dict(crosscheck={"matches": True, "host_constant": 1920},
                                events_complete=True, event_position_native_qualified=True,
                                events=[dict(position_bar_index=0, position_native=0, numerator=4, denominator=4)]))


def inventory(count=2):
    # All membership including track order comes from the one DFS, not the selected set.
    nodes = [dict(event_ref="f0", event_path=[], formal_track_compatible=False, name="Root"),
             dict(event_ref="f1", event_path=[0], parent_event_ref="f0", formal_track_compatible=True, name="Folder")]
    for t, name in enumerate(("Kick", "Snare")):
        parent = ("af", "bf")[t]
        nodes.append(dict(event_ref=parent, event_path=[0, t], parent_event_ref="f1",
                          formal_track_compatible=True, name=name))
        for i in range(count):
            ref = f"{0x1000 + t*count + i:x}"
            nodes.append(dict(event_ref=ref, event_path=[0, t, i], parent_event_ref=parent,
                              formal_track_compatible=False, name=f"{name} hit {i}",
                              native_concrete_class_verified=True, native_concrete_class="MAudioPartEvent",
                              typed_content_identity=dict(kind="audio_part", generic_event_id=ref,
                                                          parent_event_ref=parent)))
    return nodes


class FrameBridge:
    """No mailbox files, no host. Nested rows omit the envelope PID and thread like read_batch."""
    def __init__(self):
        self.identity = HostIdentity(PID, THREAD)
        self.calls = []
        self.head = dict(ok=True, root=ROOT, undo_entry="aa", redo_entry="bb")
        self.tail = self.head.copy()
        self.rows = dict(ok=True, read_only=True, expected_pid=PID, active_root=ROOT,
                         active_root_unchanged=True, history_unchanged=True, two_track_snapshots_stable=True,
                         formal_track_traversal_complete=True, selected_set_complete=True,
                         track_count=3, selected_track_refs=["bf"], tree=inventory(), node_count=8)
        self.studio = object.__new__(F.CubaseStudio)
        self.studio.mailbox = self

    def session(self):
        return nullcontext(self)

    def call(self, command, **kwargs):
        assert not kwargs.get("writes")
        self.calls.append(command.partition(":")[0])
        header = dict(pid=PID, thread=THREAD, protocol=1, ok=True, read_only=True)
        if command.startswith("read_batch:items="):
            commands = tuple(bytes.fromhex(c).decode("ascii") for c in command.split("=")[1].split(","))
            assert commands == (host._TOPS, ROWS, "inspect_time_grid", host._TOPS)
            return dict(header, read_batch=True, items=[self.head, self.rows, GRID, self.tail])
        if command.startswith("inspect_project_read_batch:"):
            items = [dict(operation=op, native_reply_json=json.dumps(value))
                     for op, value in ((ROWS, self.rows), ("inspect_time_grid", GRID))]
            return dict(header, same_project_and_history_verified=True, batch_capture_complete=True,
                        requested_count=2, captured_count=2, replies=items)
        if command == TREE:
            nodes = self.rows["tree"]
            return dict(header, expected_pid=PID, active_root=ROOT, active_root_unchanged=True,
                        history_unchanged=True, two_track_snapshots_stable=True,
                        formal_track_children_traversal_complete=True, nodes=nodes, node_count=len(nodes))
        raise AssertionError(command[:100])


class ArrangementInventory(unittest.TestCase):
    def setUp(self):
        self.b = FrameBridge()
        self.read = self.b.studio.arrangement_read
        self.enterContext(patch.object(F, "active_project", return_value=PROJECT))
        self.enterContext(patch.object(transaction, "READ_BATCH", True))

    def test_one_exchange_same_results_as_legacy_including_offsets_and_unselected_tracks(self):
        before = deepcopy(self.b.rows)
        page = self.read(["Snare", "Kick"], offset=1, limit=2)
        self.assertEqual(self.b.calls, ["read_batch"])
        self.assertEqual(self.b.rows, before)
        self.assertEqual([i["name"] for i in page["items"]], ["Kick hit 1", "Snare hit 0"])
        self.assertEqual((page["total_items"], page["next_offset"]), (4, 3))
        self.assertEqual(self.read([])["items"], [])
        self.assertEqual(self.read(offset=4)["next_offset"], None)
        self.assertEqual(self.read([PREFIX + "af"])["total_items"], 2)
        self.b.rows.pop("node_count")
        self.assertEqual(self.read(["Snare", "Kick"], offset=1, limit=2), page)
        self.assertEqual(self.b.calls[-2:], ["read_batch", "inspect_project_track_tree"])

    def test_same_former_exact_and_ambiguous_name_resolution(self):
        self.assertEqual(self.read(["kICK"])["items"][0]["track_id"], PREFIX + "af")
        with patch.dict(F._FORMER_NAMES, {(PROJECT.id, "old"): (PREFIX + "af", "Kick")}), \
                patch.object(F, "_NAME_RESOLUTIONS", []):
            self.assertEqual(self.read(["Old"])["total_items"], 2)
            self.assertEqual(F._NAME_RESOLUTIONS[0]["used"], "Kick")
        self.b.rows["tree"][5]["name"] = "kick"
        self.assertEqual(self.read(["kick"])["items"][0]["track_id"], PREFIX + "bf")
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            self.read(["KICK"])
        with self.assertRaisesRegex(BridgeError, "not found"):
            self.read([PREFIX + "cc"])
        with self.assertRaisesRegex(BridgeError, "No matching track"):
            self.read(["missing"])

    def test_failed_or_mismatched_rows_never_substitute_a_second_tree(self):
        baseline = self.b.rows
        for key, value in dict(pid=9, thread=9, expected_pid=9, active_root="dd", active_root_unchanged=False,
                               history_unchanged=False, two_track_snapshots_stable=False,
                               formal_track_traversal_complete=False, selected_set_complete=False,
                               node_count=7, read_only=False, tree=baseline["tree"][:-1]).items():
            with self.subTest(key=key), patch.dict(self.b.rows, {key: value}):
                self.assertFalse(self.read()["track_tree_complete"])
        with patch.dict(baseline["tree"][-1], event_ref="af"):
            self.assertFalse(self.read()["track_tree_complete"])
        with patch.object(self.b, "identity", HostIdentity(PID, THREAD + 1)):
            self.assertFalse(self.read()["track_tree_complete"])
        self.assertNotIn("inspect_project_track_tree", self.b.calls)

    def test_original_history_and_unknown_selection_refusals(self):
        with patch.dict(self.b.tail, undo_entry="ee"), self.assertRaisesRegex(BridgeError, "project changed"):
            self.read()
        with patch.dict(self.b.rows, ok=False, error="some_track_selection_unknown"), \
                self.assertRaisesRegex(BridgeError, "some_track_selection_unknown"):
            self.read()
        self.assertNotIn("inspect_project_track_tree", self.b.calls)

    def test_unbatched_legacy_envelope_keeps_history_check(self):
        with patch.object(transaction, "READ_BATCH", False):
            self.assertEqual(self.read()["total_items"], 4)
            self.assertEqual(self.b.calls, ["inspect_project_read_batch"])

    def test_large_reply_not_cloned_or_reused_between_pages_in_same_batch(self):
        nodes = inventory(600)
        self.b.rows.update(tree=nodes, node_count=len(nodes))
        # Real native emits additional fields. Exceed project-read-batch's old 512 KiB.
        for n in nodes:
            n.update(native_class_rva="123456", native_primary_ref="acd", type_evidence_error=None,
                     iterator_observed=False, name_complete=True, nontrack_payload_read=False,
                     native_class_family="audio_part" if not n["formal_track_compatible"] else "track")
        self.assertGreater(len(json.dumps(self.b.rows)), 524288)
        with batch_scope.batch() as scope:
            scope.build52 = True
            scope.reads.update({ROWS: {"tree": []}, TREE: {"nodes": []}})
            with patch.object(batch_scope.copy, "deepcopy", side_effect=AssertionError("copied full tree")):
                page = self.read(offset=545, limit=128)
                self.assertEqual((page["total_items"], page["next_offset"]), (1200, 673))
                self.assertEqual(page["items"][0]["name"], "Kick hit 545")
                nodes[548]["name"] = "manual change"
                self.assertEqual(self.read(offset=545, limit=1)["items"][0]["name"], "manual change")
            self.assertNotIn(ROWS, scope.reads)
            self.assertNotIn(TREE, scope.reads)
            self.assertFalse(batch_scope.needs_fresh_reads())
        self.assertEqual(self.b.calls, ["read_batch", "read_batch"])


if __name__ == "__main__":
    unittest.main()
