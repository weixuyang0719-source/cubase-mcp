"""One rule for every per-item batch result (blind g8, build 52.1).

An item that is already in the requested state (`no_change`) is a success: it never makes the batch `incomplete`.
The batch is `applied` when every item is applied or no_change (at least one applied), `no_change` when every item
already was as requested, `incomplete` when some but not all items succeeded, `refused` when none did."""
from __future__ import annotations

from typing import Any

SUCCESS = frozenset({"applied", "no_change"})


def batch_status(results: list[dict[str, Any]], **extra: Any) -> dict[str, Any]:
    applied = sum(r.get("status") == "applied" for r in results)
    unchanged = sum(r.get("status") == "no_change" for r in results)
    done = applied + unchanged
    if done == len(results):
        status = "applied" if applied else "no_change"
    else:
        status = "incomplete" if done else "refused"
    out: dict[str, Any] = {"status": status, **extra, "requested": len(results), "applied": applied}
    if unchanged:
        out["no_change"] = unchanged
        out["no_change_note"] = (f"{unchanged} item(s) were already as requested (status no_change): "
                                 "nothing to do for them, which is a success.")
    out["results"] = results
    return out
