"""Simulate both MediaBay channels in memory. No disk, UI or Cubase session."""
from pathlib import Path, PureWindowsPath
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from cubase_mcp.adapters import track_preset_browser as browser
from cubase_mcp.core.mailbox import BridgeError, ModalDialogUp

_PATH = r"X:\Library\示例 🎹.trackpreset"
_QUERY = PureWindowsPath(_PATH).stem
_OTHER = r"X:\Other\示例 🎹.trackpreset"
_WINDOW = dict(handle="000ABC", title="MediaBay", visible=True, enabled=True)
_DIALOG = dict(handle="608", title="选择位置和文件名", visible=True, enabled=True,
               likely_modal=True, **{"class": "#32770"})
_PREFIX = ":expected_pid=53:hwnd=abc"


class BrowserTests(unittest.TestCase):
    def setUp(self):
        self.lane = self.enterContext(patch.object(browser, "UiLane"))
        self.lane.return_value.call.side_effect = self.ui
        self.open = self.enterContext(patch.object(browser, "run_command", return_value=dict(state="returned")))
        self.enterContext(patch.object(browser, "sleep"))
        self.session = SimpleNamespace(request=Path("fixture/bridge-request.txt"), call=self.native)
        self.project = SimpleNamespace(pid=53)
        self.checkpoint = Mock()
        self.windows = [_WINDOW]
        self.active = "abc"
        self.query = "other"
        self.selected = ["55"]
        self.calls = []
        self.actions = []
        self.after = {}
        self.rows = [dict(index_at_snapshot=0, Medium_session_ref="10", path_qualified=True,
                          canonical_FilePath=_OTHER),
                     dict(index_at_snapshot=1, Medium_session_ref="20", path_qualified=False,
                          canonical_FilePath=_PATH),
                     dict(index_at_snapshot=2, Medium_session_ref="BeEf", path_qualified=True,
                          canonical_FilePath=_PATH)]

    def ui(self, command):
        if command == "ui_windows":
            return dict(ok=True, windows=self.windows)
        if command == "ui_active_window":
            return dict(ok=True, active_window=self.active)
        self.fail(f"Unexpected UI command {command}")

    def native(self, wire, *, writes, defer):
        self.assertIs(defer, False)
        op, prefix, args = wire.partition(_PREFIX)
        self.assertEqual(prefix, _PREFIX)
        self.calls.append(op)
        self.assertEqual(writes, op.startswith("set_"))
        if writes:
            self.actions.append(op)
        reply = dict(ok=True, browser_owner="fa", id=len(self.calls))
        if op == "inspect_media_browser_search":
            self.assertEqual(args, ":limit=1")
            reply.update(toolbar_query=self.query, search_state="00000000000000a3", native_busy=False)
        elif op == "set_media_browser_search":
            self.assertEqual(args, f":expected_state=00000000000000a3:query_utf16le={_QUERY.encode('utf-16-le').hex()}:limit=1")
            self.query = _QUERY
            self.selected = []
            reply.update(toolbar_query=self.query, query_parameter_readback_confirmed=True)
        elif op == "inspect_media_browser_interaction":
            self.assertEqual(args, "")
            reply.update(toolbar_query=self.query, interaction_state="00000000000000bf",
                         selected_Medium_session_refs=self.selected.copy())
        elif op == "inspect_media_browser_results":
            self.assertEqual(args, ":limit=128")
            reply.update(snapshot_stable=True, results=self.rows, total_count=len(self.rows),
                         truncated=False, current_query="unrelated internal filter")
        elif op == "set_media_browser_result_selection":
            self.assertEqual(args, ":expected_state=00000000000000bf:expected_medium=beef:index=2"
                             f":expected_path_utf16le={_PATH.encode('utf-16-le').hex()}")
            self.selected = ["beef"]
            reply.update(independent_readback_confirmed=True, selected_Medium_session_refs=["beef"],
                         toolbar_query=self.query)
        elif op == "inspect_media_browser_selected_path":
            self.assertEqual(args, "")
            reply.update(selection_and_path_stable=True, selected_Medium="beef", canonical_path_text=_PATH)
        else:
            self.fail(f"Unexpected main-lane command {wire}")
        if op in self.after:
            self.after[op](reply)
        return reply

    def select(self, timeout=1):
        return browser.select_preset(self.session, self.project, _PATH.replace("X:\\", "x:/"),
                                     timeout=timeout, checkpoint=self.checkpoint)

    def test_first_result_frame_is_still_settling(self):
        def transient(reply):
            if self.query == _QUERY:
                self.after.pop("inspect_media_browser_interaction")
                reply.update(ok=False, error="MediaBay_search_not_idle_and_parameter_readable")
        self.after["inspect_media_browser_interaction"] = transient
        self.assertEqual(self.select()["status"], "selected")
        self.assertEqual(self.actions, ["set_media_browser_search", "set_media_browser_result_selection"])

    def test_previous_large_listing_then_busy_then_current_listing(self):
        def stale(reply):
            self.after.pop("inspect_media_browser_results")
            reply.update(results=[], total_count=50000, truncated=True)
            self.after["inspect_media_browser_interaction"] = transient
        def transient(reply):
            self.after.pop("inspect_media_browser_interaction")
            reply.update(ok=False, error="MediaBay_search_not_idle_and_parameter_readable")
        self.after["inspect_media_browser_results"] = stale
        self.assertEqual(self.select()["status"], "selected")
        self.assertEqual(self.actions, ["set_media_browser_search", "set_media_browser_result_selection"])

    def test_new_user_search_while_result_frame_busy_is_preserved(self):
        def changed(reply):
            self.query = "a different query"
            reply.update(ok=False, error="MediaBay_search_not_idle_and_parameter_readable")
        self.after["inspect_media_browser_interaction"] = changed
        self.assertEqual(self.select()["status"], "not_submitted")
        self.assertEqual(self.actions, [])

    def test_full_path_match_native_utf16_and_exact_result_receipt(self):
        self.assertEqual(self.select(), dict(status="selected", hwnd="abc", medium="beef", path=_PATH))
        self.open.assert_not_called()
        self.lane.assert_called_once_with(self.session.request.parent, 1)
        self.checkpoint.assert_called()
        self.assertEqual(self.actions, ["set_media_browser_search", "set_media_browser_result_selection"])
        self.assertIn("inspect_media_browser_selected_path", self.calls)

    def test_no_toggle_or_writes_for_existing_selection(self):
        self.query, self.selected = _QUERY, ["beef"]
        self.assertEqual(self.select()["status"], "selected")
        self.open.assert_not_called()
        self.assertEqual(self.actions, [])
        self.assertIn("inspect_media_browser_selected_path", self.calls)

    def test_open_once_if_absent_waits_for_window_and_busy_search(self):
        self.windows = []
        def opened(*args, **kw):
            self.windows = [_WINDOW]
            return dict(state="returned")
        self.open.side_effect = opened
        self.after["inspect_media_browser_search"] = lambda reply: reply.update(
            native_busy=self.calls.count("inspect_media_browser_search") == 1)
        self.assertEqual(self.select()["status"], "selected")
        self.open.assert_called_once_with(self.session, self.project, "open", timeout=1, checkpoint=self.checkpoint)

    def test_open_pending_keeps_job_no_retry(self):
        self.windows = []
        self.open.return_value = dict(state="running", job_id="17")
        result = self.select()
        self.assertEqual(result["status"], "not_submitted")
        self.assertEqual(result["browser_open"]["job_id"], "17")
        self.open.assert_called_once()
        self.assertEqual(self.calls, [])

    def test_modal_or_inactive_browser_never_activated(self):
        self.windows = [_DIALOG]
        result = self.select()
        self.assertTrue(result["busy"])
        self.assertEqual(result["reason"], "modal_dialog_open")
        self.windows = [_WINDOW]
        self.active = "ed"
        self.assertEqual(self.select()["reason"], "track_preset_window_not_active")
        self.open.assert_not_called()
        self.assertEqual(self.calls, [])

    def test_dialog_appearing_before_selection_is_left_open(self):
        self.query = _QUERY
        self.after["inspect_media_browser_results"] = lambda _: self.windows.append(_DIALOG)
        self.assertEqual(self.select()["reason"], "modal_dialog_open")
        self.assertEqual(self.actions, [])

    def test_missing_or_unqualified_target_never_matches_by_name(self):
        self.rows.pop()
        result = self.select()
        self.assertEqual(result["status"], "not_submitted")
        self.assertIn("filters", result["error"])
        self.assertEqual(self.actions, ["set_media_browser_search"])

    def test_toolbar_changed_after_search_stops(self):
        self.after["set_media_browser_search"] = lambda _: setattr(self, "query", "typed by user")
        self.assertEqual(self.select()["status"], "not_submitted")
        self.assertEqual(self.actions, ["set_media_browser_search"])

    def test_different_selection_after_search_stops(self):
        self.after["set_media_browser_search"] = lambda _: setattr(self, "selected", ["aa"])
        self.assertEqual(self.select()["status"], "not_submitted")
        self.assertEqual(self.actions, ["set_media_browser_search"])

    def test_native_selection_conflict_not_retried(self):
        self.query = _QUERY
        self.after["set_media_browser_result_selection"] = lambda r: r.update(
            ok=False, error="MediaBay_interaction_CAS_conflict")
        self.assertEqual(self.select()["error"], "MediaBay_interaction_CAS_conflict")
        self.assertEqual(self.actions, ["set_media_browser_result_selection"])

    def test_selected_file_must_be_stable_and_exact(self):
        for changed in (dict(canonical_path_text=_OTHER), dict(selection_and_path_stable=False),
                        dict(selected_Medium="aa"), dict(browser_owner="f2")):
            self.after["inspect_media_browser_selected_path"] = lambda r: r.update(changed)
            self.assertEqual(self.select()["status"], "not_submitted")
        self.assertEqual(self.actions.count("set_media_browser_result_selection"), 1)

    def test_dialog_or_unknown_bridge_outcome_does_not_submit_track_creation(self):
        for error in (ModalDialogUp(5, dict(modal_windows=[_DIALOG])),
                      BridgeError("reply timed out", outcome="unknown", request_id=5)):
            self.session.call = Mock(side_effect=error)
            result = self.select()
            self.assertEqual(result["status"], "not_submitted")
            self.assertEqual(result["request_id"], "5")
            self.session.call.assert_called_once()
        self.open.assert_not_called()

    def test_timeout_or_cancel_no_writes(self):
        self.after["inspect_media_browser_search"] = lambda r: r.update(native_busy=True)
        self.assertTrue(self.select(timeout=0)["busy"])
        self.checkpoint.side_effect = InterruptedError
        with self.assertRaises(InterruptedError):
            self.select()
        self.assertEqual(self.actions, [])
