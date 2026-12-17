"""No DAW. Exercise actual D152 modules, simulated raw bridge packets and mixer snapshots only."""
import unittest,sys,hashlib,json
from contextlib import nullcontext,ExitStack
from unittest.mock import patch
from cubase_mcp.core import mailbox,plugins,instruments,transaction,host,batch_scope
from cubase_mcp.adapters import removal_reads as reads,plugin_ops
from cubase_mcp import facade
from cubase_mcp.core.media import LocalMedia
MISSING=object()
def slot(i):return f"ab-{i}"
def row(i,empty=False):
 return dict(kind='Synth',instrument_key='effectType',key_resolved=True,
             parameter_class_is_the_selection_class=True,selection_service_available=True,
             current_raw_finite=True,current_raw=0 if empty else 1,
             current_uid=('0'if empty else 'A')*32,slot_is_empty=empty,
             selection_result=0,current_display_whole=True,current_display='SynthX',
             track_id=slot(i),serial=i)
class Endpoint:
 def __init__(self,values,*,old=False,no_fallback=False,costs=None,raw=None,bad=(),empty=(),batch_fault=False):
  self.v=values
  self.costs=costs if costs is not None else [5000]*len(values)
  self.raw=raw if raw is not None else [1]*len(values)
  self.capabilities=frozenset(([]if old else ['read_batch'])+([]if no_fallback else ['set_channel_parameter']))
  self.p=host.Project(12345,67890,'abc',capabilities=self.capabilities)
  self.count=len(values);self.nums=range(1,self.count+1)
  self.bad=bad;self.empty=empty
  self.batch_fault=batch_fault
  self.commands=[];self.gains=[];self.windows=[];self.pages=[]
  self.mix=dict(complete=True,total_channels=self.count,channels=[dict(role='Synth',name=f'Strings{i}',id=self.cid(i))for i in self.nums])
 def cid(self,i):return self.p.id+'.'+slot(i)
 def session(self):return nullcontext(self)
 def frame(self,i):
  self.pages.append(i)
  c=dict(pid=self.p.pid,project_root_token=self.p.root,track_id=slot(i),section="Instrument",slot=0,child=0,
         node_identity_token='a'+str(i),controller_identity_token='b'+str(i),
         controller_source="formal_Instrument_receiver_standard_IEditController")
  if i in self.bad:c['track_id']='cd-99'
  f=dict(ok=True,context=c,read_only_project=True,metadata_only=True,controlled_page_state_unchanged=True,
         project_root_unchanged=True,section="Instrument",slot=0,child=0)
  if self.v[i-1] is not MISSING:f['instrument_slot_power_on']=self.v[i-1]
  if self.costs[i-1] is not MISSING:f['main_thread_us']=self.costs[i-1]
  return f
 def index(self,w):
  i=int(w.split(':')[1].split('-')[1])
  assert w==plugins._page_wire(slot(i),0,0,1,'Instrument')
  return i
 def call(self,w,**kw):
  assert not kw.get('writes')
  self.commands.append(w)
  if w.startswith('inspect_instrument_load'):
   ids=self.nums if ':'not in w else [int(w.split(':')[1])]
   return dict(ok=True,pid=self.p.pid,thread=self.p.thread,read_only=True,commands_executed=False,
               slot_index=None,report_cap=None,channels=[row(i,i in self.empty) for i in ids],
               channels_reported=len(ids),channels_total=self.count)
  if w.startswith('read_batch:items='):
   assert 'read_batch'in self.capabilities
   ids=[self.index(bytes.fromhex(v).decode())for v in w.split('=')[1].split(',')]
   self.windows.append(ids)
   return dict(ok=True,read_batch=True,read_only=True,count=len(ids),run=len(ids),
               items=[self.frame(i) for i in ids],items_us=[self.costs[i-1]for i in ids],
               active_root='abcd' if self.batch_fault else self.p.root)
  if w.startswith("inspect_mixer_automation_parameter_bindings:"):
   i=self.index(w);self.windows.append([i]);return self.frame(i)
  if w.startswith('set_channel_parameter:'):
   assert 'set_channel_parameter'in self.capabilities
   i=int(w.split('|')[0].split('-')[1])
   assert w==f"set_channel_parameter:{slot(i)}|g:0:Slot:on"
   self.gains.append(i)
   if self.raw[i-1]=='error':raise mailbox.BridgeError('inaccessible')
   return dict(ok=True,read_only=True,raw=self.raw[i-1])
  raise AssertionError(w)
 def inv(self,channel=None):
  studio=facade.CubaseStudio(self, LocalMedia([]))
  with patch.object(facade,'active_project',return_value=self.p),patch.object(studio,'_slot_channel_state',return_value=self.mix):
   return studio.plugins_read_slots(kind='instruments',channel=channel)['instruments']
 def direct(self,**kw):
  return instruments.read_instrument_slots(self,self.p,initial_mixer=self.mix,mixer_reader=lambda *a:self.mix,**kw)
class Instrument(unittest.TestCase):
 def test_true_false_no_fallback(self):
  q=Endpoint([True,False,True,False],raw=[0,1,0,1])
  r=q.inv()
  self.assertTrue(r['complete'])
  self.assertEqual(q.gains,[])
  self.assertEqual([s['slot_power_on']for s in r['slots']],q.v)
  self.assertIn("['Strings2', 'Strings4']",r['power_note'])
  self.assertEqual([s['plugin_id'] for s in r['slots']],[f'{q.cid(i)}.instrument.0.a{i}.b{i}'for i in q.nums])
 def test_default_excludes_optional_field(self):
  q=Endpoint([True,False])
  self.assertFalse(any('slot_power_on'in s for s in q.direct()['slots']))
  self.assertEqual(q.gains,[])
 def test_exact_booleans_only(self):
  q=Endpoint([1,0,1.,'true',{},[],False,True,None,MISSING])
  r=q.direct(include_power=True)
  self.assertEqual([i for i,s in enumerate(r['slots']) if 'slot_power_on'in s],[6,7])
  self.assertIs(r['slots'][6]['slot_power_on'],False)
  self.assertIs(r['slots'][7]['slot_power_on'],True)
 def test_bad_values_mixed_with_boolean(self):
  q=Endpoint([MISSING,0,'false',True,1,None,{},False],raw=[0,1,1,0,0,'error',None,1])
  r=q.inv()
  self.assertEqual(q.gains,[1,2,3,5,6,7])
  self.assertEqual([s['slot_power_on']for s in r['slots']],[False,True,True,True,False,None,None,False])
  self.assertIn("['Strings1', 'Strings5', 'Strings8']",r['power_note'])
 def test_manual_bad_row_recovers(self):
  q=Endpoint([False]*4,raw=[1,0,1,0])
  d=q.direct(include_power=True)
  for v,s in zip(['off',0,False,True],d['slots']):s['slot_power_on']=v
  facade.CubaseStudio._annotate_instrument_power(q,q.p,d)
  self.assertEqual(q.gains,[1,2])
  self.assertEqual([s['slot_power_on']for s in d['slots']],[True,False,False,True])
 def test_legacy(self):
  for old in (False,True):
   q=Endpoint([MISSING]*5,old=old,raw=[0,1,1,0,1])
   r=q.inv()
   self.assertEqual(q.gains,list(q.nums))
   self.assertEqual([s['slot_power_on']for s in r['slots']],[False,True,True,False,True])
   if old:self.assertEqual([len(g)for g in q.windows],[1]*5)
 def test_single(self):
  q=Endpoint([False,True])
  r=q.inv(q.cid(1))
  self.assertEqual(q.pages,[1])
  self.assertEqual(q.gains,[])
  self.assertIs(r['slots'][0]['slot_power_on'],False)
 def test_no_power_support(self):
  q=Endpoint([MISSING,'True'],old=True,no_fallback=True)
  r=q.inv()
  self.assertEqual(q.gains,[])
  self.assertEqual([s['slot_power_on']for s in r['slots']],[None,None])
  self.assertNotIn('power_note',r)
 def test_bad_page_does_not_supply_power(self):
  q=Endpoint([False,False],bad=[2],raw=[1,1])
  r=q.inv()
  self.assertEqual(q.gains,[2])
  self.assertIn('parameter_read_error',r['slots'][1])
  self.assertNotIn('plugin_id',r['slots'][1])
  self.assertIs(r['slots'][1]['slot_power_on'],True)
 def test_empty_not_powered(self):
  q=Endpoint([False,False],empty=[2])
  r=q.inv()
  self.assertEqual(q.pages,[1])
  self.assertNotIn('slot_power_on',r['slots'][1])
  self.assertEqual(q.gains,[])
 def test_slow_first_then_rapid(self):
  q=Endpoint([True]*10,costs=[120_000]+[6000]*9)
  r=q.inv()
  self.assertEqual(q.windows,[[1],[2],[3,4,5,6],[7,8,9,10]])
  self.assertEqual(q.pages,list(q.nums))
  self.assertEqual(len(r['slots']),10)
 def test_slow_later_shrinks(self):
  q=Endpoint([False]*9,costs=[5000]+[55000]*4+[6000]*4)
  q.inv()
  self.assertEqual(q.windows,[[1],[2,3,4,5],[6],[7,8,9]])
  self.assertEqual(q.pages,list(q.nums))
 def test_total_window_count(self):
  for cost in (5000,19000,40000):
   q=Endpoint([True]*25,costs=[cost]*25)
   q.inv()
   self.assertEqual(len(q.windows),7 if cost==5000 else 25)
   self.assertEqual(q.pages,list(q.nums))
 def test_bad_times_do_not_widen(self):
  for cost in (True,False,-1,0,'5000',1.,None,MISSING):
   q=Endpoint([True]*7,costs=[cost]+[5000]*6)
   q.inv()
   self.assertEqual(q.windows,[[1],[2],[3,4,5,6],[7]])
 def test_old_windows_unaffected(self):
  q=Endpoint([True]*6)
  ws=lambda i:[plugins._page_wire(slot(i),0,0,1,'Instrument')]
  for view,chunk in reads.windows(q,q.p,list(q.nums),ws):
   for i in chunk:view.call(ws(i)[0])
  self.assertEqual(q.windows,[[1,2],[3,4,5,6]])
 def test_wrong_root(self):
  q=Endpoint([True]*4,batch_fault=True)
  with self.assertRaises(mailbox.BridgeError):q.inv()
  self.assertEqual(q.gains,[])
 def test_no_power_cache(self):
  q=Endpoint([False,True])
  with batch_scope.batch():
   r=q.inv()
   q.v=[True,False]
   s=q.inv()
  self.assertEqual([i['slot_power_on']for i in r['slots']],[False,True])
  self.assertEqual([i['slot_power_on']for i in s['slots']],[True,False])
  self.assertEqual(q.pages,[1,2,1,2])

def setUpModule():
    guard = patch.object(mailbox.MailboxSession, "call", side_effect=AssertionError("No real mailbox"))
    guard.start()
    unittest.addModuleCleanup(guard.stop)

    reads = patch.object(transaction, "READ_BATCH", True)
    reads.start()
    unittest.addModuleCleanup(reads.stop)
