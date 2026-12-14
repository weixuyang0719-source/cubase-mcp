"""In-memory scanner and editing checks. No host or mailbox files."""
import math
import unittest
from unittest.mock import patch

from cubase_mcp import facade as F
from cubase_mcp.adapters import audio_event_ops as A
from cubase_mcp.core.host import Project
from test_d92_audio_batch import MemoryBridge

PROJECT = Project(123456, 654321, "1234abcd", capabilities=frozenset({
    "audio_duplicate_batch_v2", "inspect_audio_event_geometry"}))
REF = "abcd9876"
SOURCE = PROJECT.id + "." + REF
TIMES = [17 + index * .36 for index in range(1168)]
ERROR = "operation_too_long_or_extra_token"


def wire(positions):
    return A._dup_wire(PROJECT, REF, positions, {"state_token": "a" * 64})


class ScaleBridge(MemoryBridge):
    def __init__(self, refuse_page=None):
        super().__init__(n=32)
        self.refuse_page = refuse_page
        self.starts[REF] = self.starts.pop("1000")
        self.packets = []

    def one(self, command):
        if command.startswith("duplicate_audio_event:"):
            n = len(command.encode("ascii"))
            self.packets.append(n)
            if n >= 8192 or len(self.packets) == self.refuse_page:
                return dict(ok=False, executed=False, error=ERROR, id=1234567890123456000)
        r = super().one(command)
        r.update(pid=PROJECT.pid, thread=PROJECT.thread)
        for key in ("active_root", "root"):
            if key in r:
                r[key] = PROJECT.root
        if "expected_pid" in r:
            r["expected_pid"] = PROJECT.pid
        return r

    def apply_scale(self, positions=TIMES):
        with patch.object(F, "active_project", return_value=PROJECT):
            return self.studio.audio_event_edit(event=SOURCE, action="duplicate",
                                               position=[{"project_seconds": x} for x in positions])


class DuplicateWireTests(unittest.TestCase):
    def test_scale_32_to_1200_full_facade_roundtrip(self):
        self.assertEqual([len(wire(TIMES[i:i+512])) for i in range(0, 1168, 512)], [8084, 8326, 2540])
        s = ScaleBridge()
        result = s.apply_scale()
        self.assertEqual(s.packets, [8084, 8179, 2687])
        self.assertEqual([len(v) for v in s.edits], [512, 503, 153])
        self.assertEqual([v for batch in s.edits for v in batch], TIMES)
        self.assertEqual(result["status"], "applied", result.get("error"))
        self.assertEqual([r["first_copy"] for r in result["duplicate_pages"]], [1, 513, 1016])
        self.assertEqual((result["created"], result["read_back"], result["undo_steps"]), (1168, 1168, 3))
        self.assertEqual(len(set(r["event_id"] for r in result["copies"])), 1168)
        self.assertEqual(len(s.starts), 1200)

    def test_exact_boundary_and_no_precision_loss(self):
        # 422 x 18-digit values with separators, plus a comma and two digits.
        vals = [100000.12345678901 + i for i in range(422)]
        self.assertTrue(all(len(f"{v:.17g}") == 18 for v in vals))
        vals.append(42.0)
        self.assertEqual(len(wire(vals)), 8191)
        pages = A.duplicate_pages(PROJECT, REF, vals + [43.0])
        self.assertEqual([len(v) for v in pages], [423, 1])
        parsed = [float(text) for v in pages for text in
                  wire(v).partition(":position_seconds=")[2].partition(":token=")[0].split(",")]
        self.assertEqual(parsed, vals + [43.0])

    def test_large_floats_in_a_single_count_page(self):
        vals = [100000.12345678901 + i for i in range(512)]
        s = ScaleBridge()
        out = s.apply_scale(vals)
        self.assertEqual((out["created"], out["read_back"], out["undo_steps"]), (512, 512, 2))
        self.assertLessEqual(max(s.packets), 8191)
        self.assertEqual([v for batch in s.edits for v in batch], vals)

    def test_transport_refusal_is_not_a_stale_event(self):
        s = ScaleBridge(refuse_page=1)
        out = s.apply_scale()
        self.assertEqual(out["status"], "refused", out)
        self.assertNotIn("result_unknown", out)
        self.assertIn(ERROR, out["error"])
        self.assertNotIn("event changed", out["error"])
        self.assertEqual(out["stopped_at"]["native_error"], ERROR)
        self.assertIs(out["stopped_at"]["executed"], False)
        self.assertEqual(s.packets, [8084])
        self.assertEqual(len(s.edits), 0)
        stale = A.explain_audio_edit_refusal({"status": "refused", "error": "stale_event_token"}, "duplicate")
        self.assertIn("event changed", stale["user_message"])

    def test_arbitrary_ids_and_float_lengths(self):
        p = Project(4242424242, 3131, "f" * 16, capabilities=PROJECT.capabilities)
        ref = "c" * 16
        values = [math.nextafter(10 ** (i % 6) / (i + 1), 0) for i in range(1904)]
        chunks = A.duplicate_pages(p, ref, values)
        self.assertEqual([v for page in chunks for v in page], values)
        for page in chunks:
            self.assertLessEqual(len(A._dup_wire(p, ref, page, {"state_token":"d"*64})), 8191)
            self.assertLessEqual(len(page), 512)


    def test_count_fit_but_split_by_bytes_groups_or_falls_back_to_standalone(self):
        values = [100000.12345678901 + i for i in range(512)]
        for grouped in (True, False):
            s = ScaleBridge()
            s.capabilities = {"transaction", "retain_transaction"}

            def run(session, project, path, ref, chunks, checkpoint):
                self.assertEqual([len(c) for c in chunks], [422, 90])
                if not grouped:
                    return [dict(status="refused", rolled_back=True, error="rolled back")]
                results = []
                for page in chunks:
                    ids = []
                    for sec in page:
                        key = f"{4096+len(s.starts):x}"
                        s.starts[key] = sec
                        ids.append(f"{PROJECT.id}.{key}")
                    results.append(dict(status="applied", new_event_ids=ids))
                return results

            with patch.object(F._txn, "current", return_value=object()), \
                 patch.object(F, "duplicate_audio_event_chunks", side_effect=run) as plan:
                out = s.apply_scale(values)
            self.assertEqual(out["read_back"], 512, out.get("error"))
            self.assertEqual(out["undo_steps"], 1 if grouped else 2)
            plan.assert_called_once()

    def test_nonuniform_page_failure_index_and_no_retry(self):
        s = ScaleBridge(refuse_page=3)
        with patch.object(F, "delete_audio_events", return_value=dict(status="incomplete")):
            out = s.apply_scale()
        self.assertEqual(out["created"], 1015)
        self.assertEqual(out["read_back"], 1015)
        self.assertEqual(out["stopped_at"]["copy_index"], 1016)
        self.assertEqual(out["stopped_at"]["native_error"], ERROR)
        self.assertEqual(out["undo_steps"], 2)
        self.assertEqual(s.packets, [8084, 8179, 2687])
