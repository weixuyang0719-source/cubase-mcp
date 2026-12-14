"""Which open Cubase projects a test runner may close (re-review N2).

A runner may close - and discard changes in - only projects it created itself in this run: recorded by root token
at creation, with the document path under the sandbox parent. Any other open project is the person's: a run that
finds one at start refuses to start (it never closes, switches away from, or discards it)."""
from __future__ import annotations

from pathlib import Path


class ForeignProjectOpen(RuntimeError):
    """A project this run does not own is open; the run must not start (or must leave it alone)."""


def _under(path: str | Path | None, parent: Path) -> bool:
    if not path:
        return False
    try:
        p = Path(path).resolve()
    except OSError:
        return False
    return parent == p or parent in p.parents


class RunOwnership:
    def __init__(self, sandbox_parent: str | Path) -> None:
        self.sandbox = Path(sandbox_parent).resolve()
        self.owned: dict[str, str] = {}

    def adopt(self, root: str | None, path: str | Path | None) -> None:
        """Record a project this run just created. Refused when its path is outside the sandbox parent."""
        if not root or not isinstance(root, str):
            raise ValueError("adopt needs the created project's root token")
        if not _under(path, self.sandbox):
            raise ForeignProjectOpen(f"project {root} at {path!r} is outside the sandbox {self.sandbox}; not owned")
        self.owned[root] = str(Path(path).resolve())

    def foreign(self, open_roots) -> list[str]:
        return [r for r in open_roots if r not in self.owned]

    def check_start(self, open_roots) -> None:
        """Refuse to start while any project this run did not create is open."""
        other = self.foreign(open_roots)
        if other:
            raise ForeignProjectOpen(
                f"{len(other)} project(s) not created by this run are open ({', '.join(map(str, other))}); "
                "the runner does not close, switch away from or discard them. Close them yourself, then start again.")

    def may_close(self, root: str | None, path: str | Path | None = None) -> bool:
        """Owned root, and (when the path is known) the same sandbox path that was recorded at creation."""
        if root not in self.owned:
            return False
        return path is None or (_under(path, self.sandbox) and str(Path(path).resolve()) == self.owned[root])

    def closable(self, open_roots) -> list[str]:
        return [r for r in open_roots if self.may_close(r)]

    def closed(self, root: str) -> None:
        self.owned.pop(root, None)
