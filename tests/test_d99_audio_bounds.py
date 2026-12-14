"""Offline coverage for scoped audio bounds. No host, sample files or installed bridge required."""
from pathlib import Path
import unittest
from unittest.mock import Mock

from cubase_mcp.core import batch_scope
from cubase_mcp.core.arrangement import read_arrangement, read_audio_starts
from cubase_mcp.core.audio_import import _WavImport, _geometry_projection
from cubase_mcp.core.host import Project, _bridge_capabilities
from cubase_mcp.core.mailbox import BridgeError


OP = "inspect_audio_event_geometry"
CAP = "audio_geometry_page_v1"
NEW = Project(42, 43, "abcd", capabilities=frozenset({OP, CAP}))
OLD = Project(42, 43, "abcd", capabilities=frozenset({OP, "audio_large_geometry"}))
HOST = dict(ok=True, read_only=True, pid=NEW.pid, thread=NEW.thread)
BASE = f"{OP}:{NEW.wire}:"


def tree():
    nodes = []
    for index, track in enumerate(("b1", "b2")):
        nodes.append(dict(event_ref=track, event_path=[index], formal_track_compatible=True,
                          muted=index == 0, solo=index == 1))
        for child in range(600):
            ref = f"{4096 + 600 * index + child:x}"
            nodes.append(dict(event_ref=ref, event_path=[index, child], parent_event_ref=track,
                              formal_track_compatible=False, native_concrete_class_verified=True,
                              native_concrete_class="MAudioEvent", typed_content_identity=dict(
                                  kind="audio_event", generic_event_id=ref, parent_event_ref=track)))
    return dict(HOST, expected_pid=NEW.pid, active_root=NEW.root, active_root_unchanged=True,
                history_unchanged=True, formal_track_children_traversal_complete=True,
                two_track_snapshots_stable=True, nodes=nodes, node_count=len(nodes))


def event(i):
    return dict(event_id=f"{4096 + i:x}", event_path=list(divmod(i, 600)), muted=i % 3 == 0,
                complete_known_payload=True, geometry_read_eligible=True,
                project_start_seconds=i + 0.123456789, project_end_seconds=i + 0.25)


def projection(rows, mode="bounds"):
    return dict(HOST, active_root=NEW.root, history_unchanged=True, serialization_called=False,
                two_scoped_snapshots_stable=True, observed_Audio_events=len(rows),
                projection=mode, requested_events=rows)


def old_graph(row):
    return dict(HOST, two_complete_snapshots_stable=True, serialization_called=False,
                event=row, all_Audio_events=[row], observed_Audio_events=1)


def importer(session, project):
    return _WavImport(session, project, "b1", "ff", Path("fixture.wav"), (0,) * 4, 0, None)


class AudioBoundsTest(unittest.TestCase):
    def test_capability_needs_operation_and_explicit_boolean(self):
        for ops, flag in [([], True), ([CAP], True), ([OP], 1), ([OP], False),
                          ([OP, CAP], None), ([OP], "true"), ([OP], True)]:
            with self.subTest(ops=ops, flag=flag):
                caps = _bridge_capabilities({"diagnostic_operations": ops, CAP: flag})
                self.assertEqual(CAP in caps, OP in ops and flag is True)
        self.assertNotIn(CAP, _bridge_capabilities({"diagnostic_operations": [OP]}))

    def test_cross_track_page_keeps_inventory_order_precision_and_event_mute(self):
        # The requested page begins on a muted track and ends on a soloed track.
        # Neither state should override the event flag. Reverse the rows inside each reply.
        session = Mock(capabilities=NEW.capabilities)
        session.call.side_effect = [
            tree(), projection([event(i) for i in reversed(range(533, 661))]),
            projection([event(i) for i in reversed(range(661, 789))]), projection([event(789)])]
        page = read_arrangement(session, NEW, offset=533, limit=257)
        self.assertTrue(page["timing_complete"])
        self.assertEqual((page["total_items"], page["next_offset"]), (1200, 790))
        self.assertEqual(session.call.call_count, 4)
        for call, start, stop in zip(session.call.call_args_list[1:], (533, 661, 789), (661, 789, 790), strict=True):
            keys = [f"{i // 600}.{i % 600}@b{1 + i // 600}@{4096 + i:x}" for i in range(start, stop)]
            self.assertEqual(call.args, (BASE + "bounds=" + ",".join(keys),))
            self.assertIs(call.kwargs["defer"], False)
        for i, row in enumerate(page["items"], 533):
            self.assertEqual(row["id"], f"{NEW.id}.{4096 + i:x}")
            self.assertEqual(row["track_id"], f"{NEW.id}.b{1 + i // 600}")
            self.assertIs(row["muted"], i % 3 == 0)
            self.assertEqual(row["project_start_seconds"], i + 0.123456789)
            self.assertEqual(row["project_end_seconds"], i + 0.25)
        self.assertEqual(len(page["items"]), 257)

    def test_rejects_misaligned_missing_and_duplicate_rows(self):
        keys = [("0.2", "b1", "1002"), ("1.2", "b2", "125a")]
        for rows in [[event(2)], [event(2), event(2)], [event(2), event(603)],
                     [event(2), dict(event(602), event_path=[0, 2])], [event(2), None]]:
            with self.subTest(rows=rows):
                session = Mock()
                session.call.return_value = dict(projection(rows), observed_Audio_events=2)
                self.assertEqual(_geometry_projection(session, NEW, keys), {})

    def test_rejects_wrong_host_mode_count_history_and_non_integer_paths(self):
        reply = projection([event(1)])
        keys = [("0.1", "b1", "1001")]
        for patch in (dict(pid=7), dict(thread=8), dict(active_root="beef"), dict(ok=False),
                      dict(read_only=False), dict(history_unchanged=False), dict(serialization_called=True),
                      dict(two_scoped_snapshots_stable=False), dict(projection="placement"),
                      dict(observed_Audio_events=True), dict(observed_Audio_events=1.0),
                      dict(requested_events=[dict(event(1), event_path=[False, 1])]),
                      dict(requested_events=[dict(event(1), event_path=[0, 1.0])])):
            with self.subTest(patch=patch):
                session = Mock()
                session.call.return_value = dict(reply, **patch)
                self.assertEqual(_geometry_projection(session, NEW, keys), {})

    def test_last_page_failure_never_reassigns_other_rows_or_claims_success(self):
        for failed in (projection([]), BridgeError("event changed")):
            with self.subTest(failed=failed):
                session = Mock(capabilities=NEW.capabilities)
                session.call.side_effect = [
                    tree(), projection([event(i) for i in range(1071, 1199)]), failed, {"ok": False}]
                page = read_arrangement(session, NEW, offset=1071, limit=129)
                self.assertFalse(page["timing_complete"])
                self.assertIsNone(page["next_offset"])
                self.assertEqual(len(page["items"]), 129)
                self.assertTrue(all(row["timing_status"] == "verified" for row in page["items"][:-1]))
                self.assertEqual(page["items"][-1]["timing_status"], "unavailable")
                self.assertIsNone(page["items"][-1]["muted"])
                session.call.assert_called_with(
                    f"inspect_audio_event_context_comparison:{NEW.wire}:event_path=1.599")

    def test_filtered_start_readback_observes_the_latest_edit_in_a_batch(self):
        replies = iter([tree(), projection([event(2)]), tree(),
                        projection([dict(event(2), project_start_seconds=2.2)])])

        def call(command, **kwargs):
            self.assertTrue(batch_scope.needs_fresh_reads())
            if command.startswith(BASE):
                self.assertEqual(command, BASE + "bounds=0.2@b1@1002")
            return next(replies)

        session = Mock(capabilities=NEW.capabilities)
        session.call.side_effect = call
        ref = f"{NEW.id}.1002"
        with batch_scope.batch():
            for value in [2.123456789, 2.2]:
                self.assertEqual(read_audio_starts(session, NEW, NEW.id + ".b1", {ref}), {ref: value})
                self.assertFalse(batch_scope.needs_fresh_reads())

    def test_missing_event_mute_never_inherits_track_state(self):
        session = Mock(capabilities=NEW.capabilities)
        session.call.side_effect = [tree(), projection([dict(event(1), muted=1)])]
        row = read_arrangement(session, NEW, offset=1, limit=1)["items"][0]
        self.assertEqual(row["timing_status"], "verified")
        self.assertIsNone(row["muted"])

    def test_projection_bypasses_an_outer_batch_cache(self):
        session = Mock()

        def call(command, **kwargs):
            self.assertTrue(batch_scope.needs_fresh_reads())
            return projection([event(1)])

        session.call.side_effect = call
        with batch_scope.batch():
            self.assertEqual(_geometry_projection(session, NEW, [("0.1", "b1", "1001")]), {"1001": event(1)})
            self.assertFalse(batch_scope.needs_fresh_reads())

    def test_legacy_bridge_uses_complete_graph(self):
        session = Mock(capabilities=OLD.capabilities)
        session.call.side_effect = [tree(), old_graph(event(1199))]
        page = read_arrangement(session, OLD, offset=1199)
        self.assertTrue(page["timing_complete"])
        session.call.assert_called_with(BASE + "event_path=1.599:event_id=14af", defer=False)

    def test_placement_uses_one_fresh_projection_or_legacy_geometry(self):
        row = dict(event(1), source_clip="c1", native_length_raw=123.25, native_offset_raw=0,
                   state_token="a" * 64)
        for project, reply, wire in [
            (NEW, projection([row], "placement"), "placement=0.1@b1@1001"),
            (OLD, old_graph(row), "event_path=0.1:event_id=1001")]:
            with self.subTest(project=project):
                session = Mock()
                session.call.return_value = reply
                operation = importer(session, project)
                operation._place(dict(event_ref="1001", event_path=[0, 1]), "c1", row["project_start_seconds"])
                self.assertTrue(operation.result["placement_verified"])
                self.assertEqual(session.call.call_count, 1)
                self.assertEqual(session.call.call_args.args, (BASE + wire,))

    def test_placement_refuses_unverified_sources_or_tokens_before_any_move(self):
        row = dict(event(1), source_clip="c1", native_length_raw=123.25, native_offset_raw=0,
                   state_token="b" * 64)
        for patch in (dict(source_clip="c2"), dict(state_token=None), dict(state_token="b" * 63),
                      dict(state_token="g" * 64), dict(complete_known_payload=False),
                      dict(native_offset_raw=float("nan")), dict(project_end_seconds=0)):
            with self.subTest(patch=patch):
                session = Mock()
                session.call.return_value = projection([dict(row, **patch)], "placement")
                operation = importer(session, NEW)
                with self.assertRaises(BridgeError):
                    operation._place(dict(event_ref="1001", event_path=[0, 1]), "c1", 99.0)
                self.assertFalse(operation.result["placement_verified"])
                session.call.assert_called_once_with(BASE + "placement=0.1@b1@1001", defer=False)


if __name__ == "__main__":
    unittest.main()
