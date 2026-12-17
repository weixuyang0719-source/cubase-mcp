"""D97 transport fixtures. Stateful virtual clock, no Cubase, no mailbox files."""
import unittest
from unittest.mock import patch
from test_d96_transport import Frame, CAPS, LOC, GRID, GATE, B, H, T, transaction, BridgeError


QUICK = "inspect_transport_playback"
from cubase_mcp.adapters import transport_ops as Ops
from cubase_mcp.core.mailbox import TRANSPORT_SEEN
SET = "set_transport_playback"
QUICK_CAPS = CAPS | {QUICK,SET}

class Playback(Frame):
    def __init__(self, caps=QUICK_CAPS, *, latency=0., overhead=0., costs=None):
        super().__init__(caps)
        self.clock = 0.
        self.latency, self.overhead = latency, overhead
        self.costs = costs or {}
        self.dispatch = self.target = None
        self.sleeps, self.cost, self.work = [], [], []
        self.recording, self.same, self.reject = False, True, None
        self.before_issue = self.after_issue = {}
        self.callback = None
        self.set_issue = {}
        self.manual = None
        self.snapshots = []
        self.grids = 0
        self.bpm = 120.

    def sleep(self, seconds):
        self.sleeps.append(seconds)
        self.clock += seconds

    def state(self):
        return dict(super().state(),recording=self.recording)

    def call(self, cmd, **kw):
        self.work = []
        if kw.get("checkpoint"):
            kw["checkpoint"]()
        start = self.clock
        self.clock += self.overhead
        if cmd.startswith(SET+":"):
            assert kw["writes"] and not kw["defer"]
            self.ops.append(SET)
            self.wires.append(cmd)
            B.note_write(SET)
            response=self.one(cmd)
        else:
            response=super().call(cmd,**kw)
        self.cost.append(self.clock - start - self.overhead)
        return response

    def one(self,cmd):
        op = cmd.partition(":")[0]
        self.work.append(op)
        if op == "read_batch":
            n = len(cmd.split("items=")[1].split(","))
            self.clock += self.costs.get("batch_item",0.) * n
        else:
            self.clock += self.costs.get(op,0.)
        if self.target is not None and self.clock >= self.target:
            self.playing = self.dispatch == "transport_play"
            if not self.playing:
                self.recording = False
            self.seconds = 2.25
            self.target = None
        if op in ("transport_play","transport_stop","dispatch_command"):
            if self.reject and op=="transport_stop":
                return dict(id=41,ok=False,accepted=False,error=self.reject)
            self.target = self.clock+self.latency
            self.dispatch=op
            if self.latency==0:
                self.playing=op=="transport_play"
                if not self.playing:
                    self.recording=False
                self.seconds=2.25
                self.target=None
            return dict(id=54,ok=True,accepted=True,queued=True,completed=self.latency==0,
                        pid=71,thread=72,same_project=self.same,state_available=True,**self.state())
        if op == "inspect_tempo_map":
            return dict(ok=True,fast_path_mode=True,fast_path_bpm=self.bpm)
        if op == "inspect_time_grid":
            self.grids += 1
            return dict(super().one(cmd),fast_path_bpm=self.bpm)
        if op == SET:
            _,action,scope=cmd.split(":",2)
            # Batch stop and restart carry their preconditions into the bridge.
            if action == "stop_for_move":
                assert not self.recording
                action = "stop"
            elif action.startswith("play_after_move="):
                assert not self.playing and not self.recording
                assert float(action.split("=")[1]) == self.seconds
                action = "play"
            assert scope==self.project.wire and action in ("play","stop")
            self.clock += self.costs.get(QUICK,0.)
            if self.manual:
                self.manual(self)
            if self.current!=self.project.root or self.reject:
                return dict(id=54,ok=False,submitted=False,accepted=False,
                            error=self.reject or "transport_precondition_changed")
            need=(not self.playing) if action=="play" else (self.playing or self.recording)
            recording=self.recording
            if need:
                # D97 conditional write includes service lookup, two guard checks and post-state.
                self.clock+=2*self.costs.get(GATE,0.)
                self.writes.append('transport_'+action)
                self.one('transport_'+action)
            completed=not need or self.latency==0
            out=dict(id=54,pid=71,thread=72,target=action,active_root=self.current,after=self.state(),
                ok=self.same,read_only=not need,verified=True,submitted=need,accepted=need,same_project=self.same,
                completed=completed,readback_observed=True,requires_status_poll=not completed,recording=recording,
                dispatch_result=0 if need else None)
            if completed:
                out["time_grid"]=self.one("inspect_time_grid")
            out.update(self.set_issue)
            return out
        if op == QUICK:
            _,action,scope=cmd.split(":",2)
            assert scope==self.project.wire and action in ("play","stop")
            after=self.state()
            issue=self.after_issue if self.dispatch else self.before_issue
            response=dict(id=66+len(self.snapshots),ok=True,read_only=True,verified=True,submitted=False,
                     pid=71,thread=72,readback_observed=True,target=action,active_root=self.current,after=after)
            if self.callback:
                self.callback(self)
            if (action=="play" and self.playing) or (action=="stop" and not self.playing and not self.recording):
                response["time_grid"]=self.one("inspect_time_grid")
            self.snapshots.append(after.copy())
            response.update(issue)
            return response
        response=super().one(cmd)
        if op==LOC:
            if self.callback:
                self.callback(self)
            response.update(self.after_issue if self.dispatch else self.before_issue)
        return response

    def run(self,action,**kw):
        with (patch.object(T,"monotonic",side_effect=lambda:self.clock),patch.object(T,"sleep",self.sleep),
              patch.object(Ops,"monotonic",side_effect=lambda:self.clock),patch.object(Ops,"sleep",self.sleep)):
            return self.c.transport_control(action,**kw)


class PlaybackCases(unittest.TestCase):
    def setUp(self):
        for registry in (H._PROJECT_CACHE, H._READ_BATCH_BRIDGE):
            self.enterContext(patch.dict(registry,{},clear=True))
        self.enterContext(patch.object(transaction,"READ_BATCH",True))

    def fixture(self,*args,**kw):
        f=Playback(*args,**kw)
        self.addCleanup(f.c.media.close)
        return f

    def test_noop_single_scope_still_reports_all_annotations(self):
        for action in ("play","stop"):
            f=self.fixture()
            f.playing=action=="play"
            out=f.run(action)
            self.assertEqual((f.ops,f.grids,f.writes,f.sleeps),([SET],1,[],[]))
            self.assertEqual(out['status'],'unchanged')
            self.assertTrue({'bar','beat','tick','position','bpm','at','recording','playing','position_seconds'}<=out.keys())

    def test_completed_dispatch_fresh_confirmation_no_sleep(self):
        f=self.fixture()
        out=f.run('play')
        self.assertEqual((out["status"],out["request_id"]),("applied","54"))
        self.assertEqual(f.ops,[SET])
        self.assertEqual(f.sleeps,[])
        self.assertEqual(f.grids,1)

    def test_pending_single_write_one_grid_current_annotations(self):
        for action in ("play","stop"):
            f=self.fixture(latency=.135,overhead=.018)
            f.playing=action=="stop"
            f.callback=lambda x: setattr(x,'bpm',95.) if x.dispatch else None
            with B.batch() as scope:
                scope.build52=True
                B.store_read('inspect_time_grid',GRID)
                out=f.run(action)
            self.assertEqual(out['bpm'],95.)
            self.assertEqual(f.grids,1)
            self.assertEqual(out["status"],"applied")
            self.assertEqual(f.writes,['transport_'+action])
            self.assertNotIn(GATE,f.ops)
            self.assertNotIn("transport_status",f.ops)
            self.assertTrue(f.sleeps and all(.0079<=s<.060 for s in f.sleeps))
            self.assertEqual(out["position_seconds"],2.25)
            self.assertLess(f.clock,.25)

    def test_slow_exchange_no_initial_delay_and_bounded_backoff(self):
        f=self.fixture(latency=.19,overhead=.075)
        self.assertEqual(f.run('play')['status'],'applied')
        self.assertEqual(f.sleeps,[.008,.008])

    def test_no_confirmation_never_replays(self):
        f=self.fixture(latency=5.)
        out=f.run('play')
        self.assertEqual((out['status'],out['request_id']),('unconfirmed','54'))
        self.assertIn('note',out)
        self.assertFalse(out['playing'])
        self.assertLessEqual(f.clock,.9001)
        self.assertTrue(0<len(f.sleeps)<=9)
        self.assertEqual(f.grids,1)
        self.assertEqual(f.writes,['transport_play'])

    def test_scope_failure_after_acceptance_is_unknown(self):
        for failure in [dict(verified=False),dict(thread=73),dict(pid=17),dict(readback_observed=False),
                        dict(id=0),dict(after={'position_seconds':float('nan')}),dict(target='stop'),
                        dict(active_root='a2'),dict(active_root=None),dict(read_only=False),
                        dict(submitted=True),dict(build_id='10987654321'),dict(accepted=True,ok=False),
                        dict(after=dict(position_seconds=0,playing=True,recording=False,position_unit='bars'))]:
            with self.subTest(failure=failure):
                f=self.fixture(latency=.05)
                f.after_issue=failure
                with self.assertRaises(BridgeError) as err:
                    f.run('play')
                self.assertEqual(err.exception.outcome,"unknown")
                self.assertEqual(str(err.exception.request_id),"54")
                self.assertEqual(f.writes,["transport_play"])

    def test_changed_project_before_prevents_submission(self):
        f=self.fixture()
        f.current="b2"
        with self.assertRaises(BridgeError):
            f.run('play')
        self.assertEqual(f.writes,[])

    def test_cannot_claim_same_project_from_matching_state_only(self):
        f=self.fixture()
        f.same=False
        with self.assertRaises(BridgeError) as ctx:
            f.run('play')
        self.assertEqual(ctx.exception.outcome,"unknown")
        self.assertEqual(f.writes,["transport_play"])

    def test_handoff_pinned_batch_preserved(self):
        f=self.fixture()
        with B.batch() as scope:
            scope.resume_project_id="71.72.b2"
            with self.assertRaises(BridgeError):
                f.run("play")
        self.assertFalse(f.writes)

    def test_manual_changes_between_operations_in_one_batch(self):
        f=self.fixture()
        with B.batch() as scope:
            scope.build52=True
            self.assertEqual(f.run("stop")["status"],"unchanged")
            f.playing=True
            self.assertEqual(f.run("play")["status"],"unchanged")
            self.assertEqual(f.run("stop")["status"],"applied")
            f.seconds=42.
            self.assertEqual(f.run("stop")["position_seconds"],42.)
        self.assertEqual(f.writes,["transport_stop"])

    def test_stop_must_clear_recording_even_if_already_not_rolling(self):
        f=self.fixture(latency=.06)
        f.recording=True
        out=f.run("stop")
        self.assertEqual(out['status'],'applied')
        self.assertFalse(out['recording'])
        self.assertEqual(f.writes,["transport_stop"])

    def test_recording_stop_immediate_qualified_inner_state_wins(self):
        f=self.fixture()
        f.recording=f.playing=True
        out=f.run("stop")
        self.assertFalse(out["recording"])
        self.assertFalse(TRANSPORT_SEEN["recording"])
        self.assertEqual(f.ops,[SET])

    def test_explicit_recording_refusal_only(self):
        for reason in ("recording_active_transport_probe_refused","transport_precondition_changed", "unknown"):
            f=self.fixture()
            f.recording=True
            f.reject=reason
            with self.assertRaises(BridgeError) as ctx:
                f.run('stop')
            self.assertEqual(ctx.exception.outcome,"not_submitted")
            self.assertEqual(f.ops,[SET])
            self.assertFalse(f.writes)

    def test_preflight_race_manual_action(self):
        f=self.fixture()
        f.manual=lambda owner: setattr(owner, "playing",True)
        self.assertEqual(f.run("play")["status"],"unchanged")
        self.assertEqual(f.writes,[])

    def test_invalid_first_response_no_retry(self):
        for fields in [dict(accepted=False),dict(read_only=True),dict(target="stop"),dict(active_root="ff"),
                       dict(verified=False),dict(pid=2),dict(thread=314),dict(requires_status_poll=True),
                       dict(readback_observed=False),dict(completed=False,requires_status_poll=True),
                       dict(accepted=True,ok=False),dict(id=0)]:
            with self.subTest(fields=fields):
                f=self.fixture()
                f.set_issue=fields
                with self.assertRaises(BridgeError) as err:
                    f.run("play")
                self.assertEqual(err.exception.outcome,"unknown")
                self.assertEqual(f.writes,["transport_play"])
                self.assertEqual(f.ops,[SET])

    def test_accepted_without_snapshot_only_reads(self):
        f=self.fixture()
        f.set_issue=dict(after=None,verified=False,completed=False,
                         readback_observed=False,requires_status_poll=True)
        self.assertEqual(f.run("play")["status"],"applied")
        self.assertEqual(f.ops,[SET,QUICK])

    def test_cancel_before_dispatch_no_write(self):
        f=self.fixture()
        with self.assertRaises(InterruptedError):
            f.run("play",checkpoint=lambda: (_ for _ in ()).throw(InterruptedError()))
        self.assertEqual(f.writes,[])

    def test_cancel_while_pending_no_replay(self):
        f=self.fixture(latency=4.)
        def cancel():
            if f.writes:
                raise InterruptedError()
        with self.assertRaises(InterruptedError):
            f.run('play', checkpoint=cancel)
        self.assertEqual(f.writes,['transport_play'])

    def test_partial_grid_falls_back_without_replaying(self):
        f=self.fixture()
        f.set_issue={"time_grid":{"ok":False}}
        self.assertEqual(f.run("play")["bpm"],120.)
        self.assertEqual(f.ops[-1],"read_batch")
        self.assertEqual(f.work,['read_batch',GATE,'inspect_time_grid',GATE])
        self.assertEqual(f.writes,["transport_play"])

    def test_scoped_and_legacy_compatibility(self):
        for caps in (CAPS, CAPS-{LOC}, CAPS-{"read_batch"},CAPS|{QUICK},CAPS|{SET}):
            f=self.fixture(caps,latency=.055)
            result=f.run("play")
            self.assertEqual(result["status"],"applied")
            self.assertEqual(result['bpm'],120.)
            self.assertNotIn(QUICK,f.ops)
            self.assertEqual(f.writes,["transport_play"])
            self.assertEqual(f.ops,["transport_status","transport_play","transport_status","transport_status",
                                    GATE,"inspect_time_grid"])


class PublicCases(unittest.IsolatedAsyncioTestCase):
    async def test_public_play_stop_and_ordered_batch(self):
        from cubase_mcp.server import create_server
        f=Playback()
        self.addCleanup(f.c.media.close)
        server=create_server(f.c)
        first=await server.call_tool("transport_control",{"action":"play"})
        self.assertFalse(first.is_error)
        self.assertEqual(first.structured_content["status"],"applied")
        self.assertTrue(first.structured_content["playing"])
        self.assertEqual(first.structured_content["position_seconds"],2.25)
        batch=await server.call_tool("cubase_batch",{"steps":[
            {"tool":"transport_control","args":{"action":a}} for a in ("play","stop","play","stop")]})
        self.assertFalse(batch.is_error)
        self.assertEqual(f.writes,["transport_play","transport_stop","transport_play","transport_stop"],
                         batch.structured_content)
        self.assertFalse(f.playing)

class GuardCases(unittest.TestCase):
    def setUp(self):
        for registry in (H._PROJECT_CACHE, H._READ_BATCH_BRIDGE):
            self.enterContext(patch.dict(registry,{},clear=True))
        self.enterContext(patch.object(transaction,"READ_BATCH",True))

    def fixture(self,*args,**kw):
        f=Playback(*args,**kw)
        self.addCleanup(f.c.media.close)
        return f

    def test_partial_grid_other_project_no_annotation(self):
        for batch in (True, False):
            for partial in (None,dict(GRID,fast_path_bpm=None)):
                f=self.fixture(QUICK_CAPS if batch else QUICK_CAPS-{"read_batch"})
                f.set_issue=dict(time_grid=partial)
                old=f.one
                def one(cmd):
                    if cmd==GATE:
                        f.current="c3"
                    return old(cmd)
                f.one=one
                out=f.run('play')
                self.assertEqual(out['position_seconds'],2.25)
                self.assertEqual(out['status'],'applied')
                self.assertNotIn("bar",out)
                self.assertNotIn("bpm",out)
                self.assertNotIn("at",out)
                self.assertEqual(f.writes,['transport_play'])

    def test_tempo_missing_inside_frame_uses_double_gate(self):
        f=self.fixture()
        f.set_issue=dict(time_grid=dict(GRID,fast_path_bpm=None))
        self.assertEqual(f.run("play")["bpm"],120.)
        self.assertEqual(f.work,["read_batch",GATE,"inspect_tempo_map",GATE])

    def test_explicit_pending_guard_rejection(self):
        f=self.fixture()
        refusal=dict(ok=False,mutation_submitted=False,write_attempted=False,refusal_stage="not_submitted",
                     id=47,error="Another edit is pending")
        for flag,reason in [(False,'not_submitted'),(True,'unknown')]:
            with patch.object(f,"call",return_value=dict(refusal,write_attempted=flag)) as call:
                with self.assertRaises(BridgeError) as ctx:
                    f.run("play")
                self.assertEqual(ctx.exception.outcome,reason)
                self.assertEqual(call.call_count,1)

    def test_guarded_position_and_locator_moves(self):
        for action,spec in [("set_position",dict(seconds=3.125)), ("set_locators",dict(left_seconds=2.25,right_seconds=4.5))]:
            for fault in ("none","recording","before_unknown","unknown_stop","timeout","refused_move",
                          "unknown_move","moved_after","during_resume","playing_before_resume","bad_recording_after"):
                with self.subTest(action=action,fault=fault):
                    f=self.fixture()
                    f.playing=True
                    wires=[]
                    position=1.125 if action=="set_locators" else 3.125
                    def call(cmd,**kw):
                        wires.append(cmd)
                        op,_,args=cmd.partition(":")
                        state=dict(position_unit="seconds",recording=False,playing=False,position_seconds=1.125)
                        head=dict(id=len(wires),pid=71,thread=72,active_root=f.current)
                        if len(wires)==1:
                            self.assertIn(op,("set_transport_position","set_transport_locators"))
                            before=None if fault=="before_unknown" else dict(state,playing=True,recording=fault=="recording")
                            return dict(head,ok=False,submitted=False,before=before,error="transport_local_owner_or_state_changed")
                        if op==QUICK:
                            self.assertEqual(fault,'timeout')
                            return dict(head,ok=True,verified=True,read_only=True,readback_observed=True,submitted=False,
                                        target="stop",after=dict(state,playing=True))
                        self.assertEqual(op,SET)
                        self.assertIn(":expected_pid=71:expected_root=a1",args)
                        self.assertTrue(kw["writes"])
                        if args.startswith("position_if_stopped=") or args.startswith("locators_if_stopped="):
                            self.assertTrue(args.startswith(("position" if action=="set_position" else "locators")+"_if_stopped=1.125:"))
                            after=dict(state,position_seconds=position,recording=fault=="bad_recording_after",
                                       playing=fault=="playing_before_resume")
                            if fault in ("refused_move","unknown_move"):
                                return dict(head,ok=False,submitted=fault=="unknown_move",error="transport_changed_after_stop")
                            return dict(head,ok=True,submitted=True,effect_verified=True,before=state,after=after)
                        pause=args.startswith("stop_for_move:")
                        if pause and fault=="unknown_stop":
                            return dict(head,ok=False,submitted=True,accepted=True,same_project=False)
                        if not pause:
                            self.assertTrue(args.startswith(f"play_after_move={position:.17g}:"),args)
                            if fault in ("moved_after","during_resume"):
                                return dict(head,ok=False,submitted=fault=="during_resume",error="transport_precondition_changed")
                        complete=fault!="timeout"
                        return dict(head,ok=True,submitted=True,accepted=True,same_project=True,read_only=False,
                                       verified=True,readback_observed=True,target="stop" if pause else "play",
                                       completed=complete,requires_status_poll=not complete,
                                       after=dict(state,playing=not pause or not complete))
                    f.call=call
                    result=f.run(action,**spec)
                    self.assertNotIn('transport_stop',wires)
                    self.assertNotIn('transport_play',wires)
                    writes=[cmd for cmd in wires if not cmd.startswith(QUICK)]
                    if fault in ("recording","before_unknown"):
                        self.assertEqual(len(writes),1)
                    elif fault in ("timeout","unknown_stop"):
                        self.assertEqual(len(writes),2)
                        self.assertEqual(result["status"],"unconfirmed")
                    elif fault in ("refused_move","unknown_move","playing_before_resume","bad_recording_after"):
                        self.assertEqual(len(writes),3)
                        self.assertFalse(result["stopped_to_move_and_resumed_playback"])
                    else:
                        self.assertEqual(len(writes),4)
                        self.assertEqual(result["stopped_to_move_and_resumed_playback"],fault=="none")


if __name__ == "__main__":
    unittest.main()
