"""Discover official Cubase 15 project templates and prepare new .cpr project folders safely (zero dialogs).

Pairs with Ticket 5 `open_native_project` so an agent at the Steinberg Hub can create, open,
configure (BPM / initial tracks), and save a brand-new Cubase project without touching any UI dialog.
"""

from __future__ import annotations

from collections.abc import Sequence
import os
from ..system_paths import folder as system_folder
from pathlib import Path
import re
import shutil
import struct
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


def _template_search_dirs(extra_dirs: Sequence[Path] = ()) -> list[tuple[str, Path]]:
    dirs: list[tuple[str, Path]] = []
    for d in extra_dirs:
        dirs.append(("Custom", d))

    # No .cpr files are distributed. The tester can save an ordinary blank
    # project as empty.cpr in this per-user templates folder.
    local = system_folder("LOCALAPPDATA")
    templates = local / "Cubase MCP" / "templates"
    if templates.is_dir():
        dirs.append(("Local", templates))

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
            files = sorted(root.rglob("*.cpr"), key=lambda p: p.stem.casefold())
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
                "Use template='empty' (zero-dialog clean Cubase 15 project) or any normal saved .cpr."
            )
        return p, p.stem

    want = (template or "empty").strip()
    low = want.casefold()
    blank = low in ("", "empty", "blank", "default", "minimal")
    if blank:
        custom = os.environ.get("CUBASE_MCP_EMPTY_TEMPLATE", "").strip()
        if custom:
            return resolve_template(template_path=custom, allow_folder_dialog=allow_folder_dialog)

    catalog = discover_project_templates(extra_dirs)
    if blank:
        # A small project isn't necessarily empty. Never clone an unrelated
        # song or orchestral template merely because it is the smallest file.
        for preferred in ("empty", "blank", "empty_cubase15"):
            for item in catalog:
                if item["name"].casefold() == preferred and (item["headless_safe"] or allow_folder_dialog):
                    return Path(item["path"]), item["name"]
        raise FileNotFoundError(
            "No blank template found. Save an empty project as "
            "%LOCALAPPDATA%/Cubase MCP/templates/empty.cpr or set CUBASE_MCP_EMPTY_TEMPLATE "
            "to its full path. You can also pass template_path or select any listed template."
        )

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
            "Use template='empty' (100% zero-dialog clean Cubase 15 starter) and add tracks/BPM via project_create(..., bpm=..., tracks=...)."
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

    tmp_path = proj_dir / f".{target_cpr.name}.staging"
    try:
        shutil.copyfile(template_file, tmp_path)
        os.replace(tmp_path, target_cpr)
    finally:
        if tmp_path.exists():
            try:
                tmp_path.unlink()
            except OSError:
                pass

    return {
        "path": str(target_cpr),
        "project_dir": str(proj_dir),
        "audio_dir": str(audio_dir) if create_audio_folder else None,
        "bytes": target_cpr.stat().st_size,
    }
