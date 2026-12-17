"""Load a sound through the plug-in's OWN preset browser (deploy 30, build 28922e2d05f282ab).

The bridge drives the instrument's editor (drive_plugin_editor) with the steps of a per-plug-in browser profile
(core/plugin_browser_profiles.json): open the browser, type the name into its search field, pick the first result.

Proven live (deploy 30, message method, editor parked off-screen, Cubase never took the foreground):
Serum 2 ('808 - Diesel'), Vital ('zZ-Wobble'), Nexus ('[Vintage Synths 3] Mellow Keys'; needs a mouse-move before each
click). Nexus crashed Cubase once when Enter was sent in its search field (real input), so profiles never send Enter.

Verification never trusts a capture or image diff taken while the editor is parked (no repaint off-screen): it is the
plug-in's state (changed vs the capture before) plus, where the plug-in keeps it, the asked name inside that state.
Order: open the editor off-screen -> capture state (receipt + archive) -> geometry -> drive -> wait for the sequence ->
inspect state -> close the editor -> settle keep=1 -> second capture (archive) for the name check -> settle keep=1.
"""

from __future__ import annotations

from collections.abc import Callable
import ctypes
from ctypes import wintypes
from dataclasses import dataclass
import json
from pathlib import Path
import time
import uuid

from ..core.host import Project
from ..core.mailbox import BridgeError, MailboxSession
from ..core.ui_lane import external_census
from .plugin_file_drop import _close_wire, _hex, _open_wire, _state_wire

PROFILES_PATH = Path(__file__).resolve().parent.parent / "core" / "plugin_browser_profiles.json"
NO_PROFILE = "no browser profile yet"
_CACHE: dict | None = None


@dataclass(frozen=True)
class BrowserContext:
    """An open off-screen plug-in editor with its preset browser open, reusable for consecutive preset switches."""
    project_id: str
    native_track: str
    track_ref: str
    cid: str
    editor_receipt: int
    client_size: tuple[int, int]
    opened_at: float
    window_handle: str | None = None
    existing_menus: frozenset[str] | None = None
    plugin_id: str | None = None


def close_browser_context(session: MailboxSession, project: Project, ctx: BrowserContext) -> bool:
    """Close a previously cached off-screen plug-in editor cleanly."""
    try:
        closed = session.call(_close_wire(project, ctx.native_track, ctx.track_ref, ctx.cid, int(ctx.editor_receipt)), writes=True)
        return _confirm_browser_closed(closed, project.pid, ctx.window_handle, ctx.existing_menus)[0]
    except BridgeError:
        return False


def profile_for_ext(ext: str, profiles: dict | None = None) -> dict | None:
    """Return the single browser profile handling file extension `ext` (e.g. '.serumpreset'), or None."""
    want = (ext or "").casefold()
    if not want:
        return None
    data = profiles or load_profiles()
    for p in data.get("profiles") or []:
        if want in [e.casefold() for e in p.get("file_exts") or []]:
            return p
    return None


def load_profiles(path: Path | None = None) -> dict:
    global _CACHE
    if path is not None:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    if _CACHE is None:
        _CACHE = json.loads(PROFILES_PATH.read_text(encoding="utf-8"))
    return _CACHE


def profile_for(class_id: str | None = None, plugin: str | None = None, profiles: dict | None = None) -> dict | None:
    data = profiles or load_profiles()
    cid = (class_id or "").upper()
    name = (plugin or "").casefold()
    for p in data.get("profiles") or []:
        if cid and cid in [c.upper() for c in p.get("class_ids") or []]:
            return p
        if name and name == str(p.get("plugin") or "").casefold():
            return p
    return None


def why_not_profiled(plugin: str | None, profiles: dict | None = None) -> str:
    data = profiles or load_profiles()
    extra = (data.get("not_profiled") or {}).get(plugin or "")
    return f"{NO_PROFILE} for {plugin or 'this plug-in'}" + (f" ({extra})" if extra else "")


def in_library(profile: dict, path: str) -> bool:
    """Is this file one the plug-in's own browser lists (inside a library folder the profile names)?"""
    low = str(path).casefold()
    if profile.get("file_exts") and not any(low.endswith(e) for e in profile["file_exts"]):
        return False
    return any(m.casefold() in low for m in profile.get("library_markers") or [])


def query_for(profile: dict, name: str) -> str:
    """The words to type for a file's name (Nexus files carry a two-letter category prefix its browser shows as a badge)."""
    import re
    rx = profile.get("query_strip_regex")
    return (re.sub(rx, "", name, count=1) if rx else name).strip()


def _hex16(text: str) -> str:
    return "".join(f"{ord(c):04x}" for c in text)


def steps_wire(profile: dict, client_size: tuple[int, int] | list[int], text: str, *, reuse: bool = False) -> str:
    """The profile's steps as drive_plugin_editor steps in client pixels (max 32 steps, wait <= 5000 each)."""
    cw, ch = int(client_size[0]), int(client_size[1])
    if cw <= 0 or ch <= 0:
        raise ValueError("The editor reported no client size.")
    hover = bool(profile.get("hover"))
    raw_steps = (profile.get("reuse_steps") if reuse else None) or profile.get("steps") or []
    out: list[str] = []
    for step in raw_steps:
        kind = step[0]
        if kind in ("click", "dclick", "rclick"):
            x, y = round(float(step[1]) * cw), round(float(step[2]) * ch)
            if hover:
                out += [f"move@{max(0, x - 8)},{y}", "wait@60", f"move@{x},{y}", "wait@60"]
            out.append(f"{kind}@{x},{y}")
        elif kind == "key":
            out.append(f"key@{step[1]}")
        elif kind == "text":
            out.append(f"text@{_hex16(text)}")
        elif kind == "wait":
            ms = int(step[1])
            while ms > 0:
                out.append(f"wait@{min(ms, 5000)}")
                ms -= 5000
        else:
            raise ValueError(f"Unknown profile step {kind!r}.")
    if len(out) > 32:
        raise ValueError(f"The profile has {len(out)} steps; the bridge takes at most 32.")
    waits = sum(int(x.split("@", 1)[1]) for x in out if x.startswith("wait@"))
    if waits > 15000:
        raise ValueError(f"The profile waits {waits} ms in total; the bridge takes at most 15000.")
    return ";".join(out)


def name_in_state(folder: Path, name: str) -> bool | None:
    """Does the archived plug-in state name this preset? None when nothing was archived."""
    files = [f for f in Path(folder).rglob("*.bin") if f.is_file()] if Path(folder).is_dir() else []
    if not files or not name.strip():
        return None
    needles = {name.encode("utf-8"), name.encode("utf-16-le")}
    low = name.casefold().encode("utf-8")
    for f in files:
        data = f.read_bytes()
        if any(n in data for n in needles) or low in data.lower():
            return True
    return False


def cubase_is_foreground(pid: int | None) -> bool | None:
    """Is a window of Cubase (pid) the foreground window right now? None when it cannot be read."""
    if not pid:
        return None
    try:
        user32 = ctypes.windll.user32
        hwnd = user32.GetForegroundWindow()
        owner = ctypes.c_ulong(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        return int(owner.value) == int(pid)
    except (AttributeError, OSError):
        return None


def _wait_sequence(session: MailboxSession, seq: int, timeout_s: float, checkpoint, *, poll_s: float = 0.15) -> dict:
    t0, res = time.monotonic(), {}
    while time.monotonic() - t0 < timeout_s:
        if checkpoint is not None:
            checkpoint()
        time.sleep(poll_s)
        res = session.call(f"inspect_plugin_editor_input:sequence={seq}")
        if res.get("state") in ("finished", "aborted"):
            return res
    return res | {"state": res.get("state") or "timeout"}


def _menu_handles(windows: list[dict]) -> frozenset[str]:
    return frozenset(w["handle"] for w in windows if w.get("class") == "#32768" and w.get("handle"))


class _GuiThreadInfo(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("flags", wintypes.DWORD), ("active", wintypes.HWND),
                ("focus", wintypes.HWND), ("capture", wintypes.HWND), ("menu_owner", wintypes.HWND),
                ("move_size", wintypes.HWND), ("caret", wintypes.HWND), ("caret_rect", wintypes.RECT)]


def _post_category_menu_escape(pid: int, editor: str, menu: str) -> bool:
    """Dismiss only the new native menu on the parked editor's GUI thread. No focus change."""
    user = ctypes.WinDLL("user32", use_last_error=True)
    editor_hwnd, menu_hwnd = (wintypes.HWND(int(h, 16)) for h in (editor, menu))
    editor_pid, menu_pid = wintypes.DWORD(), wintypes.DWORD()
    editor_thread = user.GetWindowThreadProcessId(editor_hwnd, ctypes.byref(editor_pid))
    menu_thread = user.GetWindowThreadProcessId(menu_hwnd, ctypes.byref(menu_pid))
    menu_class = ctypes.create_unicode_buffer(32)
    user.GetClassNameW(menu_hwnd, menu_class, len(menu_class))
    if not editor_thread or menu_thread != editor_thread or editor_pid.value != pid or menu_pid.value != pid:
        return False
    if menu_class.value != "#32768":
        return False
    info = _GuiThreadInfo(size=ctypes.sizeof(_GuiThreadInfo))
    if not user.GetGUIThreadInfo(editor_thread, ctypes.byref(info)):
        return False
    if info.active != editor_hwnd.value or not info.flags & 0x4:  # GUI_INMENUMODE
        return False

    # A native menu loop can stop the mailbox's timer. Posted keys reach the exact
    # menu without activating the off-screen editor or moving the real cursor.
    user.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    key_down = user.PostMessageW(menu_hwnd, 0x0100, 0x1B, 0x00010001)
    key_up = user.PostMessageW(menu_hwnd, 0x0101, 0x1B, 0xC0010001)
    return bool(key_down and key_up)


def _confirm_browser_closed(closed: dict, pid: int, editor: str | None,
                            existing_menus: frozenset[str] | None) -> tuple[bool, bool]:
    acknowledged = closed.get("ok") is True and (closed.get("after") or {}).get("editor_open") is not True
    if not acknowledged or not editor or existing_menus is None:
        return acknowledged, False
    deadline = time.monotonic() + 1.0
    posted = False
    while time.monotonic() < deadline:
        windows = external_census(pid)
        if all(w["handle"] != editor for w in windows):
            return True, posted
        menus = _menu_handles(windows) - existing_menus
        if len(menus) == 1 and not posted:
            posted = _post_category_menu_escape(pid, editor, next(iter(menus)))
        time.sleep(0.05)
    return False, False


def _ui_evidence(out, stage, reply):
    row = {key: reply[key] for key in ("foreground_changed","foreground_restored","cursor_restored",
           "active_window_restored") if type(reply.get(key)) is bool}
    if reply.get("id") is not None:
        row["request_id"]=str(reply["id"])
    out.setdefault("ui_evidence", {})[stage]=row
    if row.get("foreground_changed"):
        out["took_foreground"]=True


def load_by_browser(
    session: MailboxSession,
    project: Project,
    *,
    native_track: str,
    track_ref: str,
    cid: str,
    query: str,
    profile: dict,
    archive_root: Path,
    foreground: str = "auto",
    cubase_pid: int | None = None,
    checkpoint: Callable[[], None] | None = None,
    timeout_s: float = 60.0,
    capture_window: Callable[[str], bytes] | None = None,
    reuse_context: BrowserContext | None = None,
    keep_open: bool = False,
    plugin_id: str | None = None,
) -> dict:
    """Type `query` into the plug-in's browser and load the first result. Never sends Enter."""
    t_total0 = time.monotonic()
    method = str(profile.get("method") or "message")
    out: dict = {"route": "plugin_browser", "plugin": profile.get("plugin"), "query": query, "method": method,
                 "status": "failed", "took_foreground": False, "browser_reused": False}
    if method == "input":
        fg = cubase_is_foreground(cubase_pid)
        if foreground == "refuse" or (foreground == "auto" and fg is not True):
            out.update(status="not_loaded", written=False, foreground_refused=True,
                       error=(f"Nothing was changed: {profile.get('plugin')}'s browser needs real mouse/keyboard input, which "
                              "takes the foreground and moves the cursor for a few seconds"
                              + (" and Cubase is not the foreground app" if fg is False else "")
                              + ". Call again with foreground='allow' when that is acceptable."))
            return out
    text = query.strip()
    if not text:
        raise ValueError("The plug-in browser route needs the preset name to search for.")

    can_reuse = (
        reuse_context is not None
        and reuse_context.project_id == project.id
        and reuse_context.track_ref == track_ref
        and reuse_context.cid.upper() == cid.upper()
        # Review 2026-12-17: a parked browser is reused only for a KNOWN instance - a non-empty plugin_id read for
        # this load that equals the one the browser was opened on. When the identity could not be read (parameter
        # page unavailable) two different instances would both key as "unknown": that load runs one-shot instead
        # (opens its own editor, closes it), at no extra request for the normal path.
        and bool(plugin_id) and reuse_context.plugin_id == plugin_id
        and bool(profile.get("reuse_steps"))
    )
    editor = reuse_context.editor_receipt if can_reuse else None
    size: list[int] | tuple[int, int] = reuse_context.client_size if can_reuse else [0, 0]
    window_handle = reuse_context.window_handle if can_reuse else None
    existing_menus = reuse_context.existing_menus if can_reuse else None
    reused = False

    if can_reuse:
        # Confirm the cached editor receipt is still open before reusing; if gone, open fresh below.
        try:
            chk = session.call(f"inspect_plugin_editor:editor_receipt={editor}")
            is_open = (
                chk.get("ok") is True
                and (
                    chk.get("editor_receipt") == editor
                    or chk.get("editor_open") is True
                    or (chk.get("after") or {}).get("editor_open") is True
                )
            )
            if is_open:
                reused = True
                out["browser_reused"] = True
                out["editor_parked_offscreen"] = True
            else:
                editor = None
        except BridgeError:
            editor = None

    if not reused:
        if cubase_pid and profile.get("dismiss_category_menu"):
            existing_menus = _menu_handles(external_census(cubase_pid))
        opened = session.call(_open_wire(project, native_track, track_ref, cid), writes=True, checkpoint=checkpoint)
        _ui_evidence(out, "open", opened)
        out["open_request_id"] = str(opened.get("id"))
        out["editor_parked_offscreen"] = opened.get("parked_offscreen")
        editor = opened.get("editor_receipt")
        # Build 58: JUCE/OpenGL plug-ins (e.g. Vital) can create their editor window slightly after writeEditGuarded(1.0).
        # Poll inspect_plugin_editor:editor_receipt=N before giving up, and ALWAYS close any created editor_receipt on error!
        if opened.get("ok") is not True and editor and opened.get("error") == "no_new_visible_window_yet_call_inspect_plugin_editor":
            t_wait = time.monotonic() + 5.0
            while time.monotonic() < t_wait:
                if checkpoint is not None:
                    checkpoint()
                time.sleep(0.25)
                polled = session.call(f"inspect_plugin_editor:editor_receipt={editor}")
                if polled.get("ok") is True and (polled.get("after") or {}).get("editor_open") is True:
                    opened = polled
                    break
                if polled.get("error") not in (None, "", "no_new_visible_window_yet_call_inspect_plugin_editor"):
                    opened = polled
                    break
        if opened.get("ok") is not True or not editor:
            if opened.get("result_unknown") is True:
                out["result_unknown"] = True
            if editor:
                try:
                    closed_err = session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
                    _ui_evidence(out,"close_after_error",closed_err)
                    out["editor_closed"] = closed_err.get("ok") is True and (closed_err.get("after") or {}).get("editor_open") is not True
                except BridgeError:
                    out["editor_closed"] = False
            prefix = "Result unknown: " if out.get("result_unknown") else "Nothing was changed: "
            out["error"] = f"{prefix}the plug-in editor did not open ({opened.get('error') or 'no receipt'})."
            return out
        window_handle = (opened.get("window") or {}).get("handle")

    receipt = 0
    keep_ctx: BrowserContext | None = None
    try:
        if not reused:
            open_settle_s = float(profile.get("open_settle_s", 1.5))
            if open_settle_s > 0:
                time.sleep(open_settle_s)  # live: some plug-ins write editor state into their own state when the editor opens
        run = (Path(archive_root) / f"browser-{uuid.uuid4().hex[:12]}").resolve()
        (run / "before").mkdir(parents=True, exist_ok=True)
        cap = session.call(_state_wire("capture", project, track_ref, archive_hex=_hex(run / "before")), writes=True)
        receipt = cap.get("receipt_id") if cap.get("ok") is True and type(cap.get("receipt_id")) is int else 0
        out["state_receipt"] = receipt or None
        if not reused:
            geo = session.call(f"drive_plugin_editor:editor_receipt={editor}:method=message:settle=0:capture=-:steps=wait@1",
                               writes=True)
            size = geo.get("client_size") or [0, 0]
            if geo.get("input_sequence"):
                _wait_sequence(session, int(geo["input_sequence"]), 5.0, checkpoint, poll_s=0.05)  # one sequence at a time
        wire_steps = steps_wire(profile, size, text, reuse=reused)
        verify = profile.get("verify") or {}
        if verify.get("file_activity"):
            # Deploy 31: record which files the plug-in opens during the load (read only, removed at editor close).
            started = session.call(f"observe_plugin_file_activity:editor_receipt={editor}:action=start"
                                   f":duration_ms=60000:threads=any")
            out["file_activity_started"] = started.get("ok") is True
        drive_settle_ms = int(profile.get("drive_settle_ms", 800))
        drive = session.call(f"drive_plugin_editor:editor_receipt={editor}:method={method}:settle={drive_settle_ms}:capture=-"
                             f":steps={wire_steps}", writes=True, checkpoint=checkpoint)
        out["drive_request_id"] = str(drive.get("id"))
        seq = drive.get("input_sequence")
        if drive.get("ok") is not True or not seq:
            out["error"] = f"Nothing was changed: Cubase refused the editor input ({drive.get('error') or 'not queued'})."
            return out
        res = _wait_sequence(session, int(seq), timeout_s, checkpoint, poll_s=0.15)
        out["input"] = {k: res.get(k) for k in ("state", "abort_reason", "foreground_changed", "foreground_restored",
                                                "cursor_restored", "active_window_restored", "elapsed_ms") if k in res}
        _ui_evidence(out,"input",res)
        out["took_foreground"] = bool(out.get("took_foreground")) or method == "input"
        if receipt:
            before_sha = cap.get("original_component_sha256")
            ins = session.call(_state_wire("inspect", project, track_ref, receipt=receipt))
            settle_s = float(verify.get("settle_state_s") or 0)
            poll_step = 0.25 if settle_s <= 3.0 else 1.0
            max_polls = max(2, int(settle_s / poll_step) + 1) if settle_s > 0 else 0
            t_end = time.monotonic() + settle_s
            polls = 0
            while settle_s and polls < max_polls and time.monotonic() < t_end:
                # A large instrument keeps loading after the input ends: wait until two non-empty reads agree.
                # If state has not moved away from `before_sha` yet, allow up to 3 polls before stopping so
                # tighter post-click waits never declare a still-loading preset unchanged.
                if checkpoint is not None:
                    checkpoint()
                time.sleep(poll_step)
                polls += 1
                again = session.call(_state_wire("inspect", project, track_ref, receipt=receipt))
                sha_a, sha_b = again.get("fresh_component_sha256"), ins.get("fresh_component_sha256")
                same = bool(sha_a) and sha_a == sha_b
                ins = again
                if same and (sha_a != before_sha or polls >= 3):
                    break
            before = (before_sha, cap.get("original_component_bytes"))
            after = (ins.get("fresh_component_sha256"), ins.get("fresh_component_bytes"))
            out["state_changed"] = bool(after[0]) and after != before
            out["state_bytes"] = [before[1], after[1]]
        else:
            out["state_changed"] = None
        if out.get("file_activity_started"):
            seen = session.call("observe_plugin_file_activity:action=read")
            out["files_opened"] = opened_files(seen, profile.get("file_exts") or [])
        if (keep_open and bool(plugin_id) and out.get("state_changed") is True and bool(profile.get("reuse_steps"))
                and not res_aborted(out) and not out.get("error")):
            keep_ctx = BrowserContext(
                project_id=project.id, native_track=native_track, track_ref=track_ref, cid=cid.upper(),
                editor_receipt=int(editor), client_size=(int(size[0]), int(size[1])), opened_at=time.monotonic(),
                window_handle=window_handle, existing_menus=existing_menus, plugin_id=plugin_id,
            )
    finally:
        if keep_ctx is not None:
            out["editor_closed"] = False
            out["browser_kept_open"] = True
            out["_browser_context"] = keep_ctx
        else:
            closed = session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
            if closed.get("ok") is not True and "sequence" in str(closed.get("error") or ""):
                time.sleep(2.0)  # an input sequence still running blocks the close; it ends within its own wait steps
                closed = session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
            _ui_evidence(out,"close",closed)
            out["editor_closed"], dismissed = _confirm_browser_closed(closed, cubase_pid or 0, window_handle, existing_menus)
            if dismissed:
                out["category_menu_dismissed"] = True
        if receipt:
            settled = session.call(_state_wire("settle", project, track_ref, receipt=receipt, keep=1), writes=True)
            out["receipt_released"] = settled.get("ok") is True and settled.get("receipt_pending") is not True
    if res_aborted(out):
        reason = out["input"].get("abort_reason") or out["input"].get("state")
        if out.get("state_changed") and "modal_dialog" in str(reason) and out.get("editor_closed"):
            # Kontakt shows a progress window while it loads; the remaining waits were skipped, nothing else.
            out["input_note"] = f"The input ended at the plug-in's own loading window ({reason})."
        else:
            out["error"] = f"The editor input stopped early ({reason})."
    named = None
    if profile.get("verify", {}).get("name_in_state") and out.get("state_changed"):
        cap2_rid = 0
        try:
            (run / "after").mkdir(parents=True, exist_ok=True)
            cap2 = session.call(_state_wire("capture", project, track_ref, archive_hex=_hex(run / "after")), writes=True)
            if cap2.get("ok") is True and type(cap2.get("receipt_id")) is int:
                cap2_rid = cap2["receipt_id"]
                named = name_in_state(run / "after", text)
        except BridgeError as exc:
            out["name_check_error"] = str(exc)
        finally:
            if cap2_rid:
                try:
                    session.call(_state_wire("settle", project, track_ref, receipt=cap2_rid, keep=1), writes=True)
                except BridgeError:
                    pass
    out["name_in_state"] = named
    if out.get("files_opened") is not None and out.get("state_changed"):
        stems = [Path(f).stem for f in out["files_opened"]]
        out["loaded_file"] = next((f for f in out["files_opened"] if _compact(text) in _compact(Path(f).stem)),
                                  out["files_opened"][0] if out["files_opened"] else None)
        named = any(_compact(text) in _compact(stem) for stem in stems) if stems else None
    region = (profile.get("verify") or {}).get("name_on_screen")
    if region and out.get("state_changed") and capture_window is not None:
        # Deploy 31: Nexus keeps its browser search in its state, so a state change alone is no proof; the preset
        # name field of a freshly opened editor is (a parked editor's later frames can be stale).
        shown = _name_on_screen(session, project, native_track, track_ref, cid, region, capture_window, run)
        for phase, values in shown.pop("ui_evidence",{}).items():
            _ui_evidence(out,phase,values)
            if "request_id" in values:
                out["ui_evidence"][phase]["request_id"]=values["request_id"]
        out["name_on_screen"] = shown
        if shown.get("text") is not None:
            named = shown["matches"] = _compact(text) in _compact(shown["text"])
    if named is None and out.get("state_changed") and not profile.get("verify", {}).get("name_in_state"):
        out["name_check"] = (profile.get("verify") or {}).get("why") or "the plug-in does not expose the preset name"
    if out.get("state_changed"):
        out.update(status="loaded" if named is not False else "loaded_other", written=True)
        if named is False and out.get("loaded_file"):
            out["note"] = (f"{profile.get('plugin')} opened {Path(out['loaded_file']).name}, not {text!r}: the first "
                           "result was another preset. Search with the exact preset name.")
        elif named is False and out.get("name_on_screen"):
            shown = " ".join(str(out["name_on_screen"].get("text") or "").split())
            out["note"] = (f"{profile.get('plugin')} now shows {shown!r}, not {text!r}: the search did not load that "
                           "preset (its state changed, which can be just the browser's search text). Search with the "
                           "exact preset name.")
        elif named is False:
            out["note"] = (f"The plug-in loaded a sound, but its state does not name {text!r}: the first search result "
                           "was another preset. Search with the exact preset name.")
    if out.get("state_changed") and out.get("files_opened") == []:
        # Only the plug-in's own UI state (e.g. the search text) changed: no instrument file was opened.
        out.update(status="not_loaded", written=True, note=None,
                   error=f"Nothing was loaded: {profile.get('plugin')} opened no {'/'.join(profile.get('file_exts') or [])} "
                         f"file for {text!r} (only its browser state changed). Search with another part of the name.")
    elif out.get("state_changed") is False:
        out.update(status="not_loaded", written=False,
                   error=out.get("error") or (f"Nothing changed: {profile.get('plugin')}'s browser found no preset for "
                                              f"{text!r} (or it is already loaded)."))
    out["elapsed_ms"] = round((time.monotonic() - t_total0) * 1000.0, 1)
    return out


def opened_files(reply: dict, exts: list[str]) -> list[str]:
    """Files with one of `exts` that the plug-in opened successfully (observe_plugin_file_activity action=read)."""
    want = tuple(e.casefold() for e in exts)
    out: list[str] = []
    for entry in reply.get("entries") or []:
        if not isinstance(entry, dict):
            continue
        path = str(entry.get("path") or "")
        if entry.get("ok") is True and path.casefold().endswith(want) and path not in out:
            out.append(path)
    return out


def _compact(text: str) -> str:
    return "".join(c for c in (text or "").casefold() if c.isalnum())


def _name_on_screen(session: MailboxSession, project: Project, native_track: str, track_ref: str, cid: str,
                    region: list[float], capture_window: Callable[[str], bytes], run: Path) -> dict:
    """Reopen the editor parked, capture it once, OCR the profile's preset-name region, close it again."""
    from .win_ocr import ocr_image
    shown: dict = {"text": None}
    opened = session.call(_open_wire(project, native_track, track_ref, cid), writes=True)
    _ui_evidence(shown,"ocr_open",opened)
    editor, handle = opened.get("editor_receipt"), (opened.get("window") or {}).get("handle")
    if opened.get("ok") is not True or not editor:
        shown["error"] = f"editor did not reopen ({opened.get('error')})"
        return shown
    try:
        time.sleep(1.5)
        png = run / "name-check.png"
        png.write_bytes(capture_window(str(handle)))
        text = ocr_image(png, lang="en-US", region=tuple(region))
        shown["text"] = text.strip() if isinstance(text, str) else None
        if text is None:
            shown["error"] = "OCR unavailable"
    except (BridgeError, ValueError, OSError) as exc:
        shown["error"] = str(exc)
    finally:
        closed = session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
        _ui_evidence(shown,"ocr_close",closed)
        shown["editor_closed"] = closed.get("ok") is True
    return shown


def res_aborted(out: dict) -> bool:
    return (out.get("input") or {}).get("state") in ("aborted", "timeout")
