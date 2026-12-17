"""First-run creation through Cubase's own Hub. Never guess a template or a screen coordinate."""
from __future__ import annotations

import json
from pathlib import Path
import subprocess
import tempfile
import time

from . import ui_ops, win_ocr
from .channel_strip import _hash
from ..core.mailbox import BridgeError
from ..core.ui_lane import read_bmp, utf16_hex


def _hub(lane):
    rows = ui_ops.windows(lane)
    hubs = [w for w in rows if w.get("title") in ("Cubase Pro Hub", "Cubase Hub")
            and w.get("visible") and w.get("enabled") and not w.get("iconic")
            and w.get("ui_thread") and w.get("class", "").startswith("SteinbergWindowClass")]
    if len(hubs) == 1 and not ui_ops.lifecycle_busy(rows):
        return hubs[0]
    raise ValueError("Open the Projects page of the Cubase Hub with no project or dialog open, "
                     "or provide template_path pointing to a blank .cpr.")


def _labels(path, lang):
    # Keep line bounds from the same Windows OCR engine as the file and preset dialogs.
    prefix, sep, _ = win_ocr._SCRIPT.partition("foreach ($line in $result.Lines)")
    if not sep:
        return []
    script = path.with_suffix(".ps1")
    script.write_text(prefix + r"""
$lines = foreach ($line in $result.Lines) {
    $rects = @(foreach ($word in $line.Words) { $word.BoundingRect })
    $first = $rects[0]
    $last = $rects[-1]
    [PSCustomObject]@{text=$line.Text; x=$first.X; y=$first.Y; r=($last.X+$last.Width); h=$first.Height}
}
ConvertTo-Json -InputObject @($lines) -Compress
""", encoding="utf-8-sig")
    try:
        r = subprocess.run([win_ocr.windows_powershell(), "-NoProfile", "-NonInteractive", "-File",
                            str(script), "-Path", str(path), "-Lang", lang], timeout=10, capture_output=True,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        return [] if r.returncode else json.loads(r.stdout.decode("utf-8-sig"))
    except (OSError, ValueError, subprocess.TimeoutExpired):
        return []


def _plus(image, x, y, h):
    """Require the adjacent new-project glyph, regardless of theme and display scaling."""
    radius = max(2, round(.4*h))
    pixels = image.load()
    for cy in range(max(radius, y+h//4), min(image.height-radius, y+3*h//4+1)):
        for cx in range(max(radius, x-7*h), min(image.width-radius, x+radius)):
            ink = sum(pixels[cx, cy])
            if all(abs(sum(pixels[cx+i, cy+j])-ink) < 90
                   for i,j in ((radius,0),(-radius,0),(0,radius),(0,-radius))):
                background = [sum(pixels[cx+i, cy+j]) for i in (-radius,radius) for j in (-radius,radius)]
                if max(background)-min(background) < 70 and abs(background[0]-ink) > 105:
                    return cx
    return None


def _button(image, labels, scale):
    # Exact label on the action row, not a project called "Create Empty Project" in Recents.
    matches = []
    for line in labels:
        title = win_ocr.compact(line["text"]).strip("+＋.,，。…")
        if title not in ("创建空白工程", "创建空工程", "建立空白專案", "createemptyproject"):
            continue
        x, y, r, h = [round(line[k] / scale) for k in ("x", "y", "r", "h")]
        if not (0 < x < r < image.width and 0 < y < image.height * .38 and h > 0):
            continue
        glyph = _plus(image, x, y, h)
        if glyph is not None:
            matches.append((x, y, r, h, glyph))
    if len(matches) != 1:
        return None
    x, y, r, h, glyph = matches[0]
    box = (max(0, glyph - h), max(0, y - h//2), min(image.width, r+h), min(image.height, y+2*h))
    return ":".join(map(str, (image.width, image.height, *box, (x+r)//2, y+h//2, f"{_hash(image, box):016x}")))


def _token(lane, hub, pid):
    from PIL import Image, ImageOps
    with tempfile.TemporaryDirectory(prefix="cubase-new-") as folder:
        path = Path(folder) / "hub.bmp"
        shot = lane.call(f"ui_capture:{hub['handle']}:{utf16_hex(str(path))}")
        if (not shot.get("ok") or shot.get("uniform_image") or shot.get("pid") != pid
                or shot.get("thread") != hub["thread"]):
            raise ValueError("The Cubase Hub is unavailable. Open its Projects page or supply template_path.")
        pixels, w, h = read_bmp(path)
        image = Image.frombytes("RGB", (w, h), pixels, "raw", "BGRX")
        scale = min(3, 3800 / w)
        crop = image.crop((0, 0, w, int(h * .38)))
        path = path.with_suffix(".png")
        ImageOps.autocontrast(crop.convert("L")).resize((round(w*scale), round(crop.height*scale))).save(path)
        for lang in ("zh-Hans-CN", "en-US"):
            token = _button(image, _labels(path, lang), scale)
            if token:
                return token
    raise ValueError("Cannot identify Create Empty Project on the Hub. Use its Projects page with Windows "
                     "English or Chinese OCR, or provide template_path to a saved blank .cpr.")


def _idle(studio, pid=None):
    state = studio.status()
    if not (state.get("connected") and state.get("open_project_count") == 0
            and state.get("active_project") is False and state.get("pending_receipts") == 0
            and state.get("cubase_pid") and (pid is None or state["cubase_pid"] == pid)):
        raise ValueError("No blank template installed. Start from the idle Cubase Hub or supply "
                         "template_path to a saved blank project. No other template was substituted.")
    return state["cubase_pid"]


class _FolderLane(ui_ops._LifecycleLane):
    """A folder chooser gets one submit, never the generic activate-and-retry path."""

    def __init__(self, lane, dialog, folder):
        super().__init__(lane, dialog)
        self.folder = str(folder)
        self.sent = False

    def call(self, command):
        if command in ("ui_windows", "ui_active_window"):
            return super().call(command)
        if self.sent or not command.startswith(("ui_set_text:", "ui_press:")):
            raise ui_ops._DialogChanged("Leave the folder chooser open. No retries.")
        if command.startswith("ui_press:"):
            active = ui_ops._lifecycle_windows(ui_ops.windows(self.lane))
            fields = ui_ops._live(active[0].get("edits")) if len(active) == 1 else []
            if len(fields) != 1 or fields[0].get("text") != self.folder:
                raise ui_ops._DialogChanged("The project folder changed. Left the dialog open.")
            self.sent = True
        return super().call(command)


def _wait_for_project(studio, lane, hub, folder, pid):
    deadline = time.monotonic() + 16
    chosen = False
    while time.monotonic() < deadline:
        time.sleep(.12)
        rows = ui_ops.windows(lane)
        dialogs = ui_ops._lifecycle_windows(rows, ignore_progress=True)
        if dialogs:
            dialog = dialogs[0]
            if (chosen or len(dialogs) != 1 or ui_ops.classify(dialog)[0] != "select_project_folder"
                    or dialog.get("owner") != hub["handle"]):
                raise BridgeError("Unexpected or unrelated dialog during Hub creation. Left it open.")
            scoped = _FolderLane(lane, dialog, folder)
            reply = ui_ops.answer_dialog(scoped, "choose", rule="select_project_folder",
                                         path=str(folder), handle=dialog["handle"])
            if reply.get("status") != "applied":
                raise BridgeError("The new-project folder was not confirmed. Check the Cubase dialog.")
            chosen = True
            continue
        if any(w.get("visible") and w.get("handle") == hub["handle"] for w in rows):
            continue
        studio._forget_project()
        state = studio.status()
        if state.get("open_project_count") == 0:
            continue
        if (state.get("cubase_pid") != pid or state.get("open_project_count") != 1
                or not state.get("active_project") or state.get("document_status") != "unsaved"
                or state.get("document_path") or not state.get("project_id")):
            raise BridgeError("The new untitled Cubase project could not be identified. Nothing else was sent.")
        return state, chosen
    raise BridgeError("Timed out waiting for the new empty project. Check Cubase before another action.")


def create_in_hub(studio, path: Path, checkpoint=None):
    """Hub-only fallback for a fresh machine. Persist the first file before musical edits."""
    from ..core.host import active_project
    from ..core.project_save import save_project_copy

    pid = _idle(studio)
    if path.exists() or path.is_symlink():
        raise ValueError(f"target_exists_overwrite_refused: {path}")
    lane = studio._ui_lane()
    hub = _hub(lane)
    token = _token(lane, hub, pid)
    if checkpoint:
        checkpoint()
    _idle(studio, pid)
    if _hub(lane)["handle"] != hub["handle"]:
        raise ValueError("The Hub changed before creation. No project was created.")
    path.parent.mkdir(exist_ok=True, parents=True)
    result = dict(path=str(path), project_dir=str(path.parent), audio_dir=str(path.parent / "Audio"),
                  template_used=None, template_path=None, creation_method="hub_empty", dialog_path_used=True)
    try:
        # The native guarded input checks exact pixels, process, HWND and drag state
        # on the UI thread. Do not send an unguarded second click on failure.
        posted = lane.call(f"ui_input:{hub['handle']}:strip:{pid}:{token}:enable=1")
        result["open_request_id"] = str(posted.get("id"))
        if not posted.get("posted"):
            raise BridgeError(posted.get("error") or "Hub button press not confirmed.")
        state, chosen = _wait_for_project(studio, lane, hub, path.parent, pid)
        result.update(project_id=state["project_id"], folder_dialog_used=chosen)
        view = studio.project_overview(include_mixer=False, include_inserts=False)
        transport = view.get("transport") or {}
        if ((view.get("project") or {}).get("id") != state["project_id"] or view.get("parts")
                or view.get("audio_items") or transport.get("playing") or transport.get("recording")
                or any(t.get("kind") not in ("", None, "native_folder_track") for t in view.get("tracks", []))):
            raise BridgeError("The new project no longer looks empty and stopped. Left it open without saving.")
        if not chosen:
            result["location_note"] = "Cubase selected its default project media directory. Save As names the CPR only."
            result["audio_dir"] = None
        with studio.mailbox.session() as session:
            project = active_project(session)
            if project.id != state["project_id"]:
                raise BridgeError("The active project changed before its first save.")
            saved = save_project_copy(session, project, path, checkpoint)
        result["first_save"] = saved
        studio._forget_project()
        after = studio.status()
        if (saved.get("status") != "saved" or after.get("project_id") != state["project_id"]
                or not after.get("document_path") or Path(after["document_path"]) != path):
            raise BridgeError(saved.get("error") or "Could not confirm the new project's first save and active path.")
        return dict(result, status="created", active=True,
                    project_root_token=state["open_projects"][0]["root"])
    except (BridgeError, OSError, ValueError, ui_ops._DialogChanged) as exc:
        studio._forget_project()
        return dict(result, status="incomplete", automatic_retry_allowed=False, error=str(exc),
                    hint="Check cubase_status and the Hub. Do not repeat creation if the project already exists.")
