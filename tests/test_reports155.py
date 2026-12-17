"""Offline D155 regression cases. Uses real stdio tool validators and no live Cubase."""
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch

from cubase_mcp import facade, server
from cubase_mcp.core.batch import midi_receipt
from cubase_mcp.core.prewrite_refusals import PreWriteRefusal, refusal_for


class Report(unittest.TestCase):
    def test_ids_annotated_and_legacy(self):
        rows = [dict(id=str(i+1), velocity=78, channel=2, pitch=50, start={"project_tick":i*12}) for i in range(491)]
        rows[13]["warning"] = "quantized"
        res = dict(status="applied", part_id="P", added=rows, batches=[{"request_id":"123"}])
        short = midi_receipt(res, "ids")
        self.assertEqual(short["added_ids"], [r["id"] for r in rows])
        self.assertEqual(short["event_details"], [dict(index=13, event=rows[13])])
        self.assertEqual(short["batches"], res["batches"])
        self.assertNotIn("added_ids", midi_receipt(res, "summary"))
        self.assertEqual(short["added_count"],491)
        self.assertIs(res, midi_receipt(res, "full"))
        self.assertEqual(res["added"],rows)

    def test_uncertain_results_and_malformed_rows_never_trimmed(self):
        for patch_data in (dict(status="partial"),dict(status="incomplete"),dict(receipt_pending=True),
                           dict(result_unknown=True),dict(added=[None]),dict(added=[{},{}]),
                           dict(added=[{"id":"e"},{"id":"e"}]),dict(error="warning")):
            result={"status":"applied","added":[{"id":"x"}],**patch_data}
            self.assertIs(midi_receipt(result,"summary"),result)

    def test_cc_rounding(self):
        row = {"id":"e", "controller":64, "project_tick":42.0, "tick_delta":0.001}
        res = midi_receipt(dict(status="applied", added=[row]), "summary")
        self.assertEqual(res["event_details"][0]["event"], row)


class Contract(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.enterContext(patch.object(server, "_STUDIOS", []))
        self.studio=facade.CubaseStudio(None)
        self.addCleanup(self.studio.media.close)
        self.api=server.create_server(self.studio)
        self.res=dict(part_id="P",status="applied",added=[dict(id="ev",pitch=62,velocity=42)])
        self.add=self.enterContext(patch.object(self.studio,'midi_add_notes',return_value=self.res))
        self.args=dict(part="P",notes=[dict(pitch=62,velocity=42,start="1:1",duration="1/8")])

    async def call(self,name,**args):
        r=await self.api.call_tool(name,args)
        self.assertFalse(r.is_error, str(r.content)[:300])
        return r.structured_content

    async def test_full_and_short(self):
        for mode in (None,"ids","summary"):
            result=await self.call("midi_add_notes",**self.args,**({"receipt":mode} if mode else {}))
            self.assertEqual("added" in result, not mode)
            self.assertEqual("added_ids" in result,mode=="ids")
        self.assertEqual(self.add.call_count,3)

    async def test_outer_projection_keeps_full_references_and_fields(self):
        edit = self.enterContext(patch.object(self.studio,'midi_edit_notes', return_value=dict(status="applied")))
        for override in ("ids","full",None):
            step=dict(tool="midi_add_notes",id="A",args=dict(self.args))
            if override:step["args"]["receipt"]=override
            r=await self.call("cubase_batch",receipt="summary",steps=[
                step,dict(tool="midi_edit_notes",args=dict(part="${A.part_id}",edits=[
                    dict(id="${A.added.0.id}",velocity=49)])),
                dict(tool="midi_add_notes",args=self.args,fields=["added.0.velocity"])])
            self.assertEqual(r["status"],"completed",str(r)[:500])
            self.assertEqual(edit.call_args.args[0][0].id,"ev")
            self.assertEqual("added" in r["steps"][0]["result"],override=="full")
            self.assertEqual("added_ids" in r["steps"][0]["result"],override=="ids")
            self.assertEqual(r["steps"][2]["result"]["added.0.velocity"],42)
        self.assertEqual(self.add.call_count,6)

    async def test_for_each_cc(self):
        cc=self.enterContext(patch.object(self.studio,"midi_add_controls",return_value=dict(
            part_id="P", status="applied", added=[dict(id="c",controller=1,project_tick=0,value=64)])))
        result=await self.call("cubase_batch",receipt="ids",steps=[dict(tool="midi_add_controls",
            for_each=dict(part=["P","Q"]),args=dict(controls=[dict(position="1:1",controller=1,value=64)]))])
        self.assertEqual(result["status"],"completed",result)
        self.assertEqual(cc.call_count,2)
        self.assertEqual([r["result"]["added_ids"] for r in result["steps"][0]["items"]],[["c"],["c"]])

    async def test_bad_mode_before_dispatch(self):
        result=await self.call("cubase_batch",steps=[dict(tool="midi_add_notes",args=self.args),
            dict(tool="midi_add_notes",args=dict(self.args,receipt="unknown"))])
        self.assertTrue(result["nothing_ran"])
        self.add.assert_not_called()


class MixerAndColor(unittest.TestCase):
    def setUp(self):
        self.studio=facade.CubaseStudio(MagicMock())
        self.addCleanup(self.studio.media.close)
        self.proj=SimpleNamespace(id="project",wire="a")
        self.enterContext(patch.object(facade,'active_project',return_value=self.proj))
        self.enterContext(patch.object(facade,"checked",return_value={}))
        self.enterContext(patch.object(facade,'track_rows_wire',return_value="track"))
        self.enterContext(patch.object(self.studio,'_resolve_track_id',side_effect=lambda p,r,t:p.id+"."+t))

    def test_pan_read(self):
        channels=[dict(id="a",name="A",pan_normalized=0),dict(id="b",name="B",pan_normalized=None)]
        self.enterContext(patch.object(facade,'read_mixer_state',return_value=dict(channels=channels)))
        self.enterContext(patch.object(facade,'mixer_raw_of',return_value={}))
        self.enterContext(patch('cubase_mcp.core.mixer_temporary.observe'))
        self.assertEqual(self.studio.mixer_read(fields=["pan"])["channels"],
            [dict(id="a",name="A",pan=0),dict(id="b",name="B",pan=None)])
        self.assertEqual(self.studio.mixer_read(fields=["pan","pan_normalized"])["channels"][1],
            dict(id="b",name="B",pan=None,pan_normalized=None))
        self.assertNotIn("pan",self.studio.mixer_read()["channels"][0])
        with self.assertRaisesRegex(ValueError,"pan_normalized"):
            self.studio.mixer_read(fields=["pants"])

    def test_pan_write(self):
        self.assertEqual(facade.AgentMixerEditInput(channel="p",pan_normalized=0.4).pan,0.4)
        with self.assertRaises(ValueError):
            facade.AgentMixerEditInput(channel="p",pan=.45,pan_normalized=.5)

    def test_palette_only_read_on_refused_index(self):
        palette = self.enterContext(patch.object(facade,"read_track_color_palette",return_value=dict(choice_count=16)))
        write = self.enterContext(patch.object(facade,"set_track_color",return_value=dict(status="applied")))
        self.studio.track_organize("set_color",track="ab",palette_index=12)
        palette.assert_not_called()
        write.side_effect=PreWriteRefusal("set_project_track_color","track_color_palette_index_out_of_range","",1,{})
        with self.assertRaisesRegex(PreWriteRefusal,"0..15"):
            self.studio.track_organize("set_color",track="ab",palette_index=19)
        self.assertEqual(palette.call_count,1)
        self.assertEqual(write.call_count,2)

    def test_prewrite_status_uses_native_evidence(self):
        error="track_color_target_class_unverified"
        op="set_project_track_color"
        msg=dict(error=error,ok=False,submitted=False,submit_count=0)
        self.assertIn("track type",refusal_for(op,msg)[1])
        self.assertIsNone(refusal_for(op,dict(msg,receipt_id=17)))
        self.assertIsNone(refusal_for(op,dict(msg,submitted=True,submit_count=1)))
        self.assertIn("older bridge",refusal_for(op,dict(msg,error="qualified_attached_track_and_existing_palette_choice_required"))[1])

    def test_read_color_rejects_misattribution(self):
        self.studio.mailbox.session.return_value.__enter__.return_value.call.return_value=dict(
            track_ref="ab",two_reads_stable=True,index_available=True,palette_index=7,ok=True)
        rr=self.studio.track_organize("read_color",tracks=["ab","cd"])
        self.assertEqual(rr["status"],"incomplete")
        self.assertEqual(rr["results"][0]["palette_index"],7)
        self.assertNotIn("palette_index",rr["results"][1])
