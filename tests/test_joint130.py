"""Joint D130: synthetic programs only. No plug-ins, real songs, or mailbox calls."""
from types import SimpleNamespace as NS
from unittest import TestCase, main
from unittest.mock import patch
import hashlib
import random
import struct
import tempfile
from pathlib import Path

from cubase_mcp import kontakt_codec as codec, kontakt_rack as rack
from cubase_mcp import kontakt_routes as routes, kontakt_loader as loader, kontakt_panel as panel
from cubase_mcp.core.mailbox import ModalDialogUp, BridgeError
from cubase_mcp.adapters import plugin_file_drop as drop
from test_kontakt_d129 import _make_bprogram_slot, _make_kontakt_container, _u16str


def chunk(kind, body):
    return struct.pack('<HI', kind,len(body))+body


def synthetic(names=('Dusk','Dawn'),ids=(1,3), *, protect=False, compressed=True, table=64*28, order=None, output_name='Right'):
    outputs=[('Left',2,65535), ('Reverb',2,1), (output_name,2,65535), ('Mono',1,65535)]
    rows=[b'\0\x70\0'+_u16str(name)+struct.pack('<HH',width,aux)+bytes(84) for name,width,aux in outputs]
    b3e=bytes(3)+struct.pack('<I',128)+bytes(512)+((1<<len(rows))-1).to_bytes(16,'little')+b''.join(rows)
    prog=[]
    for n in names:
        # Body first byte + structured program header with the destination at offset 27.
        head=b'\x01'+chunk(0x51,bytes(14)+struct.pack('<HH',0,2))
        prog.append(chunk(0x29,head+_make_bprogram_slot(n)[6:]))
    mask=sum((1<<(n-1)) for n in ids)
    b37=struct.pack('<Q',mask)+b''.join(prog)
    b48=bytearray(28*64)
    for i,n in enumerate(ids):
        struct.pack_into('<H',b48,28*(n-1),i+1)
    order=list(order if order is not None else (v-1 for v in reversed(ids)))
    b49=struct.pack('<I'+'I'*len(order),len(order),*order)
    bm=chunk(0x3e,b3e)+chunk(0x37,b37)+chunk(0x48,bytes(b48[:table]))+chunk(0x49,b49)
    return _make_kontakt_container(raw6d=chunk(3,bm), encrypted=protect, compress=compressed)


def raw(blob):
    container,=codec._find_dsin_chunks(blob,0x74)
    return codec._unpack_dsin_74(container)[1]


def state(blob):
    return codec.inspect_kontakt_bytes(blob,ext="",decompress_payload=True)


class LosslessPatch(TestCase):
    def stream(self,data,expect):
        n=len(expect)
        self.assertEqual(codec.fastlz_decompress(data,max_output=n),expect)
        self.assertEqual(codec._fastlz(data,n,expect),data)
        with self.assertRaises(ValueError):
            codec.fastlz_decompress(data,max_output=n-1)
        for i in {0,n//2,n-1,1,2}:
            updated=expect[:i]+bytes([expect[i]^0x5a])+expect[i+1:]
            m=codec._fastlz(data,n,updated)
            self.assertEqual(codec.fastlz_decompress(m,max_output=n),updated)
            self.assertEqual(m[0]>>5,data[0]>>5)
    def test_level1_dependent_matches(self):
        self.stream(b'\x02abc\x20\x02\x20\x02\x20\x05',b'abc'*4)
    def test_level1_overlapping_match(self):
        self.stream(b'\0x\xe0\xff\0',b'x'*265)
    def test_level2_long_overlap(self):
        self.stream(b'\x21ab\xe0\xff\xff\x01\x01',b'ab'*261)
    def test_level2_exact_far_distance(self):
        b=bytes(range(256))*32
        prefix=bytearray(codec.fastlz_compress_literal(b))
        prefix[0]|=32
        self.stream(bytes(prefix)+b'\x3f\xff\0\0',b+b[:3])
    def test_truncated_and_invalid(self):
        for wire in [b'\x60\xff',b'\x03x',b'\x00x\x20\xff',b'\x00x\xe0',b'\x20x\xff\xff',b'\x20x\x3f\xff\0']:
            with self.subTest(wire=wire), self.assertRaises(ValueError):
                codec.fastlz_decompress(wire)
        for changed in [b'x',b'xyz']:
            with self.assertRaises(ValueError):
                codec._fastlz(b'\1ab',4,changed)
    def test_random_mixed_short_runs(self):
        rng=random.Random(31)
        for level in range(2):
            for sample in range(25):
                src=bytearray(rng.randbytes(13))
                wire=bytearray([12+level*32])+src
                for _ in range(80):
                    dist=rng.randint(1,min(len(src),255))
                    length=rng.randrange(3,9)
                    wire.extend([(length-2)*32,dist-1])
                    for _ in range(length): src.append(src[-dist])
                self.stream(bytes(wire),bytes(src))


class ProgramAddress(TestCase):
    def test_sparse_program_id_order_and_outputs(self):
        info=state(synthetic())
        self.assertTrue(info.slot_list_complete)
        self.assertEqual([(p.slot_index+1,p.instrument_name,p.midi_channel,p.display_order,p.output)
                           for p in info.rack_slots],[(1,'Dusk',1,1,'Left'),(3,'Dawn',2,0,'Left')])
        self.assertEqual([(v['name'],v['ordinal'],v['channels']) for v in info.main_outputs],
                         [('Left',0,2),('Right',1,2),('Mono',0,1)])
        self.assertEqual(rack._address(info,2,"Dawn")[0],3)
        self.assertIsNone(rack._address(info,2,2)[0])
    def test_sparse_two_program_route_exact_bytes(self):
        for compress in (False,True):
            b=synthetic(compressed=compress)
            ch=routes.normalize_routes([{'slot':'Dawn','midi_channel':16,'output':'Right'},
                                         {'slot':'1','midi_channel':'Omni'}])
            changed,reply=codec.route_programs(b,ch)
            self.assertTrue(routes.observe(reply,changed))
            self.assertFalse(routes.observe(reply,b))
            self.assertEqual([x['slot'] for x in reply],[3,1])
            self.assertEqual(codec.route_programs(changed,ch)[0],changed)
            info=state(b)
            old,new=raw(b),raw(changed)
            self.assertEqual(len(old),len(new))
            self.assertEqual([i for i,q in enumerate(zip(old,new)) if q[0]!=q[1]],
                             sorted([info.route_table_offset,info.route_table_offset+56,info.rack_slots[1].output_offset]))
    def test_reject_missing_id_ambiguous_name_and_hidden_aux(self):
        for b,spec in [(synthetic(),dict(slot=2,midi_channel=3)),
                       (synthetic(),dict(slot=1,output='Reverb')),
                       (synthetic(output_name="Left"),dict(slot=1,output='Left')),
                       (synthetic(names=('A','A')),dict(slot='A',output='Right')),
                       (synthetic(table=60),dict(slot=3,midi_channel=2)),
                       (synthetic(order=[2,2]),dict(slot=3,midi_channel=4)),
                       (synthetic(protect=True),dict(slot=1,midi_channel='omni'))]:
            with self.subTest(spec=spec),self.assertRaises(ValueError):
                codec.route_programs(b,[spec])
    def test_hidden_high_slot_and_omni(self):
        b=synthetic(ids=(1,64))
        changed,reply=codec.route_programs(b,[dict(slot=64,midi_channel='omni',output='Mono')])
        self.assertTrue(routes.observe(reply,changed))
        self.assertEqual(reply[0]['actual'],dict(midi_channel='omni',output='Mono'))
    def test_one_id_two_names_or_fields(self):
        b=synthetic()
        with self.assertRaises(ValueError):
            codec.route_programs(b,[dict(slot='Dawn',midi_channel=7),dict(slot=3,midi_channel=1)])
        changed,reply=codec.route_programs(b,[dict(slot='Dawn',output='Mono'),dict(slot=3,midi_channel=1)])
        self.assertTrue(routes.observe(reply,changed))
    def test_ledger_keeps_sparse_ids_and_reuses_one(self):
        s=NS()
        kw=dict(studio=s,project_id='Test',track_ref='R',plugin_id="K",sound_id=None)
        table=loader.record_loaded_kontakt(**kw,path='A.nkm',mode='replace_multi',file_info=state(synthetic()))
        self.assertEqual([t.slot_index for t in table.slots],[1,3])
        prior=table.slots[0].slot_uid
        loader.record_loaded_kontakt(**kw,path='New.nki',mode='append_slot',slot_index=1,file_info=None)
        self.assertEqual([(t.instrument_name,t.slot_index) for t in table.slots],[('New',1),('Dawn',3)])
        self.assertNotEqual(prior,table.slots[0].slot_uid)
        loader.record_loaded_kontakt(**kw,path='B.nkm',mode='append_multi',file_info=state(synthetic()))
        self.assertEqual([t.slot_index for t in table.slots],[1,3])


class ContentAndControls(TestCase):
    def material(self,base,parts):
        inst=base/'Instruments'/'Small.nki'
        inst.parent.mkdir(parents=True)
        inst.write_bytes(_make_kontakt_container())
        (base/'Samples').mkdir()
        for name,size in parts.items():
            (base/'Samples'/name).write_bytes(bytes(size))
        return inst
    def test_split_files_and_missing_chunks(self):
        from cubase_mcp.core.sound_library import route_for
        with tempfile.TemporaryDirectory() as tmp:
            for i,(sizes,ok) in enumerate([([1000,990,300],True),([1000,None,999],False),([1000,400,300],False)]):
                p=self.material(Path(tmp)/str(i),{f'Lib_{k}.nkx':v for k,v in enumerate(sizes) if v})
                value=codec.check_kontakt_content(p)
                self.assertEqual(value.ok,ok,value)
                self.assertEqual(route_for("patch",".nki","Kontakt 8",None,None,str(p)).auto_loadable,ok)
                self.assertEqual(value.status,'monolith_verified' if ok else 'monolith_incomplete')
    def test_loose_samples_are_advisory_not_proof(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=self.material(Path(tmp)/'Library',{'Quiet.wav':400})
            v=codec.check_kontakt_content(p)
            self.assertTrue(v.ok and v.advisory)
            self.assertEqual(v.status,'loose_samples_present')
            p.write_bytes(b'x')
            self.assertFalse(codec.check_kontakt_content(p).ok)
    def test_high_page_disambiguates_control_from_proxy(self):
        reads=[]
        def read(**kw):
            start,n=kw['offset'],kw['limit']
            reads.append((start,n))
            return dict(total_plugin_parameters=4145,next_offset=start+n,plugin_id="K",
             parameters=[{'name':'NIKT0008' if i==2048 else 'Tone' if i==2046 else '#%03d'%i,
                         'parameter_id':i,'normalized':0.1,'formatter':'current_only','display':'10%'}
                         for i in range(start,start+n)])
        pg=rack._read_host_parameters(NS(plugin_parameters_read=read),"K",offset=1749,limit=300,include_unbound=True)
        self.assertEqual(reads,[(1749,200),(1949,100)])
        self.assertEqual(pg['next_offset'],2049)
        self.assertTrue(pg['bound'][0]['writable'])
        self.assertEqual(pg['bound'][0]['parameter_id'],2046)
        self.assertEqual(pg['bound'][0]['display_basis'],'plugin_current_value')
        self.assertEqual(pg['unbound_placeholders'][-1]['parameter_id'],2047)
        self.assertFalse(pg['unbound_placeholders'][-1]['writable'])
        self.assertFalse(pg['other_published_parameters'][0]['writable'])
    def test_no_pagination_loop_or_foreign_owner(self):
        for page in [dict(next_offset=0,parameters=[]),dict(next_offset=1,plugin_id='X',parameters=[{'name':'Other'}])]:
            ans=rack._read_host_parameters(NS(plugin_parameters_read=lambda **k:page),"K")
            self.assertTrue(ans['truncated'])
            self.assertFalse(ans['bound'])
            self.assertIn('error',ans)


class Combined(TestCase):
    def test_unconfirmed_children_stop_continuation(self):
        for flag in [dict(status='restored_pending'),dict(outcome='unknown'),dict(status='busy'),
                     dict(editor_closed=False),dict(receipt_released=False),dict(receipt_pending=True),
                     dict(status="applied_pending"),dict(cleanup_pending=True),dict(submission_unconfirmed=True)]:
            first=dict(status='loaded', written=True,results=[{'inner':[flag]}])
            self.assertTrue(rack._requires_pause(first))
            with patch.object(rack,'_set_routing_one_track') as route:
                after=rack._load_with_routing(NS(),'test',{},first,1,2,None,True,None)
                self.assertFalse(after['automatic_retry_allowed'])
                self.assertEqual(after['routing']['status'],'not_attempted')
                route.assert_not_called()
        self.assertFalse(rack._requires_pause(dict(status='no_change',receipt_pending=False,automatic_retry_allowed=False)))
    def test_append_target_hole_and_peer_change(self):
        before=state(synthetic())
        after=state(synthetic(('Dusk','Moon','Dawn'),(1,2,3)))
        initial=lambda:dict(status='loaded',written=True)
        def attempt(out,new,n):
            with patch.object(rack,'_read_topology',return_value=(None,new,n)):
                return rack._observed_rack(None,None,out,before,2,None,'append_slot','Moon.nki',None)
        ok=initial()
        self.assertEqual(attempt(ok,after,3),2)
        self.assertTrue(ok['rack_after']['title_matches_file'])
        for new,n in ((None,None),(before,2),(state(synthetic(('Removed','Moon','Dawn'),(1,2,3))),3),
                (state(synthetic(('Dusk','Moon','Dawn','X'),(1,2,3,4))),4)):
            out=initial()
            self.assertIsNone(attempt(out,new,n))
            self.assertFalse(out.get('automatic_retry_allowed',False))
    def test_visible_duplicate_requires_exact_full_order(self):
        hs=[dict(name='Soft',center=[15,20]),dict(name='Soft',center=[15,100])]
        args='Soft',['Soft','Soft'],1
        self.assertEqual(panel._row(dict(headers=hs,navigator=None),*args)[0],hs[1])
        self.assertIsNone(panel._row(dict(headers=hs[:1],navigator=None),*args)[0])
    def test_modal_pauses_before_second_destination(self):
        writes=[]
        def attempt(tid,**kw):
            writes.append(tid)
            raise ModalDialogUp(302,dict(modal_windows=[dict(title="Save As")]))
        rows=[dict(track_name=v,track_ref=v,track_id='proj.'+v)for v in ('A','B')]
        inst=dict(plugin_id='k',is_kontakt=True,raw_slot={'state':'loaded'})
        f=NS(midi_routing_set=attempt,_kontakt_apply_routes=lambda *a,**kw:dict(status="applied",written=True))
        with patch.object(rack,'_read_kontakt_instance',return_value=inst),patch.object(rack,'_resolve_target_tracks',return_value=('proj',rows,True)):
            z=rack.run_kontakt_rack(f,'set_routing',tracks=['A','B'],midi_channel=5,configure_track_channel=True)
        self.assertEqual(writes,['proj.A'])
        self.assertEqual(z['not_attempted'],['B'])
        self.assertEqual(z['status'],'incomplete')
        self.assertTrue(z['results'][0]['cubase_midi_routing']['busy'])
    def test_no_repeat_close_or_replay_during_cleanup(self):
        proj=NS(id='p',wire='w')
        for mode in ['refusal','busy','unknown','wrong_settle','pending']:
            calls=[]
            def invoke(wire,**kw):
                if wire.startswith("close_plugin_editor"):
                    calls.append("close")
                    if mode=="busy":
                        raise ModalDialogUp(88,dict(modal_windows=[dict(title="Save As")]))
                    if mode=="unknown":
                        raise BridgeError("delay",outcome="unknown")
                    return dict(id=1, ok=mode!='refusal', after={'editor_open':mode=='refusal'})
                self.assertIn('action=settle',wire)
                calls.append('settle')
                return dict(ok=True,id=2,receipt_pending=mode=='pending',receipt_settled=True,
                            settled_receipt_id=31 if mode=='wrong_settle' else 30)
            pend=drop.PendingDrop('p','a','b','c',12,'x',30,'a.nki',queued=False)
            out={}
            self.assertFalse(drop._close_and_settle(NS(call=invoke),proj,pend,out))
            self.assertEqual(calls,['close','settle'] if mode in ('pending','wrong_settle') else ['close'])
            self.assertEqual(out['editor_receipt'],'12')
            self.assertEqual(out['state_receipt'],30)
            self.assertFalse(out['written'])
            self.assertTrue(rack._requires_pause(out))
    def test_aci_handles_missing_and_contradictory_children(self):
        from cubase_mcp.core.aci_errors import kontakt_result
        for fixture in [dict(routing={}),dict(routing={'status':'applied'},editor_closed=False),
                dict(routing={'status':'applied'},receipt_released=False),
                dict(routing={'status':'applied'},post_read=dict(status='busy',busy=True,reason='modal_dialog_open'))]:
            data=dict(status='loaded',written=True,**fixture)
            result=kontakt_result(data,write=True,need_routing=True)
            self.assertIn('kontakt_failure',result)
            self.assertFalse(result['automatic_retry_allowed'])
            if "post_read" in fixture:
                self.assertTrue(result['busy'])


if __name__ == "__main__":
    main()
