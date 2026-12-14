"""Windows x64. No Cubase mailbox/transport operations. Audio is copied only on demand."""
import ctypes as C, math, os, re, struct, tempfile, time, uuid
from pathlib import Path
from contextlib import contextmanager
from collections import namedtuple

K=C.WinDLL("kernel32",use_last_error=True)
USER=C.WinDLL("user32",use_last_error=True)
P,D,Q=C.c_void_p,C.c_uint32,C.c_int64
def api(name,rest,*args):
    f=getattr(K,name);f.restype=rest;f.argtypes=args;return f
openmap=api("OpenFileMappingW",P,D,D,C.c_wchar_p)
view=api("MapViewOfFile",P,P,D,D,D,C.c_size_t)
unmap=api("UnmapViewOfFile",D,P)
close=api("CloseHandle",D,P)
event=api("OpenEventW",P,D,D,C.c_wchar_p)
signal=api("SetEvent",D,P)
mutex=api("CreateMutexW",P,P,D,C.c_wchar_p)
release=api("ReleaseMutex",D,P)
wait=api("WaitForSingleObject",D,P,D)
clock=api("QueryPerformanceCounter",D,C.POINTER(Q))
freq=Q();K.QueryPerformanceFrequency(C.byref(freq))
foreground_window=USER.GetForegroundWindow
foreground_window.restype=P
foreground_window.argtypes=[]
window_pid=USER.GetWindowThreadProcessId
window_pid.restype=D
window_pid.argtypes=[P,C.POINTER(D)]
def now():
    n=Q();clock(C.byref(n));return n.value
def u(p,off=0):return C.c_ulonglong.from_address(p+off).value
def d(p,off):return D.from_address(p+off).value
def key(uid):return "Local\\CubaseListen-"+uid
@contextmanager
def mapping(name,write=False):
    access=6 if write else 4
    h=openmap(access,0,name)
    if not h:raise OSError("tap_closed")
    address=view(h,access,0,0,0)
    try:
        if not address:raise C.WinError(C.get_last_error())
        yield address
    finally:
        if address:unmap(address)
        close(h)

def identity(uid,p):
    first=u(p,40)
    name=C.string_at(p+48,512).decode("utf-16le","replace").split("\0")[0]
    if first&1 or first!=u(p,40) or not d(p,16):raise OSError("source_changed")
    owner=d(p,20)
    return dict(id=uid,source=name,host_pid=d(p,16),enabled=bool(owner),owned=owner==os.getpid(),
                generation=d(p,24),sample_rate=C.c_double.from_address(p+32).value,label_version=first)
def host_exe(pid):
    proc=api("OpenProcess",P,D,D,D)(0x1000,0,pid)
    if not proc:return ""
    try:
        b=C.create_unicode_buffer(32768);n=D(len(b))
        if api("QueryFullProcessImageNameW",D,P,D,C.c_wchar_p,P)(proc,0,b,C.byref(n)):
            return Path(b.value).name
        return ""
    finally:close(proc)
def sources():
    result=[]
    for path in Path(tempfile.gettempdir()).glob("CubaseListen-*.tap"):
        uid=path.stem[13:]
        if not re.fullmatch(r"\{[0-9A-Fa-f-]{36}\}",uid):continue
        try:
            with mapping(key(uid)) as p:
                item=identity(uid,p)
                expected="cubase15.exe" if os.environ.get("CUBASE_CODEX_LISTEN")=="opt-in-v1" else "listenhost.exe"
                if host_exe(item["host_pid"]).casefold()!=expected:continue
                result.append(item)
        except OSError:continue
    return result
def switch(src,on,*,release_owned=False):
    name=key(src["id"])
    with mapping(name,True) as p:
        lock=mutex(None,0,name+"-writer")
        if not lock:raise C.WinError(C.get_last_error())
        try:
            if wait(lock,3000) not in (0,128):raise OSError("control_busy")
            try:
                current=identity(src["id"],p)
                # Exit cleanup is implicit, unlike an explicit off. The previous
                # source list may already be stale by the time this lock is held.
                if release_owned:
                    if (on or not src.get("owned") or not current["owned"]
                            or current["generation"]!=src["generation"]):
                        raise OSError("ownership_changed")
                elif current["label_version"]!=src["label_version"]:
                    raise OSError("source_changed")
                h=event(2,0,name+"-change")
                if not h:raise OSError("source_closed")
                try:
                    cmd=(os.getpid()<<32)|((uuid.uuid4().int&0xfffffffe)|int(on))
                    C.c_ulonglong.from_address(p).value=cmd
                    if not signal(h):raise C.WinError(C.get_last_error())
                    until=time.perf_counter()+3
                    while u(p,8)!=cmd:
                        if time.perf_counter()>until or not d(p,16):raise OSError("control_unconfirmed")
                        time.sleep(.002)
                    if d(p,28)==170:raise OSError("owned_by_another_GPT_session")
                    if d(p,28):raise C.WinError(d(p,28))
                    s=identity(src["id"],p)
                    if s['enabled']!=on:raise OSError("switch_unconfirmed")
                    return s
                finally:close(h)
            finally:release(lock)
        finally:close(lock)

B=namedtuple("Block","id offset project continuous stamp qn bar left right bpm num den n ch flags epoch")
fmt=struct.Struct("<QQqqq5d4iII")
SLOTS=65536
DATA=4096+SLOTS*fmt.size
STATES=["armed","playing","stopped","offline_render","no_transport_context","oversize_block"]
def callback_totals(p):
    """Live diagnostic counters, which may advance during a read. D70 lacks them."""
    if u(p, 56) != 1:
        return None
    names = (
        "callbacks", "delivered_frames", "captured_frames", "stopped_frames",
        "offline_frames", "no_context_frames", "oversize_frames",
        "captured_prefetch_frames", "processing_starts", "processing_stops",
    )
    totals = dict(zip(names, (u(p, 64 + 8*i) for i in range(len(names)))))
    stamp = u(p, 144)
    totals["last_callback_age_s"] = round(max(0, now() - stamp) / freq.value, 4) if stamp else None
    totals["host_flagged_silent_frames"] = u(p, 152)
    return totals


def foreground_observation(host_pid):
    pid = D()
    window = foreground_window()
    if not window or not window_pid(window, C.byref(pid)):
        return "unknown"
    return "host" if host_pid == pid.value else "other_app"


def capture_diagnostics(source, p, audio_status=None):
    focus = foreground_observation(source.get("host_pid"))
    out = {"foreground_at_read": focus}
    totals = callback_totals(p)
    if totals is not None:
        out["callback_totals"] = totals
    if focus == "other_app" and audio_status in (
        "no_audio", "stale", "stale_selection", "capture_unavailable", "processing_restart", "frame_gap", "seek_or_gap",
        "waiting_for_new_audio", "waiting_for_next_cycle"
    ):
        out["diagnostic_hint"] = ("If Cubase loses sound in the background, compare the fore-/background test "
                                  "and the Release Driver when Application is in Background setting in Audio System. "
                                  "Check whether another app holds the device exclusively. Focus is sampled now, not at the gap.")
    return out


def block_edge(older, newer):
    continuous = bool(older.flags & newer.flags & 131072)
    return {
        "previous_end_sample": older.project + older.n,
        "next_start_sample": newer.project,
        "project_sample_delta": newer.project - older.project - older.n,
        "continuous_sample_delta": newer.continuous - older.continuous - older.n if continuous else None,
        "ring_frame_delta": newer.offset - older.offset - older.n,
        "previous_epoch": older.epoch,
        "next_epoch": newer.epoch,
        "previous_prefetch": bool(older.flags & 0x80000000),
        "next_prefetch": bool(newer.flags & 0x80000000),
        "callback_spacing_ms": round((newer.stamp - older.stamp) * 1000 / freq.value, 3),
    }


def info(s):
    if not s["enabled"]:return dict(s,state="off")
    with mapping(key(s["id"])+"-"+str(s["generation"])) as p:
        serial=u(p,16)
        last=B._make(fmt.unpack(C.string_at(p+4096+((serial-1)%SLOTS)*104,104))) if serial else None
        age=round((now()-last.stamp)/freq.value,4) if last else None
        return dict(s,state=STATES[u(p,24)],latest_block=serial,age_s=age,cursor=f"{s['id']}:{s['generation']}:{serial}",
                    capacity_frames=u(p),capacity_blocks=SLOTS,overruns=u(p,32),ring_bytes=DATA+u(p)*8,
                    **capture_diagnostics(s,p))
def musical(b):return b.flags&1536==1536 and b.bpm>0
def cycling(b):return b.flags&4100==4100 and musical(b) and b.right>b.left
def endqn(b,sr):return b.qn+b.n*b.bpm/(60*sr)
def barvalid(b):return musical(b) and b.flags&10240==10240 and b.num>0 and b.den>0
def boundary(b,sr):
    return cycling(b) and abs(endqn(b,sr)-b.right)<=2.1*b.bpm/(60*sr)
def pieces(b,a,sr):
    """Newest first. Cubase ASIO Guard may deliver one block across a loop.
    Leave PCM, producer serial, clock and offsets intact. Infer a wrap only
    when BOTH sides agree with the locator crossing to sample precision."""
    if cycling(b):
        step=b.bpm/(60*sr)
        i=round((b.right-b.qn)/step)
        if (a is not None and 0<i<b.n and cycling(a)
            and (b.left,b.right)==(a.left,a.right)
            and relation(b,a,sr)=="seek_or_gap" and a.project<b.project+b.n
            and abs((a.qn-a.left)*60*sr/a.bpm-(b.n-i))<=1.1
            and (not (a.flags&b.flags&131072) or b.continuous+b.n==a.continuous)):
            tail=b.n-i
            yield a._replace(id=b.id,offset=b.offset+i,project=a.project-tail,
                             continuous=b.continuous+i,stamp=b.stamp,n=tail,qn=a.left,
                             bar=a.bar+math.floor((a.left-a.bar)/(a.num*4/a.den)+1e-7)*(a.num*4/a.den)
                             if barvalid(a) else a.bar)
            b=b._replace(n=i)
        elif a is None and 0<i<b.n:
            # Following block not published yet. Never invent the wrapped tail.
            b=b._replace(n=i)
        j=round((b.left-b.qn)/step)
        if 0<j<b.n:
            yield b._replace(offset=b.offset+j,project=b.project+j,continuous=b.continuous+j,
                             qn=b.left,n=b.n-j)
            b=b._replace(n=j)
    yield b
def relation(b,a,sr):
    if b.epoch!=a.epoch or b.ch!=a.ch:return "processing_restart"
    if b.offset+b.n!=a.offset:return "overrun"
    if b.flags&a.flags&131072 and b.continuous+b.n!=a.continuous:return "frame_gap"
    if cycling(b) and cycling(a) and (b.left,b.right)==(a.left,a.right) and boundary(b,sr) and abs(a.qn-a.left)<=2.1*a.bpm/(60*sr):return "wrap"
    if b.project+b.n!=a.project:return "seek_or_gap"
    if cycling(b)!=cycling(a) or (cycling(a) and (b.left,b.right)!=(a.left,a.right)):return "cycle_changed"
    return "ok"
def position(b,i,sr,curve=None):
    obj={"sample":b.project+i,"seconds":round((b.project+i)/sr,7)}
    if musical(b):
        q=b.qn+i*b.bpm/(60*sr) if curve is None else b.qn+i*(curve[0]+curve[1]*i)
        # Host PPQ is interpolated. Normalize sub-sample rounding at musical
        # boundaries only. Sample indices and PCM are never rounded or moved.
        eps=.5*(b.bpm/(60*sr) if curve is None else curve[0]+2*i*curve[1])
        if cycling(b):
            for marker in (b.left,b.right):
                if abs(q-marker)<=eps:q=marker
        if barvalid(b):
            width=b.num*4/b.den
            nearest=b.bar+round((q-b.bar)/width)*width
            if abs(nearest-q)<=eps:q=nearest
            delta=q-b.bar;idx=math.floor(delta/width+1e-7)
            obj.update(bar_start_ppq=round(b.bar+idx*width,8),ticks_in_bar=round((delta-idx*width)*480),meter=[b.num,b.den])
        obj.update(ppq=round(q,8),tempo=b.bpm if curve is None or not curve[1]
                   else round((curve[0]+2*i*curve[1])*60*sr,8))
    return obj


def _valid_ppq(b):
    return (musical(b) and math.isfinite(b.qn) and math.isfinite(b.bpm)
            and (not barvalid(b) or math.isfinite(b.bar))
            and (not b.flags & 4 or (cycling(b) and math.isfinite(b.left) and math.isfinite(b.right))))


def _ppq_curve(b,following,sr):
    """Quarter notes at local frame x = qn + x*(speed + curvature*x).

    Host stamps anchor both ends when available. Accept a step at the next
    block or a linear tempo ramp only if its integral agrees within one
    sample. An unverified clock jump must not bridge two passes.
    """
    speed=b.bpm/(60*sr)
    if following is None:
        return speed,0.
    span=following.qn-b.qn
    if span<=0 or not math.isfinite(span):return None
    flat=abs(span-b.n*speed)
    slope=abs(span-b.n*(b.bpm+following.bpm)/(120*sr))
    if min(flat,slope)>1.1*speed:return None
    if slope<flat and 2*span/b.n>speed:
        return speed,(span/b.n-speed)/b.n
    return span/b.n,0.


def _ppq_index(b,curve,ppq):
    """Nearest frame boundary, with exact half frames rounded forward."""
    speed,curvature=curve
    x=ppq-b.qn
    # A boundary just before a tempo jump belongs to the preceding
    # block. The new tempo may have a much wider half-sample interval.
    if x < -1e-7*speed or x>b.n*(speed+curvature*b.n)+.5*(speed+2*curvature*b.n):return None
    at=x/speed if not curvature else 2*x/(speed+math.sqrt(max(0.,speed*speed+4*curvature*x)))
    idx=math.floor(at+.5+1e-9)
    return idx if 0<=idx<=b.n else None


def latest(s):
    """Latest complete header only. No PCM or host operations, no persistent mapping."""
    if not s.get("enabled"):return {"status":"off"}
    if not s.get("owned"):return {"status":"owned_by_another_GPT_session"}
    sr=s["sample_rate"]
    if not math.isfinite(sr) or sr<=0:return {"status":"source_changed"}
    name=key(s["id"])
    try:
        with mapping(name+"-"+str(s["generation"])) as p:
            cap=u(p);last=u(p,16);st=u(p,24)
            state=STATES[st] if st<len(STATES) else "unknown"
            out=dict(state=state,serial=last,capacity_frames=cap,
                     cursor=f"{s['id']}:{s['generation']}:{last}")
            if not u(p,40):return dict(out,status="source_changed")
            # labelAtBlock is published only with PCM. An empty ring still
            # needs its current control-page identity before it can arm Play.
            if last:
                if u(p,48)!=s["label_version"]:return dict(out,status="source_changed")
                if state not in ("playing","stopped"):return dict(out,status="capture_unavailable")
                b=B._make(fmt.unpack(C.string_at(p+4096+((last-1)%SLOTS)*fmt.size,fmt.size)))
                published=u(p,16)
                if b.id!=last or b.n<=0 or b.n>cap or published<last or published-last>=SLOTS-1:
                    return dict(out,status="overwritten")
                if b.ch not in (1,2):return dict(out,status="unsupported_channel_count")
                if not u(p,40) or u(p,48)!=s["label_version"]:return dict(out,status="source_changed")
        with mapping(name) as ctl:
            if identity(s["id"],ctl)!=s:return dict(out,status="source_changed")
        if not last:
            return dict(out,status="no_audio" if state in ("armed","playing","stopped") else "capture_unavailable")
    except OSError:
        return {"status":"source_changed"}
    # A wrap in an unconfirmed final callback does not prove its tail is in the new pass.
    musical_clock=_valid_ppq(b)
    if (b.flags&4 or musical(b)) and not musical_clock:
        return dict(out,status="musical_position_unavailable")
    head=next(pieces(b,None,sr))
    end=head.project+head.n
    return dict(out,status="ok",project_sample=b.project,project_seconds=b.project/sr,
                end_sample=end,end_seconds=end/sr,end_ppq=endqn(head,sr) if musical_clock else None,
                start_ppq=b.qn if musical_clock else None,
                n=b.n,channels=b.ch,epoch=b.epoch,cycle=cycling(b),prefetch=bool(b.flags&0x80000000),
                deferred_frames=b.project+b.n-end,age_s=max(0.,(now()-b.stamp)/freq.value))


def _copy_pcm(p,cap,target,count):
    """All borrowed views die here, before the mapping closes. Return owned bytes."""
    start=target%cap
    first=min(count,cap-start)
    if first==count:
        return C.string_at(p+DATA+8*start,8*count)
    # Build one immutable buffer even at a physical ring wrap. No raw+tail copy.
    a=(C.c_ubyte*(first*8)).from_address(p+DATA+start*8)
    b=(C.c_ubyte*((count-first)*8)).from_address(p+DATA)
    return b"".join((a,b))


def snapshot(s,seconds,bars,loop,max_age,after,whole_after=False,*,start_ppq=None,end_ppq=None,start_seconds=None,end_seconds=None):
    by_ppq=start_ppq is not None or end_ppq is not None
    by_time=start_seconds is not None or end_seconds is not None
    ranged=by_time or by_ppq
    if by_time:
        if by_ppq or seconds is not None or bars is not None or loop:
            return {"status":"choose_one_time_or_ppq_or_recent_range"}
        sr=s["sample_rate"]
        try:
            if not all(type(t) in (int,float) and math.isfinite(t) for t in (start_seconds,end_seconds)) or start_seconds>=end_seconds:
                raise ValueError()
            # Absolute VST project samples. Exact half-samples round forward, including negative times.
            first_frame,last_frame=(math.floor(t*sr+.5+1e-9) for t in (start_seconds,end_seconds))
        except (ValueError,OverflowError):
            return {"status":"require_finite_start_seconds_before_end_seconds"}
        if last_frame<=first_frame:return {"status":"duration_below_one_sample"}
    if by_ppq:
        if seconds is not None or bars is not None or loop:
            return {"status":"choose_ppq_or_seconds_or_bars_or_cycle"}
        if not all(type(q) in (int,float) and math.isfinite(q) for q in (start_ppq,end_ppq)) or start_ppq>=end_ppq:
            return {"status":"require_finite_start_ppq_before_end_ppq"}
    sr=s["sample_rate"];token=s["id"]+":"+str(s["generation"])+":"
    if after and (not after.startswith(token) or not after[len(token):].isdigit()):return {"status":"cursor_source_changed"}
    with mapping(key(s["id"])+"-"+str(s["generation"])) as p:
        cap=u(p);last=u(p,16);state=STATES[u(p,24)]
        def error(reason,**kw):
            return dict(status=reason,state=state,**kw,**capture_diagnostics(s,p,reason))
        if not last:return error("no_audio")
        if u(p,48)!=s['label_version']:return error("source_changed")
        if state in ("offline_render","no_transport_context","oversize_block"):return error("capture_unavailable")
        if after and int(after[len(token):])>=last:return error("waiting_for_new_audio")
        rec=[];target=None;stop=None;issue=None;edge_detail=None;bounds=[];chunks=[];end_id=last
        # Header values are copied into the tuple. Never expose a borrowed
        # memory view. Producer serial checks below still bracket the PCM copy.
        meta=(C.c_ubyte*(SLOTS*fmt.size)).from_address(p+4096)
        def get(i):
            return B._make(fmt.unpack_from(meta,((i-1)%SLOTS)*fmt.size))
        b=latest=get(last)
        if b.id!=last or b.n<=0:return error("overwritten")
        age=(now()-b.stamp)/freq.value
        if max_age is not None and age>max_age:return error("stale",age_s=round(age,3))
        if loop and not cycling(b):return error("cycle_inactive_or_unavailable")
        if bars and not barvalid(b):return error("musical_position_unavailable")
        if ranged and b.ch not in (1,2):return error("unsupported_channel_count")
        if (by_ppq or (by_time and (b.flags&4 or musical(b)))) and not _valid_ppq(b):
            return error("musical_position_unavailable")
        head=next(pieces(b,None,sr))
        newest=head.offset+head.n
        deferred=b.offset+b.n-newest
        if by_ppq:
            if deferred:return error("waiting_for_new_audio",deferred_frames=deferred)
            if end_ppq>endqn(head,sr)+.5*head.bpm/(60*sr):
                return error("waiting_for_end_ppq",latest_end_ppq=endqn(head,sr))
        elif by_time:
            if last_frame-first_frame>cap:return error("history_exceeds_ring",capacity_frames=cap)
            if deferred:return error("waiting_for_new_audio",deferred_frames=deferred)
            if last_frame>head.project+head.n:
                return error("waiting_for_end_seconds",latest_end_seconds=(head.project+head.n)/sr)
            # This offset is valid only inside the latest continuous pass. Every
            # crossed block is checked below; seeking or looping cancels this mapping.
            target=head.offset+first_frame-head.project
            stop=head.offset+last_frame-head.project
        elif not bars and not loop:
            if seconds>cap/sr:return error("history_exceeds_ring",capacity_frames=cap)
            stop=newest;target=stop-round(sr*seconds)
            if target==stop:return error("duration_below_one_sample")
        nextb=None
        first_selected=last_selected=None
        prefetch=False
        continuous_clock=True
        def history():
            following=None
            for serial in range(last,max(0,last-SLOTS),-1):
                block=get(serial)
                if block.id!=serial or block.n<=0 or block.offset+block.n>newest+deferred:
                    yield None
                    return
                if (by_ppq or (by_time and (block.flags&4 or musical(block)))) and not _valid_ppq(block):
                    yield block
                    return
                yield from pieces(block,following,sr)
                following=block
        for b in history():
            if b is None:return error("overwritten")
            serial=b.id
            if (by_ppq or (by_time and (b.flags&4 or musical(b)))) and not _valid_ppq(b):return error("musical_position_unavailable")
            edge=relation(b,nextb,sr) if nextb else "ok"
            if edge=="wrap" and ranged:edge="cycle_boundary"
            if edge not in ("wrap","ok"):
                issue=edge;edge_detail=block_edge(b,nextb);break
            if by_ppq:
                curve=_ppq_curve(b,nextb,sr)
                if curve is None:
                    issue="ppq_discontinuity"
                    edge_detail=dict(block_edge(b,nextb),expected_end_ppq=endqn(b,sr),next_start_ppq=nextb.qn)
                    break
                if stop is None:
                    index=_ppq_index(b,curve,end_ppq)
                    if index is not None:
                        stop=b.offset+index
                        ppq_to=position(b,index,sr,curve)
                if stop is not None:
                    index=_ppq_index(b,curve,start_ppq)
                    if index is not None:
                        target=b.offset+index
                        if target>=stop:return error("duration_below_one_sample")
                        chunks=[{"from":position(b,index,sr,curve),"to":ppq_to}]
            if loop:
                if stop is None and (edge=="wrap" or (serial==last and boundary(b,sr))):
                    stop=b.offset+b.n;end_id=b.id
                if stop is not None:
                    if after and end_id<=int(after[len(token):]):return error("waiting_for_next_cycle")
                    if edge=="wrap" and b.offset+b.n<stop:break
                    if abs(b.qn-b.left)<=2.1*b.bpm/(60*sr):
                        target=b.offset
            if bars:
                if not barvalid(b):return error("musical_position_unavailable")
                width=b.num*4/b.den
                # Last complete host bars, including a downbeat inside a process block.
                for q in (b.bar+width,b.bar):
                    idx=round((q-b.qn)*60*sr/b.bpm)
                    if 0<=idx<=b.n and (not bounds or b.offset+idx<bounds[-1]-2):
                        bounds.append(b.offset+idx)
                        if len(bounds)==bars+1:stop,target=bounds[0],bounds[-1];break
            if ranged:
                # The requested range is a single continuous span. Keep the
                # two intersecting endpoints and aggregate flags only. Late
                # playback past end_ppq must not affect either flag.
                if stop is not None and b.offset<stop and (target is None or b.offset+b.n>target):
                    first_selected=b
                    if last_selected is None:last_selected=b
                    prefetch=prefetch or bool(b.flags&0x80000000)
                    continuous_clock=continuous_clock and bool(b.flags&131072)
            else:
                rec.append(b)
            nextb=b
            if target is not None and b.offset<=target:break
            if newest-b.offset>=cap:break
        if by_ppq and target is None and first_selected is not None and first_selected is nextb:
            # The requested downbeat sometimes lies a fraction of a sample before
            # the first stamp of a fresh pass. Use frame 0 only after exhausting
            # earlier continuous anchors, so a tempo jump keeps its true mapping.
            lead=(first_selected.qn-start_ppq)*60*sr/first_selected.bpm
            if 0<lead<=.5+1e-9:
                target=first_selected.offset
                chunks=[{"from":position(first_selected,0,sr),"to":ppq_to}]
        if target is None or nextb is None or nextb.offset>target or newest-target>cap:
            detail = {}
            if edge_detail is not None:
                detail["discontinuity"] = edge_detail
            return error(issue or "not_enough_contiguous_history",
                         available_frames=min(cap,newest-nextb.offset) if nextb is not None else 0, **detail)
        if ranged:
            rec=[first_selected,last_selected] if first_selected is not None else []
            if by_time and rec:
                a,z=rec
                lo,hi=target-a.offset,stop-z.offset
                if not (0<=lo<a.n and 0<hi<=z.n and a.project+lo==first_frame and z.project+hi==last_frame):
                    return error("seek_or_gap")
                chunks=[{"from":position(a,lo,sr),"to":position(z,hi,sr)}]
        else:
            rec=[q for q in reversed(rec) if q.offset<stop and q.offset+q.n>target]
            prefetch=any(bool(b.flags&0x80000000) for b in rec)
            continuous_clock=all(bool(b.flags&131072) for b in rec)
        if not rec:return error("no_audio")
        end_id=rec[-1].id
        if after and end_id<=int(after[len(token):]):return error("waiting_for_new_audio")
        if after and whole_after and rec[0].id<=int(after[len(token):]):
            return error("waiting_for_new_audio" if ranged else "waiting_for_next_cycle")
        final=get(rec[-1].id)
        if final.id!=rec[-1].id:return error("overwritten")
        age=(now()-rec[-1].stamp)/freq.value+(final.offset+final.n-stop)/sr
        if ranged:age=max(age,(newest-stop)/sr)
        if (ranged or state!="playing") and max_age is not None and age>max_age:
            return error("stale_selection",age_s=round(age,3))
        count=stop-target
        if loop and (abs(rec[0].qn-rec[0].left)>2.1*rec[0].bpm/(60*sr) or not boundary(rec[-1],sr)):
            return error("incomplete_cycle")
        raw=_copy_pcm(p,cap,target,count)
        if u(p,8)-target>cap or u(p,16)-rec[0].id>=SLOTS-1 or not u(p,40):return error("overwritten")
        with mapping(key(s['id'])) as ctrl:
            if identity(s['id'],ctrl)!=s:return error("source_changed")
        if ranged:
            # The producer can seek, wrap or restart during the copy. Never
            # return a match made obsolete by the next published pass.
            published=u(p,16)
            if published<last or published-last>=SLOTS:return error("overwritten")
            for serial in range(last+1,published+1):
                block=get(serial)
                if block.id!=serial or block.n<=0:return error("overwritten")
                if (by_ppq or (block.flags&4 or musical(block))) and not _valid_ppq(block):return error("musical_position_unavailable")
                edge=relation(latest,block,sr)
                if edge=="wrap":edge="cycle_boundary"
                if by_ppq and edge=="ok" and _ppq_curve(latest,block,sr) is None:edge="ppq_discontinuity"
                if edge!="ok":return error(edge,discontinuity=block_edge(latest,block))
                latest=block
            if published>last:
                head=next(pieces(latest,None,sr))
                if head.offset+head.n<latest.offset+latest.n:
                    return error("waiting_for_new_audio",deferred_frames=latest.offset+latest.n-head.offset-head.n)
            if u(p,48)!=s["label_version"]:return error("source_changed")
            if u(p,8)-target>cap or published-rec[0].id>=SLOTS-1 or not u(p,40):return error("overwritten")
            state=STATES[u(p,24)]
            if state not in ("playing","stopped"):return error("capture_unavailable")
            age=max(age,(latest.offset+latest.n-stop)/sr,(now()-rec[-1].stamp)/freq.value+(final.offset+final.n-stop)/sr)
            if max_age is not None and age>max_age:return error("stale_selection",age_s=round(age,3))
        for b in (() if ranged else rec):
            if not chunks or relation(prior,b,sr)=="wrap":
                if chunks:chunks[-1]["to"]=position(prior,prior.n,sr)
                chunks.append({"from":position(b,max(0,target-b.offset),sr)})
            prior=b
            if b is rec[-1]:chunks[-1]["to"]=position(b,min(stop-b.offset,b.n),sr)
        return dict(status="ok",state=state,age_s=round(age,4),cursor=token+str(end_id),
                    frames=count,channels=rec[0].ch,duration_s=round(count/sr,7),
                    start_block=rec[0].id,end_block=end_id,spans=chunks,
                    cycle_cursor=(token+str(rec[0].id) if loop else None),
                    range_bars=bars,deferred_frames=deferred,precision="VST3 project samples; musical offsets within block interpolated from host tempo",
                    **({"range_ppq":{"start_ppq":start_ppq,"end_ppq":end_ppq,"unit":"quarter_notes"}} if by_ppq else {}),
                    **({"range_seconds":{"start_seconds":start_seconds,"end_seconds":end_seconds,
                                          "unit":"project_seconds"}} if by_time else {}),
                    prefetch=prefetch,continuous_clock=continuous_clock,overruns=u(p,32),
                    raw=raw,**capture_diagnostics(s,p))
