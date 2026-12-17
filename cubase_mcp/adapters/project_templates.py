"""Discover local Cubase project seeds and stage a non-overwriting copy. The facade can also create at the Hub."""

from __future__ import annotations

from collections.abc import Sequence
import os
import json
from ..system_paths import folder as system_folder
from pathlib import Path
import re
import shutil
import struct
import tempfile
from typing import Any

_INVALID_NAME_CHARS = re.compile(r'[<>:"/\\|?*\x00-\x1f]')


def is_valid_cpr_file(path: Path) -> bool:
    """Verify Cubase CPR container header: either RIF2(0..0, BE32(sz-16), NUND) or classic/template RIFF(BE32(sz-12), NUND)."""
    try:
        st = path.stat()
        size = st.st_size
        if size < 12:
            return False
        with path.open("rb") as fh:
            head = fh.read(16)
    except OSError:
        return False
    if len(head) >= 16 and size >= 16 and (size - 16) <= 0xFFFFFFFF:
        if head[:4] == b"RIF2" and head[4:8] == b"\x00\x00\x00\x00" and head[12:16] == b"NUND":
            return struct.unpack(">I", head[8:12])[0] == size - 16
    if len(head) >= 12 and (size - 12) <= 0xFFFFFFFF:
        if head[:4] == b"RIFF" and head[8:12] == b"NUND":
            return struct.unpack(">I", head[4:8])[0] == size - 12
    return False


def is_template_dialog_cpr(path: Path) -> bool:
    """Detect Steinberg 'Save as Template' (.cpr with MediaTemplateCategory) that forces a 'Select Project Folder' dialog on open."""
    try:
        raw = path.read_bytes()
    except OSError:
        return False
    return b"MediaTemplateCategory" in raw


def default_projects_directory() -> Path:
    """Default folder for newly created projects when caller only specifies a project name."""
    env = os.environ.get("CUBASE_PROJECTS_DIR", "").strip()
    if env:
        return Path(env)
    return system_folder("Documents") / "Cubase Projects"


class EmptyTemplateUnavailable(FileNotFoundError):
    """No clean project seed is installed. Only this case can use Hub creation."""


def _blank_sources():
    """Only local, explicitly designated seeds. Never search music projects."""
    base = system_folder("LOCALAPPDATA") / "Cubase MCP"
    yield ("Local", base / "templates")
    yield ("Built-in", Path(__file__).resolve().parents[1] / "data" / "templates")
    # A side-by-side LiveClient keeps the empty project local to this computer.
    # No imports or arbitrary paths from its pointer, and no historical releases.
    live = base / "LiveClient"
    try:
        pointer = json.loads((live / "active.json").read_bytes())
        rev = pointer.get("active") if isinstance(pointer, dict) and pointer.get("format") == 1 else None
        if isinstance(rev, str) and re.fullmatch("[0-9a-f]{64}", rev):
            path = live / "releases" / rev / "cubase_mcp" / "data" / "templates"
            if path.resolve() == path and (path / "empty.cpr").is_file() and not (path / "empty.cpr").is_symlink():
                yield ("LiveClient", path)
    except (OSError, ValueError, RuntimeError):
        return


def _template_search_dirs(extra_dirs: Sequence[Path] = ()) -> list[tuple[str, Path]]:
    dirs: list[tuple[str, Path]] = []
    for d in extra_dirs:
        dirs.append(("Custom", d))

    for kind, root in _blank_sources():
        if root.is_dir():
            dirs.append((kind, root))

    appdata = os.environ.get("APPDATA")
    if appdata:
        user_tpl = Path(appdata) / "Steinberg" / "Cubase 15_64" / "Project Templates"
        if user_tpl.is_dir():
            dirs.append(("User", user_tpl))

    prog_files = Path(os.environ.get("ProgramFiles", r"C:\Program Files"))
    stock_root = prog_files / "Steinberg" / "Cubase 15" / "Project Templates"
    for edition in ("Cubase Pro", "Cubase Artist", "Cubase Elements", "Cubase AI"):
        cand = stock_root / edition
        if cand.is_dir():
            dirs.append((edition, cand))
            break  # Avoid listing duplicate edition copies of the same templates
    return dirs


def discover_project_templates(extra_dirs: Sequence[Path] = ()) -> list[dict[str, Any]]:
    """List verified Cubase 15 .cpr templates across User and installed Steinberg Project Templates."""
    found: list[dict[str, Any]] = []
    seen_names: set[str] = set()
    for category, root in _template_search_dirs(extra_dirs):
        try:
            files = [root / "empty.cpr"] if category == "LiveClient" else sorted(root.rglob("*.cpr"), key=lambda p: p.stem.casefold())
        except OSError:
            continue
        for p in files:
            if not p.is_file() or not is_valid_cpr_file(p):
                continue
            key = p.stem.casefold()
            if key in seen_names:
                continue
            seen_names.add(key)
            headless_safe = not is_template_dialog_cpr(p)
            found.append({
                "name": p.stem,
                "category": category,
                "path": str(p),
                "bytes": p.stat().st_size,
                "headless_safe": headless_safe,
            })
    return found


def resolve_template(
    template: str | None = None,
    template_path: str | None = None,
    *,
    extra_dirs: Sequence[Path] = (),
    allow_folder_dialog: bool = False,
) -> tuple[Path, str]:
    """Resolve a template name or explicit .cpr path to a verified on-disk Cubase 15 .cpr file."""
    if template_path is not None:
        cleaned = template_path.strip().replace("/", "\\")
        p = Path(cleaned)
        if not p.is_absolute() or not p.is_file() or p.suffix.lower() != ".cpr":
            raise ValueError(f"template_path must be an existing absolute .cpr file, got: {template_path!r}.")
        if not is_valid_cpr_file(p):
            raise ValueError(f"Template file is not a valid Cubase 15 .cpr container: {p}")
        if not allow_folder_dialog and is_template_dialog_cpr(p):
            raise ValueError(
                f"Template {p.name!r} carries Steinberg's MediaTemplateCategory flag, which forces a modal 'Select Project Folder' dialog on open. "
                "Use template='empty' (clean Cubase project) or any normal saved .cpr."
            )
        return p, p.stem

    want = (template or "empty").strip()
    low = want.casefold()
    blank = low in ("", "empty", "blank", "default", "minimal")
    if blank:
        custom = os.environ.get("CUBASE_MCP_EMPTY_TEMPLATE", "").strip()
        if custom:
            return resolve_template(template_path=custom, allow_folder_dialog=allow_folder_dialog)
        # Only use dedicated empty seeds. A coincidentally named user template can contain a whole song.
        sources = [*extra_dirs, *(folder for _, folder in _blank_sources())]
        for stem in ("empty", "blank", "empty_cubase15"):
            for root in sources:
                seed = root / f"{stem}.cpr"
                if is_valid_cpr_file(seed) and (allow_folder_dialog or not is_template_dialog_cpr(seed)):
                    return seed, seed.stem
        raise EmptyTemplateUnavailable(
            "No blank template found. Save an empty project as "
            "%LOCALAPPDATA%/Cubase MCP/templates/empty.cpr or set CUBASE_MCP_EMPTY_TEMPLATE "
            "to its full path. You can also pass template_path or select any listed template."
        )

    catalog = discover_project_templates(extra_dirs)
    if not catalog:
        raise FileNotFoundError(
            "No Cubase 15 .cpr project templates were found. Pass an explicit template_path to an existing .cpr."
        )

    # 1. Exact case-insensitive stem match
    matched: dict[str, Any] | None = None
    for item in catalog:
        if item["name"].casefold() == low:
            matched = item
            break

    # 2. Unique substring match
    if matched is None:
        subs = [item for item in catalog if low in item["name"].casefold()]
        if len(subs) == 1:
            matched = subs[0]
        elif len(subs) > 1:
            names = ", ".join(item["name"] for item in subs)
            raise ValueError(f"Ambiguous template {template!r}; matches: {names}. Specify the exact template name.")

    if matched is None:
        avail = ", ".join(f"{item['name']}{'' if item.get('headless_safe') else ' (dialog)'}" for item in catalog)
        raise ValueError(f"Unknown project template {template!r}. Available templates: {avail}.")

    if not allow_folder_dialog and matched.get("headless_safe") is False:
        raise ValueError(
            f"Steinberg factory template {matched['name']!r} carries MediaTemplateCategory and triggers a modal 'Select Project Folder' dialog. "
            "Use template='empty' (clean Cubase starter) and add tracks/BPM via project_create(..., bpm=..., tracks=...)."
        )
    return Path(matched["path"]), matched["name"]


def resolve_new_project_path(
    *,
    path: str | None = None,
    name: str | None = None,
    directory: str | None = None,
) -> Path:
    """Resolve destination .cpr path from either explicit `path` or (`name` + optional `directory`)."""
    if path is not None and name is not None:
        # Blind r23: both given. Accept when they cannot disagree (name == the .cpr file name, and any directory is the
        # path's parent folder); otherwise say exactly which spelling to use.
        stem = Path(path.strip().replace("/", "\\")).name
        stem = stem[:-4] if stem.lower().endswith(".cpr") else stem
        clean = name.strip()
        clean = clean[:-4].strip() if clean.lower().endswith(".cpr") else clean
        parent = Path(path.strip().replace("/", "\\")).parent
        same_dir = directory is None or Path(directory.strip().replace("/", "\\")) in (parent, parent.parent)
        if clean != stem or not same_dir:
            raise ValueError(
                f"`path` and `name` disagree (path file {stem!r}, name {clean!r}). Use ONE of: "
                f"path='{parent}\\{clean}.cpr' (exact file), or name={clean!r}, directory='{parent.parent}' "
                f"(creates <directory>\\{clean}\\{clean}.cpr).")
        name = None
    if path is not None:
        cleaned = path.strip().replace("/", "\\")
        if not cleaned.lower().endswith(".cpr"):
            cleaned += ".cpr"
        target = Path(cleaned)
        if not target.is_absolute() or any(part in (".", "..") for part in target.parts):
            raise ValueError(f"Project path must be a normalized absolute Windows path ending in .cpr, got: {path!r}.")
        return target

    if not name or not name.strip():
        raise ValueError("Provide either `path` (absolute .cpr path) or `name` (project name, e.g. 'MidnightLoFi').")
    clean_name = name.strip()
    if clean_name.lower().endswith(".cpr"):
        clean_name = clean_name[:-4].strip()
    if not clean_name or _INVALID_NAME_CHARS.search(clean_name) or clean_name.endswith((" ", ".")):
        raise ValueError(f"Invalid project name: {name!r}. Avoid path separators or illegal Windows filename characters.")

    base_dir = Path(directory.strip().replace("/", "\\")) if directory else default_projects_directory()
    if not base_dir.is_absolute() or any(part in (".", "..") for part in base_dir.parts):
        raise ValueError(f"directory must be a normalized absolute path, got: {directory!r}.")
    return base_dir / clean_name / f"{clean_name}.cpr"


def stage_new_project_file(
    target_cpr: Path,
    template_file: Path,
    *,
    create_audio_folder: bool = True,
) -> dict[str, Any]:
    """Create the project directory + Audio subfolder and copy the verified template .cpr (refuses overwrite)."""
    if target_cpr.exists():
        raise ValueError(f"target_exists_overwrite_refused: Project file already exists: {target_cpr}")
    if not is_valid_cpr_file(template_file):
        raise ValueError(f"Template is not a valid Cubase 15 .cpr container: {template_file}")

    proj_dir = target_cpr.parent
    proj_dir.mkdir(parents=True, exist_ok=True)
    audio_dir = proj_dir / "Audio"
    if create_audio_folder:
        audio_dir.mkdir(parents=True, exist_ok=True)

    # A second process can win the destination between the check and the copy.
    # A private staging directory also leaves any pre-existing .staging file alone.
    with tempfile.TemporaryDirectory(dir=proj_dir, prefix=".cubase-create-") as scratch:
        tmp_path = Path(scratch) / "project.cpr"
        shutil.copyfile(template_file, tmp_path)
        staged = tmp_path.stat()
        try:
            if os.name == "nt":
                tmp_path.rename(target_cpr)  # Windows rename refuses an existing destination.
            else:
                os.link(tmp_path, target_cpr)
        except FileExistsError as exc:
            raise ValueError(f"target_exists_overwrite_refused: {target_cpr}") from exc

    return {
        "path": str(target_cpr),
        "project_dir": str(proj_dir),
        "audio_dir": str(audio_dir) if create_audio_folder else None,
        "bytes": staged.st_size,
        "_staged": (staged.st_dev, staged.st_ino, staged.st_mtime_ns, staged.st_size),
    }


def discard_staged(path, staged):
    """Only clean up an unsubmitted copy if its identity and content metadata still match."""
    try:
        now = path.stat(follow_symlinks=False)
        if now.st_ino and (now.st_dev, now.st_ino, now.st_mtime_ns, now.st_size) == staged.get("_staged"):
            path.unlink()
    except OSError:
        pass


def create_receipt(result, *, detail=False):
    """Trim successful native tempo probes only. Retain IDs, values, warnings and every setup outcome."""
    if detail or not isinstance(result, dict) or result.get("status") != "created":
        return result
    tempo = result.get("tempo")
    if not isinstance(tempo, dict) or tempo.get("status") not in ("applied", "no_change"):
        return result
    after = tempo.get("after") or {}
    mapping = after.get("tempo_map") or {}
    if not mapping.get("complete") or not isinstance(mapping.get("nodes"), list):
        return result
    nodes = mapping["nodes"]
    if not all(isinstance(n, dict) and n.get("payload_valid") is True for n in nodes):
        return result
    public = [{k: n[k] for k in ("index", "position_native_coordinate", "bpm_native_getter_semantics",
               "curve_type_raw") if k in n} for n in nodes]
    clean = {k: mapping[k] for k in ("complete", "count", "native_coordinate_unit") if k in mapping}
    clean["nodes"] = public
    summary = dict(tempo, after=dict(after, tempo_map=clean))
    if after.get("mode") == "fixed":
        bpm = after.get("fixed_bpm")
    elif after.get("mode") == "track" and len(nodes) == 1:
        bpm = nodes[0].get("bpm_native_getter_semantics")
    else:
        bpm = None
    if bpm is not None:
        summary["bpm"] = bpm
    return dict(result, tempo=summary)
