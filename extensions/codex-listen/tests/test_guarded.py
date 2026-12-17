"""Offline D97 phrase-guard regression. Use python -B -I -S tests/test_guarded.py -v.

No installed packages, live host, named mappings, Windows events or mailbox.
The client source talks only to a per-test byte buffer and a scripted peer.
These are contract/timing tests, not evidence of native host performance.
"""
import contextlib
import importlib.util
import os
from pathlib import Path
import re
import struct
import sys
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
fixture = ROOT / "tests" / "test_phrase.py"
spec = importlib.util.spec_from_file_location("_isolated_d97_fixture", fixture)
base = importlib.util.module_from_spec(spec)
exec(compile(fixture.read_bytes(), str(fixture), "exec"), base.__dict__)
assert __debug__, "Run without -O"
GUID = "{01234567-89ab-cdef-0123-456789abcdef}"
P = base.PROJECT
P.wire = f"expected_pid={P.pid}:expected_root={P.root}"
P.supports = lambda key: key in ("transport_phrase_begin","set_transport_playback")
PREFIX = "transport_phrase_begin:" + P.wire + ":ticket="
NAME = "Local\\CubasePhrase-"
CLOCK = 10_000_000
TRACE = []


def now():
    return time.perf_counter_ns() // 100


def disabled(*args, **kwargs):
    raise AssertionError("No external access in isolated test")


class Ticket(bytearray):
    """Anonymous, process-local ABI bytes. Client and peer share a single object."""
    closed = False

    def put(self, offset, fmt, value):
        struct.pack_into("<"+fmt, self, offset, value)

    def get(self, offset, fmt="I"):
        return struct.unpack_from("<"+fmt, self, offset)[0]

    def close(self):
        self.closed = True

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()


class Peer(base.Host):
    def __init__(self, mode="normal"):
        self.tickets, self.history, self.threads = {}, [], []
        self.failures, self.external_attempts, self.events = [], [], []
        self.current = None
        self.delay = {"slow_reply":1.25, "delayed_cancel":.70, "delayed_timeout":.70}.get(mode)
        mode = {"delayed_cancel":"cancel_play","delayed_timeout":"no_new_audio"}.get(mode, mode)
        self.maps = base.module("mmap", mmap=self.open_map, ACCESS_WRITE=2)
        maker = base.module

        def stub(name, **fields):
            if name=="cubase_mcp.core.mailbox":
                fields.update(EVENTS=SimpleNamespace(pair=self.no_events), NativeMailbox=disabled)
            if name=="_fake.capture":
                fields.update(now=now, freq=SimpleNamespace(value=CLOCK), mapping=disabled,
                              switch=disabled, identity=disabled)
            return maker(name, **fields)

        with patch.object(base, "module", stub), patch.dict(sys.modules, {"mmap":self.maps}):
            super().__init__(mode)
        self.mocks["mmap"] = self.maps
        self.source.update(id=GUID, generation=1, label_version=31, host_pid=P.pid)
        self.epoch=7

    def seek(self,session,project,op,seconds,*,stopped_at):
        if self.mode=="take_at_restore" and seconds==self.origin:
            self.state["position_seconds"]=.918
        if self.mode=="take_at_locate" and seconds!=self.origin:
            self.state["position_seconds"]=.731
        if self.state["position_seconds"]!=stopped_at:
            return dict(status="refused",error="transport_changed_after_stop")
        return super().seek(session,project,op,seconds)

    def no_events(self,pid):
        assert pid==P.pid
        self.events.append(pid)
        return None

    def open_map(self, fileno, length, tagname=None, **kw):
        assert fileno==-1 and length==256
        assert re.fullmatch(re.escape(NAME)+r"[0-9a-fA-F]{32}",tagname)
        assert tagname not in self.tickets, "one fresh ticket per pass"
        block=Ticket(length)
        self.tickets[tagname]=block
        return block

    def latest(self,src):
        h=super().latest(src)
        if self.mode in ("cancel_then_expire","expire_during_cancel") and self.running and self.block==1:
            self.cancel.set()
            if self.mode=="expire_during_cancel":
                return dict(status="source_changed")
        if self.mode=="expired_after_stop" and self.pass_no and not self.running:
            return dict(status="source_changed")
        if "serial" in h:
            h["cursor"]=f"{GUID}:1:{h['serial']}"
        return h

    def audio(self,src,secs,bars,loop,age,cursor,whole,**kwargs):
        assert cursor==f"{GUID}:1:{self.first}"
        res=super().audio(src,secs,bars,loop,age,f"fake:1:{self.first}",whole,**kwargs)
        if self.current is not None:
            self.current["last_pcm"]=time.monotonic()
        return res

    def responder(self, ticket, record):
        """An independent fake Stop dispatcher. Never reads the client mailbox."""
        try:
            deadline=time.monotonic()+4
            while not ticket.get(120):
                if time.monotonic()>=deadline:
                    raise AssertionError("ticket never signalled")
                time.sleep(.001)
            signal=ticket.get(120)
            record.update(signal=signal, signal_seen=time.monotonic(),
                          watch_epoch=ticket.get(164),watch_serial=ticket.get(168,"Q"))
            assert signal in (1,2,3)
            if signal==2:
                ticket.put(124,"I",8)
                return
            if self.mode=="cancel_then_expire":
                # The native side sees a different tap before executing a
                # cleanup, even if the worker already saw the cancellation.
                ticket.put(124,"I",5)
                return
            if signal==3 and self.mode=="no_new_audio":
                # Mirrors native status noEvidence, no blind Stop without a new callback.
                ticket.put(124,"I",12)
                return
            if signal==1:
                assert record["watch_epoch"]==self.epoch
                assert self.first<record["watch_serial"]<=self.serial
            # Simulate a real operator touching transport between the audio
            # notification and the native side's decision to send Stop.
            if self.mode=="record_before_peer_stop":
                self.state["recording"]=True
            if self.mode=="peer_manual_stop":
                self.state.update(playing=False,position_seconds=.327)
                self.running=False
            if self.mode=="peer_manual_seek":
                self.state["position_seconds"]=6.4
            if self.mode in ("record_before_peer_stop","peer_manual_stop","peer_manual_seek","peer_reject"):
                ticket.put(124,"I",6 if self.mode!="peer_reject" else 7)
                return
            ticket.put(136,"d",float("nan") if self.mode=="bad_position" else self.state["position_seconds"])
            ticket.put(144,"q",1 if self.mode=="stale_clock" else now())
            ticket.put(152,"Q",self.serial-1 if self.mode=="old_witness" else self.serial)
            ticket.put(160,"I",self.epoch+1 if self.mode=="wrong_epoch" else self.epoch)
            ticket.put(124,"I",2)
            record["stop_sent"]=time.monotonic()
            self.writes.append("guard_stop")
            if self.mode=="stop_unconfirmed":
                ticket.put(124,"I",9)
                return
            self.running=False
            self.state.update(playing=False,position_seconds=self.frame/base.SR)
            if self.mode=="moved_after_stop":
                self.state["position_seconds"]=6.1
            if self.mode=="record_after_stop":
                self.state.update(playing=True, recording=True)
            ticket.put(124,"I",3)
        except BaseException as e:
            self.failures.append(repr(e))
            ticket.put(124,"I",7)

    def call(self,op,writes):
        if not op.startswith(PREFIX):
            self.external_attempts.append(op.split(":")[0])
            raise AssertionError("No ordinary transport fallback for a guarded dispatch")
        assert writes and threading.current_thread() is base.MAIN
        key=op.removeprefix(PREFIX)
        assert re.fullmatch(r"[0-9a-fA-F]{32}",key)
        ticket=self.tickets[NAME+key]
        assert ticket.get(120)==ticket.get(124)==0 and not ticket.closed
        header=struct.unpack_from("<6IQQ4dq40s",ticket)
        assert header[:8]==(0x37395043,1,P.pid,os.getpid(),self.source["generation"],0,
                            self.source["label_version"],self.serial)
        assert header[8:12]==(base.SR,self.state["position_seconds"],self.state["left_seconds"],self.state["right_seconds"])
        assert header[12]>header[9]*base.SR and header[13].rstrip(b"\0").decode("ascii")==GUID
        record={"begin":time.monotonic()}
        self.current=record
        self.history.append(record)
        rid=1000+len(self.history)
        ticket.put(128,"Q",rid)
        if self.mode=="refuse_begin":
            self.writes.append("guard_begin")
            ticket.put(124,"I",4)
            return dict(id=rid,pid=P.pid,thread=P.thread,ok=False,accepted=False,same_project=True,
                        recording=False,build_id=P.build_id,error="rejected")
        ticket.put(192,"q",now())
        ticket.put(124,"I",1)
        response=super().call("transport_play",writes=True)
        self.writes[-1]="guard_begin"
        worker=threading.Thread(target=self.responder,args=(ticket,record),name="FakeGuardStop",daemon=True)
        self.threads.append(worker)
        worker.start()
        if self.delay:
            # Block only the simulated primary command, never the tap reader.
            time.sleep(self.delay)
        if self.mode=="late_play_id_mismatch":
            worker.join(.5)
        if self.mode in ("mismatched_play_id","late_play_id_mismatch"):
            rid+=1
        record["reply"]=time.monotonic()
        response["id"]=rid
        return response

    def run(self,*args,**kwargs):
        try:
            return super().run(*args,**kwargs)
        finally:
            for thread in self.threads:
                thread.join(5)
                if thread.is_alive():self.failures.append("simulator did not finish")
            assert not self.failures,self.failures
            assert not self.external_attempts,self.external_attempts


class GuardTests(unittest.TestCase):
    def invoke(self,mode,*args,**kwargs):
        h=Peer(mode)
        meta,clips=h.run(*args,**kwargs)
        for r,step in zip(h.history,meta.get("passes",[])):
            seq={key+"_ms":round((value-r["begin"])*1000,3) for key,value in r.items()
                 if key in ("last_pcm","signal_seen","stop_sent","reply")}
            fields=("audio_ready_ms","native_play_dispatch_ms","stop_dispatch_ms","stop_trigger",
                    "audio_ready_to_stop_dispatch_ms","stop_confirmed_ms","play_reply_ms","stop_ticket_status")
            observed={k:step[k]for k in fields if k in step}
            TRACE.append(dict(scenario=mode,signal=r.get("signal"),status=meta["status"],
                              client_clock=observed,peer_clock=seq))
        if any("signal" in r for r in h.history):
            self.assertTrue(h.events,"No wake-up through the fake EVENTS.pair")
        self.assertTrue(all(t.closed for t in h.tickets.values()))
        self.assertLessEqual(h.writes.count("guard_stop"),h.writes.count("guard_begin"))
        return h,meta,clips

    def test_stop_before_1250ms_play_reply(self):
        h,m,clips=self.invoke("slow_reply")
        self.assertEqual(m["status"],"ok",m)
        self.assertEqual(h.writes,["locate","guard_begin","guard_stop","restore"])
        self.assertEqual(clips[0][1],base.pcm(200,232))
        r,=h.history
        self.assertEqual(r["signal"],1)
        self.assertGreaterEqual(r["reply"]-r["begin"],1.245)
        self.assertGreaterEqual(r["stop_sent"],r["last_pcm"])
        self.assertLess(r["stop_sent"]-r["begin"],.9)
        self.assertGreater(r["reply"]-r["stop_sent"],.30)
        self.assertTrue(m["restored"])
        step=m["passes"][0]
        self.assertEqual(step["stop_trigger"],"audio_witness")
        self.assertLess(step["stop_dispatch_ms"],step["play_reply_ms"])
        self.assertGreaterEqual(step["audio_ready_to_stop_dispatch_ms"],0)

    def test_batch_fresh_ticket_and_exact_audio_in_requested_order(self):
        h,m,clips=self.invoke("batch",None,None,ranges=[dict(start=.6,end=.67),
                          dict(start=.2,end=.397),dict(start=.397,end=.432)])
        self.assertEqual(m["status"],"ok",m)
        self.assertEqual(h.writes,["locate","guard_begin","guard_stop","restore"]*2)
        self.assertEqual(len(h.tickets),2)
        self.assertEqual([r["signal"]for r in h.history],[1,1])
        self.assertEqual([raw for _,raw in clips],[base.pcm(a,b) for a,b in ((600,670),(200,397),(397,432))])

    def test_takeover_or_native_refusal_does_not_issue_another_command(self):
        for mode in ("record_before_peer_stop","peer_manual_stop","peer_manual_seek",
                     "peer_reject","refuse_begin","stop_unconfirmed","moved_after_stop","record_after_stop"):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode)
                self.assertNotEqual(m["status"],"ok",m)
                self.assertFalse(clips)
                self.assertEqual(h.writes.count("guard_begin"),1)
                if mode in ("record_before_peer_stop","peer_manual_stop","peer_manual_seek","peer_reject","refuse_begin"):
                    self.assertNotIn("guard_stop",h.writes)
                self.assertNotIn("restore",h.writes)

    def test_play_reply_identity_does_not_match_ticket(self):
        for mode in ("mismatched_play_id","late_play_id_mismatch"):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode)
                self.assertNotEqual(m["status"],"ok",m)
                self.assertFalse(clips)
                self.assertEqual(h.writes.count("guard_begin"),1)
                self.assertNotIn("restore",h.writes)
                r,=h.history
                if mode=="mismatched_play_id" and r.get("reply",0)<r.get("last_pcm",float("inf")):
                    self.assertNotIn("guard_stop",h.writes)
                    self.assertEqual(r["signal"],2)
                if mode=="late_play_id_mismatch":
                    self.assertEqual(h.writes.count("guard_stop"),1)

    def test_cancel_vs_tap_expiry_does_not_stop_foreign_source(self):
        for mode in ("expire_during_cancel","cancel_then_expire"):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode,.2,.34)
                self.assertNotEqual(m["status"],"ok",m)
                self.assertFalse(clips)
                self.assertEqual(h.writes,["locate","guard_begin"])
                sig=h.history[0]["signal"]
                if mode=="expire_during_cancel": self.assertEqual(sig,2)
                else: self.assertIn(sig,(2,3))

    def test_stale_receipts_after_stop_do_not_allow_restore(self):
        for mode in ("expired_after_stop","bad_position","stale_clock","wrong_epoch","old_witness"):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode)
                self.assertNotEqual(m["status"],"ok",m)
                self.assertFalse(clips)
                self.assertEqual(h.writes,["locate","guard_begin","guard_stop"])

    def test_give_up_on_discontinuity_or_changed_ownership(self):
        for mode in ("changed_owner","restart","rewind","seek_or_gap"):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode,.2,.312)
                self.assertNotEqual(m["status"],"ok",m)
                self.assertFalse(clips)
                self.assertEqual(h.writes,["locate","guard_begin"])
                self.assertEqual(h.history[0]["signal"],2)

    def test_cancel_and_timeout_use_cleanup_without_audio(self):
        for mode in ("cancel_play","no_new_audio"):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode,.2,.32,grace=.12)
                self.assertNotEqual(m["status"],"ok",m)
                self.assertFalse(clips)
                self.assertEqual(h.history[0]["signal"],3)
                self.assertEqual(h.writes.count("guard_begin"),1)
                self.assertEqual(h.writes.count("guard_stop"),int(mode!="no_new_audio"))
                if mode=="no_new_audio":
                    self.assertEqual(m['passes'][0]['native_stop']['state'],'no_audio_evidence_stop_not_sent')

    def test_cancel_or_timeout_before_delayed_play_reply(self):
        for mode in ("delayed_cancel","delayed_timeout"):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode,.2,.32,grace=.12)
                self.assertNotEqual(m["status"],"ok",m)
                self.assertFalse(clips)
                r,=h.history
                self.assertEqual(r["signal"],3)
                self.assertLess(r["signal_seen"],r["reply"])
                if mode=="delayed_timeout":
                    self.assertEqual(h.writes,["locate","guard_begin"])
                    self.assertEqual(m['passes'][0]['native_stop']['state'],'no_audio_evidence_stop_not_sent')
                    continue
                self.assertEqual(h.writes,["locate","guard_begin","guard_stop","restore"])
                self.assertLess(r["stop_sent"],r["reply"])
                self.assertEqual(m["passes"][0]["stop_trigger"],"cleanup")

    def test_takeover_inside_native_position_write(self):
        for mode,where in (("take_at_locate",.731),("take_at_restore",.918)):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode)
                self.assertEqual(m["status"],"incomplete")
                # A cursor takeover *after* a verified pass must not lose the pass.
                expected = [0] if mode == "take_at_restore" else []
                self.assertEqual(m["delivered_indexes"],expected)
                self.assertEqual([x["index"] for x,_ in clips],expected)
                self.assertFalse(m["restored"])
                self.assertEqual(h.state["position_seconds"],where)
                self.assertNotIn("restore",h.writes)
                if mode=="take_at_locate":self.assertFalse(h.writes)

    def test_no_guard_on_user_owned_transport(self):
        for mode in ("record_at_arm","user_at_arm","unsolicited_play","record_before_locate"):
            with self.subTest(mode=mode):
                h,m,clips=self.invoke(mode)
                self.assertNotEqual(m["status"],"ok",m)
                self.assertFalse(clips)
                self.assertFalse(h.history)
                self.assertNotIn("restore",h.writes)


if __name__=="__main__":
    unittest.main()
