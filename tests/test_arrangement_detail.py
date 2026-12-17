"""Deterministic fake native replies. Never connect to Cubase or the live mailbox."""
import sys,hashlib,time,json,statistics,copy
from pathlib import Path
from contextlib import nullcontext
from collections import Counter
from types import SimpleNamespace
from unittest.mock import patch
import unittest
from cubase_mcp.core import mailbox
from cubase_mcp import facade as f
from cubase_mcp.core import arrangement as ar, host, batch_scope as bs, music
from cubase_mcp.core.repeat import Follow
from cubase_mcp.musical_notation import TempoMap,TempoNode
from cubase_mcp.adapters import audio_event_ops as au
caps={'read_batch','inspect_project_history_tops','audio_geometry_page_v1','audio_geometry_detail_v1','track_row_views_v1',au._PROPS_INSPECT,au._FADES_INSPECT}
pr=host.Project(201,99,'ab8',capabilities=frozenset(caps))
prefix=pr.id+'.'
header=dict(ok=True,pid=pr.pid,thread=pr.thread,id=1,build_id=pr.build_id)
grid={**header,'ppq':480,'time_signature':dict(crosscheck=dict(matches=True,host_constant=1920),events_complete=True,event_position_native_qualified=True,events=[dict(position_bar_index=0,position_native=0,numerator=4,denominator=4)]),'fast_path_bpm':120,'fast_path_mode':True}
sg=music.ScoreGrid.from_native(grid)
tempo=TempoMap.from_native_nodes(grid)
def obj(n):return format(n,'x')
def child(i,md=False):
    kind,typ,id,par,path=('midi_part','MMidiPartEvent',obj(0xf000+i),'cb',[1,i])if md else ('audio_event','MAudioEvent',obj(0x1000+i),'ca',[0,i])
    return dict(event_ref=id,parent_event_ref=par,formal_track_compatible=False,event_path=path,name=('M' if md else 'A')+str(i),typed_content_identity=dict(kind=kind,generic_event_id=id,parent_event_ref=par),native_concrete_class=typ,native_concrete_class_verified=True)
tracks=[dict(event_ref='ca',event_path=[0],name='Kick',formal_track_compatible=True),dict(event_ref='cb',event_path=[1],name='Swell',formal_track_compatible=True)]
nodes=[*tracks,*[child(i)for i in range(1200)],*[child(i,True)for i in range(129)]]
ctx=dict(descriptor_available=True,origin_observed=True,descriptor=dict(kind_raw=0,payload8_hex='aa'),origin_descriptor={},origin_native={'value':0})
def edge(t):return dict(available=True,same_input_mapping_repeated_stable=True,stored_native_is_projection=False,origin_native={'value':0},absolute_native={'value':t},native_inverse_scalar={'value':t/960})
def part(path):
    n=int(path.split('.')[-1])
    return dict(part_path=path,part_id=obj(0xf000+n),complete=True,two_geometry_snapshots_stable=True,observation_scope='part_bounds',event_payload_observed=False,events=None,parent_context_for_Part=ctx,Part_start=edge(480*n),Part_end=edge(480*(n+1)))
class Fake:
  identity=SimpleNamespace(pid=pr.pid,thread=pr.thread)
  capabilities=pr.capabilities
  def __init__(self,cache=False):
    self.log=[];self.cache=cache;self.tempo=120;self.fault=None;self.shift=0;self.muted=False
  def session(self):return nullcontext(self)
  def call(self,cmd,**kw):
    assert not kw.get('writes')
    if self.cache and (hit:=bs.cached_read(cmd))is not None:return hit
    self.log.append(cmd.split(':')[0])
    ans=self.make(cmd)
    if self.cache:bs.store_read(cmd,ans)
    return ans
  def make(self,cmd):
    op=cmd.split(':')[0]
    if op=='read_batch':
        if self.fault=='decline':return {**header,'read_batch':False}
        items=[self.make(bytes.fromhex(v).decode()) for v in cmd.split('items=')[1].split(',')]
        if self.fault=='wrong_host':items[0]['thread']+=1
        if self.fault=='short':items.pop()
        if self.fault=='badroot':items[0]['active_root']='ae'
        return {**header,'read_batch':True,'items':items}
    if op=='inspect_time_grid': return {**grid,'fast_path_bpm':self.tempo}
    if op=='inspect_project_history_tops':return {**header,'root':pr.root}
    if op in ('inspect_project_track_tree',host.TRACK_ROWS):
        tree=nodes;extra={}
        if ':view=midi'in cmd:tree=tracks+nodes[1202:];extra['row_view']='midi'
        if ':view=tracks'in cmd:tree=tracks;extra['row_view']='tracks'
        if ':view=page'in cmd:
            off=int(cmd.partition('offset=')[-1].split(':')[0]);lim=int(cmd.partition('limit=')[-1]); tree=tracks+nodes[2+off:2+off+lim];extra=dict(row_view='page',clip_total=len(nodes)-2,clip_limit=lim,clip_offset=off,clip_unclassified=0)
        key='nodes' if op=='inspect_project_track_tree' else 'tree'
        return dict(**header,**extra,**{key:tree},read_only=True,active_root=pr.root,expected_pid=pr.pid,active_root_unchanged=True,history_unchanged=True,two_track_snapshots_stable=True,formal_track_traversal_complete=True,formal_track_children_traversal_complete=True,selected_set_complete=True,node_count=len(tree))
    if op=='inspect_audio_event_geometry':
        out=[]
        for piece in cmd.split('bounds=')[1].split(','):
            path,par,id=piece.split('@');i=int(id,16)-4096
            assert par=='ca'and path=='0.'+str(i)
            out.append(dict(event_id=id,event_path=[0,i],complete_known_payload=True,geometry_read_eligible=True,muted=bool(i%2),project_start_seconds=i*.5+self.shift,project_end_seconds=i*.5+.2+self.shift))
        assert 1<=len(out)<=128
        return dict(**header,read_only=True,active_root=pr.root,history_unchanged=True,projection='bounds',serialization_called=False,two_scoped_snapshots_stable=True,requested_events=out,observed_Audio_events=len(out))
    if op=='inspect_midi_part_endpoint_frames':
        rows=list(map(part,cmd.partition('part_paths=')[2].split(':')[0].split(';')))
        assert 1<=len(rows)<=8
        return dict(**header,read_only=True,expected_pid=pr.pid,active_root_before=pr.root,active_root_after=pr.root,active_root_unchanged=True,history_unchanged=True,observation_scope='part_bounds',event_payload_observed=False,part_count=len(rows),parts=rows)
    if op==au._SOURCE_FILES_INSPECT and ':detail:'in cmd:
        e=cmd.rpartition('event_id=')[-1];i=int(e,16)-4096;t='be'*32
        item=dict(event_ref=e,state_token=t)
        row=dict(event_id=e,event_path=[0,i],state_token=t,name='A'+str(i),source_sample_rate=44100,project_start_seconds=i*.5,project_end_seconds=i*.5+.2,
          Move_source_units_eligible=True,Trim_source_units_eligible=False,
          properties={**item,'muted':self.muted,'gain_db':0.,'gain_silent':False,'gain_native_linear':1.,'editable_gain_min_db':-60.,'editable_gain_max_db':24.},
          fades={**item,'crossfade_linked':False,'fade_in_seconds':.051,'fade_out_seconds':.019,'fade_in_curve_shape':{},'fade_out_curve_shape':{}})
        return dict(**header,read_only=True,active_root=pr.root,setter_called=False,event_id=e,detail=row,
             source_files={'complete':True,'files':[{'absolute_path':'X:/mock/test.wav'}]},
             live_event_source_file_path_join=True,two_source_file_frames_identical=True,
             target_audio_frame_unchanged=True,project_history_unchanged=True)
    raise AssertionError(cmd)
def studio(fake):
    s=object.__new__(f.CubaseStudio);s.mailbox=fake
    return s
from time import perf_counter as now
def digest(obj):return hashlib.sha256(json.dumps(obj,sort_keys=True).encode()).hexdigest()
stats={}
def sample(name,fn,cache=False,trials=1):
    times=[]
    for _ in range(trials):
        s=Fake(cache);a=studio(s)
        with bs.batch()as scope:
            scope.build52=True
            start=now();result=fn(s,a);times.append((now()-start)*1000)
    stats[name]=dict(calls=dict(Counter(s.log)),digest=digest(result),simulation_ms=round(statistics.median(times),3))
    return result
def rejected(fn):
    try:fn()
    except mailbox.BridgeError:return
    raise AssertionError('expected refusal')
def follow(s,a):return a._follow_anchors(Follow(track='Kick'),tempo,None,None)
def find(s,a,ix):
    rows=s.make(host.track_rows_wire(pr,'midi'))
    actual=a._part_for_notes(s,pr,rows,sg,prefix+'cb','Swell',[SimpleNamespace(start=music.ProjectTick(project_tick=ix*480),duration_ticks=24)],None)
    return actual[1]
class Shifted(Fake):
    def make(self,cmd):
        if self.fault=='moved' and cmd.startswith(au._SOURCE_FILES_INSPECT+':detail:'):
            return dict(ok=False,error='Audio_event_path_points_to_another_event')
        if self.fault=='moved' and cmd.startswith('inspect_audio_event_geometry:'):
            row=super().make(au._SOURCE_FILES_INSPECT+':detail:'+cmd)['detail']
            row.update(event_path=[0,999],project_start_seconds=76.,project_end_seconds=77.5)
            return dict(**header,two_complete_snapshots_stable=True,event=row,all_Audio_events=[row])
        if self.fault=='moved' and cmd.startswith(au._SOURCE_FILES_INSPECT+':'):
            return super().make(cmd.replace(au._SOURCE_FILES_INSPECT+':',au._SOURCE_FILES_INSPECT+':detail:',1))
        if self.fault=='moved' and cmd.startswith((au._PROPS_INSPECT+':',au._FADES_INSPECT+':')):
            data=super().make(au._SOURCE_FILES_INSPECT+':detail:'+cmd)['detail']
            body=data['properties'if cmd.startswith(au._PROPS_INSPECT) else 'fades']
            return dict(**header,properties=body)
        if self.fault=='bad_count' and cmd.startswith(host.TRACK_ROWS+':'):
            return {**super().make(cmd),'node_count':0}
        return super().make(cmd)

class EventPages(unittest.TestCase):
    def setUp(self):
        self.enterContext(patch.object(mailbox.MailboxSession, "call", side_effect=AssertionError("No real mailbox")))
        self.enterContext(patch.object(f, "active_project", lambda s: pr))

    def test_all_pages_and_detail(self):
        for cache in (False,True):
           z=sample('follow_cache_'+str(cache),follow,cache)
           assert z[0]==[480.*n for n in range(1200)]
           z=sample('detail_cache_'+str(cache),lambda s,a:a.audio_event_read('A199'),cache)
           assert z['properties']['muted']==False and z['at']['tick']==199*480 and 'state_token' not in z
        for cache in (False,True):
           z=sample('six_ids_'+str(cache),lambda s,a:[a.audio_event_read(prefix+obj(0x1000+i))for i in [1,137,511,512,900,1199]],cache)
           assert len(z)==6 and z[-1]['at']['tick']==1199*480
        for i in (0,128):
           z=sample('notes_'+str(i),lambda s,a:find(s,a,i))
           assert z['part_id']==prefix+obj(0xf000+i)
        for offset,size in [(0,32),(0,1200),(1172,300),(0,sys.maxsize)]:
           z=sample('page_'+str(size),lambda s,a:a.arrangement_read(offset=offset,limit=size))
           assert z['timing_complete'] and z['total_items']==1329 and len(z['items'])==min(1329-offset,size)
           for i,x in enumerate(z['items'],offset):
               if i<1200:assert x['muted']==bool(i%2)


    def test_invalid_frames_and_live_changes(self):
        for bad in ('wrong_host','badroot','short'):
            s=Fake();s.fault=bad;rejected(lambda:studio(s).audio_event_read('A7'))
            assert s.log==['read_batch']
        s=Fake();s.fault='decline';assert studio(s).audio_event_read('A7')['properties']['muted']==False
        with bs.batch() as scope:
            scope.build52=True
            s=Fake(True);a=studio(s)
            q=a.audio_event_read('A25')
            s.tempo=60;s.muted=True
            r=a.audio_event_read('A25')
            assert r['at']['tick']*2==q['at']['tick'] and r['properties']['muted']
            q=follow(s,a);s.shift=.25;r=follow(s,a)
            assert r[0][0]-q[0][0]==240
        s=Fake();rows=s.make(host.track_rows_wire(pr,'midi'))
        for key,bad in (('row_view','tracks'),('active_root','dead'),('node_count',1),('thread',88)):
            rejected(lambda:list(ar.track_midi_bounds(s,pr,prefix+'cb',{**rows,key:bad})))
        t=list(ar.track_midi_bounds(s,pr,prefix+'cb',rows,requested={prefix+'f080'}))
        assert len(t)==1 and t[0]['project_start_tick']==128*480 and len(s.log)==1
        s=Fake();rows=s.make(host.track_rows_wire(pr,'midi'));del rows['node_count']
        assert len(list(ar.track_midi_bounds(s,pr,prefix+'cb',rows)))==129 and s.log[0]=='inspect_project_track_tree'
        with bs.batch()as scope:
            s=Fake(True);a=studio(s);key=prefix+obj(0x1000+19)
            q=a.audio_event_read(key)
            assert len(scope.audio_paths)==1200
            s.tempo=60;s.muted=True
            r=a.audio_event_read(key)
            assert r['at']['tick']*2==q['at']['tick'] and r['properties']['muted'] and s.log==['read_batch',au._SOURCE_FILES_INSPECT,'read_batch']
            bs.note_write('any_mcp_edit');assert not scope.audio_paths
            r=a.audio_event_read(key)
            assert s.log[-2:]==['read_batch',au._SOURCE_FILES_INSPECT]
            bs.forget('inspect_project_track_tree');assert not scope.audio_paths
            r=a.audio_event_read(key);bs.note_failure();assert not scope.audio_paths
            r=a.audio_event_read(key);s.fault='wrong_host';rejected(lambda:a.audio_event_read(key))
        with bs.batch()as scope:assert not scope.audio_paths

    def test_relocation_and_duplicate_receipts(self):
        with bs.batch()as scope:
            s=Shifted();a=studio(s);key=prefix+obj(0x1000+19)
            q=a.audio_event_read(key)
            s.fault='moved'
            r=a.audio_event_read(key)
            assert r['id']==q['id']==key and r['project_start_seconds']==76. and r['project_end_seconds']==77.5
            assert 'inspect_audio_event_geometry'in s.log
        for fail in (False,True):
            s=Shifted();a=studio(s)
            calls=[]
            def fake_copy(*args,**kwargs):
                calls.append(1)
                if fail:s.fault='bad_count'
                return dict(status='applied',new_part_id=prefix+obj(0xf000+len(calls)),notes_copied=2,controls_copied=1)
            a.part_duplicate=fake_copy
            q=a._part_duplicate_many(prefix+'f000',['1:2','1:3'],None,target_track=None,name=None,include_controls=True,allow_overlap=False,checkpoint=None)
            assert len(calls)==q['created']==2
            assert [e['part_id'] for e in q['copies']]==[prefix+'f001',prefix+'f002']
            if fail:
                assert q['status']=='incomplete'and q['read_back']==0 and q['automatic_retry_allowed']==False
            else:
                assert q['status']=='applied'and q['read_back']==2 and s.log.count('inspect_midi_part_endpoint_frames')==1
        s=Shifted();a=studio(s);s.fault='bad_count'
        rejected(lambda:follow(s,a))
        s=Fake();a=studio(s)
        result=a.arrangement_read(['Kick'],offset=1100,limit=200)
        assert len(result['items'])==100 and result['total_items']==1200 and result['timing_complete']
        assert [q['id']for q in result['items']]==[prefix+obj(0x1000+i)for i in range(1100,1200)]
        with bs.batch():
            s=Fake();a=studio(s)
            p=a.audio_event_read('A5')
            old=nodes[7];nodes[7]={**old,'name':'Renamed'}
            try:
                rejected(lambda:a.audio_event_read('A5'))
                assert a.audio_event_read('Renamed')['id']==p['id']
            finally:
                nodes[7]=old

        with bs.batch():
            s=Fake();a=studio(s)
            old=nodes[7];nodes[7]={**old,'name':'A9'}
            try:
                try:a.audio_event_read('A9')
                except ValueError as exc:assert 'ambiguous' in str(exc)
                else:raise AssertionError('ambiguous name accepted')
            finally:nodes[7]=old
            r=s.make(host.track_rows_wire(pr,'midi'))
            rejected(lambda:list(ar.track_midi_bounds(s,pr,prefix+'cb',{**r,'history_unchanged':False})))
