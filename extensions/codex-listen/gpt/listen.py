"""Lazy Codex-only tool. No background collection or Cubase bridge calls."""
import base64, json, math, struct, tempfile, time
from pathlib import Path
from mcp.types import CallToolResult, TextContent, AudioContent
from . import capture as c

pins={}
files={}
def clear(uid=None):
    for k in list(pins):
        if uid is None or uid==k[0]:pins.pop(k,None)
    for p,(owner,stamp) in list(files.items()):
        if uid is None or owner==uid or time.monotonic()-stamp>600:
            try:p.unlink(missing_ok=True);files.pop(p,None)
            except OSError:pass
def shutdown():
    try:
        for s in c.sources():
            if s['owned']:
                try:c.switch(s,False,release_owned=True)
                except OSError:continue  # vanished or handed off; still release other owned taps
    finally:clear()


def _reconcile(taps):
    """Prune just this process's obsolete clips. Valid A/B pairs never expire."""
    owners={s["id"]:s for s in taps if s["owned"]}
    invalidated=set()
    for uid in {k[0] for k in pins}|{t[0] for t in files.values()}:
        if uid not in owners:clear(uid)
    for key in list(pins):
        uid=key[0]
        meta=pins[key][0]
        if any(meta[k]!=owners[uid][k] for k in ("generation","label_version","sample_rate")):
            pins.pop(key)
            invalidated.add(uid)
    return invalidated


def _memory(sources):
    """Payload counts only. Never add shared ring bytes to private process commit."""
    return dict(owned_shared_ring_bytes=sum(s.get("ring_bytes",0) for s in sources if s["owned"]),
                owned_unmeasured_rings=sum(1 for s in sources if s["owned"] and "ring_bytes" not in s),
                pinned_pcm_bytes=sum(len(raw) for _,raw in pins.values()),
                pinned_clips=len(pins),tracked_wav_files=len(files))

def reply(meta,clips=(),delivery="audio"):
    created=[]
    try:
        return _deliver(meta,clips,delivery,created)
    except BaseException:
        for p in created:
            try:
                p.unlink(missing_ok=True)
                files.pop(p,None)
            except OSError:pass
        raise

def _deliver(meta,clips,delivery,created):
    result=[]
    for m,raw in clips:
        n=len(raw);sr=round(m["sample_rate"])
        # IEEE float32 carries >0 dBFS samples without clipping. Dual mono for mono inserts.
        head=struct.pack("<4sI8sIHHIIHH4sII4sI",b"RIFF",n+48,b"WAVEfmt ",16,3,2,sr,sr*8,8,32,
                         b"fact",4,n//8,b"data",n)
        if delivery=='file':
            f=tempfile.NamedTemporaryFile(prefix="gpt-listen-",suffix=".wav",delete=False)
            try:
                with f:
                    f.write(head);f.write(raw)
                created.append(Path(f.name))
                m['wav']=f.name;files[Path(f.name)]=(m['id'],time.monotonic())
            except BaseException:
                try:Path(f.name).unlink(missing_ok=True)
                except OSError:pass
                raise
        else:
            result.append(AudioContent(type="audio",mimeType="audio/wav",data=base64.b64encode(head+raw).decode("ascii")))
    return CallToolResult(content=[TextContent(type="text",text=json.dumps(meta,ensure_ascii=False,separators=(',',':'))),*result],
                          structuredContent=meta)
def find(sources,name):
    ids=[s for s in sources if s["id"]==name or s["source"].casefold()==name.casefold()]
    if len(ids)!=1:raise OSError("ambiguous_source_use_id" if ids else "no_matching_insert")
    return ids[0]
def aligned(a,b):
    return all(a[k]==b[k] for k in ("id","generation","label_version","sample_rate","frames","spans","channels"))
def handle(action='status',source='Stereo Out',seconds=None,bars=None,cycle=False,after=None,wait_seconds=0.,
           max_age=3.,pin=None,delivery="audio",whole_after=False,start_ppq=None,end_ppq=None,ppq_source=None,start_seconds=None,end_seconds=None):
    by_time=start_seconds is not None or end_seconds is not None
    by_ppq=start_ppq is not None or end_ppq is not None or by_time
    if by_time and action!="get":return reply(dict(status="seconds_range_requires_get"))
    if by_ppq and action!="get":
        return reply(dict(status="ppq_requires_get"))
    taps=c.sources()
    for p,(_,stamp) in list(files.items()):
        if time.monotonic()-stamp>600:
            try:p.unlink(missing_ok=True);files.pop(p,None)
            except OSError:pass
    invalidated=_reconcile(taps)
    if action=='status':
        result=[]
        for t in taps:
            try:result.append(c.info(t))
            except OSError:result.append(dict(t,state="changed"))
        return reply(dict(status="ok",sources=result,memory=_memory(result),
                          setup=None if taps else "Insert Cubase Listen on the desired channel, then enable it."))
    uid=None
    try:
        s=find(taps,source)
        uid=s['id']
        if action in ('on','off'):
            z=c.switch(s,action=='on')
            if action=='off' or s['generation']!=z['generation']:clear(uid)
            return reply(dict(status='ok',**c.info(z)))
        if not s["owned"]:return reply(dict(status="off" if not s["enabled"] else "owned_by_another_GPT_session",id=uid))
        if by_ppq and ppq_source is not None and ppq_source!=tuple(s[k] for k in ("id","generation","label_version","sample_rate")):
            return reply(dict(status="source_changed",id=uid))
        if action=="get" and delivery in ("pin","pair") and not pin:
            return reply(dict(status="specify_pin_A_or_B"))
        if action=='ab':
            if uid in invalidated:return reply(dict(status="source_changed",id=uid))
            pair=[pins.get((uid,label)) for label in 'AB']
            if not all(pair):return reply(dict(status="pin_A_and_B_first"))
            a,b=pair[0][0],pair[1][0]
            if any(m[k]!=s[k] for m in (a,b) for k in ('generation','label_version')):
                clear(uid);return reply(dict(status="source_changed"))
            ok=aligned(a,b)
            return compare(pair,delivery,ok)
        if (sum([seconds is not None,bars is not None,cycle])>1 or
            (seconds is not None and (not math.isfinite(seconds) or seconds<=0)) or
            (bars is not None and bars<1) or not math.isfinite(wait_seconds) or wait_seconds<0 or
            (max_age is not None and (max_age<0 or not math.isfinite(max_age)))):
            return reply(dict(status="choose_positive_seconds_or_complete_bars_or_cycle"))
        if by_ppq:
            r=c.snapshot(s,seconds,bars,cycle,max_age,after,whole_after,start_ppq=start_ppq,end_ppq=end_ppq,
                         start_seconds=start_seconds,end_seconds=end_seconds)
        else:
            r=c.snapshot(s,seconds if seconds is not None else 4,bars,cycle,max_age,after,whole_after)
        raw=r.pop("raw",None);m={**s,**r}
        if raw is None:return reply(m)
        # Avoid a NumPy dependency and a large per-call allocation for silence detection.
        m["silent"]=not any(memoryview(raw).cast("f"))
        if m["silent"] and m["foreground_at_read"]=="other_app":
            m["diagnostic_hint"]="Captured PCM is digital silence. Cubase is in the background at read time. Compare callback totals across reads."
        m["format"]="stereo-f32-wav"
        if pin:
            m["pin"]=pin
            pins[(uid,pin)]=(dict(m),raw)
            if delivery=="pin":return reply(m)
            if delivery=="pair":
                return handle(action="ab",source=uid)
        return reply(m,[(m,raw)],delivery)
    except OSError as e:return reply(dict(status=str(e),sources=taps))
    except MemoryError:
        # No replay or format change on failure. An already pinned take is
        # still available; callers can request file delivery explicitly.
        if action not in ("get","ab"):raise
    # Release transient PCM and the exception traceback before formatting.
    raw=None
    return reply(dict(status="memory_pressure",id=uid,pinned_pcm_bytes=sum(len(x[1]) for x in pins.values()),
                      diagnostic_hint="Try delivery=file to avoid base64, or choose a shorter range. Check pins with status."))
def compare(pair,delivery,ok):
    clips=[(dict(m),r)for m,r in pair]
    a,b=[m for m,r in clips]
    return reply(dict(status="ok" if ok else "ranges_differ",aligned=ok,same_capture=a["cursor"]==b["cursor"],
                      clips=[a,b]),clips,delivery)
