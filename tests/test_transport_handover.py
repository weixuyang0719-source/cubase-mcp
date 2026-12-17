import sys
import unittest,asyncio
from types import SimpleNamespace as NS
from unittest.mock import Mock,patch
from cubase_mcp.core import batch,cooperation as co,batch_scope,host,mailbox
from cubase_mcp.adapters import transport_ops as tr

class Handover(unittest.IsolatedAsyncioTestCase):
 async def test_record_start(self):
  with co.handoffs() as t:
   mailbox._note_transport(dict(recording=False))
   await t.before("midi_add_controls",{},True)
   mailbox._note_transport(dict(recording=True))
   self.assertTrue(t.busy)
   for tool,args in [('transport_control',{'action':'stop'}), ('audio_export_render',{'action':'mixdown_cancel'}), ('synth_patch',{'jobs':{'action':'apply','track':'A'}}),('mixer_edit',{})]:
    self.assertTrue(co.paused(await t.before(tool,args,True)))
   self.assertIsNone(await t.before("transport_read",{},False))
   self.assertIsNone(await t.before("synth_patch",{"jobs":{"action":"plan","plugin":"Hive"}},True))
   self.assertEqual(t.summary()['handed_back'],'recording_started_during_batch')
  self.assertIsNone(co.current())
 async def test_record_present(self):
  with co.handoffs() as t:
   mailbox._note_transport(dict(recording=True))
   self.assertIsNone(await t.before("midi_add_controls",{},True))
   self.assertIsNone(await t.before("transport_control",{"action":"stop"},True))
 async def test_action_vs_external(self):
  with co.handoffs() as t:
   await t.before('transport_read',{},False)
   t.finish('transport_read',{},dict(playing=False,recording=False))
   await t.before("transport_control",{"action":"play"},True)
   t.finish('transport_control',{},dict(playing=True,recording=False))
   self.assertFalse(t.busy)
   await t.before('transport_read',{},False)
   t.finish('transport_read',{},dict(playing=False,recording=False))
   self.assertTrue(co.paused(await t.before('transport_control',{"action":"play"},True)))
 async def test_scoped_stop(self):
  s=Mock()
  s.call.return_value=dict(ok=False,submitted=False,error='transport_precondition_changed',id=88)
  with co.handoffs() as t:
   t.transport_seen(dict(playing=True,recording=False))
   await t.before("transport_control",{"action":"stop"},True)
   with self.assertRaises(mailbox.BridgeError):
    tr.scoped_playback(s,NS(wire='scope'),'stop',None)
   self.assertEqual(s.call.call_count,1)
   self.assertIn(':stop_for_move:',s.call.call_args.args[0])
   self.assertEqual(t.takeover,'transport_precondition_changed')
   self.assertTrue(co.paused(await t.before('transport_control',{"action":"play"},True)))
 async def test_stop_direct(self):
  s=Mock()
  s.call.return_value=dict(ok=False,submitted=False,error='stop',id=89)
  with self.assertRaises(mailbox.BridgeError):
   tr.scoped_playback(s,NS(wire="scope"),'stop',None)
  self.assertIn(":stop:",s.call.call_args.args[0])
 async def test_drag_between_replies(self):
  with co.handoffs() as t,batch_scope.batch() as scope,patch.object(co,'captured',return_value=True) as probe,patch("anyio.sleep") as wait:
   scope.project=NS(id='A')
   co.observed(dict(timing={}),NS(thread=915))
   self.assertTrue(co.paused(await t.before("part_create",{},True)))
   self.assertEqual(scope.resume_project_id,'A')
   self.assertEqual(wait.await_count,8)
   self.assertEqual(probe.call_args.args,(915,))
   probe.return_value=False
   self.assertTrue(co.paused(await t.before("mixer_edit",{},True)))
   self.assertIsNone(await t.before('cubase_status',{},False))
 async def test_quick_drag(self):
  with co.handoffs() as t,batch_scope.batch() as scope,patch.object(co,'captured',side_effect=[True,False]):
   co.observed(dict(timing={}),NS(thread=9))
   scope.reads["stale"]=123
   self.assertIsNone(await t.before("part_create",{},True))
   self.assertEqual(scope.reads,{})
   self.assertFalse(t.busy)
 async def test_project_changed(self):
  with co.handoffs() as t,batch_scope.batch() as s:
   s.resume_project_id='A'
   with self.assertRaises(mailbox.BridgeError):
    host._bound_project(NS(),NS(id='B'))
   self.assertTrue(co.paused(await t.before("transport_control",{"action":"stop"},True)))
   self.assertTrue(co.paused(await t.before("project_save",{},True)))
 async def test_dont_replay_unknown_each(self):
  with co.handoffs() as t:
   sent=[]
   async def dispatch(name,args):
    pause=await t.before(name,args,True)
    if pause:return pause
    sent.append(args["i"])
    r=dict(status="applied",request_id=len(sent))
    if args["i"]==6:r.update(status='incomplete',result_unknown=True,error='test')
    t.finish(name,args,r)
    return r
   step=batch.BatchStep(tool="mixer_edit",for_each={'i':list(range(20))})
   out=await batch.run([step,batch.BatchStep(tool="transport_control",args={"action":"stop"},always=True)],call=dispatch,validate=lambda n,a,_:(n,a))
   c=out['continuation']
   self.assertEqual(sent,list(range(7)))
   self.assertEqual(c["inspect"],[dict(step=0,item=6,reason='unknown',request_id='7')])
   self.assertEqual(c["completed"],[dict(step=0,items=list(range(6)))])
   self.assertEqual(c["not_sent"][0]['first_item'],7)
   self.assertEqual(c["not_sent"][0]['count'],13)
   self.assertEqual(c["not_sent"][1]["step"],1)
   self.assertFalse(c['automatic_replay'])
   self.assertEqual(t.summary()['unresolved_request_id'],'7')
 async def test_20_steps_bad_and_timeout(self):
  with co.handoffs() as t:
   sent=[]
   async def dispatch(name,args):
    if hold:=await t.before(name,args,True):return hold
    i=args["i"];sent.append(i)
    if i==2:r=dict(status="refused",error="target")
    elif i==10:r=dict(status="timeout",outcome="unknown",request_id=4001,error="timeout")
    else:r=dict(status="applied",request_id=i)
    t.finish(name,args,r);return r
   steps=[batch.BatchStep(tool='mixer_edit',args={'i':i})for i in range(20)]
   out=await batch.run(steps,call=dispatch,validate=lambda n,a,_:(n,a))
   c=out['continuation']
   self.assertEqual(sent,list(range(11)))
   self.assertEqual(len(c["completed"]),9)
   self.assertEqual([x["step"] for x in c["not_sent"]],list(range(11,20)))
   self.assertEqual(c["inspect"][1]['request_id'],'4001')
   self.assertTrue(out["result_unknown"])
 async def test_no_resume_on_unknown_move(self):
  p=NS(wire='a',id='A')
  with patch.object(tr,'scoped_playback',return_value=({"status":"applied","recording":False,"playing":False,"position_seconds":9.},None)) as stop:
   s=Mock()
   s.call.side_effect=mailbox.BridgeError("timeout",outcome="unknown",request_id=105)
   orig=dict(status='refused',error="transport_not_stopped")
   out=tr.playback_move_fallback(s,p,'set_position',orig,dict(seconds=25.),None)
   self.assertTrue(out["result_unknown"])
   self.assertFalse(out["stopped_to_move_and_resumed_playback"])
   self.assertEqual(stop.call_count,1)
   self.assertEqual(s.call.call_count,1)


def setUpModule():
    guard = patch.object(mailbox.MailboxSession, "call", side_effect=AssertionError("No real mailbox"))
    guard.start()
    unittest.addModuleCleanup(guard.stop)

    import ctypes
    probe = patch.object(ctypes.windll.user32, "GetGUIThreadInfo", new=lambda *args: False)
    probe.start()
    unittest.addModuleCleanup(probe.stop)
