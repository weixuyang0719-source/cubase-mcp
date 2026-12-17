"""Kontakt 8 Classic View targets within a bridge-owned plug-in editor.

A host instrument slot, a Kontakt program ID, its row in the Multi and a
visible navigator row are separate addresses. Never scan alternate points
after a targeted file drop. The navigator lists programs but does not accept
a targeted replacement. Its empty space accepts additions.
"""
from __future__ import annotations

import json
from pathlib import Path
import subprocess
import tempfile
import time
import unicodedata

from .adapters import win_ocr


def _words(path: Path, width: int, height: int, *, region=None):
    """The same one-shot Windows OCR used for preset browsers, retaining positions."""
    # No local image templates, model downloads or plug-in binary dependencies.
    x0,y0,x1,y1 = region or (0,0,1,1)
    scale = 3 if region else max(1, min(3, 4000 // max(width, height)))
    prefix, marker, _ = win_ocr._SCRIPT.partition("foreach ($line in $result.Lines)")
    if not marker:
        return []
    src = prefix.replace(" * 3;", " * "+str(scale)+";").replace(" * 3\n", " * "+str(scale)+"\n") + r"""
$words = foreach ($line in $result.Lines) {
    foreach ($word in $line.Words) {
        $b = $word.BoundingRect
        [PSCustomObject]@{s=$word.Text; x=$b.X; y=$b.Y; w=$b.Width; h=$b.Height}
    }
}
ConvertTo-Json -InputObject @($words) -Compress
"""
    with tempfile.TemporaryDirectory(prefix="kontakt-read-") as td:
        script = Path(td)/"read.ps1"
        script.write_text(src, encoding="utf-8-sig")
        try:
            cp = subprocess.run([win_ocr.windows_powershell(),"-NoProfile","-NonInteractive","-File",str(script),
                                 "-Path",str(path.resolve()),"-Lang","en-US","-Region",",".join(f"{n:.6f}" for n in (x0,y0,x1,y1))],
                                capture_output=True,timeout=12,creationflags=subprocess.CREATE_NO_WINDOW)
            if cp.returncode:
                return []
            words = json.loads(cp.stdout.decode("utf-8-sig"))
        except (OSError, ValueError, subprocess.TimeoutExpired):
            return []
    return [dict(s=w["s"], **{k:w[k]/scale + {"x":x0*width, "y":y0*height}.get(k,0) for k in ("x","y","w","h")}) for w in words]


def _key(text):
    return " ".join(unicodedata.normalize("NFKC", str(text)).casefold().split())

def _phrase(words, x, y, stop, scale):
    tokens = sorted((w for w in words if x-7*scale <= w["x"] < stop
                     and abs(w["y"]-y) < 8*scale and w["h"] > 6*scale), key=lambda w:w["x"])
    return " ".join(w["s"] for w in tokens).strip()


def locate(words, width, height):
    """Infer layout from aligned native labels. No global screen coordinates."""
    words = sorted(words, key=lambda a: (a["y"], a["x"]))
    def hits(value):
        return [w for w in words if _key(w["s"]).strip(":") == value]

    frames = []
    for multi in hits("multi"):
        for tune in hits("tune"):
            for purge in hits("purge"):
                scale = (tune["x"]-purge["x"])/196
                if not 0.4 < scale < 4 or not 22 < (purge["y"]-tune["y"])/scale < 43:
                    continue
                if tune["y"] <= multi["y"] or multi["x"] + 385*scale >= purge["x"]:
                    continue
                if not 120*scale < width-tune["x"] < 410*scale:
                    continue
                if tune["y"] > height-53*scale:
                    continue
                frames.append((multi, tune, purge, scale))
    if not frames or len({pair[0]["x"] for pair in frames}) != 1:
        return {"headers": [], "navigator": None, "reason": "The Classic View rack was not identifiable."}

    frames.sort(key=lambda f:f[1]["y"])
    multi = frames[0][0]
    scale = sorted(f[-1] for f in frames)[len(frames)//2]
    left = multi["x"]
    headers = []
    for _, tune, purge, factor in frames:
        if abs(factor-scale) > scale*.08:
            continue
        y = tune["y"]
        x0 = left+112*scale
        name = _phrase(words, x0, y+2*scale, purge["x"]-70*scale, scale)
        if not name:
            continue
        body = [w for w in words if x0-23*scale < w["x"] < purge["x"]-32*scale
                and y+21*scale < w["y"] < y+75*scale]
        output_tag = next((w for w in body if _key(w["s"]).startswith("output")), None)
        memory = next((w for w in body if _key(w["s"]).startswith("memory")), None)
        row = dict(name=name, center=[round(x0+43*scale), round(y+10*scale)])
        if output_tag or memory:
            values = _phrase(body, x0+40*scale, y+60*scale, x0+175*scale, scale)
            if _key(values) == "omni":
                row["midi_channel"] = "omni"
            bus = _phrase(body, x0+40*scale, y+34*scale, x0+175*scale, scale)
            if bus:
                row["output_text"] = bus
        else:
            label = _phrase(body, x0, y+44*scale, purge["x"]-95*scale, scale)
            if label:
                row["snapshot_text"] = label
        headers.append(row)
    nav = None
    for marker in hits("navigator"):
        match = next((a for a in hits("instrument") if a["x"]<marker["x"]<left
                      and abs(a["y"]-marker["y"]) < 6*scale and 62*scale<marker["x"]-a["x"]<106*scale),None)
        if not match or match["y"] < multi["y"] or height-match["y"] < 76*scale:
            continue
        x0, y0 = match["x"], match["y"]
        rows = []
        for i in range(int((height-y0)/(28*scale))):
            y = y0 + (40 + 28.5*i)*scale
            if y + 12*scale > height-48*scale:
                break
            title = _phrase(words,x0+10*scale,y,left-108*scale,scale)
            if title:
                rows.append(dict(name=title, center=[round(x0+70*scale),round(y+8*scale)]))
        if 145*scale < left-x0:
            nav = dict(center=[round(x0+85*scale),round(y0+48*scale)],rows=rows)
            break
    return dict(headers=headers, navigator=nav, scale=round(scale,3))
def _label_key(text):
    # The native OCR sometimes omits *standalone* dashes in Spitfire
    # instrument captions. Never relax identifiers in state/file lookups.
    return " ".join(s for s in _key(text).split() if s not in ("-","–","—","‐","−"))



def _read_frame(studio, opened, *, wanted=None):
    """Take one unscaled capture of the same editor. Crops never supply a click alone."""
    win = opened["window"]
    handle = str(win["handle"])
    with tempfile.TemporaryDirectory(prefix="kontakt-rack-") as tmp:
        path = Path(tmp) / "rack.png"
        meta, _ = studio.window_capture(window=handle, path=str(path), max_side=4096)
        width, height = meta["width"], meta["height"]
        if (str(meta.get("window")) != handle or meta.get("uniform_image")
                or (width, height) != (meta.get("image_width"), meta.get("image_height"))):
            return dict(headers=[], navigator=None, reason="Could not capture the Kontakt editor at native size.")
        view = locate(_words(path, width, height), width, height)
        if not view["headers"]:
            return view
        scale = view["scale"]
        nav = view["navigator"]
        def crop(x, y, w, h):
            box = (max(0,x/width), max(0,y/height), min(1,(x+w)/width), min(1,(y+h)/height))
            if box[2] <= box[0] or box[3] <= box[1]:
                return ""
            return (win_ocr.ocr_image(path, "en-US", timeout=5, region=box) or "").strip()

        # A full-frame pass sometimes loses the leading character of the header.
        # Read that label alone when the navigator or the live list disagrees.
        names = {_key(v["name"]) for v in (nav or {}).get("rows", [])}
        if wanted:
            names.add(_key(wanted))
        for row in view["headers"]:
            if names and _key(row["name"]) not in names:
                x, y = row["center"]
                label = crop(x-49*scale, y-18*scale, 312*scale, 38*scale)
                if label and _key(label) in names:
                    row["name"] = label
        if nav and (not nav["rows"] or (wanted and _key(wanted) not in names_in(view["headers"])
                                        and _key(wanted) not in names_in(nav["rows"]))):
            # Only use positioned labels. An omitted row must not shift the following addresses.
            x, y = nav["center"]
            left, top = x-87*scale, y-17*scale
            if left > 0 and top > 0 and height > top + 64*scale:
                region = (left/width, top/height, min(1,(left+400*scale)/width), (height-47*scale)/height)
                extra = _words(path, width, height, region=region)
                rows = []
                for n in range(int((height-47*scale-top)/(28*scale))):
                    pos = y+n*28.5*scale
                    phrase = _phrase(extra, left, pos-8*scale, left+396*scale, scale)
                    if phrase:
                        rows.append(dict(name=phrase, center=[x,round(pos)]))
                if len(rows) > len(nav["rows"]) or (wanted and _key(wanted) in names_in(rows)):
                    nav["rows"] = rows
        return view


def names_in(rows):
    return {_key(r["name"]) for r in rows}


def _point(opened, row):
    ox, oy = opened["window"]["client_origin_in_window_capture"]
    w, h = opened["window"]["client_size"]
    x, y = row["center"]
    if not (0 < x-ox < w and 0 < y-oy < h):
        return None
    return x-ox, y-oy


def _row(view, name, order=None, index=None):
    """An integer index addresses the live list. A name addresses a visible label only."""
    # Broaden panel comparison only if a complete, unambiguous live
    # program list identifies this target. A protected state stays exact.
    compare = _label_key if order else _key
    key = compare(name)
    if not key:
        return None, None
    if order and len({_key(t) for t in order if compare(t)==key}) > 1:
        return None, None
    headers = view["headers"]
    labels = [compare(r["name"]) for r in headers]
    nav = (view["navigator"] or {}).get("rows", [])
    if order:
        names = [compare(s) for s in order]
        if index is None or not (0 <= index < len(names)) or names[index] != key:
            return None, None
        if names.count(key) > 1:
            # Identical titles require a complete, aligned sequence in the rack itself.
            return (headers[index], None) if labels == names else (None, None)
    links = [r for r in nav if compare(r["name"]) == key]
    if labels.count(key) > 1 or len(links) > 1:
        return None, None
    return (headers[labels.index(key)], None) if key in labels else (None, links[0] if links else None)


def target(studio, *, append=False, name=None, order=None, index=None, sole=False, checkpoint=None):
    """Return a single-use resolver. All geometry is obtained inside the actual drop session."""
    def locate_target(opened, session):
        from .adapters.plugin_browser import _wait_sequence
        view = _read_frame(studio, opened, wanted=name)
        if not view["headers"]:
            return {"reason":view.get("reason", "No Kontakt instrument headers visible.")}
        if append:
            nav = view["navigator"]
            point = _point(opened, nav) if nav else None
            if not point:
                return {"reason":"Show Instrument Navigator in Kontakt Classic View to append."}
            return {"point":point, "basis":"instrument_navigator_append"}
        if not name:
            return {"reason":"No readable instrument title for this slot."}
        if sole:
            nav = (view["navigator"] or {}).get("rows", [])
            if len(view["headers"])!=1 or len(nav)!=1 or _key(nav[0]["name"]) != _key(name):
                return dict(reason=f"Cannot confirm a single parent {name!r}. Pass the exact instrument title as slot.",
                            visible_headers=[r["name"] for r in view["headers"]])
        row, link = _row(view, name, order, index)
        scrolled = False
        if row is None and link:
            def click(item):
                coords = _point(opened, item)
                if not coords:
                    return False
                x,y = coords
                if checkpoint:
                    checkpoint()
                cmd = (f"drive_plugin_editor:editor_receipt={int(opened['editor_receipt'])}"
                       f":method=message:settle=200:capture=-:steps=click@{x},{y}")
                res = session.call(cmd,writes=True)
                if res.get("input_sequence"):
                    res = _wait_sequence(session,int(res["input_sequence"]),5,checkpoint,poll_s=.05)
                return (res.get("ok") and res.get("state")=="finished"
                        and str(res.get("window"))==str(opened["window"]["handle"]))

            # Reopening Kontakt may keep a hidden instrument selected but scroll
            # the viewport to the top. Clicking that same navigator row has no
            # effect. Align with the visible header before selecting the target.
            first = view["headers"][0]["name"]
            current = [r for r in view["navigator"]["rows"] if _key(r["name"]) == _key(first)]
            if len(current) == 1 and _key(first) != _key(name):
                if not click(current[0]):
                    return {"reason":"Could not align the navigator. No file dropped."}
            if not click(link):
                return {"reason":"Could not reveal the requested instrument. No file dropped."}
            time.sleep(.3)
            scrolled = True
            view = _read_frame(studio, opened, wanted=name)
            row,_ = _row(view, name, order, index)
        point = _point(opened, row) if row else None
        if not point:
            return dict(reason=f"Cannot uniquely locate the {name!r} header. Show it in Kontakt Classic View.",
                        visible_headers=[r["name"] for r in view["headers"]], navigated=scrolled)
        return dict(point=point, basis="instrument_header", title=row["name"], navigated=scrolled)

    return locate_target


def inspect_panel(studio, project_id, tinfo, instance, *, checkpoint=None):
    """Optional brief native editor view. Return observations, never infer a total from visible rows."""
    from .adapters import plugin_file_drop as drop
    from .core.host import active_project
    from .core.mailbox import ModalDialogUp
    project, native, ref, cid = studio._drop_target(tinfo["track_id"], slot=instance["raw_slot"])
    if project.id != project_id or cid != instance["class_id"] or ref != tinfo["track_ref"]:
        return {"status":"unavailable", "reason":"Kontakt instance or project changed."}
    with studio.mailbox.session() as session:
        if active_project(session).id != project_id:
            return {"status":"unavailable", "reason":"Project changed."}
        o = session.call(drop._open_wire(project,native,ref,cid), writes=True, checkpoint=checkpoint)
        receipt = o.get("editor_receipt")
        if not receipt:
            return {"status":"unavailable", "reason":o.get("error") or "Editor unavailable."}
        out = dict(status="unavailable", written=False)
        def pending(*, error, dialogs=None):
            out.update(status="cleanup_pending", editor_receipt=str(receipt), cleanup_pending=True,
                       editor_closed=False, automatic_retry_allowed=False, error=str(error))
            if dialogs is not None:
                out.update(status="busy", busy=True, reason="modal_dialog_open", dialog=dialogs,
                           needs_user="Finish the open dialog in Cubase. Editor left untouched.")
            return out

        try:
            if not o.get("ok"):
                raise ValueError(o.get("error") or "Editor unavailable.")
            time.sleep(1.5)
            view = _read_frame(studio,o)
            out.update(status="ok" if view["headers"] else "unavailable", source="panel_ocr",
                       headers=[{k:v for k,v in h.items() if k!="center"} for h in view["headers"]],
                       navigator=[r["name"] for r in (view["navigator"] or {}).get("rows",[])],
                       scope="visible_only", parked=bool(o.get("parked_offscreen")))
            if view.get("reason"):
                out["reason"] = view["reason"]
        except ModalDialogUp as exc:
            return pending(error=exc,dialogs=exc.dialogs)
        except Exception as exc:
            out.update(reason=str(exc))
        try:
            closed = session.call(drop._close_wire(project,native,ref,cid,int(receipt)), writes=True)
        except ModalDialogUp as exc:
            return pending(error=exc,dialogs=exc.dialogs)
        except Exception as exc:
            return pending(error=exc)
        if not (closed.get("ok") and (closed.get("after") or {}).get("editor_open") is False):
            return pending(error=closed.get("error") or "Editor closure unconfirmed.")
        return out
