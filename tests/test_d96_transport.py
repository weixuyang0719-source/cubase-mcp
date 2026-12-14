"""Offline transport fixtures with state changes and legacy fallback."""
import json
from pathlib import Path
from contextlib import nullcontext
from unittest import TestCase
from unittest.mock import patch
from cubase_mcp import facade as F
from cubase_mcp.core import host as H, transport as T, batch_scope as B, transaction
from cubase_mcp.core.mailbox import BridgeError

GATE = "inspect_native_project_activation_gate"
LOC = "inspect_native_transport_positions"
CAPS = frozenset(("transport_status", "read_batch", "inspect_mixconsole_history", LOC))
P = H.Project(71, 72, "a1", "123456789abcdef0", CAPS)
GRID = dict(ok=True, ppq=480, fast_path_mode=True, fast_path_bpm=120,
            time_signature=dict(crosscheck={"matches":True,"host_constant":1920}, events_complete=True,
                                event_position_native_qualified=True,
                                events=[dict(position_bar_index=0, position_native=0,numerator=4,denominator=4)]))


class Frame:
    identity = None
    expected_project_id = None
    def __init__(self, caps=CAPS):
        self.capabilities = caps
        self.request = Path("synthetic-transport-fixture")
        self.project = H.Project(P.pid,P.thread,P.root,P.build_id,caps)
        self.current = P.root
        self.playing = False
        self.seconds = 1.
        self.ops, self.wires, self.writes = [], [], []
        self.c = F.CubaseStudio(self)
        self.bad_bars = self.bad_positions = self.bad_packet = False
        H._observe_project(self,self.project)
        H._remember_batch(self,"read_batch" in caps)

    def session(self):
        return nullcontext(self)

    def state(self):
        return dict(playing=self.playing,recording=False,position_seconds=self.seconds,position_unit="seconds")

    def call(self,cmd,**kw):
        op = cmd.partition(":")[0]
        if kw.get("writes"):
            self.writes.append(cmd)
            B.note_write(op)
        elif (cached := B.cached_read(cmd)) is not None:
            return cached
        self.ops.append(op)
        self.wires.append(cmd)
        response=self.one(cmd)
        if not kw.get("writes"):
            B.store_read(cmd,response)
        return response

    def one(self, cmd):
        op,_,args=cmd.partition(":")
        d=dict(w.split("=",1) for w in args.split(":") if "=" in w)
        r=dict(ok=True, id=32, pid=71, thread=72, read_only=True)
        if op=="read_batch":
            wires=[bytes.fromhex(w).decode() for w in d["items"].split(",")]
            answers=[self.one(w) for w in wires]
            if self.bad_positions and len(wires)==4:
                answers[-1]["expected_root"]="ffff"
                answers[-1]["after"]["position_seconds"] = -500
            if self.bad_packet:
                answers.pop()
            return dict(r,read_batch=True,items=answers)
        if op=="status":
            return dict(r,bridge_variant="multi_candidate_v1",build_id=P.build_id,diagnostic_operations=list(self.capabilities))
        if op==GATE:
            return dict(r,registry=dict(available=True,active_project_root=self.current),registry_stable=True,
                        broker_matches_active_root=True,broker_project_root=self.current)
        if op=="transport_status":
            return dict(r,**self.state())
        if op=="inspect_time_grid":
            return {**r,**GRID}
        if op==LOC:
            return dict(r,expected_root=d["expected_root"],verified=True,readback_observed=True,submitted=False,
                        after=dict(self.state(),left_seconds=1.,right_seconds=3.,metronome_enabled=False,
                                   cycle_enabled=False))
        if op=="inspect_project_read_batch":
            assert bytes.fromhex(d["requests"]).decode()=="inspect_time_grid"
            return dict(r,same_project_and_history_verified=True,batch_capture_complete=True,requested_count=1,
                        captured_count=1,replies=[dict(operation="inspect_time_grid",native_reply_json=json.dumps(GRID))])
        if op=="inspect_project_native_coordinates":
            rows=[]
            for v in d["values"].split(","):
                if v.startswith("b"):
                    if self.bad_bars:
                        return dict(r,ok=False)
                    bars=list(map(int,v[1:].split(".")))
                    bar,beat=bars[:2]
                    tick=bars[2] if len(bars)>2 else 0
                    row=dict(input_kind="bars_beats",requested_bar=bar,requested_beat=beat,requested_tick=tick)
                    t=(bar-1)*1920+(beat-1)*480+tick
                else:
                    row={}
                    t=float(v)
                rows.append(dict(row,ok=True,requested_native=t,native_absolute_coordinate=t,
                                 returned_native_absolute=t,native_roundtrip_exact=True,project_seconds=t/960))
            return dict(r,expected_root=self.current,coordinate_space="project_absolute",anchor_unchanged=True,
                        tempo_frame_unchanged=True,current_project_unchanged=True,history_unchanged=True,
                        mapper_binding={"map_interface":"ab","project_root":self.current},results=rows)
        if op in ("set_transport_position","set_transport_locators"):
            before=self.state()
            if op=="set_transport_position":
                self.seconds=float(d["seconds"])
            after=dict(self.state(),**{k:float(v) for k,v in d.items() if k.endswith("_seconds")})
            return dict(r,before=before,after=after,submitted=True,effect_verified=True)
        if op in ("transport_play","transport_stop"):
            self.playing=op=="transport_play"
            return dict(r,accepted=True,completed=True,same_project=True,**self.state())
        raise AssertionError(cmd)


def cases():
    return {
        "seconds": ("set_position",dict(seconds=1.875)), "tick": ("set_position",dict(position={"project_tick":25.5})),
        "bar": ("set_position",dict(position="9:1")), "locators": ("set_locators",dict(left="2:1",right="7:2:240")),
        "mixed": ("set_locators",dict(left={"project_seconds":1.5},right="8:1")),
        "status": ("status",{}),"read":(None,{}), "play":("play",{}), "stop_idle":("stop",{})}


def measure():
    results={}
    for name,(action,args) in cases().items():
        f=Frame()
        out=f.c.transport_control(action,**args) if action else f.c.transport_read()
        results[name]=dict(out=out,ops=f.ops)
    return results


class TransportCases(TestCase):
    def setUp(self):
        for registry in [H._PROJECT_CACHE,H._READ_BATCH_BRIDGE]:
            self.enterContext(patch.dict(registry,{},clear=True))
        self.enterContext(patch.object(transaction,"READ_BATCH",True))

    def test_single_read_complete_current_snapshot(self):
        f=Frame()
        for sec in (1.,9.75):
            f.seconds=sec
            out=f.c.transport_read()
            self.assertEqual(out["position_seconds"], sec)
            self.assertEqual(out["locators_and_punch"]["position_seconds"],sec)
            self.assertEqual(out["locators_and_punch"]["left_seconds"],1.)
            self.assertEqual(out["bpm"],120.)
            self.assertIs(out["metronome_enabled"],False)
        self.assertEqual(f.ops,["read_batch","read_batch"])

    def test_mismatch_and_optional_packet_fallback(self):
        f=Frame()
        f.bad_positions=True
        self.assertEqual(f.c.transport_read()["locators_and_punch"]["position_seconds"],1.)
        self.assertEqual(f.ops,["read_batch",LOC])
        f.bad_positions=False
        f.current="b2"
        out=f.c.transport_read()
        self.assertEqual(out["project_id"],"71.72.b2")
        self.assertIn("expected_root=b2",f.wires[-1])

    def test_attached_project_guard(self):
        f=Frame()
        f.current="b2"
        f.expected_project_id=P.id
        self.assertRaises(BridgeError,f.c.transport_read)
        self.assertEqual(f.writes,[])

    def test_legacy_and_partial_packets(self):
        for caps in [CAPS-{"read_batch"},CAPS]:
            f=Frame(caps)
            f.bad_packet=True
            self.assertEqual(f.c.transport_read()["position_seconds"],1.)
            self.assertEqual(f.ops[-1],LOC)
            self.assertEqual(f.writes,[])

    def test_bars_ticks_same_snapshot_and_seconds(self):
        for name,(action,args) in cases().items():
            if action not in ("set_position","set_locators"):
                continue
            f=Frame()
            out=f.c.transport_control(action,**args)
            self.assertEqual(out["status"],"applied")
            self.assertTrue(out["effect_verified"])
            self.assertEqual(len(f.writes),1)
            self.assertEqual(len(f.ops),1 if name=="seconds" else 2)
            if name=="locators":
                self.assertEqual((out["after"]["left_seconds"],out["after"]["right_seconds"]),(2.,12.75))
            if name=="tick":
                self.assertEqual(out["after"]["position_seconds"],25.5/960)

    def test_bar_fallback_combines_both_ticks(self):
        for caps in [CAPS-{"inspect_mixconsole_history"},CAPS]:
            f=Frame(caps)
            f.bad_bars=True
            out=f.c.transport_control("set_locators",left="3:1",right="8:1")
            self.assertTrue(f.wires[-2].endswith(":values=3840,13440"), f.wires)
            self.assertEqual(out["after"]["right_seconds"],14.)

    def test_explicit_seconds_and_invalid_order(self):
        f=Frame()
        f.c.transport_control("set_position",seconds=0,position="invalid")
        self.assertEqual(f.seconds,0)
        self.assertRaises(ValueError,f.c.transport_control,"set_locators",left="5:1",right_seconds=0)
        self.assertEqual(len(f.writes),1)

    def test_manual_change_inside_batch(self):
        f=Frame()
        with B.batch() as scope:
            scope.build52=True
            self.assertFalse(T._read(f)["playing"])
            f.playing=True
            self.assertTrue(T._read(f)["playing"])
            self.assertEqual(f.c.transport_control("stop")["status"],"applied")
            self.assertEqual(f.writes,["transport_stop"])
