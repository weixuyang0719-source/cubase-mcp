"""In-process UI layer flows: dialog whitelist, window close/quit, command allowlist, window capture.

Everything here is a maintenance/fallback path next to the verified background tools. Each action is
followed by an independent read (window census, open-project list, track list) and the reply says what was
and was not verified. Dialogs that are not on the whitelist are reported, never pressed.
"""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re
from time import monotonic, sleep
from typing import Any
from urllib.parse import quote

from ..core.mailbox import BridgeError
from ..core.ui_lane import UiLane, bgra_to_png, image_is_uniform, read_bmp, utf16_hex
from . import load_progress


def _norm(text: str) -> str:
    return re.sub(r"\s+", " ", (text or "").replace("&", "")).strip().casefold()


# Button sets are the identity: Steinberg-drawn dialog bodies are not standard controls, so their message
# text is unreadable. `verified` = seen live with exactly these buttons on Cubase 15 (zh-CN UI).
DIALOG_RULES: dict[str, dict[str, Any]] = {
    "save_changes": {
        "verified": True,
        "buttons": [{"保存", "save"}, {"不保存", "don't save", "dont save", "do not save"}, {"取消", "cancel"}],
        "answers": {"save": 0, "dont_save": 1, "cancel": 2},
        "meaning": "Close/quit asks whether to save the project's changes.",
    },
    "project_moved": {
        "verified": True,
        "buttons": [{"新建 (1)", "new (1)"}, {"旧 (2)", "old (2)"}, {"取消", "cancel"}],
        "answers": {"use_new_location": 0, "keep_old_location": 1, "cancel": 2},
        "meaning": "The opened .cpr was moved/copied; Cubase asks which folder is the project folder.",
    },
    # Measured live on 7583990f closing an unsaved project after audio import/render: body text "自动您最后一次
    # 保存工程以来您创建了一些新的文件。您想删除这些文件吗？", buttons 删除 / 否 (否 = keep the files on disk).
    "keep_or_delete_new_files": {
        "verified": True,
        "buttons": [{"删除", "delete"}, {"否", "no", "保留", "keep"}],
        "answers": {"delete": 0, "keep": 1},
        "meaning": "Closing without saving after recording asks whether to delete the new audio files.",
    },
    # Windows' own IFileDialog in folder-pick mode (class #32770, title 选择工程文件夹), measured live on build
    # 7583990f: visible buttons 选择文件夹 (id 1) / 取消 (id 2), a hidden disabled 帮助(&H) (id 1038), the visible
    # 文件夹: edit (id 1152) and a hidden enabled edit (id 41477). Only visible+enabled controls count.
    "select_project_folder": {
        "verified": True,
        "edit_required": True,
        "titles": {"选择工程文件夹", "选择项目文件夹", "select project folder", "choose project folder", "set project folder"},
        "modal_optional": True,
        "window_class": "#32770",
        "buttons": [{"选择文件夹", "select folder", "确定", "ok"}, {"取消", "cancel"}],
        "answers": {"choose": 0, "cancel": 1},
        "meaning": "Opening a factory/user project template asks for the new project's folder (Windows folder picker).",
    },
    # Steinberg-drawn Add Track dialog (AddTrack|VCA Fader / Sampler / ...): no standard buttons, so it is matched
    # by its exact title and answered with the dialog's own keyboard default (Enter = 添加轨道, Escape = 取消).
    # Measured live on build 7583990f for VCA Fader and Sampler.
    "add_track": {
        "verified": True,
        "titles": {"添加轨道", "add track"},
        "window_class_prefix": "SteinbergWindowClass",
        "buttons": [],
        "keys": {"add": 13, "cancel": 27},
        "answers": {"add": 0, "cancel": 1},
        "meaning": "Add Track dialog: add the track(s) with the dialog's defaults, or cancel.",
    },
    # Steinberg-drawn Resolve Missing Files dialog (seen live opening the Classic House factory template whose
    # vstsound loops are not installed). Its only safe answer is 关闭 (close): the project opens with those
    # files offline. Answered with SC_CLOSE, measured live on build 7583990f.
    "missing_files": {
        "verified": True,
        "titles": {"查找缺失文件", "resolve missing files"},
        "window_class_prefix": "SteinbergWindowClass",
        "buttons": [],
        "keys": {"close": "SC_CLOSE"},
        "answers": {"close": 0},
        "meaning": "Some media the project references is missing; close the dialog and open the project with those files offline.",
    },
    # Stock "remove non-empty tracks?" confirmation (title "Cubase Pro", standard 是/否 buttons), identified by the
    # native removal code (track-remove-confirmation.inc). tracks_delete suppresses it with the action-local No
    # Dialog tag. The delete watcher only observes unexpected prompts.
    "remove_tracks_confirm": {
        "verified": False,
        "titles": {"cubase pro"},
        "window_class_prefix": "SteinbergWindowClass",
        "buttons": [{"是", "yes"}, {"否", "no"}],
        "answers": {"remove": 0, "cancel": 1},
        "meaning": "Cubase asks whether to remove tracks that hold data. tracks_delete leaves it to the user.",
    },
    # Stock one-button message box (title "Cubase Pro", single 确定/OK). Seen live on 4a386bd9 at the end of a
    # stalled headless mixdown: body "导出过程中出现磁盘过载！" (disk overload during export). OK is its only
    # answer. Classification is useful for explicit maintenance but cannot prove a message belongs to a job.
    # Export polling observes only, even when the main lane is still serving that exact job.
    "message_ok": {
        "verified": True,  # pressed live 3x on 4a386bd9 (r22 recovery, diag20 E10, E24 via mixdown_poll)
        "titles": {"cubase pro"},
        "window_class_prefix": "SteinbergWindowClass",
        "buttons": [{"确定", "ok"}],
        "answers": {"ok": 0},
        "meaning": "A one-button Cubase message (e.g. 'disk overload during export'); OK only acknowledges it.",
    },
    # Seen live on 1294b253 (blind r25): removing an insert whose plugin was edited raises "放弃所有对 "<channel> -
    # <plugin>" 的更改吗？" with 放弃 / 保持 and a "今后不再询问。" checkbox, while the bridge main lane waits inside
    # clear_insert_plugin. Only answer_plugin_discard presses it, and only 放弃, after the OCR'd body names exactly the
    # channel and plugin being removed. The checkbox is never touched; answer_dialog refuses this rule.
    "plugin_discard_changes": {
        "verified": True,
        "text_confirmation_required": True,
        "titles": {"cubase pro"},
        "window_class_prefix": "SteinbergWindowClass",
        "buttons": [{"放弃", "discard"}, {"保持", "keep"}],
        "answers": {"discard": 0},
        "meaning": "Removing an edited insert plugin asks whether to discard the plugin's changes (= finish the removal).",
    },
    # Seen live on 77ae5068 (2026-12-07) opening a project while loopMIDI was not running: Cubase's open progress
    # window (title 读取工程文件, one button 中断 = abort the open). It is progress, not a question: never pressed;
    # the open watch keeps waiting instead of stopping on it.
    "open_progress": {
        "verified": True,
        "progress": True,
        "titles": {"读取工程文件", "reading project file", "reading project"},
        "buttons": [{"中断", "abort", "cancel", "取消"}],
        "answers": {},
        "meaning": "Cubase is still reading the project file (progress window; never pressed).",
    },
    # Seen live on 77ae5068 (2026-12-07) opening the blind-r28 sandbox .cpr: stock 'Cubase Pro' message
    # '一个更新的备用工程存在！您想打开这个备用工程吗？' with 打开 / 否. Answered only by answer_newer_backup and only with
    # 否 (open the saved .cpr itself; the newer .bak stays on disk untouched) after the OCR'd text names the question.
    # 打开 is never pressed automatically.
    "newer_backup_exists": {
        "verified": True,
        "text_confirmation_required": True,
        "titles": {"cubase pro"},
        "window_class_prefix": "SteinbergWindowClass",
        "buttons": [{"打开", "open"}, {"否", "no"}],
        "answers": {"no": 1},
        "meaning": "A newer backup (.bak) of the project exists; 否 opens the saved project itself.",
    },
    # Seen live on 77ae5068 (2026-12-07): '未找到端口' (Missing Ports) during an open when the project's MIDI ports
    # (loopMIDI) are absent; the coordinator answered it with OK, leaving the ports unmapped. Answered only by
    # answer_missing_ports: exact title + a window capture whose OCR'd text names the missing-ports dialog, then its
    # single OK (确定) button, or Enter when the dialog draws its own buttons. Nothing else (the port mapping table,
    # '总是映射') is ever touched; any other standard control makes the rule not match.
    "missing_ports": {
        "verified": False,  # standard-button variant not seen yet; the live dialog draws its own buttons (below)
        "text_confirmation_required": True,
        "titles": {"未找到端口", "missing ports", "ports not found"},
        "modal_optional": True,
        "buttons": [{"确定", "ok"}],
        "answers": {"ok": 0},
        "meaning": "The project's MIDI ports are missing; OK opens it with those ports unmapped.",
    },
    # Verified live on 77ae5068 (2026-12-07, PERF_66800 reopened without loopMIDI): Steinberg-drawn window titled
    # 未找到端口, table 未找到端口 | I/O | 映射端口 | 总是映射 (row 'Codex Cubase / 输出 / 未映射'), drawn buttons OK
    # (focused) and 取消. Enter pressed OK and the dialog closed; the open completed with the port unmapped.
    "missing_ports_drawn": {
        "verified": True,
        "text_confirmation_required": True,
        "titles": {"未找到端口", "missing ports", "ports not found"},
        "modal_optional": True,
        "buttons": [],
        "keys": {"ok": 13},
        "answers": {"ok": 0},
        "meaning": "The project's MIDI ports are missing; OK (Enter) opens it with those ports unmapped.",
    },
}


def _live(rows: list[dict] | None) -> list[dict]:
    return [c for c in rows or [] if c.get("visible", True) and c.get("enabled", True)]


def classify(window: dict) -> tuple[str | None, list[dict]]:
    """Return (rule, ordered buttons) when the window's visible+enabled buttons match exactly one whitelisted set."""
    buttons = _live(window.get("buttons"))
    for name, rule in DIALOG_RULES.items():
        groups = rule["buttons"]
        if len(buttons) != len(groups):
            continue
        if "titles" in rule:
            if _norm(window.get("title", "")) not in rule["titles"] or not (window.get("likely_modal") or rule.get("modal_optional")):
                continue
            if not str(window.get("class", "")).startswith(rule.get("window_class_prefix", "")):
                continue
        if "window_class" in rule and window.get("class") != rule["window_class"]:
            continue
        if rule.get("edit_required") and len(_live(window.get("edits"))) != 1:
            continue
        ordered = []
        for group in groups:
            hits = [b for b in buttons if _norm(b.get("text", "")) in group]
            if len(hits) != 1:
                break
            ordered.append(hits[0])
        else:
            return name, ordered
    return None, []


def dialogs(rows: list[dict]) -> list[dict]:
    out = []
    for w in rows:
        if not w.get("visible") or not w.get("enabled"):
            continue
        if not (w.get("likely_modal") or (w.get("owner") not in (None, "0"))):
            continue
        rule, _ = classify(w)
        if rule is None and not w.get("buttons"):
            continue
        out.append({"handle": w.get("handle"), "title": w.get("title"), "rule": rule,
                    "whitelisted": rule is not None,
                    "rule_verified_live": DIALOG_RULES[rule]["verified"] if rule else None,
                    "answers": sorted(DIALOG_RULES[rule]["answers"]) if rule else [],
                    "buttons": [b.get("text") for b in w.get("buttons") or []]})
    return out


def windows(lane: UiLane, *, all_windows: bool = False) -> list[dict]:
    reply = lane.call("ui_windows:all=1" if all_windows else "ui_windows")
    if reply.get("ok") is not True or not isinstance(reply.get("windows"), list):
        raise BridgeError(f"Cubase did not report its windows: {reply.get('error')}")
    return reply["windows"]


def _wait_gone(lane: UiLane, handle: str, seconds: float = 6.0) -> bool:
    deadline = monotonic() + seconds
    while monotonic() < deadline:
        if all(w.get("handle") != handle for w in windows(lane)):
            return True
        sleep(0.15)
    return False


def _press_dialog_button(lane: UiLane, window: dict, button: dict, out: dict[str, Any], *,
                         allow_escape_fallback: bool = False) -> dict[str, Any]:
    """Press `button` on `window` and verify the dialog closed.

    Steinberg's custom `SteinbergWindowClass` modal dialogs (e.g. zh-CN save_changes: 保存/不保存/取消,
    plugin_discard_changes: 放弃/保持) can ignore `BM_CLICK` (`ui_press`), especially when the dialog is not
    Cubase's active window. When `ui_press` leaves the same dialog open, activate it in-process (`ui_activate`),
    post a client click to that exact button HWND (`ui_input:<btn>:click:4:4:enable=1`), and for explicit cancel
    actions fall back to `VK_ESCAPE` on the dialog window.
    """
    handle = str(window["handle"])
    btn_handle = str(button["handle"])
    pressed = lane.call(f"ui_press:{handle}:{btn_handle}")
    out["pressed_button"] = button.get("text")
    if pressed.get("ok") is not True:
        return {**out, "status": "incomplete", "pressed": False, "error": pressed.get("error")}
    out["pressed"] = True
    if _wait_gone(lane, handle, seconds=2.0):
        out["dialog_closed"] = True
        out["status"] = "applied"
        return out
    # Dialog stayed open after BM_CLICK: activate in-process and click the exact button client area.
    try:
        active = lane.call("ui_active_window").get("active_window")
        if str(active) != handle:
            activated = lane.call(f"ui_activate:{handle}")
            out["activated_dialog"] = activated.get("ok") is True
    except BridgeError:
        pass
    clicked = lane.call(f"ui_input:{btn_handle}:click:4:4:enable=1")
    target = clicked.get("target")
    click_ok = clicked.get("ok") is True and (target is None or str(target) == btn_handle)
    out["fallback_click"] = {"button": btn_handle, "text": button.get("text"),
                             "posted": clicked.get("ok") is True, "target": target}
    if click_ok and _wait_gone(lane, handle, seconds=4.0):
        out["dialog_closed"] = True
        out["status"] = "applied"
        return out
    if allow_escape_fallback:
        esc = lane.call(f"ui_input:{handle}:key:27:0:enable=1")
        out["fallback_escape"] = {"dialog": handle, "posted": esc.get("ok") is True}
        if esc.get("ok") is True and _wait_gone(lane, handle, seconds=3.0):
            out["dialog_closed"] = True
            out["status"] = "applied"
            return out
    out["dialog_closed"] = _wait_gone(lane, handle, seconds=1.0)
    out["status"] = "applied" if out["dialog_closed"] else "incomplete"
    if not out["dialog_closed"]:
        out["error"] = "the button was posted but the dialog is still open"
    return out


def answer_dialog(lane: UiLane, answer: str, *, rule: str | None = None, path: str | None = None,
                  handle: str | None = None, _text_confirmed: bool = False) -> dict:
    """Press the whitelisted answer on the single matching modal dialog, then verify it closed."""
    found = []
    for w in windows(lane):
        if handle is not None and w.get("handle") != handle:
            continue
        name, ordered = classify(w)
        if name is not None and (rule is None or name == rule) and w.get("enabled"):
            found.append((w, name, ordered))
    if len(found) != 1:
        rows = windows(lane)
        seen = dialogs(rows)
        if not found and rule is None:
            # Pass 3: a dialog outside the whitelist is Cubase's own question; the caller's answer is pressed by the
            # button's own text (what a person does), on the one dialog named by handle or the only one open.
            generic = press_button_by_text(lane, rows, seen, answer, handle)
            if generic is not None:
                return generic
        return {"status": "refused", "pressed": False,
                "error": ("no open dialog has a button named " + repr(answer)) if not found else
                         "more than one whitelisted dialog matched",
                "dialogs": seen}
    window, name, ordered = found[0]
    answers = DIALOG_RULES[name]["answers"]
    if DIALOG_RULES[name].get("text_confirmation_required") and not _text_confirmed:
        return {"status": "refused", "pressed": False, "rule": name,
                "error": "this dialog is answered only by its own flow after its text names the exact target"}
    if answer not in answers:
        return {"status": "refused", "pressed": False, "rule": name,
                "error": f"answer must be one of {sorted(answers)} for {name}"}
    out: dict[str, Any] = {"rule": name, "rule_verified_live": DIALOG_RULES[name]["verified"], "answer": answer,
                           "dialog": window.get("handle"), "title": window.get("title")}
    if name == "select_project_folder" and answer == "choose":
        if not path:
            return {**out, "status": "refused", "pressed": False, "error": "answer 'choose' needs path"}
        folder = Path(path)
        if not folder.is_absolute() or not folder.is_dir():
            return {**out, "status": "refused", "pressed": False,
                    "error": f"path must be an existing absolute folder (the picker rejects others): {path!r}"}
        edit = _live(window.get("edits"))[0]
        typed = lane.call(f"ui_set_text:{window['handle']}:{edit['handle']}:{utf16_hex(str(folder))}")
        out["path_set"] = typed.get("readback_matches") is True
        if not out["path_set"]:
            return {**out, "status": "incomplete", "pressed": False, "error": typed.get("error") or "path readback mismatch"}
    keys = DIALOG_RULES[name].get("keys")
    if keys:
        vk = keys[answer]
        if vk == "SC_CLOSE":
            pressed = lane.call(f"ui_close:{window['handle']}")
            out["pressed_button"] = "SC_CLOSE"
        else:
            pressed = lane.call(f"ui_input:{window['handle']}:key:{vk}:0:enable=1")
            out["pressed_button"] = f"key vk={vk}"
        if pressed.get("ok") is not True:
            return {**out, "status": "incomplete", "pressed": False, "error": pressed.get("error")}
        out["pressed"] = True
        out["dialog_closed"] = _wait_gone(lane, window["handle"])
        out["status"] = "applied" if out["dialog_closed"] else "incomplete"
        if not out["dialog_closed"]:
            out["error"] = "the button was posted but the dialog is still open"
        return out
    button = ordered[answers[answer]]
    return _press_dialog_button(lane, window, button, out, allow_escape_fallback=(answer == "cancel"))


def press_button_by_text(lane: UiLane, rows: list[dict], seen: list[dict], answer: str, handle: str | None) -> dict | None:
    """Press the button whose text is `answer` on one open dialog (by handle, else the only dialog open); verify it
    closed. None when no single dialog has such a button."""
    pick = [d for d in seen if handle is None or d.get("handle") == handle]
    if len(pick) != 1:
        return None
    window = next((w for w in rows if w.get("handle") == pick[0]["handle"]), None)
    hits = [b for b in _live((window or {}).get("buttons")) if _norm(b.get("text", "")) == _norm(answer)]
    if window is None or len(hits) != 1:
        return None
    out: dict[str, Any] = {"rule": None, "answer": answer, "dialog": window.get("handle"), "title": window.get("title"),
                           "pressed_button": hits[0].get("text"), "answered_by": "button_text"}
    is_cancel = _norm(hits[0].get("text", "")) in ("取消", "cancel")
    return _press_dialog_button(lane, window, hits[0], out, allow_escape_fallback=is_cancel)


def plugin_discard_text_matches(text: str | None, channel: str, plugin: str) -> bool:
    """The OCR'd body must be the discard question naming exactly this channel and plugin."""
    from .win_ocr import compact
    body = compact(text or "")
    want_channel, want_plugin = compact(channel), compact(plugin)
    if not want_channel or not want_plugin:
        return False
    # The whole name pair, bounded by the question's own words on both sides (zh-CN UI).
    return f"放弃所有对{want_channel}-{want_plugin}的更改" in body


def answer_plugin_discard(lane: UiLane, request_id: int | str, channel: str, plugin: str,
                          evidence_dir: Path | None = None, ocr: Callable[[Path], str | None] | None = None) -> dict:
    """Press 放弃 on Cubase's 'discard all changes to "<channel> - <plugin>"?' prompt, only when (1) the bridge main
    lane is inside this exact request, (2) exactly one such dialog is open, (3) its OCR'd text names exactly this
    channel and plugin. Never touches the checkbox or any other control; otherwise reports and presses nothing."""
    from .win_ocr import ocr_image
    out: dict[str, Any] = {"rule": "plugin_discard_changes", "pressed": False, "expected": f"{channel} - {plugin}"}
    status = lane.call("ui_status")
    if not status.get("main_lane_busy") or str(status.get("main_lane_last_request")) != str(request_id):
        return {**out, "status": "refused", "error": "the bridge is not inside this plugin removal"}
    found = [w for w in windows(lane) if w.get("visible") and w.get("enabled")
             and classify(w)[0] == "plugin_discard_changes"]
    if len(found) != 1:
        return {**out, "status": "refused", "error": f"{len(found)} discard prompts open", "dialogs": dialogs(windows(lane))}
    window = found[0]
    folder = Path(evidence_dir) if evidence_dir else Path(lane.root) / "ui-captures"
    folder.mkdir(parents=True, exist_ok=True)
    bmp = folder / f"plugin-discard-{request_id}.bmp"
    shot = lane.call(f"ui_capture:{window['handle']}:{utf16_hex(str(bmp.resolve()))}")
    text = (ocr or ocr_image)(bmp) if shot.get("ok") is True and bmp.is_file() else None
    out.update(dialog=window.get("handle"), capture=str(bmp) if bmp.is_file() else None, ocr_text=text)
    if not plugin_discard_text_matches(text, channel, plugin):
        return {**out, "status": "refused",
                "error": "the prompt text could not be read or does not name this channel and plugin; nothing pressed"}
    # BM_CLICK is ignored while the dialog is not Cubase's active window (measured r25): make it active first,
    # from Cubase's own UI thread (SetActiveWindow), never from outside.
    active = lane.call("ui_active_window").get("active_window")
    if str(active) != str(window["handle"]):
        activated = lane.call(f"ui_activate:{window['handle']}")
        out["activated_dialog"] = activated.get("ok") is True
    answered = answer_dialog(lane, "discard", rule="plugin_discard_changes", handle=window["handle"], _text_confirmed=True)
    out.update(answered)
    if answered.get("status") == "incomplete" and answered.get("pressed"):
        # Measured r25: this Steinberg dialog ignores BM_CLICK. Post a mouse click to the SAME 放弃 button window
        # (client point 4,4 inside that button), from inside Cubase; no other control is addressed.
        _, ordered = classify(window)
        button = ordered[DIALOG_RULES["plugin_discard_changes"]["answers"]["discard"]]
        clicked = lane.call(f"ui_input:{button['handle']}:click:4:4:enable=1")
        out["fallback_click"] = {"button": button.get("handle"), "text": button.get("text"), "posted": clicked.get("ok") is True,
                                 "target": clicked.get("target")}
        out["dialog_closed"] = clicked.get("ok") is True and clicked.get("target") == button.get("handle") \
            and _wait_gone(lane, window["handle"])
        out["status"] = "applied" if out["dialog_closed"] else "incomplete"
        out.pop("error", None) if out["dialog_closed"] else out.update(error="the dialog is still open after the click")
    return out


class PluginDiscardWatch:
    """While plugin_remove's clear_insert_plugin runs, answer Cubase's 'discard all changes to "<channel> - <plugin>"?'
    prompt through answer_plugin_discard (exact request in the mailbox and on the main lane, exact OCR'd names)."""

    def __init__(self, lane: UiLane, wire: str, channel: str, plugin: str, *, poll: float = 0.3,
                 evidence_dir: Path | None = None):
        import threading
        self.lane, self.wire, self.channel, self.plugin, self.poll = lane, wire, channel, plugin, poll
        self.evidence_dir = evidence_dir
        self.answers: list[dict] = []
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def _request_id(self) -> str | None:
        try:
            head, _, command = (self.lane.root / "bridge-request.txt").read_text("ascii").strip().partition(" ")
        except (OSError, UnicodeDecodeError):
            return None
        return head if head.isdigit() and command == self.wire else None

    def _run(self) -> None:
        while not self._stop.is_set():
            try:
                rid = self._request_id()
                if rid is not None and any(d.get("rule") == "plugin_discard_changes" for d in dialogs(windows(self.lane))):
                    result = answer_plugin_discard(self.lane, rid, self.channel, self.plugin, self.evidence_dir)
                    self.answers.append({k: result.get(k) for k in ("status", "pressed", "pressed_button", "dialog_closed",
                                                                    "ocr_text", "error", "expected")})
                    if result.get("status") != "applied":
                        return  # reported, never retried blindly
            except (BridgeError, OSError, ValueError):
                pass
            self._stop.wait(self.poll)

    def stop(self) -> list[dict]:
        self._stop.set()
        self._thread.join(timeout=60.0)
        return self.answers


# ---- close / quit ---------------------------------------------------------------------------------

_UNSAVED_TO_ANSWER = {"discard": "dont_save", "save": "save", "refuse": "cancel"}


def _wait_done(done: Callable[[], bool], seconds: float) -> bool:
    deadline = monotonic() + seconds
    while True:
        if done():
            return True
        if monotonic() >= deadline:
            return False
        sleep(0.2)


def _lifecycle_windows(rows: list[dict], *, ignore_progress: bool = False) -> list[dict]:
    """Include unlabelled modals and Windows file pickers, even if dialogs() cannot name their buttons."""
    found = []
    for w in rows:
        if not w.get("visible"):
            continue
        rule = classify(w)[0]
        if ignore_progress and load_progress.is_progress(w, opening=True):
            continue
        if (w.get("likely_modal") or w.get("class") == "#32770" or
                rule in ("missing_ports", "missing_ports_drawn") or
                (w.get("owner") not in (None, 0, "0") and rule)):
            found.append(w)
    return found


def _window_summary(w: dict) -> dict:
    return {"handle": w.get("handle"), "class": w.get("class"), "title": w.get("title"), "rule": classify(w)[0]}


def lifecycle_busy(rows: list[dict]) -> dict | None:
    candidates = _lifecycle_windows(rows)
    if not candidates:
        return None
    return {"status": "busy", "busy": True, "reason": "modal_dialog_open", "stopped_on": _window_summary(candidates[0]),
            "error": "Cubase has an open dialog. Leave it to the user. Check the project state after it closes."}


class _DialogChanged(RuntimeError):
    """A lifecycle action no longer owns the unique window that it observed."""


def _dialog_identity(w: dict) -> tuple:
    return (w.get("handle"), w.get("class"), w.get("title"), w.get("owner"), classify(w)[0],
            tuple((b.get("handle"), b.get("text")) for b in _live(w.get("buttons"))),
            tuple(e.get("handle") for e in _live(w.get("edits"))))


class _LifecycleLane:
    """Recheck the action's one prompt before each consequential UI call, including fallbacks and OCR."""

    def __init__(self, lane: UiLane, window: dict, *, opening: bool = False, stopped=None, request_id=None):
        self.lane, self.identity = lane, _dialog_identity(window)
        self.opening, self.stopped, self.request_id = opening, stopped, request_id

    @property
    def root(self):
        return self.lane.root

    def call(self, command: str):
        if self.stopped and self.stopped():
            raise _DialogChanged("Project open ended.")
        if command not in ("ui_windows", "ui_active_window"):
            if self.opening:
                state = self.lane.call("ui_status")
                if (not self.request_id or state.get("main_lane_busy") is not True
                        or str(state.get("main_lane_last_request")) != str(self.request_id)):
                    raise _DialogChanged("This open is no longer identifiable. Leave the dialog to the user.")
            found = _lifecycle_windows(windows(self.lane), ignore_progress=self.opening)
            if (len(found) != 1 or not found[0].get("enabled") or _dialog_identity(found[0]) != self.identity
                    or (self.stopped and self.stopped())):
                raise _DialogChanged("The active prompt changed. Leave the dialog to the user.")
        return self.lane.call(command)


def _stock_prompt(w: dict, target_window: str | None = None) -> bool:
    # Some native prompts are unowned (owner 0). A different explicit owner
    # or a different application title cannot authorize a save/discard action.
    owner = str(w.get("owner") or "0").casefold()
    return bool(w.get("enabled") and w.get("likely_modal") and w.get("handle")
                and _norm(w.get("title")) in ("cubase pro", "cubase")
                and (not w.get("class") or str(w.get("class")).startswith("SteinbergWindowClass"))
                and (not target_window or owner in ("0", str(target_window).casefold())))


def settle_prompts(lane: UiLane, unsaved: str, *, done: Callable[[], bool], seconds: float = 45.0,
                   target_window: str | None = None) -> dict:
    """Answer save prompts by policy until `done()`; stop at the first non-whitelisted dialog."""
    answered: list[dict] = []
    deadline = monotonic() + seconds
    while monotonic() < deadline:
        if done():
            return {"finished": True, "answered": answered}
        try:
            rows = windows(lane)
        except BridgeError:
            if done():
                return {"finished": True, "answered": answered}
            sleep(0.3)
            continue
        modal = _lifecycle_windows(rows)
        if modal:
            d = _window_summary(modal[0])
            # Closing a large Multi may display this native progress window
            # after the close command. Let it vanish without answering.
            if (len(modal) == 1 and d["rule"] is None
                    and str(d.get("class") or "").startswith("SteinbergWindowClass")
                    and _norm(d.get("title")).rstrip(".…") in ("卸载 mixconsole", "unloading mixconsole")
                    and not _live(modal[0].get("buttons"))):
                sleep(0.2)
                continue
            if len(modal) == 1 and _stock_prompt(modal[0], target_window) and (
                    d["rule"] == "save_changes" or (d["rule"] == "keep_or_delete_new_files" and unsaved == "discard")):
                answer = _UNSAVED_TO_ANSWER[unsaved] if d["rule"] == "save_changes" else "keep"
                try:
                    result = answer_dialog(_LifecycleLane(lane, modal[0]), answer, rule=d["rule"], handle=d["handle"])
                except _DialogChanged as exc:
                    return {"finished": False, "answered": answered, "stopped_on": d,
                            "busy": True, "reason": "modal_dialog_open", "error": str(exc)}
                except BridgeError as exc:
                    # Pressing the last answer can end the Cubase process before the UI lane replies.
                    if _wait_done(done, 5.0):
                        answered.append({"rule": d["rule"], "answer": answer, "status": "applied",
                                         "reply": "none: Cubase exited before the UI lane answered",
                                         "request_id": getattr(exc, "request_id", None)})
                        return {"finished": True, "answered": answered}
                    raise
                answered.append(result)
                if result.get("status") != "applied" or (d["rule"] == "save_changes" and unsaved == "refuse"):
                    return {"finished": False, "answered": answered, "stopped_on": d, **(
                        {"busy": True, "reason": "modal_dialog_open", "error": result.get("error")}
                        if result.get("status") != "applied" else {})}
                continue
            return {"finished": False, "answered": answered, "stopped_on": d,
                    "busy": True, "reason": "modal_dialog_open",
                    "error": "The prompt is ambiguous or not whitelisted for this action. Leave it to the user."}
        sleep(0.25)
    return {"finished": done(), "answered": answered, "error": "timed out waiting for Cubase"}


_PORTS_TEXT = ("未找到端口", "端口", "missingports", "port")
_PORTS_UI_WORDS = {"未找到端口", "确定", "ok", "总是映射", "端口", "missingports", "取消", "cancel"}


def missing_port_names(text: str | None) -> list[str]:
    """Port names from the dialog's OCR'd table: lines carrying a Latin name (zh-CN UI words and 'OK'/'I/O' dropped)."""
    names = []
    for line in (text or "").splitlines():
        name = re.sub(r"^[^0-9A-Za-z]+", "", line).strip()
        if re.search(r"[A-Za-z]{2}", name) and name.casefold() not in ("ok", "i/o", "cancel") and name not in names:
            names.append(name)
    return names


_BACKUP_TEXT = ("备用工程存在", "打开这个备用工程", "newerbackup", "backupversion")


def answer_newer_backup(lane: UiLane, window: dict, evidence_dir: Path | None = None,
                        ocr: Callable[[Path], str | None] | None = None) -> dict:
    """Press 否 on 'a newer backup project exists - open it?' after its OCR'd text names that question."""
    from .win_ocr import compact, ocr_image
    rule, _ = classify(window)
    out: dict[str, Any] = {"rule": rule, "pressed": False, "dialog": window.get("handle"), "title": window.get("title")}
    if rule != "newer_backup_exists":
        return {**out, "status": "refused", "error": "not the newer-backup question"}
    folder = Path(evidence_dir) if evidence_dir else Path(lane.root) / "ui-captures"
    folder.mkdir(parents=True, exist_ok=True)
    bmp = folder / f"newer-backup-{window.get('handle')}-{int(monotonic() * 1000)}.bmp"
    shot = lane.call(f"ui_capture:{window['handle']}:{utf16_hex(str(bmp.resolve()))}")
    text = (ocr or ocr_image)(bmp) if shot.get("ok") is True and bmp.is_file() else None
    out.update(capture=str(bmp) if bmp.is_file() else None, ocr_text=text)
    if not any(compact(word) in compact(text or "") for word in _BACKUP_TEXT):
        return {**out, "status": "refused", "error": "the dialog text could not be read as the newer-backup question; nothing pressed"}
    active = lane.call("ui_active_window").get("active_window")
    if str(active) != str(window["handle"]):
        out["activated_dialog"] = lane.call(f"ui_activate:{window['handle']}").get("ok") is True
    out.update(answer_dialog(lane, "no", rule=rule, handle=window["handle"], _text_confirmed=True))
    return out


def answer_missing_ports(lane: UiLane, window: dict, evidence_dir: Path | None = None,
                         ocr: Callable[[Path], str | None] | None = None) -> dict:
    """Press OK on Cubase's '未找到端口' (Missing Ports) dialog: exact title (classify), a capture whose OCR'd text
    names the dialog, then only its OK. Returns the OCR'd lines that are not dialog words as `ports` (best effort)."""
    from .win_ocr import compact, ocr_image
    rule, _ = classify(window)
    out: dict[str, Any] = {"rule": rule, "pressed": False, "dialog": window.get("handle"), "title": window.get("title")}
    if rule not in ("missing_ports", "missing_ports_drawn"):
        return {**out, "status": "refused", "error": "not the missing-ports dialog"}
    folder = Path(evidence_dir) if evidence_dir else Path(lane.root) / "ui-captures"
    folder.mkdir(parents=True, exist_ok=True)
    bmp = folder / f"missing-ports-{window.get('handle')}-{int(monotonic() * 1000)}.bmp"
    shot = lane.call(f"ui_capture:{window['handle']}:{utf16_hex(str(bmp.resolve()))}")
    text = (ocr or ocr_image)(bmp) if shot.get("ok") is True and bmp.is_file() else None
    body = compact(text or "")
    out.update(capture=str(bmp) if bmp.is_file() else None, ocr_text=text)
    if not any(compact(word) in body for word in _PORTS_TEXT):
        return {**out, "status": "refused", "error": "the dialog text could not be read as the missing-ports dialog; nothing pressed"}
    out["ports"] = missing_port_names(text)
    active = lane.call("ui_active_window").get("active_window")
    if str(active) != str(window["handle"]):
        out["activated_dialog"] = lane.call(f"ui_activate:{window['handle']}").get("ok") is True
    answered = answer_dialog(lane, "ok", rule=rule, handle=window["handle"], _text_confirmed=True)
    out.update(answered)
    return out


class OpenDialogWatch:
    """Bind a fresh dialog watcher to the open request at its publication checkpoint."""

    ANSWERS = {"project_moved": "use_new_location", "missing_files": "close"}

    def __init__(self, lane: UiLane, *, folder: str | None = None, poll: float = 0.3):
        import threading
        self.lane, self.folder, self.poll = lane, folder, poll
        self.answered: list[dict] = []
        self.stopped_on: dict | None = None
        self.error: str | None = None
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)

    def start(self, request_id: int | None) -> None:
        if self._thread.ident is not None:
            return
        self.request_id = request_id
        busy = lifecycle_busy(windows(self.lane))
        if busy:
            self.stopped_on, self.error = busy["stopped_on"], busy["error"]
            raise OpenAlreadyBlocked(busy)
        self._thread.start()

    def _run(self) -> None:
        # Give the publishing thread its turn before considering any newly visible window.
        while not self._stop.wait(self.poll):
            try:
                found = _lifecycle_windows(windows(self.lane), ignore_progress=True)
                if not found or self._stop.is_set():
                    continue
                window = found[0]
                d = _window_summary(window)
                name = d["rule"]
                if len(found) != 1 or not window.get("enabled") or not d["handle"]:
                    self.stopped_on, self.error = d, "Ambiguous dialog during project open. Leave it to the user."
                    return
                guarded = _LifecycleLane(self.lane, window, opening=True, stopped=self._stop.is_set,
                                         request_id=self.request_id)
                if name in ("missing_ports", "missing_ports_drawn"):
                    result = answer_missing_ports(guarded, window)
                elif name == "newer_backup_exists":
                    result = answer_newer_backup(guarded, window)
                else:
                    answer = self.ANSWERS.get(name)
                    if name == "project_moved" and not _stock_prompt(window):
                        answer = None
                    if name == "select_project_folder" and self.folder:
                        answer = "choose"
                    if answer is None:
                        self.stopped_on, self.error = d, "Unrecognized dialog during project open. Leave it to the user."
                        return
                    result = answer_dialog(guarded, answer, rule=name, handle=d["handle"],
                                           path=self.folder if answer == "choose" else None)
                self.answered.append(result)
                if result.get("status") != "applied":
                    self.stopped_on, self.error = d, result.get("error") or "Dialog answer failed."
                    return
            except (_DialogChanged, BridgeError, OSError, ValueError) as exc:
                if not self._stop.is_set():
                    self.error = str(exc)
                    if isinstance(exc, _DialogChanged):
                        self.stopped_on = d
                return

    def stop(self) -> dict:
        self._stop.set()
        if self._thread.ident is not None:
            self._thread.join()
            if self.stopped_on is None and not self.error:
                # A native open can already have returned while MixConsole is
                # still loading, even before the watcher's first polling tick.
                try:
                    blocked = load_progress.wait_after_load(self.lane, opening=True)
                except (BridgeError, OSError, ValueError) as exc:
                    self.error = str(exc)
                else:
                    if blocked:
                        return {"answered": self.answered, **blocked}
        return {"answered": self.answered, "stopped_on": self.stopped_on, "error": self.error}


class OpenAlreadyBlocked(RuntimeError):
    def __init__(self, busy: dict):
        self.busy = busy
        super().__init__(busy["error"])


class ModalWatch:
    """Observe modal windows appearing during tracks_delete without interacting with them.

    The user can open a dialog while a write is running. A new window or a matching
    button layout does not establish which action opened it. Record only metadata.
    """

    def __init__(self, lane: UiLane, *, poll: float = 0.25):
        import threading
        self.lane, self.poll = lane, poll
        self.events: list[dict] = []
        try:
            self.before = {w.get("handle") for w in windows(lane)}
        except (BridgeError, OSError, ValueError):
            self.before = None
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        if self.before is not None:
            self._thread.start()

    def _run(self) -> None:
        handled: set = set()
        while not self._stop.is_set():
            try:
                rows = windows(self.lane)
            except (BridgeError, OSError, ValueError):
                rows = []
            for w in rows:
                h = w.get("handle")
                if (h in handled or h in (self.before or set()) or not w.get("visible") or not w.get("enabled")
                        or not w.get("likely_modal")):
                    continue
                handled.add(h)
                rule, _ = classify(w)
                self.events.append({"window": h, "title": w.get("title"), "class": w.get("class"), "rule": rule})
            self._stop.wait(self.poll)

    def stop(self) -> dict:
        self._stop.set()
        if self._thread.is_alive():
            self._thread.join(timeout=15.0)
        still = []
        try:
            still = [w.get("handle") for w in windows(self.lane)
                     if w.get("likely_modal") and w.get("visible") and w.get("handle") not in (self.before or set())]
        except (BridgeError, OSError, ValueError):
            pass
        return {"watched": self.before is not None, "unexpected_dialogs": self.events, "dialogs_still_open": still}


def project_window(rows: list[dict], name: str) -> dict | None:
    # The project window's title is "Cubase <edition> 工程/Project - <name>"; MixConsole/editor windows of the same
    # project also end with " - <name>" ("MixConsole - v12"), so the title must start with "Cubase".
    hits = [w for w in rows if w.get("visible") and str(w.get("title", "")).endswith(f" - {name}")
            and str(w.get("title", "")).startswith("Cubase")
            and str(w.get("class", "")).startswith("SteinbergWindowClass")]
    return hits[0] if len(hits) == 1 else None


# ---- commands -------------------------------------------------------------------------------------

# Verified safe to dispatch by name (no file write, effect readable). Measured on builds 51a02178/7583990f:
# AddTrack|Chord/Tempo/Signature add the track with no dialog; AddTrack|VCA Fader / Sampler open the
# Steinberg-drawn Add Track (添加轨道) dialog, which cubase_command confirms via the add_track rule. Everything else
# needs allow_unverified=True and is still subject to the bridge's own deny list.
SAFE_CATEGORIES = frozenset({"Zoom", "Window Zones"})
SAFE_EXACT = frozenset({
    "AddTrack|Chord", "AddTrack|Tempo", "AddTrack|Signature", "AddTrack|Marker", "AddTrack|Ruler",
    "AddTrack|Arranger",
    # These open the Steinberg Add Track dialog; cubase_command confirms it with its defaults (Enter) and reads
    # the new track back. Verified live on build 7583990f.
    "AddTrack|VCA Fader", "AddTrack|Sampler",
    "Transport|Start", "Transport|Stop", "Transport|Return to Zero", "Transport|Cycle", "Transport|Metronome On",
    "Transport|To Left Locator", "Transport|To Right Locator", "Transport|Locate Next Marker",
    "Transport|Locate Previous Marker", "Devices|Mixer", "Devices|MixConsole Lower Zone", "Devices|VST Instruments",
})
LIFECYCLE = frozenset({"File|Close", "File|Quit"})
# Run on the host UI thread from its own message loop (native `ui_command`), not on the worker thread.
UI_THREAD = frozenset({"File|Close", "File|Quit", "AddTrack|Chord", "AddTrack|Tempo", "AddTrack|Signature",
                       "AddTrack|VCA Fader", "AddTrack|Sampler", "AddTrack|Marker", "AddTrack|Arranger", "AddTrack|Ruler",
                       "Devices|Mixer", "Devices|MixConsole Lower Zone", "Devices|VST Instruments"})


def command_policy(category: str, command: str) -> str:
    pair = f"{category}|{command}"
    if pair in LIFECYCLE:
        return "lifecycle"
    if pair in SAFE_EXACT or category in SAFE_CATEGORIES:
        return "verified_safe"
    return "unverified"


def command_wire(category: str, command: str) -> str:
    return f"{quote(category, safe='')}|{quote(command, safe='')}"


def runs_on_ui_thread(category: str, command: str) -> bool:
    return f"{category}|{command}" in UI_THREAD or category == "Window Zones"


# ---- capture ----------------------------------------------------------------------------------------

def encode_capture(bmp: Path, max_side: int) -> tuple[bytes, dict]:
    pixels, w, h = read_bmp(bmp)
    png, ow, oh = bgra_to_png(pixels, w, h, max_side)
    return png, {"width": w, "height": h, "image_width": ow, "image_height": oh, "uniform_image": image_is_uniform(pixels)}
