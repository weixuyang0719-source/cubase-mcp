"""Offline only. Guard the actual mailbox and replace Windows thread probes."""
import sys,asyncio,json,ctypes,unittest
from types import SimpleNamespace as NS
from unittest.mock import Mock,patch
from cubase_mcp.core import cooperation as co,batch_scope,mailbox
from cubase_mcp.adapters import mixdown_channels as stems
def fake(flags=0,capture=0,owner=0,ok=1):
 def get(thread,ref):
  assert thread.value==915
  info=ref._obj
  assert info.size==ctypes.sizeof(info)
  info.flags=flags;info.capture=capture;info.owner=owner
  return ok
 return patch.object(ctypes.windll.user32,'GetGUIThreadInfo',new=get)

class Menu(unittest.IsolatedAsyncioTestCase):
 async def test_native_modes(self):
  for flags,owner in [(4,0),(8,0),(16,0),(20,1),(0,1)]:
   with self.subTest(flags=flags),fake(flags,1,owner),patch("anyio.sleep")as wait,co.handoffs()as t,batch_scope.batch()as scope:
    scope.project=NS(id='P');scope.reads["stale"]=91
    co.observed(dict(timing={}),NS(thread=915))
    out=await t.before("plugin_parameters_set",{},True)
    self.assertTrue(co.paused(out))
    self.assertFalse(out["automatic_retry_allowed"])
    self.assertEqual(out["outcome"],"not_submitted")
    self.assertEqual(t.summary()["handed_back"],"manual_menu_active")
    self.assertFalse(scope.reads)
    self.assertEqual(scope.resume_project_id,"P")
    wait.assert_not_awaited()
    with fake():
     self.assertTrue(co.paused(await t.before("plugin_parameters_set",{},True)))
     self.assertIsNone(await t.before("cubase_status",{},False))

 async def test_flags_are_not_a_new_gate(self):
  for flag in [0,1,2,4,8,16]:
   with fake(flag,0,1),patch("anyio.sleep")as wait:
    t=co.Turn(ui_thread=915)
    self.assertIsNone(await t.before("plugin_parameters_set",{},True))
    self.assertEqual(t.summary(),{})
    wait.assert_not_awaited()
 async def test_failed_probe(self):
  with fake(16,1,1,0): self.assertFalse(co.captured(915))
  with patch.object(ctypes.windll.user32,'GetGUIThreadInfo',side_effect=OSError):self.assertFalse(co.captured(915))
  self.assertFalse(co.captured(0))
 async def test_no_stale_buffer(self):
  with fake(16,1): self.assertEqual(co.captured(915),'manual_menu_active')
  with fake(1,1): self.assertEqual(co.captured(915),'manual_capture_active')
  with fake(): self.assertFalse(co.captured(915))

 async def test_drag_becomes_menu(self):
  with patch.object(co,"captured",side_effect=["manual_capture_active","manual_menu_active"]),patch("anyio.sleep")as w:
   t=co.Turn(drag_thread=915)
   self.assertTrue(co.paused(await t.before("plugin_parameters_set",{},True)))
   self.assertEqual(t.summary()['handed_back'],'manual_menu_active')
   w.assert_awaited_once()
 async def test_pointer_tap_short(self):
  with patch.object(co,"captured",side_effect=["manual_capture_active",None]),patch("anyio.sleep")as w:
   t=co.Turn(ui_thread=915)
   self.assertIsNone(await t.before('plugin_parameters_set',{},True))
   self.assertEqual(t.summary()['handoffs'],1)
   self.assertFalse(t.busy)
   w.assert_not_awaited()
 async def test_generic_release_budget(self):
  class Tick:
   def __init__(self): self.t=0.
   def monotonic(self):return self.t
   async def sleep(self,v):self.t+=max(.023,v)
  tick=Tick()
  with fake(2,1),patch.object(co,"time",tick),patch("anyio.sleep",tick.sleep):
   t=co.Turn(ui_thread=915)
   self.assertTrue(co.paused(await t.before("mixer_edit",{},True)))
   self.assertEqual(t.summary()["handed_back"],"manual_capture_active")
   self.assertEqual(t.summary()["wait_ms"],138.)
 async def test_preexisting_takeover(self):
  with fake(4,1),patch("anyio.sleep")as w:
   t=co.Turn(drag_thread=915,takeover='active_project_changed',unknown=True)
   out=await t.before("plugin_parameters_set",{},True)
   self.assertEqual(out['collaboration']['reasons'],['active_project_changed','previous_write_unknown'])
   w.assert_not_awaited()
 async def test_no_tool_during_capture(self):
  with fake(16,1),patch("anyio.sleep")as w,co.handoffs()as t:
   co.observed(dict(timing={"gesture_active":True}),NS(thread=915))
   self.assertTrue(co.paused(await t.before("mixer_edit",{},True)))
   self.assertIsNone(await t.before("media_search",{},False))
   w.assert_not_awaited()
 async def test_stems(self):
  with fake(16,1),co.handoffs()as t:
   t.drag_thread=915
   render=Mock()
   out=stems.run([({"id":"s"},[])],{},render,None,dict(project_id="A"))
   render.assert_not_called()
   self.assertEqual(out["collaboration"]["reasons"],["manual_menu_active"])
   self.assertEqual(out['not_attempted'],['s'])
 async def test_direct(self):
  @co.direct_edit
  def op():
   co.observed(dict(timing={"gesture_active":True}),NS(thread=915))
   return {"status":"applied"}
  with fake(16,1),patch("time.sleep")as w:
   q=op()
   self.assertEqual(q["status"],"applied")
   self.assertTrue(q['collaboration']['pause'])
   self.assertEqual(q['collaboration']['capture'],'manual_menu_active')
   w.assert_not_called()


def setUpModule():
    guard = patch.object(mailbox.MailboxSession, "call", side_effect=AssertionError("No real mailbox"))
    guard.start()
    unittest.addModuleCleanup(guard.stop)

    import ctypes
    probe = patch.object(ctypes.windll.user32, "GetGUIThreadInfo", new=lambda *args: False)
    probe.start()
    unittest.addModuleCleanup(probe.stop)
