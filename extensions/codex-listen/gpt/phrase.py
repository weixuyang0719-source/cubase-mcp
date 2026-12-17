"""Opt-in one-shot playback. The audio clock, never a command timestamp, selects PCM."""
import math
import time
from contextlib import contextmanager
from threading import Event
from concurrent.futures import ThreadPoolExecutor

from cubase_mcp.core import batch_scope
from cubase_mcp.core.host import active_project
from cubase_mcp.adapters.transport_ops import _read_scoped_transport_snapshot, set_transport_seconds
from . import capture as c
from . import listen

def ms(start):
    return round((time.monotonic()-start)*1000, 3)

class Interrupted(Exception):
    pass

@contextmanager
def measured(row, name):
    t = time.monotonic()
    with batch_scope.timing_capture() as timer:
        try:
            yield
        finally:
            detail = timer.summary()
            row[name] = dict(wall_ms=ms(t), **{k:detail[k] for k in
                ('exchanges','round_trip_ms','native_ms','native_measured','max_handler_ms')})

def position(x):
    if type(x) in (float, int):
        return {'project_seconds': x}
    if x is None or isinstance(x, bool):
        raise ValueError("Give both start and end, e.g. '59:2' to '63:4', or seconds.")
    return x

def intervals(studio, session, project, sr, start, end, ranges, start_ppq, end_ppq):
    if start_ppq is not None or end_ppq is not None:
        if (start is not None or end is not None or ranges is not None
                or not all(type(v) in (float,int) and math.isfinite(v) for v in (start_ppq,end_ppq))):
            raise ValueError("Use one start/end pair, ranges, or both start_ppq and end_ppq.")
        start, end = ({'project_tick': q*480} for q in (start_ppq,end_ppq))
    if ranges is not None:
        if (start is not None or end is not None or not ranges
                or any(not isinstance(r, dict) or set(r) != {'start','end'} for r in ranges)):
            raise ValueError('Use ranges=[{"start":"2:1","end":"3:1"}, ...] or one start/end pair.')
    else:
        ranges = [dict(start=start,end=end)]
    coords = [position(pair[k]) for pair in ranges for k in ('start','end')]
    values = studio._positions_seconds(session, project, coords, None)
    if len(values)!=len(coords) or not all(math.isfinite(t) for t in values):
        raise ValueError("Cubase did not map all requested endpoints.")
    frames = [math.floor(t*sr+.5+1e-9) for t in values]
    work = [(a,b,i) for i,(a,b) in enumerate(zip(frames[::2],frames[1::2]))]
    if any(a>=b for a,b,_ in work):
        raise ValueError('Each phrase must end at least one sample after its start.')
    groups = []
    for a,b,i in sorted(work):
        if not groups or a > groups[-1][1]:
            groups.append([a,b,[]])
        groups[-1][1] = max(groups[-1][1],b)
        groups[-1][2].append((a,b,i))
    return groups

class Buffer:
    """Bounded ring reads with an overlapping witness block at every segment joint."""
    def __init__(self, src, cursor, item):
        self.src, self.cursor = src, cursor
        self.a, self.b, self.index = item
        self.pos, self.parts, self.meta = self.a, [], None

    def collect(self, h):
        if self.pos == self.b or h['end_sample'] <= self.pos:
            return
        end = min(self.b,h['end_sample'])
        # Allow ample space both for ring publication and very small ASIO blocks.
        if end < self.b and end-self.pos < min(h['capacity_frames']//2, c.SLOTS//2):
            return
        sr = self.src['sample_rate']
        start = self.pos - int(self.meta is not None)
        part = c.snapshot(self.src,None,None,False,None,self.cursor,True,
                          start_seconds=start/sr, end_seconds=end/sr)
        if part['status']!='ok':
            raise Interrupted(part['status'])
        raw = part.pop('raw')
        if (part['frames']!=end-start or len(raw)!=8*(end-start)
                or part['spans'][0]['from']['sample']!=start or part['spans'][0]['to']['sample']!=end):
            raise Interrupted('range_mismatch')
        if self.meta is not None:
            old = self.meta
            # Touch the exact same sample in the same published block. Each
            # snapshot already checked every edge inside its own interval.
            if (old['end_block']!=part['start_block'] or self.parts[-1][-8:]!=raw[:8]
                    or old['channels']!=part['channels']):
                raise Interrupted('frame_gap')
            raw = raw[8:]
            part['spans'][0]['from'] = old['spans'][0]['from']
            part['start_block'] = old['start_block']
            part['continuous_clock'] &= old['continuous_clock']
            part['prefetch'] |= old['prefetch']
        self.parts.append(raw)
        self.meta, self.pos = part, end

    def finish(self):
        if self.pos!=self.b or not self.meta:
            raise Interrupted('missing_end')
        sr = self.src['sample_rate']
        data = b''.join(self.parts)
        self.parts.clear()
        meta = dict(self.src, **self.meta)
        meta.update(index=self.index, frames=self.b-self.a,duration_s=round((self.b-self.a)/sr,7),
                    range_seconds=dict(start_seconds=self.a/sr,end_seconds=self.b/sr,unit='project_seconds'),
                    silent=not any(memoryview(data).cast('f')),format='stereo-f32-wav')
        return meta,data

class Ticket:
    """Windows x64, one pass. The D97 UI bridge owns the actual command.
    Each side publishes its body before a single aligned 32-bit signal/state.
    This page contains no audio, project object, callback or command payload.
    """
    terminal = {4:'begin_rejected',5:'source_or_clock_changed',6:'operator_or_project_changed',
                7:'unavailable',8:'abandoned',9:'stop_unconfirmed',10:'host_detached',11:'outcome_unknown',
                12:'no_audio_evidence_stop_not_sent'}

    def __init__(self, project, src, armed, state, located, target, began, first_wanted=0):
        import mmap, os, secrets, struct
        from threading import Lock
        self.lock=Lock()
        self.page = None
        self.pid, self.began = project.pid, began
        self.clock0 = c.now()
        self.zero_ms = (time.monotonic()-began)*1000
        key = secrets.token_hex(16)
        self.wire = 'transport_phrase_begin:'+project.wire+':ticket='+key
        spec = struct.pack('<6IQQ4dq40s',0x37395043,1,self.pid,os.getpid(),src['generation'],0,
                           src['label_version'],armed['serial'],src['sample_rate'],located,
                           state['left_seconds'],state['right_seconds'],target,src['id'].encode('ascii'))
        page = mmap.mmap(-1,256,tagname='Local\\CubasePhrase-'+key)
        try:
            if any(page[:]):
                raise Interrupted('phrase_ticket_collision')
            page[:120] = spec
            struct.pack_into("<q",page,248,first_wanted)  # optional D112 start of requested audio
            self.page = page
        except BaseException:
            page.close()
            raise

    def word(self, offset):
        return int.from_bytes(self.page[offset:offset+4],'little')

    def signal(self, code, head=None):
        import struct
        with self.lock:
            # Withdrawal wins over a late notification from the reader.
            if code!=2 and self.word(120):
                return
            if head is not None:
                struct.pack_into('<IQ',self.page,164,head['epoch'],head['serial'])
            struct.pack_into('<I',self.page,120,code)
        # A wake-up only. The existing periodic tick also checks pending pages.
        try:
            from cubase_mcp.core.mailbox import EVENTS
            pair = EVENTS.pair(self.pid)
            if pair:
                EVENTS.signal(pair)
        except Exception:
            pass

    def match_play(self, reply):
        request_id=int.from_bytes(self.page[128:136],'little')
        if not request_id or request_id!=reply.get('id') or self.word(124)==0:
            raise Interrupted('play_ticket_mismatch_no_replay')

    def close(self,row):
        import struct
        try:
            if self.word(124)<3:
                self.signal(2)
            # Preserve what the bridge actually reported even when the primary
            # reply was lost or the audio reader failed. Never imply confirmation.
            status = self.word(124)
            request_id,_,stamp,serial,epoch = struct.unpack_from('<QdqQI',self.page,128)
            observed=self.terminal.get(status,{0:'not_armed',1:'withdraw_requested',
                                   2:'dispatch_pending',3:'submitted'}.get(status,'unknown'))
            row['native_stop'] = dict(state=observed,plan_request_id=str(request_id) if request_id else None,
                play_reply_matched=bool(request_id and row.get('play_request_id')==str(request_id)),
                stop_confirmed=bool(row.get('stopped')))
            if status>=3:
                # D109 native page tail, valid only after terminal publication.
                # All-zero tail on older bridges. Do not read a pending writer.
                first,first_qpc,observed,end,bits,detail,initial=struct.unpack_from('<qqQqIId',self.page,200)
                if bits&1:
                    row['native_stop'].update(first_sample=first,first_qpc=first_qpc,
                        observed_block=observed,observed_end_sample=end,
                        early_audio=bool(bits&4),early_prefetch=bool(bits&2),
                        crossed_start=bool(bits&8),cursor_witness=bool(bits&16),
                        late_preroll=bool(bits&32),first_block_prefetch=bool(bits&2))
                    if bits&16:
                        row['native_stop']['initial_cursor_seconds']=initial
                if detail:
                    row['native_stop']['detail']={1:'owner_changed',2:'tap_discontinuous_or_source_changed',
                        3:'start_not_covered',4:'audio_predates_request',5:'initial_transport_unavailable_or_recording',
                        6:'initial_play_not_observed',7:'initial_cursor_moved',
                        8:'missing_start_witness',9:'operator_moved_back'}.get(detail,'unknown')
            if status in (3,9,11) and stamp>=self.clock0:
                flags=self.word(184)
                row['native_stop'].update(serial=serial,epoch=epoch,early_audio=bool(flags&1),
                    early_prefetch=bool(flags&2),dispatch_ms=round(self.zero_ms+(stamp-self.clock0)*1000/c.freq.value,3))
        finally:
            self.page.close()

    def receipt(self, row, reason):
        import struct
        if not self.word(120):
            if reason not in ('audio_timeout','cancelled','missing_end','frame_gap') and reason is not None:
                raise Interrupted('external_transport_change_or_missing_witness')
            if not reason:
                raise Interrupted('missing_audio_witness')
            self.signal(3)
        deadline = time.monotonic()+1.5
        while self.word(124)<3:
            if time.monotonic()>=deadline:
                raise Interrupted('stop_outcome_unknown_no_replay')
            time.sleep(.004)
        status = self.word(124)
        row['stop_ticket_status'] = self.terminal.get(status,'submitted' if status==3 else 'unknown')
        play_id,pos,stamp,serial,epoch = struct.unpack_from('<QdqQI',self.page,128)
        if not play_id or str(play_id)!=row.get('play_request_id'):
            raise Interrupted('play_ticket_mismatch_no_replay')
        if status!=3 or not math.isfinite(pos) or stamp<self.clock0:
            raise Interrupted('conditional_stop_'+row['stop_ticket_status'])
        if self.word(120)==1:
            witness_epoch,witness_serial = struct.unpack_from('<IQ',self.page,164)
            if witness_epoch!=epoch or serial<witness_serial:
                raise Interrupted('stop_clock_mismatch')
        row['stop_dispatch_ms'] = round(self.zero_ms+(stamp-self.clock0)*1000/c.freq.value,3)
        start = struct.unpack_from('<q',self.page,192)[0]
        if self.clock0<=start<=stamp:
            row['native_play_dispatch_ms']=round(self.zero_ms+(start-self.clock0)*1000/c.freq.value,3)
        if 'audio_ready_ms' in row:
            row['audio_ready_to_stop_dispatch_ms'] = round(row['stop_dispatch_ms']-row['audio_ready_ms'],3)
        row['stop_trigger'] = 'audio_witness' if self.word(120)==1 else 'cleanup'
        return pos,serial,epoch

def confirm_ticket(s,project,original,located,src,row,ticket,reason):
    sr = src['sample_rate']
    with measured(row,'stop'):
        pos,serial,epoch = ticket.receipt(row,reason)
        deadline = time.monotonic()+1.5
        while True:
            state = snapshot(s,project)
            if state['recording'] or signature(state)!=signature(original):
                raise Interrupted('transport_changed')
            if not state['playing']:
                break
            if time.monotonic()>=deadline:
                raise Interrupted('stop_unconfirmed_no_replay')
            time.sleep(.012)
    row['stopped']=True
    row['stop_confirmed_ms']=ms(ticket.began)
    landed=state['position_seconds']
    if abs(landed-located)>1.1/sr and not pos-.1<=landed<=pos+.5:
        raise Interrupted('cursor_changed')
    if serial:
        waiting = False
        until = time.monotonic()+.15
        while True:
            head=c.latest(src)
            if (head.get('status')!='ok' or head.get('serial',0)<serial or head.get('epoch')!=epoch
                    or head.get('state') not in ('playing','stopped')):
                raise Interrupted('capture_ownership_changed')
            if head['state']=='stopped':
                break
            # The audio callback can trail the native stopped flag.
            if time.monotonic()>=until:
                raise Interrupted('tap_stop_not_observed')
            waiting=True
            time.sleep(.008)
        if waiting:
            state=snapshot(s,project)
            check_idle(state,original,landed,sr)
    return state



def watch(src, armed, buffers, start, timeout, cancel, done, ready, row, ticket=None):
    """Run independently from the mailbox. No host calls, even during slow acknowledgements."""
    last = armed['serial']
    previous = None
    until = start+timeout
    ready.set()
    while not done.is_set():
        head = c.latest(src)
        if head['status'] not in ('ok','no_audio'):
            raise Interrupted(head['status'])
        if head.get('serial',0)>last:
            if not previous:
                row['first_new_audio_ms'] = ms(start)
                row['epoch'] = head['epoch']
            elif head['epoch'] != previous['epoch']:
                raise Interrupted('processing_restart')
            elif head['end_sample'] <= previous['end_sample']:
                raise Interrupted('seek_or_cycle')
            last, previous = head['serial'],head
            if not head['deferred_frames']:
                for item in buffers:
                    item.collect(head)
                if all(item.pos==item.b for item in buffers):
                    row['audio_ready_ms'] = ms(start)
                    if ticket and not done.is_set():
                        ticket.signal(1,head)
                    row['tail_frames_at_capture'] = head['end_sample']-max(x.b for x in buffers)
                    return
        if cancel.is_set() or time.monotonic()>=until:
            if ticket and not done.is_set():
                ticket.signal(3)
            raise Interrupted('cancelled' if cancel.is_set() else 'audio_timeout')
        if previous and head.get('state')=='stopped':
            raise Interrupted('transport_stopped')
        done.wait(.012)
    raise Interrupted('not_submitted')

def snapshot(session,project):
    return _read_scoped_transport_snapshot(session,project,require_flag='cycle_enabled')[0]

def signature(s):
    return (s['cycle_enabled'],s.get('left_seconds'),s.get('right_seconds'))

def check_idle(now, initial, seconds, sr):
    if now['playing'] or now['recording'] or signature(now)!=signature(initial) or abs(now['position_seconds']-seconds)>1.1/sr:
        raise Interrupted('transport_changed')

def seek(session,project,seconds,row,name,stopped_at):
    # The native command repeats this check at the actual position write.
    guard = {'stopped_at':stopped_at} if getattr(project,'supports',lambda _:False)('set_transport_playback') else {}
    r = set_transport_seconds(session,project,'set_position',seconds=seconds,**guard)
    row[name+'_request_id'] = r.get('request_id')
    if r['status'] not in ('applied','unchanged'):
        raise Interrupted(f"{name}_{r['status']}: {r.get('error')}")
    return r['after']

def command(session,project,name,row,ticket=None):
    # A single dispatch. A native pending transition is followed only by reads.
    r = session.call(ticket.wire if ticket else 'transport_'+name,writes=True)
    row[name+'_request_id'] = str(r['id'])
    if (r.get('ok') is not True or type(r.get('id')) is not int or r['id']<=0
            or r.get('build_id') not in (None,project.build_id) or r.get('recording') is True
            or r.get('pid')!=project.pid or r.get('thread')!=project.thread or r.get('same_project') is not True
            or r.get('accepted') is not True):
        raise Interrupted(r.get('error') or (name+'_unconfirmed'))
    if ticket:
        ticket.match_play(r)
    row[name+'_completed_on_dispatch'] = r.get('completed') is True

def restore(studio,project,original,located,began,dispatch,src,armed,row,reason,ticket=None):
    """No speculative transport toggles. An operator's seek/stop wins."""
    sr = src['sample_rate']
    with measured(row,'finish'), studio.mailbox.session() as s:
        guarded = ticket is not None and dispatch=='accepted'
        if guarded:
            state = confirm_ticket(s,project,original,located,src,row,ticket,reason)
        else:
            checking = time.monotonic()
            state = snapshot(s,project)
            row['stop_check_ms'] = ms(checking)
        if state['recording'] or signature(state)!=signature(original):
            raise Interrupted('transport_changed')
        if dispatch == 'unknown':
            raise Interrupted('play_outcome_unknown_no_replay')
        if dispatch == 'accepted' and not guarded:
            # On cancel just after dispatch Cubase may still be starting.
            if not state['playing'] and not row.get('first_new_audio_ms'):
                while time.monotonic()-began<1 and not state['playing']:
                    if state['recording'] or abs(state['position_seconds']-located)>1.1/sr:
                        raise Interrupted('transport_changed')
                    time.sleep(.03)
                    state = snapshot(s,project)
            if reason in ('seek_or_cycle','seek_or_gap','cycle_changed','cycle_boundary','transport_stopped',
                          'processing_restart','source_changed','capture_unavailable','off','owned_by_another_GPT_session'):
                raise Interrupted('external_transport_change')
            if not state['playing'] or state['recording'] or signature(state)!=signature(original):
                raise Interrupted('transport_changed')
            # Protect an intervening manual seek. This guard is independent of sample selection.
            head = c.latest(src)
            if (head['status'] not in ('ok','no_audio')
                    or ('epoch' in row and (head.get('epoch')!=row['epoch'] or head.get('state')=='stopped'))):
                raise Interrupted('capture_ownership_changed')
            now = time.monotonic()
            pos = state['position_seconds']
            if pos < located-1.1/sr or pos>located+(now-began)+.5:
                raise Interrupted('cursor_changed')
            if head['status']=='ok' and head['serial']>armed['serial'] and head.get('state')=='playing':
                # Allow ASIO prefetch and the age of either observation.
                allowance = max(.5,4*head['n']/sr)+head['age_s']+row.get('stop_check_ms',0)/1000
                if abs(pos-head['end_seconds'])>allowance:
                    raise Interrupted('cursor_changed')
            row['stop_dispatch_ms'] = ms(began)
            with measured(row,'stop'):
                command(s,project,'stop',row)
                limit = time.monotonic()+1.5
                while True:
                    state = snapshot(s,project)
                    if state['recording'] or signature(state)!=signature(original):
                        raise Interrupted('transport_changed')
                    if not state['playing']:
                        break
                    if time.monotonic()>limit:
                        raise Interrupted('stop_unconfirmed_no_replay')
                    time.sleep(.025)
            row['stopped'] = True
            # Return-to-start-on-stop is a Cubase preference. Accept either
            # natural stop position but never chase a newly moved cursor.
            landed = state['position_seconds']
            if (abs(landed-located)>1.1/sr and
                    not pos-.1<=landed<=pos+row['stop']['wall_ms']/1000+.5):
                raise Interrupted('cursor_changed')
        elif not guarded:
            check_idle(state,original,located,sr)
        # A matching audio witness + same transport and confirmed stop prove
        # the clip before we attempt the independent UI position restoration.
        if guarded and not reason and row.get('stop_trigger')=='audio_witness' and row.get('stopped'):
            row['capture_confirmed']=True
        origin = original['position_seconds']
        if abs(state['position_seconds']-origin)>1.1/sr:
            with measured(row,'restore'):
                state = seek(s,project,origin,row,'restore',state['position_seconds'])
        check_idle(state,original,origin,sr)
        row['restored'] = True

def perform(studio,project,original,src,group,preroll,grace,cancel,row,confirmed=None):
    sr = src['sample_rate']
    a,b,items = group
    located = max(0.,a/sr-preroll)
    row.update(start_seconds=a/sr,end_seconds=b/sr,locate_seconds=located,
               indexes=[x[2] for x in items],restored=False)
    ticket = None
    done,ready = Event(),Event()
    dispatch,armed,began,at_target = None,None,None,False
    with ThreadPoolExecutor(max_workers=1,thread_name_prefix="ListenRange") as reader:
        try:
            with studio.mailbox.session() as s:
                with measured(row,'locate'):
                    state = snapshot(s,project)
                    check_idle(state,original,original['position_seconds'],sr)
                    if cancel.is_set():
                        raise Interrupted('cancelled')
                    if abs(state['position_seconds']-located)>1.1/sr:
                        state = seek(s,project,located,row,'locate',state['position_seconds'])
                    check_idle(state,original,located,sr)
                    at_target = True
                armed = c.latest(src)
                if armed['status'] not in ('ok','no_audio'):
                    raise Interrupted(armed['status'])
                row['after'] = armed['cursor']
                buffers = [Buffer(src,armed['cursor'],item) for item in items]
                began = time.monotonic()
                if getattr(project,'supports',lambda _:False)('transport_phrase_begin'):
                    ticket = Ticket(project,src,armed,original,located,b,began,a)
                    row['stop_mode'] = 'scoped_audio_witness'
                else:
                    row['stop_mode'] = 'legacy_mailbox'
                future = reader.submit(watch,src,armed,buffers,began,b/sr-located+grace,cancel,done,ready,row,ticket)
                ready.wait()
                if future.done():
                    future.result()
                    raise Interrupted('transport_changed')
                with measured(row,'arm'):
                    check_idle(snapshot(s,project),original,located,sr)
                    current = c.latest(src)
                    if (current['status'] not in ('ok','no_audio')
                            or current.get('serial')!=armed['serial']):
                        raise Interrupted('source_advanced_before_play')
                if cancel.is_set():
                    raise Interrupted('cancelled')
                if future.done():
                    future.result()
                    raise Interrupted('transport_changed')
                with measured(row,'play'):
                    row['play_dispatch_ms'] = ms(began)
                    dispatch = 'unknown'
                    try:
                        command(s,project,'play',row,ticket)
                    except BaseException:
                        if ticket:
                            ticket.signal(2)
                        raise
                    dispatch = 'accepted'
                row['play_reply_ms'] = ms(began)
                row['play_command_ms'] = row['play']['wall_ms']
            # No mailbox lock while audio advances. Capture can finish before the play reply.
            wait_start = time.monotonic()
            try:
                future.result()
            finally:
                row['audio_wait_after_reply_ms'] = ms(wait_start)
        except BaseException as e:
            row['failure'] = str(e)
            raise
        finally:
            done.set()
            if ticket:
                reader.shutdown(wait=True)
            if at_target:
                try:
                    restore(studio,project,original,located,began,dispatch,src,armed,row,row.get('failure'),ticket)
                except Exception as e:
                    row['cleanup'] = str(e)
                    if not row.get('failure'):
                        if (confirmed is not None and row.get('capture_confirmed') and
                                not cancel.is_set() and not isinstance(e,MemoryError)):
                            confirmed.extend([x.finish() for x in buffers])
                        raise
                finally:
                    if ticket:
                        ticket.close(row)
    return [x.finish() for x in buffers]

@contextmanager
def linear_pass(studio,project,original,sr,meta):
    """If cycling, pause cycle once around all passes. Never change either locator."""
    if not original['cycle_enabled']:
        yield original
        return
    from cubase_mcp.adapters.transport_ops import extended_transport
    def flip(expected,label):
        with measured(meta['timing'],label),studio.mailbox.session() as session:
            check_idle(snapshot(session,project),expected,original['position_seconds'],sr)
            r = extended_transport(session,'toggle_cycle',expected_root=project.root,project=project)
            meta[label+'_request_id'] = r.get('request_id')
            if r['status']!='applied':
                raise Interrupted(label+'_unconfirmed_no_replay')
            after = snapshot(session,project)
            check_idle(after,dict(expected,cycle_enabled=not expected['cycle_enabled']),original['position_seconds'],sr)
            return after
    meta['cycle_restored']=False
    try:
        idle = flip(original,'cycle_pause')
    except Exception:
        meta['cycle_cleanup']='Pause not verified. Check cycle_enabled before any new transport action.'
        raise
    try:
        yield idle
    except BaseException:
        # Preserve the first failure if an operator took over during recovery.
        try:
            flip(idle,'cycle_resume')
            meta['cycle_restored']=True
        except Exception as cleanup:
            meta['cycle_cleanup']=str(cleanup)
        raise
    else:
        try:
            flip(idle,'cycle_resume')
        except Exception as e:
            meta['cycle_cleanup']=str(e)
            raise
        meta['cycle_restored']=True

def run(studio,source,start,end,ranges,start_ppq,end_ppq,preroll,grace,delivery,cancel,clock,stats,
        pin=None,match_loudness=False,pair_delivery="audio"):
    rows,clips = [],[]
    delivering=False
    meta = dict(action='phrase',delivery=delivery,passes=rows,timing=stats)
    try:
        if (delivery in ("pair","pin") and pin not in ("A","B")) or (match_loudness and delivery!="pair"):
            raise ValueError("Use pin=A or B for pin/pair. Loudness matching requires a pair.")
        if studio is None:
            raise Interrupted('studio_unavailable')
        if not all(math.isfinite(v) and v>=0 for v in (preroll,grace)):
            raise ValueError('Use finite nonnegative preroll_seconds and wait_seconds.')
        src = listen.find(c.sources(),source)
        if not src['owned']:
            raise Interrupted('owned_by_another_GPT_session' if src['enabled'] else 'off')
        sr = src['sample_rate']
        if not math.isfinite(sr) or sr<=0:
            raise Interrupted('source_changed')
        with batch_scope.fresh_reads():
            with measured(stats,'prepare'), studio.mailbox.session() as session:
                project = active_project(session)
                if src['host_pid'] != project.pid:
                    raise Interrupted('source_host_changed')
                meta['project_id'] = project.id
                original = snapshot(session,project)
                if original['recording'] or original['playing']:
                    raise Interrupted('transport_in_use_use_get')
                meta['return_seconds'] = original['position_seconds']
                groups = intervals(studio,session,project,sr,start,end,ranges,start_ppq,end_ppq)
            if cancel.is_set() or c.latest(src)['status'] not in ('ok','no_audio'):
                raise Interrupted('source_changed_or_cancelled')
            with linear_pass(studio,project,original,sr,meta) as idle:
                for group in groups:
                    row = {}
                    rows.append(row)
                    clips.extend(perform(studio,project,idle,src,group,preroll,grace,cancel,row,clips))
            if c.latest(src)['status']!='ok' or cancel.is_set():
                raise Interrupted('source_changed_or_cancelled')
        clips.sort(key=lambda pair:pair[0]['index'])
        meta.update(status='ok',clips=[m for m,_ in clips],restored=True)
        stats['before_delivery_ms'] = ms(clock)
        delivering=True
        result=(listen.pin_phrase(meta,clips,src,pin,delivery,match_loudness,pair_delivery,cancel)
                if pin else listen.reply(meta,clips,delivery))
        stats['delivery_ms']=round(ms(clock)-stats['before_delivery_ms'],3)
        stats['server_ms']=ms(clock)
        # CallToolResult may have validated a copy of the structured content.
        if hasattr(result,'structured_content'):
            result.structured_content['timing']=stats
        return result
    except Exception as e:
        stats['before_delivery_ms'] = ms(clock)
        meta.update(status='incomplete' if rows or 'cycle_restored' in meta else 'not_started',
                    reason='memory_pressure' if isinstance(e,MemoryError) else str(e),
                    completed_indexes=sorted(m['index'] for m,_ in clips))
        meta.pop('clips',None)
        if rows:
            meta['restored'] = all(r.get('restored') for r in rows) and meta.get('cycle_restored',True)
            meta['retry'] = 'No automatic replay. Inspect passes and transport first.'
        # Previous verified passes survive a later failure. Never retry a
        # delivery, play, seek or stop. Never deliver an ambiguous current pass.
        safe=False
        if clips and not delivering and not cancel.is_set() and not isinstance(e,MemoryError):
            try:
                safe=c.latest(src)['status']=='ok' and not cancel.is_set()
            except Exception:
                safe=False
        last=rows[-1] if rows else {}
        native=last.get('native_stop',{})
        maybe_playing=bool(rows and ('play_dispatch_ms' in last or 'play_request_id' in last)
                           and not last.get('stopped'))
        header=dict(action='phrase',status=meta['status'],reason=meta['reason'],
                    playback_may_be_active=maybe_playing,restored=meta.get('restored',False),
                    stop_state=native.get('state'),stop_detail=native.get('detail'),
                    completed_indexes=meta['completed_indexes'],delivered_indexes=[],
                    audio_collected='audio_ready_ms' in last)
        if 'first_sample' in native: header['first_sample']=native['first_sample']
        info={**header,**meta}
        if pin:
            info.update(pin=pin, pin_committed=bool(meta.get("pinned")))
        if safe and delivery not in ("pin","pair"):
            clips.sort(key=lambda pair:pair[0]['index'])
            info.update(clips=[m for m,_ in clips],delivered_indexes=[m['index'] for m,_ in clips])
            try:
                return listen.reply(info,clips,delivery)
            except Exception as err:
                info.pop('clips',None)
                info.update(delivered_indexes=[],delivery_error=type(err).__name__)
        return listen.reply(info)
