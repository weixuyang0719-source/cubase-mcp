"""Offline contracts for compressed public automation receipts."""
import copy
import json
import unittest

from cubase_mcp.core.automation_receipt import annotate_positions, automation_receipt
from cubase_mcp.core.music import Meter, ScoreGrid


GRID = ScoreGrid(480, (Meter(0, 0, 6, 8), Meter(4, 5760, 4, 4)))


def channel_point(tick=2880):
    return {
        "point_id": f"pt{tick}", "index_observation": 0, "context_scalar_time": tick / 768,
        "project_tick": tick, "native_float_value": 0.202600792, "linear_gain": 0.06309573348759216,
        "native_flags_field30": 0, "generic_property_store_token": "0",
        "generic_property_contents_verified": True, "shape_kind": 1, "shape_vtable": "abc",
        "interpolator_vtable": "def", "curve_shape": "linear", "shape_xyw": [0, 0, 0],
    }


class AutomationReceiptTests(unittest.TestCase):
    def test_send_slot_hidden_only_if_redundant(self):
        lane = {"parameter_key": "send1_level", "send_slot": 1, "send_number": 2}
        self.assertEqual(automation_receipt(lane), {"parameter_key": "send1_level", "send_number": 2})
        self.assertEqual(automation_receipt(lane, detail=True), lane)
        mismatch = dict(lane, send_slot=3)
        self.assertEqual(automation_receipt(mismatch), mismatch)
        self.assertEqual(automation_receipt({"send_slot": 1}), {"send_slot": 1})

    def test_send_edit_and_detail(self):
        result = {
            "channel_id": "c1", "parameter_key": "send1_level", "send_number": 2, "status": "applied",
            "frame": "new", "request_id": "99", "retain_request_id": "100", "points": [channel_point()],
            "curves_applied": [{"channel_id": "c1", "parameter_key": "send1_level", "point_id": "pt2880",
                                "status": "no_change", "request_id": "101", "curve_shape": "linear",
                                "requested_shape": "linear", "frame": "new"}],
            "automation_read_write": {"read": True, "write": False},
        }
        before = copy.deepcopy(result)
        out = automation_receipt(result, grid=GRID)
        self.assertEqual(result, before)
        self.assertIs(automation_receipt(result, detail=True), result)
        p = out["points"][0]
        self.assertEqual((p["position"], p["project_seconds"], p["db"]), ("3.1.1.0", 3.75, -24.0))
        self.assertEqual(p["linear_gain"], result["points"][0]["linear_gain"])
        self.assertEqual(out["curves_applied"][0]["request_id"], "101")
        self.assertNotIn("vtable", json.dumps(out))
        for k in ("channel_id", "parameter_key", "send_number", "frame", "request_id", "retain_request_id",
                  "automation_read_write"):
            self.assertEqual(out[k], result[k])

    def test_grid_annotation_only_on_observed_ticks(self):
        old = channel_point(6240)
        res = {"points": [old, {"requested_project_tick": 240}, {"position": "x", "project_tick": 240}]}
        self.assertIs(annotate_positions(res, GRID), res)
        self.assertEqual(res["points"][0]["position"], "5.2.1.0")
        self.assertNotIn("position", old)
        self.assertNotIn("position", res["points"][1])
        self.assertEqual(res["points"][2]["position"], "x")
        self.assertEqual(annotate_positions({}, None), {})

    def test_precision_and_at_survive(self):
        tick = 44188.055003847505
        p = channel_point(tick)
        p.update(project_seconds=57.53652995292644, bar=1, beat=2, tick=0, position="23.1.1.0",
                 at={"tick": tick, "bbt": "23.1.1.0"}, exact_position="57.53652995292644s",
                 db=-23.999, bpm=96, curve_shape="bezier", shape_xyw=[0.3, 0.7, 1])
        r = automation_receipt({"points": [p], "frame": "F", "points_complete": True})["points"][0]
        for key in ("project_tick", "project_seconds", "at", "exact_position", "position", "db", "bpm",
                    "curve_shape", "shape_xyw"):
            self.assertEqual(r[key], p[key])
        self.assertNotIn("bar", r)
        self.assertNotIn("tick", r)

    def test_unqualified_or_unsupported_values_not_guessed(self):
        for key in ("pan", "mute", "volume", "send1_level"):
            p = {"point_id": "p", "native_float_value": 0.5, "context_scalar_time": 3.75,
                 "requested_project_tick": 480, "shape_kind": 1}
            r = automation_receipt({"points": [p], "time_unit": "context_scalar_unqualified",
                                    "parameter_key": key, "value_unit": "none", "points_error": "stale snapshot"})
            self.assertEqual(r["points"], [p])
            self.assertEqual(r["points_error"], "stale snapshot")

    def test_read_pan_mute_and_fader(self):
        for key, unit, value in [("pan", "pan_normalized", 0.75), ("mute", "mute_binary", 1)]:
            r = automation_receipt({"parameter_key": key, "value_unit": unit,
                                    "points": [{"point_id": "p", "native_float_value": value}]})
            self.assertEqual(r["points"], [{"point_id": "p", "normalized": value}])
        row = {"id": "abc", "linear_gain": 0, "native_float_value": 0.1, "project_seconds": 1e-7}
        out = automation_receipt({"point": row})
        self.assertEqual(out["point"]["db"], "negative_infinity")
        self.assertEqual(out["point"]["position"], "0.0000001s")

    def test_plugin_points_retain_measured_steps_and_mismatch(self):
        p = {"id": "p1", "normalized": 0.25, "stored_value_out_of_range": 511,
             "step_index": 1, "option": "sine", "display": "Sine", "project_tick": 480.25,
             "curve_shape": "bezier", "shape_parameters": (0.1, 0.8, 1), "requested_project_tick": 480,
             "project_seconds": 0.6253, "requested_project_seconds": 0.625, "exact_requested_seconds": False}
        out = automation_receipt({"plugin_id": "p", "parameter_id": 0, "revision": "r", "added": [p],
                                  "curves_applied": [{"point": p, "revision": "r", "status": "applied"}]})
        self.assertEqual(out["added"][0], dict(p, position="tick:480.25"))
        self.assertEqual(out["curves_applied"][0]["point"], out["added"][0])
        self.assertEqual(out["revision"], "r")

    def test_incomplete_keeps_guard_fields_and_curve_failure(self):
        fail = {"point_id": "p1", "status": "incomplete", "frame": "older",
                "error": "changed", "request_id": "99", "requested_shape": "step"}
        raw = {"status": "incomplete", "frame": "new", "receipt_pending": True, "result_unknown": True,
               "automatic_retry_allowed": False, "curves_applied": [fail], "points_scope": "before_curve_edits",
               "not_attempted_point_ids": ["p"], "unconfirmed_point_ids": ["p1"],
               "pending_batch": {"receipt_id": "R"}, "points": [{"generic_property_contents_verified": False}]}
        self.assertEqual(automation_receipt(raw), raw)

    def test_no_count_limit_or_id_reordering(self):
        original = [channel_point(i) for i in range(4097)]
        out = automation_receipt({"points": original, "time_unit": "project_canonical_seconds"})
        self.assertEqual([p["point_id"] for p in out["points"]], [p["point_id"] for p in original])
        self.assertLess(len(json.dumps(out["points"])), 0.6 * len(json.dumps(original)))
