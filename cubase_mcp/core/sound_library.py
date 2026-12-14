"""One searchable index over the producer's sounds: samples, presets, patches, kits (and MIDI files), backed by SQLite.

Built from a names-only walk of the configured roots (no file contents are read except the 48-byte header of a
.vstpreset, which names the plug-in class). The walk and the tagging rules come from the deploy-25 library survey
(sound-library/inventory_libraries.py + build_compact_index.py). The index is a cache: it is built on first use and
rebuilt on demand (refresh); searching never walks the disk.

Every row has a stable `sound_id` (hash of the normalised path) and, at query time, a route verdict: whether the MCP
can load it by itself today (`auto_loadable`) and if not, why. Only routes proven live are marked auto-loadable
(deploy 27, build de1515c33f189e73):
  - WAV samples: zero-dialog headless WAV import onto an Audio track (proven since Ticket 3; re-checked in deploy 27).
  - .vstpreset files (incl. snapshots this MCP saves) of instruments whose state capture/apply was proven live:
    Retrologue and Serum 2.
Not auto-loadable (deploy 27 measurements): plug-in native files (.vital/.SerumPreset/.nki/.nbkt/.fxp ...) - the
in-process editor file drop loaded nothing (Serum 2 refused at DragEnter; Vital/Nexus expose no controller state;
Kontakt/Battery state differs on every read, so the bridge cannot capture/restore them).
"""

from __future__ import annotations

from collections.abc import Callable, Iterable, Sequence
from dataclasses import dataclass
import hashlib
import os
from pathlib import Path, PurePosixPath
import re
import sqlite3
import threading
import time

SCHEMA_VERSION = 1

# ext -> (index kind, loader plug-in). Same table as the survey's build_compact_index.py.
EXT = {
    ".nki": ("patch", "Kontakt 8"), ".nkm": ("multi", "Kontakt 8"), ".nksn": ("snapshot", "Kontakt 8"),
    ".nkb": ("bank", "Kontakt 8"), ".nbkt": ("kit", "Battery 4"),
    ".vstpreset": ("preset", None), ".serumpreset": ("preset", "Serum 2"),
    ".vital": ("preset", "Vital"), ".fxb": ("bank", "VST2 bank"), ".fxp": ("preset", "VST2 program"),
    ".spf": ("preset", "Spire"), ".h2p": ("preset", "u-he"), ".nmsv": ("preset", "Massive"),
    ".nksf": ("preset", "Komplete Kontrol"), ".mxgrp": ("kit", "Maschine"), ".mxsnd": ("preset", "Maschine"),
    ".exs": ("patch", "Logic EXS24"), ".sfz": ("patch", "SFZ"), ".obw": ("kit", "Superior Drummer 3"),
    ".wav": ("audio", None), ".aif": ("audio", None), ".aiff": ("audio", None), ".flac": ("audio", None),
    ".mp3": ("audio", None), ".rx2": ("audio_rex", None), ".rex": ("audio_rex", None),
    ".mid": ("midi", None), ".midi": ("midi", None),
}
# Model-facing sound types.
SOUND_TYPE = {"audio": "sample", "audio_rex": "sample", "preset": "preset", "bank": "preset", "patch": "patch",
              "multi": "patch", "snapshot": "patch", "kit": "kit", "midi": "midi"}
SOUND_TYPES = ("sample", "preset", "patch", "kit", "midi")
# Audio under these path fragments is an instrument's own content, not a sample to drag in (survey rule).
_INTERNAL = re.compile(r"(?i)(nexus library/samples|serum v2 .*?/(?:.*?/)?samples|/wavetables?/|battery 4 factory library|"
                       r"vital pro/.*?/wavetables|\.nicnt|/instruments/|kontakt factory library|/samples/.*\.flac$)")

TYPE_WORDS = {
    "kick": "kick", "bd": "kick", "kik": "kick", "snare": "snare", "sd": "snare", "snr": "snare", "clap": "clap",
    "hat": "hat", "hats": "hat", "hh": "hat", "hihat": "hat", "hihats": "hat", "openhat": "hat", "ride": "ride",
    "crash": "crash", "cymbal": "cymbal", "tom": "tom", "toms": "tom", "perc": "perc", "percussion": "perc",
    "shaker": "perc", "808": "808", "bass": "bass", "sub": "bass", "reese": "bass", "lead": "lead", "leads": "lead",
    "pad": "pad", "pads": "pad", "pluck": "pluck", "plucks": "pluck", "arp": "arp", "chord": "chord", "chords": "chord",
    "stab": "stab", "fx": "fx", "sfx": "fx", "riser": "fx", "uplifter": "fx", "downlifter": "fx", "impact": "fx",
    "sweep": "fx", "vocal": "vocal", "vocals": "vocal", "vox": "vocal", "keys": "keys", "piano": "piano",
    "ep": "keys", "rhodes": "keys", "organ": "keys", "string": "strings", "strings": "strings", "brass": "brass",
    "guitar": "guitar", "synth": "synth", "bell": "bell", "bells": "bell", "drum": "drums", "drums": "drums",
    "kit": "drums", "loop": "loop", "fill": "fill", "atmos": "atmos", "atmosphere": "atmos", "texture": "atmos",
    "drone": "atmos", "seq": "seq", "sequence": "seq", "top": "loop", "break": "loop", "flute": "woodwind",
    "sax": "woodwind", "woodwind": "woodwind", "choir": "vocal", "harp": "harp", "marimba": "mallet",
    "mallet": "mallet", "violin": "strings", "cello": "strings",
}
# Chinese producer words -> the same English tags (longest match first).
ZH_WORDS = {
    "底鼓": "kick", "大鼓": "kick", "踢鼓": "kick", "军鼓": "snare", "小鼓": "snare", "拍手": "clap", "掌声": "clap",
    "踩镲": "hat", "闭镲": "hat", "开镲": "hat", "镲片": "cymbal", "吊镲": "crash", "叮叮镲": "ride", "嗵鼓": "tom",
    "通鼓": "tom", "打击乐": "perc", "打击": "perc", "沙锤": "perc", "贝斯": "bass", "低音": "bass", "贝司": "bass",
    "主音": "lead", "主旋律": "lead", "铺底": "pad", "垫音": "pad", "长音": "pad", "拨弦": "pluck", "琶音": "arp",
    "和弦": "chord", "人声": "vocal", "唱": "vocal", "合唱": "vocal", "钢琴": "piano", "电钢": "keys", "键盘": "keys",
    "风琴": "keys", "弦乐": "strings", "小提琴": "strings", "大提琴": "strings", "铜管": "brass", "吉他": "guitar",
    "合成器": "synth", "铃": "bell", "钟": "bell", "鼓组": "drums", "鼓": "drums", "循环": "loop", "加花": "fill",
    "音效": "fx", "上升": "fx", "冲击": "fx", "氛围": "atmos", "环境": "atmos", "纹理": "atmos", "音序": "seq",
    "长笛": "woodwind", "笛子": "woodwind", "萨克斯": "woodwind", "竖琴": "harp", "马林巴": "mallet",
}
# Chinese descriptive words -> English name words (matched against file and folder names).
ZH_ADJ = {
    "温暖": "warm", "暖": "warm", "黑暗": "dark", "暗": "dark", "明亮": "bright", "亮": "bright", "柔和": "soft",
    "干净": "clean", "脏": "dirty", "失真": "distort", "复古": "vintage", "模拟": "analog", "史诗": "epic",
    "空灵": "air", "梦幻": "dream", "悲伤": "sad", "快乐": "happy", "古典": "classic", "电子": "electro",
    "嘻哈": "hip", "陷阱": "trap", "浩室": "house", "科技": "techno", "爵士": "jazz", "民族": "ethnic", "中国": "chinese",
    "古筝": "guzheng", "二胡": "erhu", "琵琶": "pipa", "笛": "flute", "宽": "wide", "厚": "fat", "胖": "fat",
    "冷": "cold", "金属": "metal", "玻璃": "glass", "低频": "sub", "重": "heavy", "轻": "light", "慢": "slow", "快": "fast",
}
ZH_FORMS = {"单发": "oneshot", "单音": "oneshot", "一次性": "oneshot", "循环": "loop", "乐句": "loop"}
_FORM_WORDS = {"loop": "loop", "loops": "loop", "oneshot": "oneshot", "one shot": "oneshot", "one-shot": "oneshot",
               "one_shot": "oneshot", "shot": "oneshot", "shots": "oneshot", "oneshots": "oneshot", "one shots": "oneshot"}
_RE_BPM = re.compile(r"(?<!\d)(\d{2,3})\s?(?:bpm)\b|\bbpm\s?(\d{2,3})\b", re.I)
_RE_KEY_TOKEN = re.compile(r"(?:^|[_\-\s(\[])([A-G](?:#|b)?)(maj|min|m|major|minor)?(?=$|[_\-\s)\].])")
_RE_WORD = re.compile(r"[A-Za-z]+|\d+")
_RE_CJK = re.compile(r"[㐀-鿿]+")
_RE_LATIN = re.compile(r"[A-Za-z0-9#]+")

# Instrument class ids whose .vstpreset state load was proven live (deploy 27 e6: capture -> .vstpreset -> apply on a
# fresh instance, component+controller hash equal, parameters equal; earlier deploys: Retrologue factory preset).
PROVEN_PRESET_CLASSES = {
    "CC3695D88FE74881B46E6CCFFB291CFF": "Retrologue",
    "56534558667350736572756D20320000": "Serum 2",
    # deploy 29 f3: build 29 applies Vital component-only (controller kNotImplemented accepted); 200/200 parameters equal
    # and the readback matches exactly. Byte-level undo is not exact (Vital re-encodes its sample buffer); parameters restore.
    "56535456697461766974616C00000000": "Vital",
}
# Instruments measured live whose .vstpreset/snapshot state the bridge cannot load (deploy 27, updated deploy 28).
BLOCKED_STATE_CLASSES = {
    "ABCDEF019182FAEB726546584E455855": ("Nexus", "Loading .vstpreset state into Nexus is not proven (Nexus exposes no controller "
                                                  "state and changes its own state when its editor opens)"),
    "5653544E694B386B6F6E74616B742038": ("Kontakt 8", "Kontakt's state differs on every read: a snapshot loads back and is matched by "
                                                      "plug-in identity only, and that the sound itself comes back is not yet proven"),
    "5653544E426134626174746572792034": ("Battery 4", "Battery's state differs on every read; loading its state is not proven"),
}
# .vstpreset classes that must never be applied (pre-write refusal). Vital was here in deploy 28 (kNotImplemented left it
# half-changed); build 29 applies it component-only and deploy 29 f3 verified it, so the guard was lifted.
STATE_APPLY_UNSUPPORTED: dict[str, str] = {}
# Native files proven to load by an in-process drop on the plug-in's editor (plugin -> extensions). Deploy 29 f8 (build
# a9e8dadedb3882a5): NOIRE Pure.nki on Kontakt 8 loaded with no dialog and rendered sound; .nki only when its library
# content checks complete (kontakt_content_check).
DROP_LOADABLE: dict[str, tuple[str, ...]] = {"Kontakt 8": (".nki",)}
DROP_PLUGIN_CLASS = {"Kontakt 8": "5653544E694B386B6F6E74616B742038"}
_NATIVE_FILE_REASON = {
    "Vital": ("A .vital preset opens only inside Vital; dropping it on Vital's editor in-process was refused by Vital at "
              "every point tried (deploy 29 build 29: 9 scanned points; a .wav on the same editor was accepted), so there is no unattended route."),
    "Serum 2": ("Serum 2 refuses a dropped .SerumPreset at every point of its editor (deploy 29, build 29: 9 scanned "
                "points, DragEnter effect 0, nothing changed); no other route loads .SerumPreset files."),
    "Kontakt 8": ("Only Kontakt .nki instruments load unattended (dropped on Kontakt's editor, proven live); multis, "
                  "snapshots and banks are not proven. Load this file inside Kontakt."),
    "Battery 4": "Battery kits load only inside Battery; no unattended loading route is proven.",
    "Nexus": "Nexus .fxp presets load only inside Nexus; no unattended loading route is proven.",
}


def vstpreset_class(path: str | os.PathLike) -> str | None:
    """The plug-in class id a .vstpreset file names (header bytes 8..40), or None."""
    return _vst3_class(os.fspath(path))


# Library roots are local to each tester. Add more with --sound-root or
# CUBASE_MCP_SOUND_ROOTS (semicolon-separated on Windows).
DEFAULT_LIBRARY_ROOTS: tuple[str, ...] = ()


def _app_dir() -> Path:
    return Path(os.environ.get("LOCALAPPDATA", str(Path.home()))) / "Cubase MCP"


def sound_index_path() -> Path:
    return Path(os.environ.get("CUBASE_MCP_SOUND_INDEX") or (_app_dir() / "sound-index.sqlite"))


def snapshot_dir() -> Path:
    """Where save_snapshot writes .vstpreset files (indexed with the libraries)."""
    return Path(os.environ.get("CUBASE_MCP_SNAPSHOT_DIR") or (_app_dir() / "snapshots"))


def default_sound_roots() -> list[Path]:
    env = os.environ.get("CUBASE_MCP_SOUND_ROOTS")
    roots = [Path(r) for r in env.split(os.pathsep) if r.strip()] if env else [Path(r) for r in DEFAULT_LIBRARY_ROOTS]
    roots += [Path.home() / "Documents" / "VST3 Presets", Path(os.environ.get("PROGRAMDATA", r"C:\ProgramData")) / "VST3 Presets"]
    return [r for r in roots if r.is_dir()]


def _like_prefix(folder: Path) -> str:
    """SQL LIKE pattern for every path under `folder` (case-insensitive for ASCII; '!' escapes)."""
    base = os.path.normpath(os.fspath(folder)).rstrip("\\/") + os.sep
    return base.replace("!", "!!").replace("%", "!%").replace("_", "!_") + "%"


def sound_id_for(path: str | os.PathLike) -> str:
    norm = os.path.normcase(os.path.normpath(os.fspath(path)))
    return "snd-" + hashlib.sha1(norm.encode("utf-8", "surrogatepass")).hexdigest()[:16]


def _tags(parts: Sequence[str]) -> tuple[list[str], str | None, int | None]:
    text = " ".join(parts)
    low = text.lower()
    tags = {TYPE_WORDS[w.lower()] for w in _RE_WORD.findall(text) if w.lower() in TYPE_WORDS}
    for zh, tag in ZH_WORDS.items():
        if zh in text:
            tags.add(tag)
    form = None
    for k, v in _FORM_WORDS.items():
        if k in low:
            form = v
            if v == "loop":
                break
    m = _RE_BPM.search(text)
    bpm = int(m.group(1) or m.group(2)) if m else None
    return sorted(tags), form, bpm


def _key(parts: Sequence[str]) -> str | None:
    name = PurePosixPath(parts[-1]).stem
    m = _RE_KEY_TOKEN.search(name)
    if m:
        return m.group(1) + ("m" if (m.group(2) or "").lower() in ("m", "min", "minor") else "")
    for p in reversed(parts[:-1]):
        m = re.search(r"(?i)\b- ([A-G])(?: (sharp|flat))?$", p)
        if m:
            return m.group(1).upper() + {"sharp": "#", "flat": "b"}.get((m.group(2) or "").lower(), "")
    return None


def normalize_key(text: str | None) -> str | None:
    """'A minor' / 'Am' / 'a小调' / 'F# maj' -> 'Am' / 'F#'."""
    if not text:
        return None
    t = text.strip().replace("♯", "#").replace("♭", "b")
    minor = bool(re.search(r"(?i)(minor|min\b|小调|m$)", t))
    m = re.match(r"(?i)\s*([A-G])\s*([#b]?)", t)
    if not m:
        raise ValueError(f"Unrecognised key {text!r}; use e.g. 'Am', 'C', 'F#m', 'A minor'.")
    return m.group(1).upper() + m.group(2) + ("m" if minor else "")


def _vst3_class(path: str) -> str | None:
    try:
        with open(path, "rb") as f:
            head = f.read(48)
    except OSError:
        return None
    if len(head) < 48 or head[:4] != b"VST3":
        return None
    try:
        cid = head[8:40].decode("ascii").upper()
    except UnicodeDecodeError:
        return None
    return cid if re.fullmatch(r"[0-9A-F]{32}", cid) else None


def _plugin_for(ext: str, loader: str | None, folder: str) -> str | None:
    if ext in (".fxp", ".fxb"):
        low = folder.lower()
        for word, name in (("nexus", "Nexus"), ("serum", "Serum"), ("sylenth", "Sylenth1"), ("spire", "Spire"),
                           ("massive", "Massive"), ("vital", "Vital")):
            if word in low:
                return name
    return loader


@dataclass(frozen=True)
class Route:
    auto_loadable: bool
    route: str | None
    why_not: str | None


_NKX_PART = re.compile(r"(?i)^(.*?)(?:_(\d+))?\.nkx$")
_CONTENT_CACHE: dict[str, tuple[bool, str | None]] = {}


def kontakt_content_check(nki_path: str | os.PathLike) -> tuple[bool, str | None]:
    """Is this .nki's library content verifiably complete? (deploy 29: Kontakt answers missing content with its own
    'Content Missing' modal, which the bridge cannot answer, so this is checked before a drop, not left to Kontakt.)

    Confident only for monolith libraries: <library>/Instruments/... .nki with <library>/Samples/*.nkx whose numbered
    parts are contiguous from _0 with every part but the last near the same size (a complete split). Loose samples (.ncw/.wav)
    cannot be checked without reading the .nki (live: 8Dio Basses_Legato had 155 loose samples and was still missing
    content), so they are reported as not verifiable."""
    p = Path(nki_path)
    root = next((a.parent for a in p.parents if a.name.casefold() == "instruments"), None)
    if root is None:
        return False, ("Kontakt content cannot be checked for this file (it is not inside a library's Instruments folder); "
                       "Kontakt would open its own 'Content Missing' dialog if samples are missing, which the MCP cannot answer.")
    key = os.path.normcase(str(root))
    if key in _CONTENT_CACHE:
        return _CONTENT_CACHE[key]
    samples = next((d for d in (root / "Samples", root / "samples") if d.is_dir()), None)
    verdict: tuple[bool, str | None]
    try:
        files = [f for f in samples.iterdir() if f.is_file()] if samples else []
    except OSError:
        files = []
    groups: dict[str, dict[int, int]] = {}
    for f in files:
        m = _NKX_PART.match(f.name)
        if m and f.suffix.lower() == ".nkx":
            try:
                groups.setdefault(m.group(1).casefold(), {})[int(m.group(2) or 0)] = f.stat().st_size
            except OSError:
                pass
    if not groups:
        loose = samples is not None and any(f.suffix.lower() in (".ncw", ".wav", ".aif", ".aiff") for f in files[:2000]) \
            or (samples is not None and any(d.is_dir() for d in samples.iterdir()))
        verdict = (False, ("This Kontakt library keeps loose samples, whose completeness the MCP cannot check; if any are "
                           "missing Kontakt opens its own 'Content Missing' dialog, which the MCP cannot answer. Load it "
                           "inside Kontakt." if loose else
                           "This Kontakt library has no sample content next to its instruments (no Samples folder with "
                           ".nkx files); Kontakt would ask for the missing content in a dialog the MCP cannot answer."))
    else:
        bad = []
        for name, parts in groups.items():
            idx = sorted(parts)
            if idx != list(range(idx[-1] + 1)):
                bad.append(f"{name}: parts {idx} are not contiguous from 0")
            elif len(idx) > 1 and (min(parts[i] for i in idx[:-1]) < 0.97 * max(parts[i] for i in idx[:-1])
                                   or parts[idx[-1]] > 1.03 * max(parts[i] for i in idx[:-1])):
                # A complete split has near-equal parts (live Noire: 2.094-2.097 GB) and a smaller last part.
                bad.append(f"{name}: split parts are uneven (a part may be truncated)")
            elif parts[idx[-1]] == 0:
                bad.append(f"{name}: last part is empty")
        verdict = (False, "This Kontakt library's sample monolith looks incomplete (" + "; ".join(bad)[:200] +
                   "); Kontakt would ask for the missing content in a dialog the MCP cannot answer.") if bad else (True, None)
    _CONTENT_CACHE[key] = verdict
    return verdict


def route_for(sound_type: str, ext: str, plugin: str | None, class_id: str | None,
              instrument_classes: dict[str, str] | None = None, path: str | None = None) -> Route:
    """What the MCP can do with this file today. auto_loadable reflects ONLY live-proven routes."""
    if sound_type == "sample":
        if ext == ".wav":
            return Route(True, "audio_import", None)
        return Route(False, None, f"Only WAV samples load directly; {ext} files have no zero-dialog import.")
    if sound_type == "midi":
        return Route(False, None, "A MIDI file is a part, not a sound; import it with smf_file_exchange.")
    if ext == ".vstpreset":
        if class_id in PROVEN_PRESET_CLASSES:
            return Route(True, "vstpreset", None)
        if class_id in BLOCKED_STATE_CLASSES:
            name, why = BLOCKED_STATE_CLASSES[class_id]
            return Route(False, None, f"{why}.")
        if instrument_classes is not None and class_id and class_id not in instrument_classes:
            return Route(False, None, "Effect preset (not an instrument sound).")
        return Route(False, "vstpreset",
                     f"Loading .vstpreset state is proven only for {', '.join(sorted(PROVEN_PRESET_CLASSES.values()))}; "
                     f"for {plugin or 'this plug-in'} it is attempted and refused without changes if the plug-in cannot be captured.")
    if ext in DROP_LOADABLE.get(plugin or "", ()):
        if not path:
            return Route(False, None, "A Kontakt .nki loads (dropped on Kontakt's editor) only when its library content "
                                      "checks complete; otherwise Kontakt opens its own 'Content Missing' dialog, which "
                                      "the MCP cannot answer. No file path was given to check.")
        if ext == ".nki":
            ok, why = kontakt_content_check(path)
            if not ok:
                return Route(False, None, why)
        return Route(True, "plugin_file_drop", None)
    if path:
        # Deploy 30: the plug-in's own browser lists files of its library folders; they load by name through it.
        from ..adapters.plugin_browser import in_library, profile_for
        prof = profile_for(class_id, plugin)
        if prof is not None and in_library(prof, path):
            return Route(True, "plugin_browser", None)
    reason = _NATIVE_FILE_REASON.get(plugin or "")
    return Route(False, None, reason or f"No loading route for {plugin or ext} files yet.")


class SoundLibrary:
    """SQLite-backed sound index. Thread-safe for the server's sequential tool calls."""

    def __init__(self, db_path: Path, roots: Sequence[Path], *, instrument_classes: dict[str, str] | None = None,
                 sample_check: Callable[[str], str | None] | None = None) -> None:
        self.db_path = Path(db_path)
        self.roots = tuple(Path(r) for r in roots)
        self._instrument_classes = instrument_classes
        # WAV header check (the import's own preflight): path -> None if importable, else a plain reason.
        self._sample_check = sample_check
        self._checked: dict[tuple[str, int, int], str | None] = {}
        self._sha_cache: dict[tuple[str, int, int], str] = {}
        self._lock = threading.Lock()

    # ---- building ----------------------------------------------------------------------------------------------
    def _connect(self) -> sqlite3.Connection:
        self.db_path.parent.mkdir(parents=True, exist_ok=True)
        con = sqlite3.connect(self.db_path)
        con.execute("PRAGMA journal_mode=WAL")
        return con

    @staticmethod
    def _create(con: sqlite3.Connection, suffix: str = "") -> None:
        con.execute(f"CREATE TABLE sounds{suffix} (sound_id TEXT PRIMARY KEY, path TEXT NOT NULL, name TEXT, folder TEXT, "
                    "ext TEXT, sound_type TEXT, plugin TEXT, class_id TEXT, size_kb INTEGER, tags TEXT, form TEXT, "
                    "bpm INTEGER, key TEXT, root TEXT)")
        con.execute(f"CREATE VIRTUAL TABLE sounds_fts{suffix} USING fts5(sound_id UNINDEXED, name, folder, tags, "
                    "tokenize='unicode61 remove_diacritics 2')")

    def _walk(self, root: Path) -> Iterable[tuple[str, int]]:
        stack = [str(root)]
        while stack:
            d = stack.pop()
            try:
                with os.scandir(d) as it:
                    for e in it:
                        try:
                            if e.is_dir(follow_symlinks=False):
                                stack.append(e.path)
                            elif e.is_file(follow_symlinks=False):
                                ext = os.path.splitext(e.name)[1].lower()
                                if ext in EXT:
                                    yield e.path, e.stat(follow_symlinks=False).st_size
                        except OSError:
                            continue
            except OSError:
                continue

    def _rows(self, roots: Sequence[Path] | None = None) -> Iterable[tuple]:
        seen: set[str] = set()
        for root in (self.roots if roots is None else roots):
            if not root.is_dir():
                continue
            for path, size in self._walk(root):
                ext = os.path.splitext(path)[1].lower()
                kind, loader = EXT[ext]
                full = path.replace("\\", "/")
                if kind.startswith("audio") and _INTERNAL.search(full):
                    continue
                sid = sound_id_for(path)
                if sid in seen:
                    continue
                seen.add(sid)
                rel = os.path.relpath(path, root).replace("\\", "/")
                parts = rel.split("/")
                folder = os.path.dirname(path)
                tags, form, bpm = _tags(parts)
                class_id = _vst3_class(path) if ext == ".vstpreset" else None
                plugin = _plugin_for(ext, loader, folder)
                if class_id:
                    plugin = (PROVEN_PRESET_CLASSES.get(class_id) or BLOCKED_STATE_CLASSES.get(class_id, (None,))[0]
                              or (self._instrument_classes or {}).get(class_id) or plugin)
                stem = os.path.splitext(parts[-1])[0]
                yield (sid, path, stem, folder, ext, SOUND_TYPE[kind], plugin, class_id, round(size / 1024),
                       " ".join(tags), form, bpm, _key(parts), str(root), " ".join(parts[:-1]))

    def refresh(self) -> dict:
        """Rebuild the index from disk (names only) and swap it in atomically."""
        t0 = time.perf_counter()
        with self._lock:
            con = self._connect()
            try:
                con.execute("DROP TABLE IF EXISTS sounds_new")
                con.execute("DROP TABLE IF EXISTS sounds_fts_new")
                self._create(con, "_new")
                n = 0
                batch: list[tuple] = []
                for row in self._rows():
                    batch.append(row)
                    if len(batch) >= 5000:
                        self._insert(con, batch); n += len(batch); batch = []
                if batch:
                    self._insert(con, batch); n += len(batch)
                con.execute("DROP TABLE IF EXISTS sounds")
                con.execute("DROP TABLE IF EXISTS sounds_fts")
                con.execute("ALTER TABLE sounds_new RENAME TO sounds")
                con.execute("ALTER TABLE sounds_fts_new RENAME TO sounds_fts")
                for col in ("sound_type", "plugin", "key", "bpm", "form"):
                    con.execute(f"CREATE INDEX IF NOT EXISTS ix_sounds_{col} ON sounds({col})")
                con.execute("CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v TEXT)")
                con.execute("INSERT OR REPLACE INTO meta VALUES ('schema', ?), ('built_at', ?), ('roots', ?)",
                            (str(SCHEMA_VERSION), time.strftime("%Y-%m-%dT%H:%M:%S"), os.pathsep.join(map(str, self.roots))))
                con.commit()
            finally:
                con.close()
        return {"indexed": n, "seconds": round(time.perf_counter() - t0, 1), "roots": [str(r) for r in self.roots if r.is_dir()]}

    @staticmethod
    def _insert(con: sqlite3.Connection, batch: list[tuple]) -> None:
        con.executemany("INSERT OR REPLACE INTO sounds_new VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)", [r[:14] for r in batch])
        con.executemany("INSERT INTO sounds_fts_new (sound_id, name, folder, tags) VALUES (?,?,?,?)",
                        [(r[0], r[2], r[14], r[9]) for r in batch])

    def add_file(self, path: Path) -> str:
        """Index one new file (a snapshot this MCP just wrote) without a full refresh."""
        path = Path(path)
        root = next((r for r in self.roots if path.is_relative_to(r)), path.parent)
        self.ensure()
        ext = path.suffix.lower()
        kind, loader = EXT[ext]
        parts = os.path.relpath(path, root).replace("\\", "/").split("/")
        tags, form, bpm = _tags(parts)
        class_id = _vst3_class(str(path)) if ext == ".vstpreset" else None
        plugin = (PROVEN_PRESET_CLASSES.get(class_id or "") or (self._instrument_classes or {}).get(class_id or "")
                  or _plugin_for(ext, loader, str(path.parent)))
        sid = sound_id_for(path)
        row = (sid, str(path), path.stem, str(path.parent), ext, SOUND_TYPE[kind], plugin, class_id,
               round(path.stat().st_size / 1024), " ".join(tags), form, bpm, _key(parts), str(root))
        with self._lock:
            con = self._connect()
            try:
                con.execute("INSERT OR REPLACE INTO sounds VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)", row)
                con.execute("DELETE FROM sounds_fts WHERE sound_id = ?", (sid,))
                con.execute("INSERT INTO sounds_fts (sound_id, name, folder, tags) VALUES (?,?,?,?)",
                            (sid, path.stem, " ".join(parts[:-1]), row[9]))
                con.commit()
            finally:
                con.close()
        return sid

    MAX_FOLDER_FILES = 20000

    def index_folder(self, folder: Path, *, replace: bool = False) -> dict:
        """Deploy 29 (blind g1/g2/d1): index one folder on demand (files not yet indexed, e.g. a test or project
        folder) so a folder-scoped search sees everything in it. Only adds/updates rows; nothing else changes.
        replace=True (blind d6: refresh with a folder rebuilt the whole library, 22 s): this folder's rows are
        re-read from disk (renamed/removed files drop out); the rest of the index is untouched."""
        folder = Path(folder)
        self.ensure()
        rows = []
        for row in self._rows([folder]):
            rows.append(row)
            if len(rows) > self.MAX_FOLDER_FILES:
                raise ValueError(f"{folder} holds more than {self.MAX_FOLDER_FILES} sound files; pass a narrower folder.")
        with self._lock:
            con = self._connect()
            try:
                known = {r[0] for r in con.execute(
                    "SELECT sound_id FROM sounds WHERE path LIKE ? ESCAPE '!'", (_like_prefix(folder),))}
                if replace and known:
                    con.executemany("DELETE FROM sounds WHERE sound_id = ?", [(k,) for k in known])
                    con.executemany("DELETE FROM sounds_fts WHERE sound_id = ?", [(k,) for k in known])
                    known = set()
                new = [r for r in rows if r[0] not in known]
                con.executemany("INSERT OR REPLACE INTO sounds VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)", [r[:14] for r in new])
                con.executemany("INSERT INTO sounds_fts (sound_id, name, folder, tags) VALUES (?,?,?,?)",
                                [(r[0], r[2], r[14], r[9]) for r in new])
                con.commit()
            finally:
                con.close()
        return {"folder": str(folder), "files": len(rows), "newly_indexed": len(new)}

    def built(self) -> bool:
        if not self.db_path.is_file():
            return False
        con = sqlite3.connect(self.db_path)
        try:
            return con.execute("SELECT count(*) FROM sqlite_master WHERE name='sounds'").fetchone()[0] == 1
        finally:
            con.close()

    def ensure(self) -> dict | None:
        return None if self.built() else self.refresh()

    # ---- querying ----------------------------------------------------------------------------------------------
    @staticmethod
    def parse_query(query: str) -> tuple[list[str], list[str], list[str], str | None]:
        """-> (latin words, tags, unmapped CJK fragments, form) from producer words in English or Chinese."""
        words, tags, cjk, form = [], [], [], None
        rest = query or ""
        for zh, f in sorted(ZH_FORMS.items(), key=lambda kv: -len(kv[0])):
            if zh in rest:
                form = form or f
                rest = rest.replace(zh, " ")
        for zh, tag in sorted(ZH_WORDS.items(), key=lambda kv: -len(kv[0])):
            if zh in rest:
                tags.append(tag)
                rest = rest.replace(zh, " ")
        for zh, en in sorted(ZH_ADJ.items(), key=lambda kv: -len(kv[0])):
            if zh in rest:
                words.append(en)
                rest = rest.replace(zh, " ")
        for frag in _RE_CJK.findall(rest):
            frag = re.sub(r"[的了和与音色声音]+", "", frag)
            if frag:
                cjk.append(frag)
        for w in _RE_LATIN.findall(rest):
            lw = w.lower()
            if lw in ("loop", "loops") and form is None:
                form = "loop"
                continue
            if lw in ("oneshot", "oneshots", "one-shot"):
                form = "oneshot"
                continue
            words.append(lw)
        return words, list(dict.fromkeys(tags)), cjk, form

    def get(self, sound_id: str) -> dict | None:
        self.ensure()
        con = sqlite3.connect(self.db_path)
        con.row_factory = sqlite3.Row
        try:
            row = con.execute("SELECT * FROM sounds WHERE sound_id = ?", (sound_id,)).fetchone()
        finally:
            con.close()
        if not row:
            return None
        out = self._public(dict(row))
        self._verify(out)
        return out

    def _verify(self, item: dict) -> None:
        """Header-check a WAV the index marked loadable (names alone cannot tell float/32-bit/multichannel files)."""
        if self._sample_check is None or item.get("_route") != "audio_import" or item.get("_checked"):
            return
        item["_checked"] = True
        try:
            st = os.stat(item["path"])
            key = (item["path"], st.st_mtime_ns, st.st_size)
        except OSError:
            item.update(auto_loadable=False, _route=None, why_not="The file is no longer on disk; refresh the search.")
            return
        if key not in self._checked:
            try:
                self._checked[key] = self._sample_check(item["path"])
            except OSError as exc:
                self._checked[key] = f"The file cannot be read ({exc.strerror or exc})."
        why = self._checked[key]
        if why:
            item.update(auto_loadable=False, _route=None, why_not=why)

    def _public(self, r: dict) -> dict:
        route = route_for(r["sound_type"], r["ext"], r["plugin"], r["class_id"], self._instrument_classes, r["path"])
        out = {"sound_id": r["sound_id"], "name": r["name"], "sound_type": r["sound_type"], "format": r["ext"].lstrip("."),
               "plugin": r["plugin"], "tags": r["tags"].split() if r["tags"] else [], "form": r["form"], "bpm": r["bpm"],
               "key": r["key"], "folder": r["folder"], "path": r["path"], "size_kb": r["size_kb"],
               "auto_loadable": route.auto_loadable}
        if route.why_not:
            out["why_not"] = route.why_not
        out["_route"] = route.route
        out["_class_id"] = r["class_id"]
        return out

    _FILTER_SCAN_LIMIT = 20000  # filtered row sets up to this size are scored directly (fast with column indexes)

    _DEDUP_MAX_BYTES = 32 * 1024 * 1024
    _SHA_CACHE_MAX = 4096

    def _file_size_and_sha256(self, path: str) -> tuple[int, str] | None:
        try:
            st = os.stat(path)
        except OSError:
            return None
        if st.st_size > self._DEDUP_MAX_BYTES:
            return None
        key = (path, st.st_mtime_ns, st.st_size)
        digest = self._sha_cache.get(key)
        if digest is None:
            h = hashlib.sha256()
            try:
                with open(path, "rb") as fh:
                    while True:
                        chunk = fh.read(65536)
                        if not chunk:
                            break
                        h.update(chunk)
            except OSError:
                return None
            digest = h.hexdigest()
            if len(self._sha_cache) >= self._SHA_CACHE_MAX:
                self._sha_cache.clear()
            self._sha_cache[key] = digest
        return st.st_size, digest

    def _deduplicate_exact_copies(self, items: list[dict], *, need: int | None = None) -> tuple[list[dict], int, bool]:
        """Collapse byte-identical duplicate files sharing the same (type, format, plugin, name, size_kb).

        Zero disk I/O for unique entries; colliding candidates are confirmed via exact byte size and SHA-256
        on disk before collapsing, so distinct files that merely share a name are always preserved.
        When `need` is set (e.g. offset + limit + 1), stops hashing as soon as enough unique entries are
        collected for the requested page and pagination lookahead, keeping searches fast on large libraries.
        """
        counts: dict[tuple, int] = {}
        keys: list[tuple] = []
        for it in items:
            k = (
                it.get("sound_type"),
                it.get("format"),
                (it.get("plugin") or "").casefold(),
                (it.get("name") or "").casefold(),
                it.get("size_kb"),
            )
            keys.append(k)
            counts[k] = counts.get(k, 0) + 1
        if all(c == 1 for c in counts.values()):
            if need is not None and len(items) > need:
                return items[:need], 0, True
            return items, 0, False
        seen: set[tuple] = set()
        out: list[dict] = []
        collapsed = 0
        for idx, (it, k) in enumerate(zip(items, keys)):
            if counts[k] == 1:
                out.append(it)
            else:
                sig = self._file_size_and_sha256(str(it.get("path") or ""))
                if sig is None:
                    out.append(it)
                else:
                    dedup_key = (k, sig[0], sig[1])
                    if dedup_key in seen:
                        collapsed += 1
                        continue
                    seen.add(dedup_key)
                    out.append(it)
            if need is not None and len(out) >= need:
                return out, collapsed, idx + 1 < len(items)
        return out, collapsed, False

    def search(self, query: str = "", *, sound_types: Sequence[str] | None = None, plugin: str | None = None,
               key: str | None = None, min_bpm: float | None = None, max_bpm: float | None = None,
               form: str | None = None, limit: int = 20, loadable_first: bool = True, loadable_only: bool = False,
               offset: int = 0, folder: Path | None = None) -> dict:
        t0 = time.perf_counter()
        building = self.ensure()
        if not 1 <= int(limit) <= 20:
            raise ValueError("limit must be 1..20.")
        for t in sound_types or ():
            if t not in SOUND_TYPES:
                raise ValueError(f"sound_types must be from {SOUND_TYPES}.")
        words, tags, cjk, qform = self.parse_query(query)
        form = form or qform
        nkey = normalize_key(key) if key else None
        where, args = [], []
        if sound_types:
            where.append(f"s.sound_type IN ({','.join('?' * len(sound_types))})"); args += list(sound_types)
        if plugin:
            where.append("s.plugin LIKE ?"); args.append(f"%{plugin.strip()}%")
        if nkey:
            where.append("s.key = ?"); args.append(nkey)
        if min_bpm is not None:
            where.append("s.bpm >= ?"); args.append(min_bpm)
        if max_bpm is not None:
            where.append("s.bpm <= ?"); args.append(max_bpm)
        if form:
            where.append("s.form = ?"); args.append(form)
        if folder is not None:
            where.append("s.path LIKE ? ESCAPE '!'"); args.append(_like_prefix(folder))
        if loadable_only:  # WAV, proven .vstpreset, and plugin-browser/drop candidates (exact route_for filter below)
            where.append(
                f"(s.ext IN ('.wav', '.vital', '.serumpreset', '.fxp', '.nki') "
                f"OR (s.ext = '.vstpreset' AND s.class_id IN ({','.join('?' * len(PROVEN_PRESET_CLASSES))})))"
            )
            args += list(PROVEN_PRESET_CLASSES)
        con = sqlite3.connect(self.db_path)
        con.row_factory = sqlite3.Row
        relaxed, dropped, path = False, [], "fts"
        try:
            rows = None
            if where and (words or tags or cjk):
                n = con.execute("SELECT count(*) FROM sounds s WHERE " + " AND ".join(where), args).fetchone()[0]
                if n <= self._FILTER_SCAN_LIMIT:
                    path = "filtered_scan"
                    cand = [dict(r) for r in con.execute("SELECT s.* FROM sounds s WHERE " + " AND ".join(where), args)]
                    rows, relaxed, dropped = self._score(cand, words, tags, cjk)
            if rows is None:
                rows, relaxed, dropped = self._fts(con, where, args, words, tags, cjk)
        except sqlite3.OperationalError as exc:
            raise ValueError(f"Could not search for {query!r}: {exc}") from exc
        finally:
            con.close()
        items = [self._public(r) | {"_score": r["score"]} for r in rows]
        if loadable_only:
            items = [x for x in items if x["auto_loadable"]]
        offset = max(0, int(offset))
        need = offset + limit + 1
        while True:  # every WAV that is shown has had its header checked (cheap: ~20-40 header reads)
            if loadable_first:
                items.sort(key=lambda x: (not x["auto_loadable"], x["_score"]))
            page_items, duplicates_collapsed, _more_raw = self._deduplicate_exact_copies(items, need=need)
            todo = [it for it in page_items[:offset + limit] if it["_route"] == "audio_import" and not it.get("_checked")]
            if not todo or self._sample_check is None:
                break
            for it in todo:
                self._verify(it)
        out = [{k: v for k, v in it.items() if not k.startswith("_")} for it in page_items[offset:offset + limit]]
        result = {"results": out, "matched": len(rows), "matched_capped_at": 400 if len(rows) >= 400 else None,
                  "offset": offset, "next_offset": offset + limit if len(page_items) > offset + limit else None,
                  "query_terms": {"words": words, "tags": tags, "other": cjk, "form": form, "key": nkey},
                  "search_ms": round((time.perf_counter() - t0) * 1000, 1), "search_path": path}
        if duplicates_collapsed:
            result["duplicates_collapsed"] = duplicates_collapsed
        if relaxed:
            result["note"] = "No sound matched every word; these match any of them."
        if dropped:
            result["ignored_words"] = dropped
        if building:
            result["index_built"] = building
        return result

    @staticmethod
    def _score(cand: list[dict], words: list[str], tags: list[str], cjk: list[str]) -> tuple[list[dict], bool, list[str]]:
        """Score a filtered candidate set in Python (same weights as the FTS path: name 10, tags 5, folder 1)."""
        pats = {w: re.compile(r"(?<![a-z])" + re.escape(w)) for w in words}
        for r in cand:
            r["_n"], r["_f"], r["_t"] = (r["name"] or "").lower(), (r["folder"] or "").lower(), set((r["tags"] or "").split())

        def term_score(r: dict, w: str, is_tag: bool) -> float:
            sc = 0.0
            if is_tag:
                return 5.0 if w in r["_t"] else 0.0
            if pats[w].search(r["_n"]):
                sc += 10
            if TYPE_WORDS.get(w, w) in r["_t"]:
                sc += 5
            if pats[w].search(r["_f"]):
                sc += 1
            return sc

        def run(require_all: bool, use_cjk: bool) -> list[dict]:
            out = []
            for r in cand:
                if use_cjk and not all(f in (r["name"] or "") or f in (r["folder"] or "") for f in cjk):
                    continue
                parts = [term_score(r, w, False) for w in words] + [term_score(r, t, True) for t in tags]
                if parts and (min(parts) == 0 if require_all else max(parts) == 0):
                    continue
                out.append(r | {"score": -sum(parts)})
            out.sort(key=lambda r: (r["score"], r["name"] or ""))
            return out[:400]
        rows = run(True, True)
        dropped: list[str] = []
        if not rows and cjk:
            rows, dropped = run(True, False), cjk
        relaxed = False
        if not rows and len(words) + len(tags) > 1:
            rows, relaxed = run(False, not dropped), True
        return rows, relaxed, dropped

    @staticmethod
    def _fts(con: sqlite3.Connection, where: list[str], args: list, words: list[str], tags: list[str],
             cjk: list[str]) -> tuple[list[dict], bool, list[str]]:
        terms = [f'("{w}"* OR tags:"{TYPE_WORDS[w]}")' if w in TYPE_WORDS else f'"{w}"*' for w in words]
        terms += [f'tags:"{t}"' for t in tags]
        cjk_where = [("(s.name LIKE ? OR s.folder LIKE ?)", [f"%{f}%", f"%{f}%"]) for f in cjk]

        def run(match: str | None, extra: list) -> list[dict]:
            w = list(where) + [c for c, _ in extra]
            a = list(args) + [x for _, xs in extra for x in xs]
            if match:
                # Rank inside the FTS table first (8x faster than bm25 over a join), then join + filter.
                sql = ("SELECT s.*, f.sc AS score FROM (SELECT sound_id, bm25(sounds_fts, 0.0, 10.0, 1.0, 5.0) AS sc "
                       "FROM sounds_fts WHERE sounds_fts MATCH ? ORDER BY sc LIMIT ?) f JOIN sounds s ON s.sound_id = f.sound_id")
                a = [match, 5000 if w else 400] + a
                if w:
                    sql += " WHERE " + " AND ".join(w)
                sql += " ORDER BY f.sc LIMIT 400"
            else:
                sql = "SELECT s.*, 0.0 AS score FROM sounds s" + (" WHERE " + " AND ".join(w) if w else "")
                sql += " ORDER BY s.name LIMIT 400"
            return [dict(r) for r in con.execute(sql, a)]
        match = " AND ".join(terms) if terms else None
        rows = run(match, cjk_where)
        dropped: list[str] = []
        if not rows and cjk and (terms or where):
            rows, dropped = run(match, []), cjk
        relaxed = False
        if not rows and len(terms) > 1:
            rows, relaxed = run(" OR ".join(terms), [] if dropped else cjk_where), True
        return rows, relaxed, dropped

    def alternatives(self, sound: dict, limit: int = 5) -> list[dict]:
        """Auto-loadable sounds close to a sound that cannot be loaded (same tags / name words)."""
        words = [w for w in re.findall(r"[A-Za-z]{3,}", sound.get("name") or "") if w.lower() not in ("the", "and")][:3]
        tags = sound.get("tags") or []
        # Same kind first; for an instrument sound, a sample with the same words is the next closest loadable thing.
        kinds = [["sample"]] if sound.get("sound_type") == "sample" else [["preset", "patch", "kit"], ["sample"]]
        seen, out = {sound.get("sound_id")}, []
        for types in kinds:
            for q in dict.fromkeys([" ".join(tags + words), " ".join(words), " ".join(tags)]):
                if not q.strip():
                    continue
                for r in self.search(q, sound_types=types, limit=20, loadable_only=True)["results"]:
                    if r["auto_loadable"] and r["sound_id"] not in seen:
                        seen.add(r["sound_id"])
                        out.append({k: r[k] for k in ("sound_id", "name", "sound_type", "plugin", "tags")})
                    if len(out) >= limit:
                        return out
        return out
