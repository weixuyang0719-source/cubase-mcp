"""Edit curve shape (linear, hold, bezier) on existing CC and controller lane points."""

from __future__ import annotations

from collections.abc import Callable
import math
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession

if TYPE_CHECKING:
    from ..core.host import Part

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
CurveFamily = Literal["cc", "channel_pressure", "pitch_bend14", "poly_pressure"]
CurveKind = Literal["linear", "hold", "bezier"]


class CurveEditResult(TypedDict):
    part_id: str
    event_id: str
    family: CurveFamily
    before_curve: str | None
    after_curve: str | None
    status: Literal["applied", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


def edit_curve_shape(
    session: MailboxSession,
    part: Part,
    event_id: str,
    curve: CurveKind,
    *,
    family: CurveFamily = "cc",
    bezier_xyw: tuple[float, float, float] | None = None,
    checkpoint: Callable[[], None] | None = None,
) -> CurveEditResult:
    """Change the interpolation curve shape of one existing CC or lane point and retain the receipt."""
    if not _HANDLE.fullmatch(event_id):
        raise ValueError(f"Invalid event ID: {event_id!r}.")
    if family not in ("cc", "channel_pressure", "pitch_bend14", "poly_pressure"):
        raise ValueError(f"Unsupported curve family: {family!r}.")
    if curve not in ("linear", "hold", "bezier"):
        raise ValueError("curve must be 'linear', 'hold', or 'bezier'.")
    if curve == "bezier":
        if bezier_xyw is None or len(bezier_xyw) != 3 or not all(math.isfinite(v) for v in bezier_xyw):
            raise ValueError("curve='bezier' requires finite bezier_xyw=(x, y, w).")
        curve_wire = f"curve=bezier:x={bezier_xyw[0]:.9g}:y={bezier_xyw[1]:.9g}:w={bezier_xyw[2]:.9g}"
    else:
        if bezier_xyw is not None:
            raise ValueError("bezier_xyw is only allowed when curve='bezier'.")
        curve_wire = f"curve={curve}"

    wire = f"edit_cc_envelope:{part.selector()}:event_id={event_id}:family={family}:{curve_wire}"
    result: CurveEditResult = {
        "part_id": part.id,
        "event_id": event_id,
        "family": family,
        "before_curve": None,
        "after_curve": None,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    request_id = str(reply["id"])
    result["request_id"] = request_id
    before = reply.get("before") if isinstance(reply.get("before"), dict) else {}
    after = reply.get("after") if isinstance(reply.get("after"), dict) else {}
    result["before_curve"] = before.get("curve")
    result["after_curve"] = after.get("curve")
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        if reply.get("submitted") is True and reply.get("undo_available") is True:
            try:
                session.call("undo_cc_envelope", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify the curve shape edit."
        return result

    try:
        kept = session.call("retain_cc_curve_result", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Curve updated (request {request_id}), but receipt finalization failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("result_retained") is not True:
        result["error"] = kept.get("error") or "Curve updated, but Cubase did not release the curve receipt."
        return result
    result["status"] = "applied"
    return result
