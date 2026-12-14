"""Search and audition ordinary WAV files in the configured local libraries."""

from __future__ import annotations

from collections.abc import Iterator, Sequence
from dataclasses import dataclass
from hashlib import sha256
from heapq import nsmallest
from math import isfinite
import os
from pathlib import Path
import re
import stat
from threading import Lock
from typing import Literal, TypedDict
from unicodedata import normalize
import wave
import winsound


MediaKind = Literal["loop", "one_shot"]
_Source = Literal["filename", "folder"]
_Rank = tuple[int, int, int, str, str, str, str]
_QueryScope = tuple[tuple[str, ...], MediaKind | None, int | float | None, int | float | None]
_FileIdentity = tuple[int, int, int, int, int]
_WORDS = re.compile(r"[^\W\d_]+|\d+")
_KIND = re.compile(r"(?<![^\W_])(?:loops?|one[\s_-]*shots?)(?![^\W_])", re.IGNORECASE)
_NUMBER = r"[0-9]+(?:\.[0-9]+)?"
_BPM = re.compile(rf"(?<![^\W_.])(?:(?P<suffix>{_NUMBER})[\s_-]*bpm(?![^\W_])"
                  rf"|bpm[\s_-]*(?P<prefix>{_NUMBER})(?![^\W_.]))", re.IGNORECASE)
_RANGE_BEFORE = re.compile(r"[0-9]\s*(?:[-–—]|\bto\b)\s*$", re.IGNORECASE)
_RANGE_AFTER = re.compile(r"\s*(?:[-–—]|\bto\b)\s*[0-9]", re.IGNORECASE)
_ID = re.compile(r"wav-[0-9a-f]{64}")
_PAGE_SIZE = 100
_PLAY_FLAGS = winsound.SND_FILENAME | winsound.SND_ASYNC | winsound.SND_NODEFAULT


class MediaEvidence(TypedDict):
    source: _Source
    label: str
    matched: str


class MediaMatch(MediaEvidence):
    term: str


class MediaItem(TypedDict):
    media_id: str
    name: str
    library: str
    folder: str
    duration_seconds: float | None
    kind: MediaKind | None
    kind_evidence: list[MediaEvidence]
    bpm: float | None
    bpm_evidence: list[MediaEvidence]
    matches: list[MediaMatch]


class SearchMediaResult(TypedDict):
    results: list[MediaItem]
    next_cursor: str | None
    skipped_directories: int
    skipped_files: int


class PreviewMediaResult(TypedDict):
    status: Literal["started"]
    media_id: str
    name: str
    duration_seconds: float | None
    replaced_media_id: str | None


class StopMediaPreviewResult(TypedDict):
    status: Literal["stopped", "idle"]
    media_id: str | None


@dataclass(frozen=True)
class _Label:
    source: _Source
    name: str
    words: tuple[str, ...]


@dataclass(frozen=True)
class _Candidate:
    root: Path
    relative: Path
    rank: _Rank
    kind: MediaKind | None
    kind_evidence: list[MediaEvidence]
    bpm: float | None
    bpm_evidence: list[MediaEvidence]
    matches: list[MediaMatch]


@dataclass(frozen=True)
class _Choice:
    root: Path
    relative: Path
    identity: _FileIdentity
    duration: float | None


@dataclass
class _Scan:
    skipped_directories: int = 0
    skipped_files: int = 0


def _words(label: str) -> tuple[str, ...]:
    words = []
    for word in _WORDS.findall(normalize("NFKC", label).casefold()):
        if word in ("oneshot", "oneshots"):
            words.extend(("one", "shot"))
        else:
            words.append({"loops": "loop", "shots": "shot"}.get(word, word))
    return tuple(words)


def _labels(root: Path, relative: Path) -> list[_Label]:
    labels = [_Label("filename", relative.name, _words(relative.name))]
    labels.extend(_Label("folder", name, _words(name)) for name in reversed(relative.parts[:-1]))
    name = root.name or root.drive
    if name:
        labels.append(_Label("folder", name, _words(name)))
    return labels


def _evidence(label: _Label, matched: str) -> MediaEvidence:
    return {"source": label.source, "label": label.name, "matched": matched}


def _matches(labels: list[_Label], terms: tuple[str, ...]) -> tuple[list[MediaMatch], int] | None:
    found: list[MediaMatch] = []
    exact_count = 0
    for term in terms:
        best = None
        for label in labels:
            word = next((word for word in label.words if word == term), None)
            if word is not None:
                best = (label, word, True)
                break
            if best is None:
                word = next((word for word in label.words if
                             (len(term) >= 3 and not term.isdecimal() and word.startswith(term))
                             or (not term.isascii() and term in word)), None)
                if word is not None:
                    best = (label, word, False)
        if best is None:
            return None
        label, word, exact = best
        found.append({**_evidence(label, word), "term": term})
        exact_count += exact
    return found, exact_count


def _kind(labels: list[_Label]) -> tuple[MediaKind | None, list[MediaEvidence]]:
    for label in labels:
        tags = list(_KIND.finditer(label.name))
        if tags:
            kinds = {"loop" if match.group().casefold().startswith("loop") else "one_shot" for match in tags}
            return (next(iter(kinds)) if len(kinds) == 1 else None,
                    [_evidence(label, match.group()) for match in tags])
    return None, []


def _tempo(labels: list[_Label]) -> tuple[float | None, list[MediaEvidence]]:
    for label in labels:
        values = set()
        evidence = []
        for match in _BPM.finditer(label.name):
            evidence.append(_evidence(label, match.group()))
            if ((match["suffix"] is not None and _RANGE_BEFORE.search(label.name[:match.start()]))
                    or (match["prefix"] is not None and _RANGE_AFTER.match(label.name[match.end():]))):
                # A tempo range supplies no exact value for the BPM filter.
                values.add(None)
                continue
            value = float(match["suffix"] or match["prefix"])
            values.add(value if isfinite(value) and value > 0 else None)
        if evidence:
            return next(iter(values)) if len(values) == 1 else None, evidence
    return None, []


def _candidate(root: Path, relative: Path, scope: _QueryScope) -> _Candidate | None:
    terms, requested_kind, min_bpm, max_bpm = scope
    labels = _labels(root, relative)
    matching = _matches(labels, terms)
    if matching is None:
        return None
    kind, kind_evidence = _kind(labels)
    bpm, bpm_evidence = _tempo(labels)
    if (requested_kind is not None and kind != requested_kind
            or min_bpm is not None and (bpm is None or bpm < min_bpm)
            or max_bpm is not None and (bpm is None or bpm > max_bpm)):
        return None
    evidence, exact_count = matching
    direct = sum(match["source"] == "filename" for match in evidence)
    exact_name = bool(terms) and terms in (_words(relative.stem), labels[0].words)
    display = relative.as_posix()
    root_key = os.fspath(root)
    rank = (-int(exact_name), -direct, -exact_count, display.casefold(), display, root_key.casefold(), root_key)
    return _Candidate(root, relative, rank, kind, kind_evidence, bpm, bpm_evidence, evidence)


def _reparse(detail: os.stat_result) -> bool:
    return bool(getattr(detail, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)


def _walk(root: Path, scan: _Scan) -> Iterator[Path]:
    directories = [root]
    while directories:
        directory = directories.pop()
        try:
            with os.scandir(directory) as entries:
                for entry in entries:
                    try:
                        if entry.is_symlink():
                            continue
                        if entry.is_dir(follow_symlinks=False):
                            if not _reparse(entry.stat(follow_symlinks=False)):
                                directories.append(Path(entry.path))
                        elif entry.name.casefold().endswith(".wav") and entry.is_file(follow_symlinks=False):
                            yield Path(entry.path).relative_to(root)
                    except OSError:
                        scan.skipped_files += 1
        except OSError:
            scan.skipped_directories += 1


def _read_file(root: Path, relative: Path) -> tuple[Path, _FileIdentity]:
    requested = root / relative
    path = requested.resolve(strict=True)
    if path == root or not path.is_relative_to(root) or path != requested or path.suffix.casefold() != ".wav":
        raise OSError("File is outside its configured library path.")
    detail = path.lstat()
    if not stat.S_ISREG(detail.st_mode) or _reparse(detail):
        raise OSError("File is not a regular local WAV.")
    identity = (detail.st_dev, detail.st_ino, detail.st_size, detail.st_mtime_ns, detail.st_ctime_ns)
    return path, identity


def _wav_duration(path: Path) -> float | None:
    try:
        with wave.open(os.fspath(path), "rb") as reader:
            frames, rate = reader.getnframes(), reader.getframerate()
            if frames <= 0 or rate <= 0:
                return None
            # Confirm the declared last frame exists without reading the whole clip.
            reader.setpos(frames - 1)
            return frames / rate if len(reader.readframes(1)) == reader.getnchannels() * reader.getsampwidth() else None
    except (OSError, EOFError, ValueError, wave.Error):
        # wave.open rejects IEEE float (32/64-bit) and WAVE_FORMAT_EXTENSIBLE WAVs common in modern sample packs.
        from .wav_timbre import wav_duration_seconds
        return wav_duration_seconds(path)


def _selection_id(root: Path, relative: Path, identity: _FileIdentity) -> str:
    path = os.fsencode(os.path.normcase(os.fspath(root / relative)))
    library = os.fsencode(os.path.normcase(os.fspath(root)))
    digest = sha256(library + b"\0" + path + b"\0" + repr(identity).encode("ascii")).hexdigest()
    return "wav-" + digest


def _one_edit_apart(a: str, b: str) -> bool:
    """True when b is a with exactly one character inserted, deleted or replaced."""
    if a == b or abs(len(a) - len(b)) > 1:
        return False
    if len(a) == len(b):
        return sum(x != y for x, y in zip(a, b)) == 1
    short, long_ = (a, b) if len(a) < len(b) else (b, a)
    return any(long_[:i] + long_[i + 1:] == short for i in range(len(long_)))


def _query_scope(query: str, kind: MediaKind | None, min_bpm: int | float | None,
                 max_bpm: int | float | None) -> _QueryScope:
    if not isinstance(query, str):
        raise ValueError("The media query must be text.")
    if kind not in (None, "loop", "one_shot"):
        raise ValueError("Media kind must be loop or one_shot.")
    for value in (min_bpm, max_bpm):
        if value is not None:
            try:
                valid = type(value) in (int, float) and isfinite(value) and value > 0
            except OverflowError:
                valid = False
            if not valid:
                raise ValueError("BPM filters must be positive finite numbers.")
    if min_bpm is not None and max_bpm is not None and min_bpm > max_bpm:
        raise ValueError("The minimum BPM must be at most the maximum BPM.")
    return tuple(dict.fromkeys(_words(query))), kind, min_bpm, max_bpm


class LocalMedia:
    def __init__(self, roots: Sequence[Path] = ()) -> None:
        canonical = []
        for configured in roots:
            try:
                root = Path(configured).expanduser().resolve(strict=True)
            except (OSError, RuntimeError) as error:
                raise ValueError(f"Media library is unavailable at {configured}.") from error
            if not root.is_dir():
                raise ValueError(f"Media library must be a folder at {configured}.")
            if root not in canonical:
                canonical.append(root)
        self._roots = tuple(root for root in canonical
                            if not any(root != other and root.is_relative_to(other) for other in canonical))
        self._state = Lock()
        self._choices: dict[str, _Choice] = {}
        self._cursors: dict[str, tuple[_QueryScope, _Rank]] = {}
        self._active: str | None = None

    def search(self, query: str = "", *, kind: MediaKind | None = None, min_bpm: int | float | None = None,
               max_bpm: int | float | None = None, limit: int = 20, cursor: str | None = None) -> SearchMediaResult:
        """Rank lexical matches and read WAV headers for the returned page."""
        if not self._roots:
            raise ValueError("No local media library is configured.")
        if type(limit) is not int or not 1 <= limit <= _PAGE_SIZE:
            raise ValueError(f"Choose a page size from 1 to {_PAGE_SIZE}.")
        scope = _query_scope(query, kind, min_bpm, max_bpm)
        after = None
        if cursor is not None:
            with self._state:
                bound = self._cursors.get(cursor) if isinstance(cursor, str) else None
            if bound is None or bound[0] != scope:
                raise ValueError("Use the cursor returned for this media search and filters.")
            after = bound[1]
        scan = _Scan()
        candidates = (_candidate(root, relative, scope) for root in self._roots for relative in _walk(root, scan))
        page = nsmallest(limit + 1, (item for item in candidates
                                     if item is not None and (after is None or item.rank > after)),
                         key=lambda item: item.rank)
        items: list[MediaItem] = []
        choices = {}
        for item in page[:limit]:
            try:
                path, identity = _read_file(item.root, item.relative)
                duration = _wav_duration(path)
                if _read_file(item.root, item.relative)[1] != identity:
                    raise OSError("File changed during its metadata read.")
            except (OSError, RuntimeError):
                scan.skipped_files += 1
                continue
            media_id = _selection_id(item.root, item.relative, identity)
            choices[media_id] = _Choice(item.root, item.relative, identity, duration)
            folder = item.relative.parent.as_posix() if len(item.relative.parts) > 1 else ""
            items.append({"media_id": media_id, "name": item.relative.name,
                          "library": item.root.name or item.root.drive, "folder": folder, "duration_seconds": duration,
                          "kind": item.kind, "kind_evidence": item.kind_evidence, "bpm": item.bpm,
                          "bpm_evidence": item.bpm_evidence, "matches": item.matches})
        next_cursor = None
        with self._state:
            self._choices.update(choices)
            if len(page) > limit:
                bound = scope, page[limit - 1].rank
                next_cursor = "page-" + sha256(os.fsencode(repr(bound))).hexdigest()
                self._cursors[next_cursor] = bound
        return {"results": items, "next_cursor": next_cursor,
                "skipped_directories": scan.skipped_directories, "skipped_files": scan.skipped_files}

    def _resolve(self, media_id: str) -> tuple[Path, _Choice]:
        choice = self._choices.get(media_id) if isinstance(media_id, str) and _ID.fullmatch(media_id) else None
        if choice is None and isinstance(media_id, str) and media_id.startswith("wav-"):
            # Blind r28: a listed ID copied with one extra/missing/changed character ('wav-093f...' for 'wav-93f...').
            near = [k for k in self._choices if _one_edit_apart(k, media_id)]
            if len(near) == 1:
                choice = self._choices[near[0]]
        if choice is None:
            raise ValueError("Choose a media ID from the current local media search results (copy it exactly, "
                             "64 hex characters after 'wav-'), or pass source_path=<the .wav path> instead.")
        try:
            path, identity = _read_file(choice.root, choice.relative)
        except (OSError, RuntimeError) as error:
            raise ValueError("That WAV is unavailable in its original library. Search again.") from error
        if identity != choice.identity:
            raise ValueError("That WAV changed since it was listed. Search again.")
        return path, choice

    def resolve(self, media_id: str) -> Path:
        """Resolve one offered media ID for a local operation."""
        with self._state:
            return self._resolve(media_id)[0]

    def preview(self, media_id: str) -> PreviewMediaResult:
        """Play a library WAV asynchronously in the Windows playback session."""
        with self._state:
            path, choice = self._resolve(media_id)
            replaced = self._stop_locked()["media_id"]
            try:
                winsound.PlaySound(os.fspath(path), _PLAY_FLAGS)
            except RuntimeError as error:
                raise RuntimeError("Windows could not start this WAV preview.") from error
            self._active = media_id
            return {"status": "started", "media_id": media_id, "name": path.name,
                    "duration_seconds": choice.duration, "replaced_media_id": replaced}

    def preview_file(self, path: Path, media_id: str) -> PreviewMediaResult:
        """Play a WAV the sound index resolved (deploy 28: media_search 'snd-' ids work here too)."""
        with self._state:
            replaced = self._stop_locked()["media_id"]
            try:
                winsound.PlaySound(os.fspath(path), _PLAY_FLAGS)
            except RuntimeError as error:
                raise RuntimeError("Windows could not start this WAV preview.") from error
            self._active = media_id
            return {"status": "started", "media_id": media_id, "name": Path(path).name,
                    "duration_seconds": _wav_duration(Path(path)), "replaced_media_id": replaced}

    def _stop_locked(self) -> StopMediaPreviewResult:
        media_id = self._active
        if media_id is None:
            return {"status": "idle", "media_id": None}
        try:
            winsound.PlaySound(None, 0)
        except RuntimeError as error:
            raise RuntimeError("Windows could not confirm stopping the WAV preview.") from error
        self._active = None
        return {"status": "stopped", "media_id": media_id}

    def stop(self) -> StopMediaPreviewResult:
        with self._state:
            return self._stop_locked()

    def close(self) -> None:
        self.stop()

