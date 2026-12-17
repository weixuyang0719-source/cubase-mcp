"""Isolated phrase.py regression. Run with python -B -I -S test_phrase.py -v.

Only the exact phrase.py source below is loaded. In particular, neither the live
capture package nor the installed cubase_mcp or mailbox are imported.
"""
import contextlib
import hashlib
import importlib.util
import math
from pathlib import Path
import struct
import sys
import threading
import time
from types import ModuleType, SimpleNamespace
import unittest
from unittest.mock import patch

FILE = Path(__file__).resolve().parents[1] / "gpt/phrase.py"
SOURCE = FILE.read_bytes()
SR, BLOCK, CAPACITY = 1000, 16, 64
MAIN = threading.current_thread()
PROJECT = SimpleNamespace(id="sandbox", pid=17, thread=31, root="abc", build_id="1234abcd5678ef90")


def pcm(a, b):
    return b"".join(struct.pack("<ff", i / 8192, -i / 8192) for i in range(a,b))


def module(name, **members):
    m = ModuleType(name)
    m.__dict__.update(members)
    m.__path__ = []  # no filesystem fallback for any stub package
    return m


def only(name, seq):
    (found,) = (s for s in seq if s["source"]==name)
    return found


def simulated(h):
    timer = SimpleNamespace(summary=lambda: dict(exchanges=1, round_trip_ms=0,
        native_ms=0, native_measured=True, max_handler_ms=0))
    # Install every source and host substitute before even compiling the SUT.
    capture = module("_fake.capture", sources=h.sources, latest=h.latest, snapshot=h.audio, SLOTS=128)
    listen = module("_fake.listen", find=lambda seq,name:only(name,seq),
                    reply=lambda meta,clips=(),delivery="audio":(meta,clips))
    batch = module("cubase_mcp.core.batch_scope",
                   timing_capture=lambda:contextlib.nullcontext(timer),
                   fresh_reads=contextlib.nullcontext)
    host = module("cubase_mcp.core.host", active_project=lambda s:PROJECT)
    ops = module("cubase_mcp.adapters.transport_ops",
        _read_scoped_transport_snapshot=h.transport, set_transport_seconds=h.seek, extended_transport=h.toggle)
    mocks = [capture, listen, module("_fake",capture=capture,listen=listen),
        module("cubase_mcp"), module("cubase_mcp.core",batch_scope=batch), batch, host,
        module("cubase_mcp.core.mailbox",NativeMailbox=lambda *a,**kw: (_ for _ in ()).throw(
            AssertionError("No external mailbox in this test"))),
        module("cubase_mcp.adapters"), ops]
    spec = importlib.util.spec_from_file_location("_fake.phrase", FILE)
    phrase = importlib.util.module_from_spec(spec)
    h.mocks={m.__name__:m for m in mocks}
    with patch.dict(sys.modules,h.mocks):
        exec(compile(SOURCE, str(FILE), "exec"), phrase.__dict__)
    return phrase


class Host:
    """Latest advances one synthetic block per reader poll; no live entry points."""
    def __init__(self, mode="normal"):
        self.mode = mode
        self.source = dict(id="fake", source="mix", sample_rate=SR, host_pid=PROJECT.pid,
                           enabled=True, owned=True, generation=1)
        self.mailbox = SimpleNamespace(session=self.session)
        self.writes, self.calls, self.reads, self.audio_reads = [], 0, 0, []
        self.state = dict(playing=False, recording=False, position_seconds=.052,
                          cycle_enabled=False,left_seconds=0.,right_seconds=9.)
        self.origin = self.state["position_seconds"]
        self.serial = self.block = self.epoch = self.pass_no = 0
        self.frame = self.head = self.first = 0
        self.cancel, self.audio_done = threading.Event(), threading.Event()
        self.armed = self.running = False
        self.command_override={}
        self.sut = simulated(self)

    def sources(self):
        return [self.source.copy()]

    @contextlib.contextmanager
    def session(self):
        if threading.current_thread() is not MAIN:
            raise AssertionError("audio reader touched mailbox")
        self.calls+=1
        yield self

    @staticmethod
    def _positions_seconds(session, project, coords, arg):
        return [v["project_tick"]/960 if "project_tick" in v else v["project_seconds"] for v in coords]

    def transport(self,session,project,require_flag):
        self.reads+=1
        if self.reads==2 and self.mode=="user_before_locate":
            self.state["position_seconds"] = 4
        if self.reads==2 and self.mode=="record_before_locate":
            self.state["recording"]=True
        if self.pass_no and self.running:
            if self.mode=="manual_seek": self.state["position_seconds"] = 8
            if self.mode=="manual_stop": self.state.update(playing=False,position_seconds=.454)
            if self.mode=="manual_cycle": self.state.update(left_seconds=.07,cycle_enabled=True)
            if self.mode=="manual_record": self.state["recording"]=True
        if self.mode=="pending_stop" and self.writes and self.writes[-1]=='stop':
            self.state["playing"] = self.pending > 0
            self.pending-=1
        return self.state.copy(),None

    def toggle(self,session,op,*,expected_root,project):
        assert expected_root == PROJECT.root and project is PROJECT and op=="toggle_cycle"
        self.writes.append("toggle_cycle")
        self.state["cycle_enabled"]=not self.state["cycle_enabled"]
        return dict(status="applied", request_id=5101)

    def seek(self,session,project,op,seconds):
        assert op=="set_position" and project is PROJECT
        self.writes.append("restore" if seconds==self.origin else "locate")
        self.state["position_seconds"]=seconds
        if self.mode=="cancel_at_locate" and seconds!=self.origin: self.cancel.set()
        return dict(status="applied",request_id=101,after=self.state.copy())

    def call(self,op,writes):
        assert writes and threading.current_thread() is MAIN
        verb = op.removeprefix("transport_")
        self.writes.append(verb)
        if verb=="play":
            self.pass_no+=1
            self.block=0
            self.first=self.serial
            self.frame=self.head=round(self.state["position_seconds"]*SR)
            self.state["playing"]=True
            self.running=True
            if self.mode=="unknown_play": raise TimeoutError("play_lost")
            if self.mode=="wrong_project":
                return dict(id=110,pid=PROJECT.pid,thread=PROJECT.thread,accepted=True,same_project=False)
            if self.mode=="play_refused":
                self.running=False
                self.state["playing"]=False
                return dict(id=111,pid=PROJECT.pid,thread=PROJECT.thread,accepted=False,same_project=True)
            if self.mode=="slow":
                if not self.audio_done.wait(1): raise RuntimeError("No early audio")
                time.sleep(.025) # playback acknowledgment intentionally behind the reader
        elif verb=="stop":
            if self.mode=="unknown_stop": raise TimeoutError("stop_lost")
            self.running=False
            self.pending=1
            self.state.update(playing=False,position_seconds=self.frame/SR)
            if self.mode=="stop_at_cursor": self.state["position_seconds"]=self.head/SR
            if self.mode=="move_after_stop": self.state["position_seconds"]=5.4
        else: raise AssertionError(op)
        response=dict(id=100+len(self.writes),pid=PROJECT.pid,thread=PROJECT.thread,
                      ok=True,build_id=PROJECT.build_id,recording=self.state["recording"],
                      same_project=True,accepted=True,completed=False)
        response.update(self.command_override.get(verb,{}))
        return response

    def latest(self,src):
        worker = threading.current_thread() is not MAIN
        if not worker and self.mode=="unsolicited_play" and "locate" in self.writes and not self.pass_no:
            # Start after the last transport snapshot, before our Play dispatch.
            if self.armed:
                self.serial=1
                self.head=224
                self.state.update(playing=True,position_seconds=.224)
                return dict(status="ok",state="playing",serial=1,cursor="fake:1:1",end_sample=self.head,
                            capacity_frames=CAPACITY,epoch=0,n=BLOCK,age_s=.01,deferred_frames=0,end_seconds=.224)
            self.armed=True
        if self.mode=="owner_lost_preflight" and not self.writes: return dict(status="source_changed")
        if not worker and self.mode in ("user_at_arm","record_at_arm","stale_playing") and not self.pass_no and "locate" in self.writes:
            self.serial=11
            self.head=240
            if self.mode!="stale_playing":
                self.state.update(playing=True,recording=self.mode=="record_at_arm",position_seconds=.240)
            return dict(status="ok",state="playing",serial=self.serial,cursor="fake:1:11",end_sample=self.head,
                        capacity_frames=CAPACITY,epoch=0,n=BLOCK,age_s=.01,deferred_frames=0,end_seconds=.240)
        if not worker and self.mode=="owner_lost" and not self.pass_no and "locate" in self.writes:
            return dict(status="source_changed")
        if worker and self.running and self.mode!="no_new_audio":
            self.serial+=1
            self.block+=1
            self.head+=BLOCK
            self.state["position_seconds"]=self.head/SR
            if self.mode=="cancel_play": self.cancel.set()
            if self.block==2 and self.mode=="restart": self.epoch+=1
            if self.block==2 and self.mode=="changed_owner": return dict(status="source_changed")
            if self.block==2 and self.mode=="rewind": self.head-=BLOCK*2
            if self.block==2 and self.mode=="lost_capture": return dict(status="capture_unavailable")
            if self.block==2 and self.mode=="seek_or_gap": self.head+=BLOCK
        return dict(status="ok" if self.serial else "no_audio",serial=self.serial,epoch=self.epoch,
                    cursor=f"fake:1:{self.serial}",capacity_frames=CAPACITY,
                    state="playing" if self.running else "stopped",n=BLOCK,age_s=0.,
                    end_sample=self.head,end_seconds=self.head/SR,deferred_frames=0)

    def audio(self,src,secs,bars,loop,age,cursor,whole,*,start_seconds,end_seconds):
        assert threading.current_thread() is not MAIN and whole
        assert cursor==f"fake:1:{self.first}", (cursor,self.first)
        a,b=(math.floor(x*SR+.5+1e-9) for x in (start_seconds,end_seconds))
        assert self.frame<=a<b<=self.head and self.head-a<=CAPACITY, (self.frame,a,b,self.head)
        self.audio_reads.append((a,b))
        if self.mode=="failed_second" and self.pass_no==2: return dict(status="overwritten")
        if self.mode=="seek_or_gap": return dict(status="seek_or_gap")
        raw=pcm(a,b)
        first=self.first+(a-self.frame)//BLOCK+1
        last=self.first+(b-self.frame-1)//BLOCK+1
        if len(self.audio_reads)==2:
            if self.mode=="bad_pcm": raw=bytes(8)+raw[8:]
            if self.mode=="bad_serial":first+=1
            if self.mode=="bad_frames":raw=raw[:-8]
            if self.mode=="bad_position":a+=1
        if self.mode=="memory":raise MemoryError("fake exhausted")
        self.audio_done.set()
        return dict(status="ok",frames=b-a,raw=raw,channels=2,
                    spans=[{"from":{"sample":a},"to":{"sample":b}}],
                    start_block=first,end_block=last,prefetch=len(self.audio_reads)==1,
                    continuous_clock=len(self.audio_reads)!=1)

    def run(self,a=.2,b=.232,**kw):
        args=dict(start=a,end=b,ranges=None,start_ppq=None,end_ppq=None,preroll=0.,grace=.75)
        args.update(kw)
        with patch.dict(sys.modules,self.mocks):
            return self.sut.run(self,"mix",**args,delivery="audio",cancel=self.cancel,
                                clock=time.monotonic(),stats={})


class Tests(unittest.TestCase):
    def success(self,h,res,slices,passes=1):
        meta,clips=res
        self.assertEqual(meta["status"],"ok",meta)
        self.assertTrue(meta["restored"])
        self.assertEqual(h.state["position_seconds"],h.origin)
        self.assertEqual(h.writes,["locate","play","stop","restore"]*passes)
        self.assertEqual(len(clips),len(slices))
        for i,((m,raw),(a,b)) in enumerate(zip(clips,slices)):
            self.assertEqual(m["index"],i)
            self.assertEqual(m["frames"],b-a)
            self.assertEqual(raw,pcm(a,b))
            self.assertEqual(m["spans"],[{"from":{"sample":a},"to":{"sample":b}}])
        return meta

    def fail_closed(self,h,res,writes=None):
        meta,clips=res
        self.assertNotEqual(meta["status"],"ok",meta)
        self.assertFalse(clips)
        if writes is not None:self.assertEqual(h.writes,writes)
        return meta

    def test_audio_before_host_reply(self):
        h=Host("slow")
        r=self.success(h,h.run(),[(200,232)])["passes"][0]
        self.assertLess(r["audio_ready_ms"],r["play_reply_ms"])

    def test_two_passes_in_user_order(self):
        h=Host()
        self.success(h,h.run(None,None,ranges=[dict(start=.4,end=.449),dict(start=.2,end=.221)]),
                     [(400,449),(200,221)],2)

    def test_overlapping_and_touching_windows_share_dispatch(self):
        h=Host()
        self.success(h,h.run(None,None,ranges=[dict(start=.24,end=.285),dict(start=.2,end=.25),
                     dict(start=.285,end=.305)]),[(240,285),(200,250),(285,305)])

    def test_more_than_three_ring_lengths(self):
        h=Host()
        m=self.success(h,h.run(.2005,.4325,preroll=.013),[(201,433)])
        self.assertGreater(len(h.audio_reads),3)
        for old,new in zip(h.audio_reads,h.audio_reads[1:]):
            self.assertEqual(old[1]-1,new[0])
        self.assertTrue(m["clips"][0]["prefetch"])
        self.assertFalse(m["clips"][0]["continuous_clock"])

    def test_ppq_mapped_once(self):
        h=Host()
        self.success(h,h.run(None,None,start_ppq=.4,end_ppq=.48),[(200,240)])

    def test_corrupt_overlap_never_delivered(self):
        for mode,reason in (("bad_pcm","frame_gap"),("bad_serial","frame_gap"),("bad_frames","range_mismatch"),("bad_position","range_mismatch")):
            with self.subTest(mode=mode):
                h=Host(mode)
                m=self.fail_closed(h,h.run(.2,.309),["locate","play","stop","restore"])
                self.assertEqual(m["reason"],reason)

    def test_second_pass_failure_delivers_only_the_completed_pass_without_retry(self):
        h=Host("failed_second")
        r=h.run(None,None,ranges=[dict(start=.2,end=.24),dict(start=.4,end=.44)])
        m,clips=r
        self.assertEqual(m["status"],"incomplete")
        self.assertEqual(h.writes,["locate","play","stop","restore"]*2)
        self.assertEqual(m["delivered_indexes"],[0])
        self.assertEqual([x["index"] for x,_ in clips],[0])
        self.assertEqual(m["completed_indexes"],[0])
        self.assertEqual(m["reason"],"overwritten")

    def test_interruption_no_replay(self):
        for mode in ("restart","lost_capture","cancel_play","rewind","seek_or_gap","unknown_play","unknown_stop"):
            with self.subTest(mode=mode):
                h=Host(mode)
                self.fail_closed(h,h.run(.2,.305))
                self.assertEqual(h.writes.count("play"),1)
                self.assertLessEqual(h.writes.count("stop"),1)
                if mode in ("rewind","seek_or_gap","unknown_play","restart","lost_capture"):
                    self.assertEqual(h.writes,["locate","play"])
                if mode=="unknown_stop":self.assertEqual(h.writes,["locate","play","stop"])

    def test_ownership_and_host(self):
        for opts in (dict(enabled=False,owned=False),dict(owned=False),dict(host_pid=33)):
            with self.subTest(opts=opts):
                h=Host()
                h.source.update(opts)
                self.fail_closed(h,h.run(),[])
                if not h.source["owned"]:self.assertEqual(h.calls,0)
        h=Host("owner_lost_preflight")
        self.fail_closed(h,h.run(),[])
        h=Host("owner_lost")
        self.fail_closed(h,h.run(),["locate","restore"])
        self.assertEqual(h.state["position_seconds"],h.origin)

    def test_busy_and_user_takeover(self):
        for mode in ("playing","recording","user_before_locate","manual_seek","manual_record",
                     "manual_cycle","manual_stop","move_after_stop"):
            with self.subTest(mode=mode):
                h=Host(mode)
                if mode in ("playing","recording"):h.state[mode]=True
                expected=[] if mode in ("playing","recording","user_before_locate") else ["locate","play"]
                if mode=="move_after_stop":expected.append("stop")
                self.fail_closed(h,h.run(),expected)

    def test_cancel_before_dispatch(self):
        h=Host()
        h.cancel.set()
        self.fail_closed(h,h.run(),[])
        h=Host("cancel_at_locate")
        self.fail_closed(h,h.run(),["locate","restore"])

    def test_stop_pending_and_both_return_preferences(self):
        for mode in ("pending_stop","stop_at_cursor","normal"):
            with self.subTest(mode=mode):
                h=Host(mode)
                self.success(h,h.run(),[(200,232)])

    def test_invalid_intervals_no_transport_writes(self):
        for args in ((.3,.3),(True,.4),(.3,.16),(float("nan"),.2)):
            h=Host()
            self.fail_closed(h,h.run(*args),[])

    def test_user_start_between_locate_and_arming(self):
        for mode in ("user_at_arm","record_at_arm"):
            with self.subTest(mode=mode):
                h=Host(mode)
                self.fail_closed(h,h.run(),["locate"])
                self.assertTrue(h.state["playing"])
                self.assertEqual(h.state["recording"],mode=="record_at_arm")

    def test_unsolicited_start_after_last_transport_snapshot(self):
        h=Host("unsolicited_play")
        self.fail_closed(h,h.run(),["locate"])
        self.assertTrue(h.state["playing"])
        self.assertEqual(h.state["position_seconds"],.224)

    def test_foreign_incomplete_or_recording_reply_does_not_authorize_followup(self):
        for verb in ("play","stop"):
            for fields in (dict(pid=33),dict(thread=42),dict(build_id="other"),
                           dict(ok=False),dict(accepted=False),dict(same_project=False),
                           dict(recording=True),dict(id=0),dict(id=True)):
                with self.subTest(verb=verb,fields=fields):
                    h=Host()
                    h.command_override[verb]=fields
                    writes=["locate","play"]+(["stop"] if verb=="stop" else [])
                    self.fail_closed(h,h.run(),writes)

    def test_recording_before_locate(self):
        h=Host("record_before_locate")
        self.fail_closed(h,h.run(),[])

    def test_no_audio_timeout_avoids_duplicate_start(self):
        h=Host("no_new_audio")
        self.fail_closed(h,h.run(.2,.23,grace=.08),["locate","play","stop","restore"])

    def test_refusal_or_project_change_never_redelivers(self):
        for mode in ("wrong_project","play_refused"):
            with self.subTest(mode=mode):
                h=Host(mode)
                self.fail_closed(h,h.run(),["locate","play"])

    def test_changed_owner_or_memory_during_capture(self):
        for mode in ("changed_owner","memory"):
            with self.subTest(mode=mode):
                h=Host(mode)
                m=self.fail_closed(h,h.run(.2,.319))
                self.assertEqual(h.writes.count("play"),1)
                self.assertLessEqual(h.writes.count("stop"),1)
                if mode=="memory":self.assertEqual(m["reason"],"memory_pressure")
                if mode=="changed_owner":self.assertEqual(h.writes,["locate","play"])

    def test_cycle_temporarily_paused_for_both_passes(self):
        h=Host()
        h.state.update(cycle_enabled=True,left_seconds=.24,right_seconds=.31)
        prior=h.state.copy()
        m,clips=h.run(None,None,ranges=[dict(start=.2,end=.281),dict(start=.4,end=.43)])
        self.assertEqual(m["status"],"ok",m)
        self.assertEqual(h.writes,["toggle_cycle"]+["locate","play","stop","restore"]*2+["toggle_cycle"])
        self.assertTrue(m["cycle_restored"])
        self.assertEqual(h.state,prior)
        self.assertEqual([v for _,v in clips],[pcm(200,281),pcm(400,430)])

    def test_no_cycle_restore_after_record_takes_over(self):
        h=Host("manual_record")
        h.state["cycle_enabled"]=True
        m=self.fail_closed(h,h.run(),["toggle_cycle","locate","play"])
        self.assertFalse(m["cycle_restored"])

    def test_stale_header_does_not_forbid_idle_transport(self):
        h=Host("stale_playing")
        self.success(h,h.run(),[(200,232)])


if __name__=="__main__":
    print("phrase_sha256",hashlib.sha256(SOURCE).hexdigest(),flush=True)
    unittest.main()
