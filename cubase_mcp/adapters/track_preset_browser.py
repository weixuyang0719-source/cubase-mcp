"""Select a local track preset in standalone MediaBay. Never create tracks here."""
from __future__ import annotations

from pathlib import PureWindowsPath
import re
from time import monotonic, sleep

from ..core.mailbox import BridgeError, ModalDialogUp
from ..core.prewrite_refusals import PreWriteRefusal
from ..core.ui_lane import UiLane
from . import ui_ops
from .track_preset_native import run_command


class _Stop(Exception):
    def __init__(self, message, **details):
        super().__init__(message)
        self.details = details


def _hex(value, *, state=False):
    if not isinstance(value, str) or not re.fullmatch("[0-9a-fA-F]{1,16}", value):
        raise _Stop("Missing native MediaBay identity or state.")
    number = int(value, 16)
    if state:
        return f"{number:016x}"
    if not number:
        raise _Stop("Missing native MediaBay identity.")
    return f"{number:x}"


def _selection(reply):
    refs = reply.get("selected_Medium_session_refs")
    if not isinstance(refs, list):
        raise _Stop("MediaBay did not report its selection.")
    return [_hex(ref) for ref in refs]


def _match(listing, target):
    rows = listing.get("results")
    if listing.get("snapshot_stable") is not True or not isinstance(rows, list):
        raise _Stop("MediaBay results changed while being read.")
    matches = [r for r in rows if r.get("path_qualified") is True
               and isinstance(r.get("canonical_FilePath"), str)
               and PureWindowsPath(r["canonical_FilePath"]) == target]
    if len(matches) > 1:
        raise _Stop("Multiple MediaBay rows reference this exact path. No row was chosen.")
    return matches[0] if matches else None


class _Browser:
    def __init__(self, session, project, timeout, checkpoint):
        self.session, self.project = session, project
        self.timeout, self.checkpoint = timeout, checkpoint
        self.lane = UiLane(session.request.parent, timeout)
        self.hwnd = self.owner = None

    def check(self):
        if self.checkpoint is not None:
            self.checkpoint()

    def window(self):
        self.check()
        rows = ui_ops.windows(self.lane)
        busy = ui_ops.lifecycle_busy(rows)
        if busy:
            raise _Stop(busy["error"], busy=True, reason=busy["reason"], stopped_on=busy["stopped_on"])
        # This is only a candidate. Each bridge operation checks the exact
        # native standalone MediaBrowser owner, process and window again.
        candidates = [w for w in rows if w.get("visible") and
                      re.fullmatch(r"(?:Cubase[^-]*-\s*)?Media\s*Bay(?:\s+[-–—]\s+.*)?",
                                   str(w.get("title", "")).strip(), re.I)]
        if len(candidates) > 1 or (candidates and not candidates[0].get("enabled")):
            raise _Stop("MediaBay is disabled or more than one browser window matches.")
        handle = _hex(candidates[0].get("handle")) if candidates else None
        if self.hwnd is not None and handle != self.hwnd:
            raise _Stop("The MediaBay window changed. No preset was submitted.")
        if handle:
            active = self.lane.call("ui_active_window")
            if active.get("ok") is not True or _hex(active.get("active_window")) != handle:
                raise _Stop("MediaBay is already open. Select its window in Cubase to continue.",
                            reason="track_preset_window_not_active")
        return handle

    def open(self):
        self.hwnd = self.window()
        if self.hwnd:
            return
        self.check()
        job = run_command(self.session, self.project, "open", timeout=self.timeout, checkpoint=self.checkpoint)
        if job.get("state") != "returned" or job.get("error"):
            raise _Stop(job.get("error") or "MediaBay open has not returned.", browser_open=job)
        deadline = monotonic() + self.timeout
        self.hwnd = self.window()
        while not self.hwnd:
            if monotonic() >= deadline:
                raise _Stop("Standalone MediaBay did not appear. Open MediaBay (F5) and check its window.",
                            browser_open=job)
            sleep(.08)
            self.hwnd = self.window()

    def call(self, op, suffix="", *, write=False):
        if write:
            self.window()  # Recheck for a modal or window change. Never press a button.
        self.check()
        wire = f"{op}:expected_pid={self.project.pid}:hwnd={self.hwnd}{suffix}"
        reply = self.session.call(wire, writes=write, defer=False)
        if reply.get("ok") is not True:
            raise _Stop(reply.get("error") or f"MediaBay could not complete {op}.",
                        operation=op, request_id=str(reply.get("id", "")))
        owner = _hex(reply.get("browser_owner"))
        if self.owner is not None and self.owner != owner:
            raise _Stop("The native MediaBay owner changed.")
        self.owner = owner
        return reply

    def idle_search(self, expected=None):
        deadline = monotonic() + self.timeout
        while True:
            search = self.call("inspect_media_browser_search", ":limit=1")
            query = search.get("toolbar_query")
            if not isinstance(query, str) or (expected is not None and query != expected):
                raise _Stop("MediaBay search changed during preset selection.")
            if search.get("native_busy") is False:
                return search
            if monotonic() >= deadline:
                raise _Stop("MediaBay is still searching.", busy=True)
            expected = query
            sleep(.08)

    def interaction(self, query, *, settling=False):
        # MediaBay can briefly advertise an idle toolbar while the result view
        # is still switching searches. Wait only during query acquisition and
        # result refresh. Never replay a search, selection or creation.
        deadline = monotonic() + self.timeout
        while True:
            try:
                info = self.call("inspect_media_browser_interaction")
                break
            except _Stop as exc:
                if (not settling or str(exc) != "MediaBay_search_not_idle_and_parameter_readable"
                        or monotonic() >= deadline):
                    raise
                sleep(.10)
                self.window()
                state = self.call("inspect_media_browser_search", ":limit=1")
                if state.get("toolbar_query") != query:
                    raise _Stop("MediaBay search changed during preset selection.") from exc
        if info.get("toolbar_query") != query:
            raise _Stop("MediaBay search changed during preset selection.")
        return info

    def select(self, target):
        self.open()
        # MediaBay interprets '-' as a search operator, even between spaces.
        # This is discovery only. Match the unmodified path and Medium below.
        query = " ".join(target.stem.replace("-", " ").split()) or target.stem
        search = self.idle_search()
        previous = None
        if search["toolbar_query"] != query:
            previous = _selection(self.interaction(search["toolbar_query"], settling=True))
            state = _hex(search.get("search_state"), state=True)
            changed = self.call("set_media_browser_search",
                                f":expected_state={state}:query_utf16le={query.encode('utf-16-le').hex()}:limit=1",
                                write=True)
            if changed.get("query_parameter_readback_confirmed") is not True or changed.get("toolbar_query") != query:
                raise _Stop("MediaBay did not confirm the query. It was not retried.")
            self.idle_search(query)

        # Capture the selection *before* reading paths. The native interaction
        # state covers the toolbar parameter, result list and existing selection.
        # A later change makes the setter refuse, never retry against a new state.
        before = self.interaction(query, settling=True)
        selected = _selection(before)
        listing = self.call("inspect_media_browser_results", ":limit=128")
        row = _match(listing, target)
        if row is None and previous is not None:
            # The results can still show the previous query even after the toolbar goes idle.
            # Only observe. A changed query, owner or different user selection ends this wait.
            deadline = monotonic() + min(2., self.timeout)
            while row is None and monotonic() < deadline:
                sleep(.12)
                observed = self.interaction(query, settling=True)
                now = _selection(observed)
                listing = self.call("inspect_media_browser_results", ":limit=128")
                row = _match(listing, target)
                if now and now != selected and (not row or now != [_hex(row.get("Medium_session_ref"))]):
                    raise _Stop("MediaBay selection changed during the search.")
                before, selected = observed, now
        if row is None:
            raise _Stop("No qualified match for this exact path in displayed MediaBay results. "
                        "Check indexed folders, active location and Track Presets filters in MediaBay.",
                        query=query, total_count=listing.get("total_count"), truncated=listing.get("truncated"))
        medium = _hex(row.get("Medium_session_ref"))
        path = row["canonical_FilePath"]
        # A native search can clear selection or select the unique result. Never
        # replace a different selection that appeared while the search ran.
        if previous is not None and selected and selected != previous and selected != [medium]:
            raise _Stop("MediaBay selection changed during the search.")
        if selected != [medium]:
            index = row.get("index_at_snapshot")
            if type(index) is not int or not 0 <= index < 128:
                raise _Stop("No valid native row index for the matched file.")
            state = _hex(before.get("interaction_state"), state=True)
            reply = self.call("set_media_browser_result_selection",
                              f":expected_state={state}:expected_medium={medium}:index={index}"
                              f":expected_path_utf16le={path.encode('utf-16-le').hex()}", write=True)
            if (reply.get("independent_readback_confirmed") is not True or _selection(reply) != [medium]
                    or reply.get("toolbar_query") != query):
                raise _Stop("MediaBay did not confirm the exact selection. It was not retried.")

        checked = self.call("inspect_media_browser_selected_path")
        if (checked.get("selection_and_path_stable") is not True or _hex(checked.get("selected_Medium")) != medium
                or checked.get("canonical_path_text") != path):
            raise _Stop("MediaBay selected file or Medium changed before handoff.")
        if _selection(self.interaction(query)) != [medium]:
            raise _Stop("MediaBay selection changed before handoff.")
        return dict(status="selected", hwnd=self.hwnd, medium=medium, path=path)


def select_preset(session, project, path: str, *, timeout=8.0, checkpoint=None) -> dict:
    """Select and independently verify a native row. No UI activation, keystrokes or automatic retries."""
    target = PureWindowsPath(path)
    if not target.is_absolute() or target.suffix.casefold() != ".trackpreset":
        return dict(status="not_submitted", error="Supply the full .trackpreset path.")
    try:
        return _Browser(session, project, timeout, checkpoint).select(target)
    except _Stop as exc:
        return dict(status="not_submitted", error=str(exc), **exc.details)
    except (BridgeError, ModalDialogUp, PreWriteRefusal) as exc:
        result = dict(status="not_submitted", error=str(exc), request_id=str(getattr(exc, "request_id", "") or ""))
        if isinstance(exc, ModalDialogUp):
            result.update(busy=True, reason="modal_dialog_open")
        return result
