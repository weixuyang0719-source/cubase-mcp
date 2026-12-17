"""D155 envelope regressions. Synthetic files, no Cubase or installed plug-ins."""
import json
import math
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from cubase_mcp import synth_codec as codec, synth_desk, synth_envelopes as env, synth_patch


def level(number, value, **other):
    return dict(op="set", target=f"ENV {number}", params=dict(Sustain=value, **other))


class EnvelopeTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        self.enterContext(patch("subprocess.Popen", side_effect=AssertionError("unexpected worker")))
        self.source = self.root / "test.SerumPreset"
        self.dest = self.root / "copy.SerumPreset"
        self.obj = dict(product="Serum2", productVersion="2.0.20")
        self.obj.update({f"Env{i}": dict(plainParams="default") for i in range(4)})
        self.obj.update({f"FXRack{i}": dict(FX=[]) for i in range(3)})
        self.source.write_bytes(codec.encode_xfer({}, self.obj))

    def submit(self, *jobs):
        return synth_patch.run(object(), list(jobs))["results"]

    def job(self, *edits, action="plan", **kw):
        return dict(action=action, source=str(self.source), edits=list(edits), **kw)

    def test_out_of_range_plan_preserves_submission_and_explains_units(self):
        result, saved = self.submit(
            self.job(level(1, 14), fields=[]),
            self.job(level(1, 14), action="edit", output=str(self.dest), fields=[]),
        )
        self.assertEqual(result["status"], "incomplete")
        self.assertFalse(result["executed"] or result["file_written"] or result["cubase_changed"])
        for text in ("ENV 1 Sustain", "14", "0..1", "dB", "0.14"):
            self.assertIn(text, result["error"])
        self.assertEqual(result["range_warnings"], saved["range_warnings"])
        self.assertEqual(saved["status"], "saved")
        self.assertFalse(saved["plugin_verified"])
        self.assertEqual(codec.xfer(self.dest.read_bytes())[1]["Env0"]["plainParams"]["kParamSustain"], 14)
        self.assertEqual(codec.xfer(self.source.read_bytes())[1]["Env0"]["plainParams"], "default")

    def test_plan_and_file_use_measured_controller_curves_for_all_four_levels(self):
        edits = [
            level(1, "−19 dB", Release="85ms"),
            level(2, {"display": "14%"}),
            level(3, "14%", Start="-14 dB", End={"display": -19}),
            level(4, 1),
        ]
        planned, saved = self.submit(self.job(*edits), self.job(*edits, action="edit", output=str(self.dest)))
        self.assertEqual(planned["status"], "ok", planned.get("error"))
        self.assertEqual(planned["edit"], saved["edit"])
        modules = saved["state"]["modules"]
        self.assertEqual(modules["Env0"]["milliseconds"]["Release"], 85)
        levels = [modules[f"Env{i}"]["estimated_levels"]["Sustain"] for i in range(4)]
        self.assertEqual([row["display"] for row in levels], ["-19.0 dB", "14%", "2%", "100%"])
        self.assertAlmostEqual(levels[0]["plain"], 0.3349654391578276)
        self.assertAlmostEqual(levels[1]["plain"], 0.37416573867739417)
        self.assertEqual(levels[2]["plain"], 0.14)
        self.assertIn('{"display":"14%"}', saved["edit"]["notes"][2]["hint"])
        self.assertEqual(modules["Env2"]["estimated_levels"]["Start"]["display"], "-14.0 dB")
        self.assertAlmostEqual(modules["Env2"]["estimated_levels"]["End"]["plain"], levels[0]["plain"])
        self.assertNotIn("estimated_levels", codec.xfer(self.dest.read_bytes())[1]["Env0"])

    def test_legacy_percent_and_plain_number_do_not_turn_into_display_text(self):
        result = self.submit(self.job(level(1, "14%"), level(2, 0.14), level(3, {"display": 14})))[0]
        notes = result["edit"]["notes"]
        self.assertEqual([r["estimated_display"] for r in notes], ["-34.2 dB", "2%", "14%"])
        self.assertAlmostEqual(notes[2]["plain"], math.sqrt(0.14))
        self.assertEqual(notes[0]["plain"], notes[1]["plain"])

    def test_lowercase_aliases_and_time_curve_limits(self):
        edits = [dict(op="set", target="ENV 3", params=dict(kParamSustain=-1, attack="33s",
                                                         decay_curve="101%", start=0, end=0))]
        result = self.submit(self.job(*edits))[0]
        self.assertEqual(result["status"], "incomplete")
        self.assertEqual({row["target"] for row in result["range_warnings"]},
                         {"ENV 3 Sustain", "ENV 3 Attack", "ENV 3 Curve2"})
        valid = self.submit(self.job(level(3, 0, Attack="32s", Curve1=100)))[0]
        self.assertEqual(valid["status"], "ok")
        self.assertNotIn("range_warnings", valid)

    def test_decibel_endpoints_and_native_positive_attenuation(self):
        for value, label in (("0 dB", "0.0 dB"), ("-120 dB", "-∞ dB"), ("-∞ dB", "-∞ dB"),
                             ("+19 dB", "-19.0 dB"), (0.5, "-12.0 dB")):
            with self.subTest(value=value):
                reply = self.submit(self.job(level(1, value)))[0]
                note = reply["edit"]["notes"][0]
                self.assertEqual(note["estimated_display"], label)
                if value == "+19 dB":
                    self.assertIn("attenuation", note["hint"])

    def test_mismatched_units_or_nonfinite_display_name_the_step(self):
        for number, value in ((2, "-19 dB"), (1, {"display":"14%"}), (1, "nan dB"), (1, "inf dB"),
                              (3, {"display":"-1%"}), (1, {"display":-9,"plain":1})):
            with self.subTest(value=value):
                reply = self.submit(self.job(level(1, 0.5), level(number, value)))[0]
                self.assertEqual(reply["status"], "incomplete")
                self.assertIn("edit[1]", reply["error"])
                self.assertIn(f"ENV {number} Sustain", reply["error"])

    def test_unmeasured_version_keeps_native_values_without_derived_labels(self):
        self.obj["productVersion"] = "2.0.21"
        self.source.write_bytes(codec.encode_xfer({}, self.obj))
        raw, typed = self.submit(self.job(level(1, 0.42)), self.job(level(1, "-19 dB")))
        self.assertEqual(raw["status"], "ok")
        self.assertNotIn("estimated_levels", raw["state"]["modules"]["Env0"])
        self.assertIn("unverified", typed["error"])

    def test_sparse_defaults_only_match_verified_elisions(self):
        before, requested, invalid = self.submit(
            self.job(action="inspect"), self.job(level(1, 1, Curve1=60), level(2, 1, Start=0, End=0, Curve1=40)),
            self.job(level(1, 14)),
        )
        self.assertTrue(before["state"]["modules"]["Env0"]["estimated_levels"]["Sustain"]["sparse_default"])
        expected, actual = requested["state"], before["state"]
        for state in (expected, actual, invalid["state"]):
            for row in state["modules"].values():
                row.pop("estimated_levels", None)
        diff, sparse = synth_patch.preset_differences(codec.SERUM, expected, actual)
        self.assertFalse(diff)
        self.assertEqual(len(sparse), 6)
        diff, sparse = synth_patch.preset_differences(codec.SERUM, invalid["state"], actual)
        self.assertEqual(diff, [dict(path="/modules/Env0/params/kParamSustain", missing_in="actual")])
        self.assertFalse(sparse)

    def test_options_and_guide_remain_file_only(self):
        options, guide = self.submit(dict(action="capabilities", plugin="Serum 2", options="env_levels"),
                                     dict(action="guide", plugin="Serum 2"))
        self.assertEqual(options["options"]["version"], "2.0.20")
        sample = guide["examples"]["Serum 2"]["envelope_levels"]
        replay = self.submit(dict(sample, source=str(self.source)))[0]
        self.assertEqual(replay["status"], "ok")
        self.assertIn("estimated_levels", replay["state"]["modules"]["Env1"])
        self.assertIsInstance(synth_patch.serum_options("env"), list)

    def test_vital_envelope_and_generic_set_share_range_and_keep_time_units(self):
        source = self.root / "source.vital"
        source.write_text(json.dumps(dict(synth_version="1.5.5", settings=dict(
            modulations=[], wavetables=[], env_1_sustain=0, env_6_sustain=0, env_1_hold=0, env_1_attack=0,
        ))))
        job = dict(action="plan", source=str(source), edits=[
            dict(op="env", sustain=14, attack="85ms", hold="4s"),
            dict(op="set", params=dict(env_6_sustain=-1)),
        ])
        reply = self.submit(job)[0]
        self.assertEqual(reply["status"], "incomplete")
        self.assertEqual([row["target"] for row in reply["range_warnings"]], ["env_1_sustain", "env_6_sustain"])
        self.assertAlmostEqual(reply["state"]["env_times_ms"]["env_1_attack"], 85)

    def test_vital_controller_disagreement_despite_exact_state_roundtrip(self):
        raw = codec.compact(dict(synth_version="1.5.5", settings=dict(
            modulations=[], wavetables=[], env_1_sustain=14, env_2_sustain=0.14,
        )))
        proof = dict(module=dict(version="1.5.5"))
        page = dict(parameters=[dict(parameter_id=1695, normalized=1.0, display="1"),
                                dict(parameter_id=1723, normalized=0.14000000059604645)])
        observed = synth_desk._observed(raw, raw, proof, {}, page)
        self.assertFalse(observed["settings_match"])
        self.assertEqual(observed["readback_differences"], [
            dict(path="/controller/env_1_sustain", parameter_id=1695, expected=14, actual=1, display="1")
        ])
        self.assertTrue(synth_desk._observed(raw, raw, proof, {})["settings_match"])

    def test_phase_envelopes_have_different_attack_and_hold_limits(self):
        warnings = []
        for prefix in ("envelope.", "output.envelope."):
            env.phase(warnings, 2, {prefix + "attack":10, prefix + "hold":2, prefix + "sustain":14,
                                    prefix + "attack_curve":-1, prefix + "decay_falloff":-2}, prefix)
        self.assertEqual([row["plain_range"] for row in warnings], [[0,1], [0,1], [-1,1]] * 2)
        self.assertEqual(warnings[-1]["target"], "output.envelope.decay_falloff")
