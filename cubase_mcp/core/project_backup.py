"""Preserve a settled Cubase Auto Save alongside the CPR identified inside it."""

from datetime import datetime, timezone
from hashlib import file_digest, sha256
from mmap import ACCESS_READ, mmap
import os
from pathlib import Path, PureWindowsPath
import re
from stat import S_ISDIR, S_ISREG
from tempfile import NamedTemporaryFile
from typing import BinaryIO, Literal, NotRequired, TypedDict

from .project_save import project_save_destination


class ProjectBackupResult(TypedDict):
    status: Literal["recovery_copy_created", "no_verified_backup", "backup_not_settled"]
    source_name: str
    output_name: str
    backup_name: NotRequired[str]
    backup_modified_utc: NotRequired[str]
    file_bytes: NotRequired[int]
    sha256: NotRequired[str]
    reopen_verified: Literal[False]


_END = b"\0\xef\xbb\xbf"


def _string(data: mmap, at: int) -> tuple[str, int]:
    size = int.from_bytes(data[at:at + 4], "big")
    start = at + 4
    if size == 0:
        return "", start
    end = start + size
    if not len(_END) <= size <= 4 * 32768 + len(_END) or end > len(data) or data[end - 4:end] != _END:
        raise ValueError("Unknown Cubase document string.")
    value = data[start:end - 4].decode("utf-8")
    if "\0" in value:
        raise ValueError("Invalid Cubase document string.")
    return value, end


def _matches_document(data: mmap, source: Path) -> bool:
    # Qualify only the RIF2/NDPR layout observed in both saved CPRs and Auto Saves.
    # A copied working CPR can still contain the path of its previous save.
    if (len(data) < 24 or data[:4] != b"RIF2" or data[12:20] != b"NUNDROOT"
            or int.from_bytes(data[4:12], "big") + 16 != len(data)):
        return False
    pos = data.find(b"NDPR")
    if pos < 0 or data.find(b"NDPR", pos + 4) >= 0:
        return False
    name_size = len(source.name.encode("utf-8")) + len(_END)
    name_at = pos - name_size - 4
    if name_at < 0 or int.from_bytes(data[name_at:name_at + 4], "big") != name_size:
        return False
    try:
        name, end = _string(data, name_at)
        extension, at = _string(data, pos + 4)
        second_extension, at = _string(data, at)
        description, at = _string(data, at)
        if (end != pos or extension.casefold() != "cpr" or second_extension.casefold() not in ("", "cpr")
                or not description or data[at:at + 6] != b"\0\0\0\1\0\0"):
            return False
        directory, _ = _string(data, at + 6)
    except ValueError:
        return False
    return (PureWindowsPath(name).name == name and PureWindowsPath(directory).is_absolute()
            and PureWindowsPath(directory, name) == PureWindowsPath(source))


def _open_settled(path: Path) -> BinaryIO:
    if os.name != "nt":
        return path.open("rb")
    # Refuse a backup that Cubase still holds for writing or replacing.
    import _winapi
    import msvcrt

    handle = _winapi.CreateFile(str(path), 0x80000000, 1, 0, 3, 0x80, 0)
    try:
        fd = msvcrt.open_osfhandle(handle, os.O_RDONLY | os.O_BINARY)
    except BaseException:
        _winapi.CloseHandle(handle)
        raise
    return os.fdopen(fd, "rb")


def _identity(item: os.stat_result) -> tuple[int, int, int, int]:
    return item.st_dev, item.st_ino, item.st_size, item.st_mtime_ns


def _publish(stream: BinaryIO, output: Path, expected: os.stat_result, source_backup: Path) -> str | None:
    digest = sha256()
    temporary = None
    try:
        stream.seek(0)
        with NamedTemporaryFile(dir=output.parent, prefix=".recovery-", suffix=".tmp", delete=False) as copy:
            temporary = Path(copy.name)
            while block := stream.read(1024 * 1024):
                digest.update(block)
                copy.write(block)
            copy.flush()
            os.fsync(copy.fileno())
        try:
            still_at_path = source_backup.lstat()
        except FileNotFoundError:
            return None
        if (_identity(os.fstat(stream.fileno())) != _identity(expected)
                or _identity(still_at_path) != _identity(expected)):
            return None
        with temporary.open("rb") as copy:
            if os.fstat(copy.fileno()).st_size != expected.st_size or file_digest(copy, "sha256").digest() != digest.digest():
                raise OSError("The staged recovery copy did not match the Cubase backup.")
        # Both operations are atomic and refuse an existing output on their OS.
        if os.name == "nt":
            os.rename(temporary, output)
            temporary = None
        else:
            os.link(temporary, output)
        return digest.hexdigest()
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def preserve_project_backup(source_cpr: Path, output_name: str, after_utc: datetime | None = None) -> ProjectBackupResult:
    """Copy the newest verified eligible Auto Save. Its mtime describes the backup, not live Cubase."""
    try:
        source = source_cpr.resolve(strict=True)
        valid_source = source.suffix.casefold() == ".cpr" and S_ISREG(source.stat().st_mode)
    except OSError as exc:
        raise ValueError("The configured source .cpr project is unavailable.") from exc
    if not valid_source:
        raise ValueError("Select an authorized existing .cpr project as the source.")
    output = project_save_destination(source.parent, output_name)
    if after_utc is not None and (after_utc.tzinfo is None or after_utc.utcoffset() is None):
        raise ValueError("The backup cutoff must include a time-zone offset.")
    try:
        return _recover(source, output, after_utc)
    except FileExistsError as exc:
        raise ValueError("This project filename already exists. Choose a new name.") from exc
    except OSError as exc:
        raise ValueError(f"Could not read the Auto Save or preserve its recovery copy: {exc.strerror or exc}.") from exc


def _recover(source: Path, output: Path, after_utc: datetime | None) -> ProjectBackupResult:
    result = ProjectBackupResult(status="no_verified_backup", source_name=source.name,
                                 output_name=output.name, reopen_verified=False)
    folder = source.parent / "Auto Saves"
    try:
        is_directory = S_ISDIR(folder.stat().st_mode)
    except FileNotFoundError:
        return result
    if not is_directory or folder.resolve() != folder:
        return result
    pattern = re.compile(re.escape(source.stem) + r"-[0-9]+(?:-\(.*\))?\.bak", re.IGNORECASE)
    candidates = []
    for item in folder.iterdir():
        if not pattern.fullmatch(item.name):
            continue
        try:
            info = item.lstat()
        except FileNotFoundError:
            continue
        if not S_ISREG(info.st_mode) or item.is_symlink() or item.resolve() != item:
            continue
        modified = datetime.fromtimestamp(info.st_mtime_ns / 1_000_000_000, timezone.utc)
        if after_utc is None or modified > after_utc:
            candidates.append((info.st_mtime_ns, item.name, item, info, modified))
    for _, _, item, info, modified in sorted(candidates, reverse=True):
        try:
            stream = _open_settled(item)
        except OSError as exc:
            if not isinstance(exc, FileNotFoundError) and getattr(exc, "winerror", None) not in (32, 33):
                raise
            result["status"] = "backup_not_settled"
            return result
        with stream:
            if _identity(os.fstat(stream.fileno())) != _identity(info):
                result["status"] = "backup_not_settled"
                return result
            if info.st_size < 24:
                continue
            with mmap(stream.fileno(), 0, access=ACCESS_READ) as data:
                if not _matches_document(data, source):
                    continue
            digest = _publish(stream, output, info, item)
            if digest is None:
                result["status"] = "backup_not_settled"
                return result
        result.update(status="recovery_copy_created", backup_name=item.name, backup_modified_utc=modified.isoformat(),
                      file_bytes=info.st_size, sha256=digest)
        return result
    return result
