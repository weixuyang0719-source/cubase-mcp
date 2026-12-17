"""Trackless Init contracts. No plug-in, live mailbox or shared user state required."""

from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from cubase_mcp import synth_patch as patcher, synth_init as init, synth_panel as panel
from cubase_mcp import (
    synth_audition as hearing,
    synth_guide as guide,
    synth_desk as desk,
)
from cubase_mcp.synth_codec import FAMILIES, NEXUS, SPIRE, VITAL, wrap, sha


def opaque(name=b"A", cid=NEXUS):
    return wrap(b"VST3\x01\0\0\0" + cid.encode("ascii"), {b"Comp": name})


class Forbidden:
    def __getattr__(self, k):
        raise AssertionError("unexpected access to Cubase: " + k)


class TestFresh(unittest.TestCase):
    def setUp(self):
        self.a = opaque()
        self.b = opaque(b"B")
        self.home = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(patch.object(desk, "_home", return_value=self.home))
        self.make = self.enterContext(
            patch.object(desk, "_template_capture", return_value=self.observed(self.a))
        )
        self.enterContext(
            patch.object(patcher.synth_bank, "builtin", return_value=None)
        )

    @staticmethod
    def observed(snapshot):
        cid=init.split(snapshot)[0]
        return snapshot, {"module":dict(name=FAMILIES[cid],version="sim",class_id=cid)}

    def test_real_path_wins_over_plugin_hint(self):
        # Standalone file and named editor paths keep their meaning.
        self.assertFalse(init.token("./init"))
        self.assertFalse(init.token("init.vstpreset"))
        for arg in ["rack_from","source","rack_bank","editor_session","plugin_id"]:
            self.assertFalse(init.requested({"plugin":"Serum 2",arg:"test"},None,"inspect"))

    def test_no_implicit_reset_or_mixed_target(self):
        for kw in (dict(track="@selected"),dict(track=[]),dict(plugin_id="P"),dict(wire={}),
                   dict(track="A",action="init"),dict(action="apply"),dict(action="snapshot")):
            v=self.invoke(plugin="Nexus",source="INIT",**kw)
            self.assertEqual(v["status"],"incomplete")
        self.make.assert_not_called()

    def test_explicit_parameter_edits(self):
        with patch.object(panel,"operate",return_value=dict(status="saved",output="other.vstpreset")) as op:
            for act in ("edit","init","params"):
                job=dict(plugin="NEXUS 5",action=act,parameters=[dict(parameter_id=39,normalized=.42)])
                r=self.invoke(**job)
                self.assertEqual(r["status"],"saved",r)
                self.assertEqual(op.call_args.args[0],self.a)
                self.assertEqual(op.call_args.args[1]["parameters"],job["parameters"])
                self.assertEqual(r["init_module"]["version"],"sim")
                self.assertFalse(r["cubase_changed"])

    def test_compares_against_fresh_plugin(self):
        p=self.home/"previous.vstpreset"
        p.write_bytes(self.b)
        r=self.invoke(action="compare",source=str(p),against="init")
        self.assertEqual(r["status"],"ok",r)
        self.assertEqual(r["other_sha256"],sha(self.a))
        self.make.assert_called_once_with(NEXUS,None)

    def test_source_revision_mismatch_never_writes(self):
        r=self.invoke(action="init",plugin="Nexus",revision="stale")
        self.assertEqual(r["status"],"incomplete")
        self.assertIn("revision",r["error"])
        self.assertEqual(list(self.home.iterdir()),[])

    def test_mismatched_module_evidence(self):
        self.make.return_value=(self.a,{"module":dict(class_id=VITAL)})
        r=self.invoke(plugin="Nexus",action="init")
        self.assertEqual(r["status"],"incomplete")
        self.assertEqual(list(self.home.iterdir()),[])

    def test_missing_helper_is_specific_and_not_replayed(self):
        self.make.side_effect=ValueError("Missing Patch Desk helper")
        r=self.invoke(plugin="Serum 2",action="init")
        self.assertIn("Serum 2",r["error"])
        self.assertIn("source=",r["error"])
        self.assertEqual(self.make.call_count,1)

    def test_same_init_and_fresh_jobs(self):
        a=self.invoke(action="init",plugin="Nexus")
        b=self.invoke(action="init",plugin="Nexus")
        self.assertNotEqual(a["output"],b["output"])
        self.assertEqual(self.make.call_count,2)
        self.assertEqual(sorted(p.name for p in (self.home/"presets").iterdir()),sorted(Path(r["output"]).name for r in (a,b)))

    def test_offline_batch_and_live_boundary(self):
        from cubase_mcp.core.cooperation import _offline_synth
        for action in ("init","edit","inspect","export","compare","audition","params","plan","reload_check"):
            job=dict(plugin="Vital",action=action)
            self.assertTrue(_offline_synth({"jobs":job}))
            for field in ("track","part","scope","editor_session","wire"):
                self.assertFalse(_offline_synth({"jobs":[job,dict(job,**{field:"A"})]}))

    def invoke(self, **job):
        return patcher.run(Forbidden(), job)["results"][0]

    def test_family_and_guide(self):
        for cid, name in FAMILIES.items():
            for value in (cid.lower(), name.upper(), name.replace(" ", "")):
                self.assertEqual(init.family(value), cid)
                recipes = guide.guide(value)["workflow"]["init"]
                self.assertEqual(recipes["inspect"]["plugin"], name)
                for k in ("inspect", "edit", "audition"):
                    self.assertEqual(recipes[k]["source"], "init")
                    self.assertNotIn("track", recipes[k])
        self.assertEqual(init.family("Nexus 5"), NEXUS)
        self.make.assert_not_called()

    def test_inspect_no_output(self):
        for kw in ({}, {"source": "Init"}):
            r = self.invoke(action="inspect", plugin="Nexus", fields=[], **kw)
            self.assertEqual(r["status"], "ok")
            self.assertEqual(r["source_kind"], "plugin_init")
            self.assertFalse(r["cubase_changed"])
            self.assertFalse(r["attempted"])
            self.assertEqual(r["revision"], sha(self.a))
        self.assertEqual(list(self.home.iterdir()), [])
        self.assertEqual(self.make.call_count, 2)

    def test_init_serializes_exact_state(self):
        r = self.invoke(action="init", plugin=NEXUS)
        self.assertEqual(r["status"], "saved")
        self.assertEqual(Path(r["output"]).read_bytes(), self.a)
        self.assertEqual(r["file_sha256"], sha(self.a))

    def test_output_not_overwritten(self):
        dest = self.home / "exists.vstpreset"
        dest.write_bytes(self.b)
        self.assertEqual(
            self.invoke(action="init", plugin=NEXUS, output=str(dest))["status"],
            "incomplete",
        )
        self.assertEqual(dest.read_bytes(), self.b)

    def test_no_daw_on_conflicts(self):
        for j in [
            dict(action="init", track="@selected"),
            dict(source="init", action="apply", track="A"),
            dict(source="init", action="restore", track="X"),
            dict(source="init", track="A"),
            dict(action="init", source="my.vstpreset"),
            dict(source="init", rack_from="Iris"),
            dict(source="init", editor_session="x"),
        ]:
            self.assertEqual(self.invoke(plugin="Nexus", **j)["status"], "incomplete")
        self.make.assert_not_called()

    def test_existing_targets_unchanged(self):
        p = self.home / "B.vstpreset"
        p.write_bytes(self.b)
        r = self.invoke(action="inspect", plugin="Nexus", source=str(p), fields=[])
        self.assertEqual(r["revision"], sha(self.b))
        self.assertNotIn("source_kind", r)
        self.assertFalse(init.requested(dict(plugin="Vital"), "T", "inspect"))
        self.assertFalse(
            init.requested(dict(plugin="Vital", editor_session="x"), None, "inspect")
        )
        self.assertFalse(
            init.requested(dict(plugin="Nexus", rack_from="Iris"), None, "inspect")
        )
        self.make.assert_not_called()

    def test_missing_or_wrong_class(self):
        for j in (dict(source="init"), dict(plugin="wrong"), dict(plugin="Vital")):
            self.assertEqual(
                self.invoke(action="inspect", fields=[], **j)["status"], "incomplete"
            )
        self.make.assert_called_once_with(VITAL, None)

    def test_fileless_and_explicit_save(self):
        with patch.object(patcher.nexus_edit, "run", return_value=(self.b, {})):
            r = self.invoke(
                action="edit",
                plugin=NEXUS,
                edits=[{"op": "arp", "layer": 1}],
                fields=[],
            )
            self.assertEqual(Path(r["output"]).read_bytes(), self.b)
            self.assertEqual(r["output_revision"], sha(self.b))

    def test_read_only_guide_and_capabilities(self):
        for action in ("guide", "capabilities"):
            self.assertEqual(self.invoke(action=action, plugin="Vital")["status"], "ok")
        self.make.assert_not_called()

    def test_preserve_top_init_for_variants(self):
        for head in [
            {"source": "A.vstpreset"},
            {"plugin": "Vital"},
            "A.vstpreset",
            {"rack_from": "Hybrid"},
        ]:
            j = dict(plugin="Serum 2", variants=[head, {}], against="original")
            q, source = patcher._rack_input(j, {}, None, "audition")
            self.assertEqual(q["plugin"], "Serum 2")
            self.assertEqual(q["source"], "init")
            self.assertIsNone(source)
        self.make.assert_not_called()

    def test_against_original_vs_existing(self):
        p = self.home / "B.vstpreset"
        p.write_bytes(self.b)
        q = dict(
            plugin="Nexus",
            source="init",
            variants=[str(p), {}, dict(source="init")],
            against="original",
        )
        rows = list(hearing._inputs(self.a, q, None, Forbidden()))
        self.assertEqual([r[0] for r in rows], [self.a, self.b, self.a, self.a])
        self.make.assert_not_called()

    def test_first_variant_supplies_init_once(self):
        for head in (dict(plugin="Nexus"), dict(plugin=NEXUS, source="init")):
            q, src = patcher._rack_input(
                dict(variants=[head, {}]), {}, None, "audition"
            )
            self.assertEqual(q["source"], "init")
            self.assertIsNone(src)
            self.assertEqual(
                [x[0] for x in hearing._inputs(self.a, q, None, Forbidden())],
                [self.a, self.a],
            )
        self.make.assert_not_called()

    def test_mixed_plugins_keep_separate_banks(self):
        other = opaque(b"C", SPIRE)
        self.make.return_value = self.observed(other)
        j = dict(
            rack_bank="@nexus",
            rack_from="Three Lines",
            variants=[dict(plugin="Spire", edits=[{}])],
        )
        with (
            patch.object(patcher.synth_bank, "Rack"),
            patch.object(patcher, "draft", return_value=(other, {})) as modify,
        ):
            list(hearing._inputs(self.a, j, None, Forbidden()))
            self.assertIsNone(modify.call_args.args[3])
        self.make.assert_called_once_with(SPIRE, None)

    def test_parameter_batch_keeps_ids(self):
        fake = dict(index=0, parameter_id=39, normalized=0.1, title="Macro 4")
        q = dict(parameters=[dict(parameter_id=39, normalized=0.1)], convert=True)
        with patch.object(
            panel,
            "_call",
            return_value=([fake], [dict(id=39, status="queried")], None, {}),
        ):
            reply = panel.operate(self.a, q, None)
            self.assertEqual(reply["parameters"][0]["title"], "Macro 4")
            self.assertEqual(reply["parameters"][0]["parameter_id"], 39)

    def test_controller_mismatch_cannot_generate_audio(self):
        with patch.object(panel, "_call", return_value=([], [dict(id=40)], self.b, {})):
            with self.assertRaisesRegex(ValueError, "requested control"):
                panel.audition_patch(
                    self.a, [dict(parameter_id=39, normalized=0.3)], None
                )

    def test_controller_failure_no_output(self):
        with patch.object(
            panel,
            "_call",
            return_value=([], [dict(id=39, status="rejected")], None, {}),
        ):
            with self.assertRaisesRegex(ValueError, "39"):
                panel.audition_patch(
                    self.a, [dict(parameter_id=39, normalized=0.3)], None
                )
        self.assertEqual(list(self.home.iterdir()), [])

    def test_batch_never_drops_a_job(self):
        q = [
            dict(action="init", plugin=NEXUS),
            dict(action="init", plugin=""),
            dict(plugin=NEXUS, fields=[]),
        ]
        reply = patcher.run(Forbidden(), q)
        self.assertEqual(
            [r["status"] for r in reply["results"]], ["saved", "incomplete", "ok"]
        )
        self.assertFalse(reply["automatic_retry_allowed"])


if __name__ == "__main__":
    unittest.main()
