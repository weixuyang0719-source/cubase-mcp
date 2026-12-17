"""D155. Offline parameter intent, formatter and guarded native-wire contracts."""
import struct
import unittest
from contextlib import nullcontext
from unittest.mock import patch

from cubase_mcp import facade
from cubase_mcp.core import param_display as pd, param_intent as pi
from cubase_mcp.core.host import Project
from cubase_mcp.facade import AgentPluginParamInput, CubaseStudio


class DisplayUnitTests(unittest.TestCase):
    def test_multiplier_display_and_explicit_factor(self):
        for text in ("0.65 X", "0.65x", "0,65 ×", ".65×"):
            with self.subTest(text=text):
                it = pi.parse_shorthand(text)
                for current, units in (("1.50 X", ""), ("1.50", "X"), (None, "×"), ("1.50×", "ms")):
                    self.assertEqual(pi.target_of(it, current, units), (0.65, "ratio"))
        explicit = CubaseStudio._intent_of(AgentPluginParamInput(parameter_id=53, factor=0.65))
        self.assertAlmostEqual(pi.target_of(explicit, "1.50 X", "")[0], 0.975)
        self.assertEqual(pi.target_of(pi.parse_shorthand("x2"), "2.00:1", ""), (4.0, "ratio"))
        self.assertEqual(pi.target_of(pi.parse_shorthand("2x"), "2.0", ":1"), (2.0, "ratio"))

    def test_relative_shorthand_remains_relative_on_other_scales(self):
        for text in ("x2", "2x", "2 X", "2×", "×2", "times 2", "*2"):
            it = pi.parse_shorthand(text)
            for current, units, target in (("300.0 ms", "", (.6, "time")), ("0.60 Hz", "", (1.2, "freq")),
                                           ("70.0 %", "", (140.0, "pct")), ("25", "%", (50.0, "pct")),
                                           ("1.2 kHz", "Hz", (2400.0, "freq"))):
                with self.subTest(text=text, current=current):
                    self.assertEqual(pi.target_of(it, current, units), target)
            for current in ("-3 dB", "Mode 2", "12", None):
                self.assertIsInstance(pi.target_of(it, current, ""), pi.Refusal)

    def test_absolute_negative_and_delta(self):
        for text, expected in (("−19.0 dB", -19), ("-3 dB", -3), ("+3 dB", -5)):
            self.assertEqual(pi.target_of(pi.parse_shorthand(text), "-8 dB", ""), (expected, "level"))
        self.assertEqual(pi.target_of(pi.Intent("delta", "-3 dB"), "-8", "dB"), (-11, "level"))
        self.assertEqual(pi.target_of(pi.Intent("delta", "+0.25 X"), "1.00 X", ""), (1.25, "ratio"))

    def test_enums_keep_their_text_and_exact_step(self):
        cases = [(["Off", "X2", "X4"], "x2", 1), (["Off", "1x", "1.5x", "2x"], "1.5 X", 2),
                 (["Room 2", "Plate 2"], "Plate 2", 1), (["1/8 D", "1/8 T"], "1/8 triplet", 1),
                 (["Ooh 1", "Ooh 2"], "Ooh 2", 1), (["Infinite 1", "Infinite 2"], "Infinite 2", 1),
                 (["LP 12", "LP 24"], "LP 24", 1)]
        for labels, text, idx in cases:
            with self.subTest(text=text):
                it = pi.bind_shorthand(pi.parse_shorthand(text), {"display": labels[0]}, labels)
                self.assertEqual(it.mode, "display")
                plan = pi.resolve_stepped(it, labels, 0, pi.target_of(it, labels[0], ""))
                self.assertEqual(plan.normalized, idx / (len(labels)-1))
                self.assertEqual(pi.verify(plan, labels[idx], plan.normalized, it)["status"], "exact")
        self.assertFalse(pd._same_text("Room 2", "Plate 2"))
        self.assertFalse(pd._same_text("1/8 D", "1/8 T"))
        self.assertTrue(pd._same_text("0.65 X", "0.65 ×"))
        self.assertFalse(pd._same_text("0.65 X", "0.65 %"))

    def test_formatter_infers_multiplier_from_range_when_current_off(self):
        it = pi.bind_shorthand(pi.parse_shorthand("0.65 X"), {"display": "Off", "range": ["Off", "1 X", "2 X"]})
        def sample(values):
            return [(v, f"{2*v:.2f} ×" if v else "Off") for v in values]
        plan = pi.resolve_continuous(it, sample, pi.target_of(it, "Off", ""), "", (.65, "1.30 X"))
        self.assertEqual(plan.expect, ("qty", .65, "ratio"))
        self.assertEqual(pi.verify(plan, "0.65 X", plan.normalized, it)["status"], "exact")
        self.assertEqual(pi.verify(plan, "0.65 %", plan.normalized, it)["status"], "refused")


PROJECT = Project(11, 12, "abc", capabilities=frozenset({
    pd.VALUES_OP, pd.RESOLVE_OP, "plugin_target_identity_v1", "set_plugin_parameters",
}))
PLUGIN = PROJECT.id + ".dd-9.insert.0.aa.bb"


class OfflineController:
    """Simulate only mailbox replies. Numeric maps below are test fixtures, not plug-in conversions."""
    def __init__(self):
        self.params = {
            53: dict(display="1.50 X", normalized=.7, formatter_ignores_requested_value=True),
            48: dict(display="25.0 %", normalized=.25),
            60: dict(display="Off", normalized=0, step_count=2, step_labels=["Off", "X2", "X4"]),
        }
        self.probes, self.edits = [], []
        self.blocked = self.stale = False

    def session(self):
        return nullcontext(self)

    def call(self, wire, *, writes=False, checkpoint=None):
        parts = wire.split(":")
        op = parts[0]
        fields = dict(k.split("=", 1) for k in parts if "=" in k)
        if writes and not wire.endswith(":expected_pid=11:expected_root=abc:node=aa:controller=bb"):
            raise AssertionError("missing instance guard")
        base = dict(ok=True, id=42, node_identity_token="aa", controller_identity_token="bb")
        if op == pd.VALUES_OP and not writes:
            ids = list(map(int, fields["ids"].split(",")))
            rows = [dict(id=i, known=True, **self.params[i]) for i in ids]
            parses = ([dict(id=53, parse_status=pd.NEEDS_PROBE)] if "53@" in fields.get("parse", "") else [])
            formats = []
            for token in fields.get("format", "").split(","):
                if token.startswith("48@"):
                    v, = struct.unpack(">f", bytes.fromhex(token[3:]))
                    formats.append(dict(id=48, normalized=v, display=f"{v*100:.1f} %"))
            return dict(base, parameters=rows, formats=formats, parses=parses)
        if op == pd.RESOLVE_OP and writes:
            text = bytes.fromhex(fields["parse"].split("@")[1]).decode("utf-16-be")
            self.probes.append(text)
            if self.blocked:
                return dict(base, setter_called=False, parses=[dict(id=53, parse_status=pd.NEEDS_PROBE,
                                                                  probe_unsafe_reason="transport_playing")])
            norm, shown = {"0.65 X": (.35, "0.65 X"), "0.75 X": (.42, "0.75 X"),
                           "0.65 %": (.35, "0.65 X")}[text]
            parsed = dict(id=53, normalized=norm, display_of_parsed=shown, parse_method="probe_set_read_restore",
                          probe_restored=True, parse_result=0)
            return dict(base, setter_called=True, probe_sets=8, parses=[parsed])
        if op == "set_plugin_parameters" and writes:
            chunk, result = {}, []
            for pair in parts[3].split(","):
                pid, bits = pair.split("=")
                pid = int(pid)
                value, = struct.unpack(">f", bytes.fromhex(bits))
                chunk[pid] = value
                row = self.params[pid]
                before, old = row["normalized"], row["display"]
                if pid == 53:
                    new = "0.65 X" if abs(value-.35) < 1e-6 else "0.75 X"
                elif pid == 48:
                    new = f"{value*100:.1f} %"
                else:
                    new = row["step_labels"][round(value*2)]
                row.update(normalized=value, display=old if self.stale and pid == 53 else new)
                result.append(dict(param_id=pid, normalized_after=value, display_after=old if pid == 53 else new,
                                   target_formatter="current_only" if pid == 53 else "plugin",
                                   set=dict(ok=True, changed=True, before_normalized=before, after_controller=value)))
            self.edits.append(chunk)
            return dict(base, results=result)
        raise AssertionError(wire)


class ParameterWireTests(unittest.TestCase):
    def setUp(self):
        self.session = OfflineController()
        self.studio = CubaseStudio(self.session)

    def apply(self, *items):
        with (patch.object(facade, "active_project", return_value=PROJECT),
              patch.object(facade, "_EDITED_PLUGINS", set()),
              patch.object(self.studio, "_current_plugin_id", return_value=(PLUGIN, None)),
              patch.object(self.studio, "_plugin_automation_conflicts", return_value=[])):
            return self.studio.plugin_parameters_set(PLUGIN, [AgentPluginParamInput(**item) for item in items])

    def test_current_only_single_absolute(self):
        out = self.apply(dict(parameter_id=53, display="0.65 X"))
        row, = out["parameters"]
        self.assertEqual((out["status"], row["status"], row["display_source"]), ("applied", "exact", "post_write_read"))
        self.assertEqual((row["requested"], row["before"], row["display_after"]), ("0.65 X", "1.50 X", "0.65 X"))
        self.assertEqual(self.session.probes, ["0.65 X"])
        self.assertAlmostEqual(self.session.edits[0][53], .35)

    def test_explicit_factor_and_mixed_batch_one_native_submission(self):
        out = self.apply(dict(parameter_id=53, factor=.5), dict(parameter_id=48, display="2x"),
                         dict(parameter_id=60, display="X2"))
        self.assertEqual(out["applied_count"], 3)
        self.assertEqual([p["display_after"] for p in out["parameters"]], ["0.75 X", "50.0 %", "X2"])
        self.assertEqual(out["parameters"][0]["requested"], "factor=0.5")
        self.assertEqual(self.session.probes, ["0.75 X"])
        chunk, = self.session.edits
        self.assertAlmostEqual(chunk[53], .42)
        self.assertEqual((chunk[48], chunk[60]), (.5, .5))

    def test_stale_display_unconfirmed_without_replay(self):
        self.session.stale = True
        out = self.apply(dict(parameter_id=53, display="0,65 ×"))
        row, = out["parameters"]
        self.assertEqual((out["status"], row["status"], row["observed_display"]), ("incomplete", "unconfirmed", "1.50 X"))
        self.assertIsNone(row["display_after"])
        self.assertEqual(len(self.session.edits), 1)

    def test_blocked_probe_never_submits(self):
        self.session.blocked = True
        out = self.apply(dict(parameter_id=53, display="0.65 X"))
        self.assertEqual(out["status"], "refused")
        self.assertIn("transport_playing", out["parameters"][0]["reason"])
        self.assertFalse(self.session.edits)

    def test_wrong_unit_even_if_same_number_and_nearest_allowed(self):
        out = self.apply(dict(parameter_id=53, display="0.65 %", match="nearest"))
        self.assertEqual(out["status"], "refused")
        self.assertEqual(out["parameters"][0]["probe"], "used, restored")
        self.assertFalse(self.session.edits)

    def test_automation_accepts_absolute_options_and_never_probes(self):
        read = lambda pid, item: self.studio._option_values(self.session, PROJECT, PLUGIN, pid, [item])
        self.assertEqual(read(60, "X2"), {"X2": .5})
        self.session.params[60]["step_labels"] = ["Off", "1x", "2x"]
        self.assertEqual(read(60, "2 X"), {"2 X": 1.0})
        with self.assertRaisesRegex(ValueError, "absolute"):
            read(48, "2x")
        with self.assertRaisesRegex(ValueError, "current value"):
            read(53, "0.65 X")
        self.assertFalse(self.session.probes or self.session.edits)
