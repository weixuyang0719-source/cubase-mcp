"""d55 decision 1: no public call leaves one of its own receipts pending across a project change.

Live 55 (d55a): a scoped plug-in load whose receipt stayed pending, then project_create of another project, left the
first project open in the background with a receipt that nothing could reach (activation refuses while a receipt is
pending; retain refuses while its project is not active). So before project_create / project_switch / project_close /
open, the product settles the pending receipts of the ACTIVE project by retaining them: the edits stay and Cubase's own
Undo in that project still undoes them.

A receipt is retained with the wire the product recorded when it got it (note/done), or with a bare retain op for kinds
whose retain needs no arguments. Anything still pending afterwards is named in the result."""
from __future__ import annotations

from typing import Any

from .mailbox import BridgeError

OWN: dict[int, dict] = {}   # receipt id -> {"kind", "retain"}: receipts the product got and has not settled yet
BARE_RETAIN = {
    "part_geometry_applied_redo_or_unowned": "retain_midi_part_geometry",  # live 55 a2: bare retain releases it
}
GATE = "inspect_native_project_activation_gate"


def note(receipt_id: Any, kind: str, retain_wire: str) -> None:
    if receipt_id:
        try:
            OWN[int(receipt_id)] = {"kind": kind, "retain": retain_wire}
        except (TypeError, ValueError):
            pass


def done(receipt_id: Any) -> None:
    try:
        OWN.pop(int(receipt_id), None)
    except (TypeError, ValueError):
        pass


def _rows(gate: dict) -> list[dict]:
    return [r for r in gate.get("pending_receipts") or [] if isinstance(r, dict)]


def settle(session: Any, why: str) -> dict | None:
    """Retain the active project's pending receipts before `why` (a project change). None when nothing was pending;
    else {"kept": [...kinds], "still_pending": [...], "fact": one sentence}."""
    try:
        gate = session.call(GATE, defer=False)
    except BridgeError:
        return None
    rows = _rows(gate)
    if not rows:
        return None
    active = (gate.get("registry") or {}).get("active_project_root")
    kept: list[str] = []
    for row in rows:
        rid, kind = row.get("receipt_id"), str(row.get("kind") or "receipt")
        try:
            key = int(rid) if rid not in (None, "") else None
        except (TypeError, ValueError):
            key = None
        wire = (OWN.get(key) or {}).get("retain") if key else None
        wire = wire or BARE_RETAIN.get(kind)
        if not wire or active in (None, "0"):
            continue  # not ours to retain, or no active project to retain it in
        try:
            reply = session.call(wire, writes=True, defer=False)
        except BridgeError:
            continue
        if isinstance(reply, dict) and reply.get("ok") is True:
            kept.append(kind)
            done(key)
    try:
        left = [str(r.get("kind") or "receipt") for r in _rows(session.call(GATE, defer=False))]
    except BridgeError:
        left = [str(r.get("kind") or "receipt") for r in rows]
    out: dict = {"kept": kept, "still_pending": left}
    parts = []
    if kept:
        parts.append(f"Before {why}, {len(kept)} pending edit(s) of the active project were kept "
                     f"({', '.join(sorted(set(kept)))}); Cubase Undo in that project still undoes them.")
    if left:
        parts.append(f"Still pending: {', '.join(sorted(set(left)))}.")
    out["fact"] = " ".join(parts)
    return out
