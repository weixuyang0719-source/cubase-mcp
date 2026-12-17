"""Settle only a captured insert/strip receipt. A setter's intermediate 'after' is not final."""
from hashlib import sha256
import struct

from ..core import own_receipts
from ..core.batch_scope import fresh_reads
from ..core.mailbox import BridgeError, ModalDialogUp
from ..core.prewrite_refusals import PreWriteRefusal
from ..core.state_snapshot import parse_vstpreset


def component_digest(data):
    try:
        return sha256(parse_vstpreset(data)[1]).hexdigest()
    except (ValueError, UnicodeError, struct.error):
        # Format acceptance belongs to the native loader.
        return None


def _same_slot(a, b):
    return all(a.get(k) and a[k] == b.get(k) for k in ("plugin_class_id", "plugin_instance"))


def _matches(frame, other):
    if not frame or not other or not frame.get("component_sha256") or not other.get("component_sha256"):
        return None
    return all(frame.get(k) == other.get(k) for k in ("component_sha256", "controller_sha256"))


def execute(session, scope, cap, before, result, command, checkpoint, inspect, *, preserve_dispatch=False):
    rid = cap["receipt_id"]
    original = cap.get("after") or before
    suffix = f"{scope}:receipt={rid}"
    retain = "retain_insert_plugin_preset_state:" + suffix
    release = "insert_plugin_preset_state:action=settle:" + suffix + ":keep=0"
    undo = "undo_insert_plugin_preset_state:" + suffix
    own_receipts.note(rid, "insert_or_strip_preset_state", retain)
    result.update(receipt_id=str(rid), receipt_released=False, settlement=[], outcome="unknown",
                  before=original, automatic_retry_allowed=False)
    applied = {}
    verified = False

    def blocked(exc):
        if preserve_dispatch and isinstance(exc, ModalDialogUp):
            result.update(busy=True, reason="modal_dialog_open", modal_request_id=str(exc.request_id),
                          automatic_retry_allowed=False, retryable=False)

    def settle(op, reason):
        if preserve_dispatch and result.get("busy"):
            return False
        step = dict(step=reason)
        result["settlement"].append(step)
        try:
            response = session.call(op, writes=True)
        except (BridgeError, ModalDialogUp, PreWriteRefusal) as exc:
            blocked(exc)
            step.update(error=str(exc))
            return False
        step.update(request_id=str(response.get("id")), error=response.get("error"),
                    receipt_released=response.get("receipt_released") is True)
        if reason == "retain":
            result["retain_request_id"] = step["request_id"]
        if response.get("ok") is True and step["receipt_released"]:
            result.update(receipt_released=True)
            own_receipts.done(rid)
            return True
        return False

    def observe():
        if preserve_dispatch and result.get("busy"):
            return None
        try:
            with fresh_reads():
                obs = inspect()
            if _same_slot(original, obs):
                return obs
            result["inspection_error"] = "Effect identity changed. No state comparison."
        except (BridgeError, ModalDialogUp, PreWriteRefusal) as exc:
            blocked(exc)
            result["inspection_error"] = str(exc)
        return None

    try:
        applied = session.call(command, writes=True, checkpoint=checkpoint)
        result.update(request_id=str(applied.get("id")), after=applied.get("after"))
        result["native"] = {k: applied[k] for k in (
            "result_unknown", "state_setter_called", "host_dirty_notification_accepted",
            "component_setState_calls", "controller_setComponentState_calls", "controller_setState_calls",
            "component_result", "controller_component_result", "controller_result",
            "controller_setComponentState_not_supported", "component_setState_native_result",
            "controller_setComponentState_native_result", "controller_setState_native_result")
            if k in applied}
        if applied.get("result_unknown") is True:
            result["result_unknown"] = True
        verified = (applied.get("ok") is True and applied.get("effect_verified") is True
                    and applied.get("result_unknown") is not True and applied.get("receipt_id") == rid)
        if not verified:
            result["error"] = applied.get("error") or "Cubase did not verify the effect preset."
    except (PreWriteRefusal, ModalDialogUp) as exc:
        if not preserve_dispatch:
            raise
        blocked(exc)
        result.update(request_id=str(exc.request_id) if exc.request_id else None,
                      error=str(exc), preset_submission="not_submitted")
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id else None, error=str(exc),
                      result_unknown=exc.outcome == "unknown")
    finally:
        # No second setter attempt on an unknown dispatch. Even on cancellation a captured-only
        # receipt can be released using the host's original-frame comparison.
        if verified:
            settle(retain, "retain")
        elif applied and applied.get("receipt_id") == rid and not applied.get("result_unknown"):
            if not settle(undo, "restore_once"):
                # setComponentState may fail during restore too, even after the processor returned
                # to its original bytes. This path only observes the exact original twice.
                settle(release, "release_if_original")
        else:
            settle(release, "release_if_original")
        final = observe()
        if not result["receipt_released"] and final and _matches(original, final) is False:
            # No further writes to the plug-in. Native retain validates the active project, instance,
            # receipt id and complete last owned frame. Never release a foreign or diverged frame.
            if (applied and applied.get("receipt_id") == rid and not applied.get("result_unknown")
                    and not verified and settle(retain, "release_only_last_owned_frame")):
                final = observe()
        result.update(final=final)
        same_original = _matches(original, final)
        observed = result.get("after") or {}
        stable = (_matches(observed, final) if _same_slot(original, observed) else None)
        target = result.get("file_component_sha256")
        result["verification"] = dict(
            native_effect_verified=verified, final_matches_original=same_original,
            final_matches_apply_observation=stable,
            final_component_matches_file=(final["component_sha256"] == target if final and target and
                                          final.get("component_sha256") else None))
        if not result["receipt_released"]:
            if preserve_dispatch:
                result.update(receipt_pending=True, retryable=False)
            result.update(outcome="receipt_pending",
                          settlement_error="Unable to confirm release of this exact receipt. Inspect before retrying.")
            result.setdefault("error", result["settlement_error"])
        elif verified and final and stable is True:
            result.update(outcome="applied" if same_original is not True else "already_current", status="applied")
        elif verified:
            result.update(outcome="readback_mismatch" if stable is False else "unverified",
                          error="The independent slot read did not confirm the retained preset.")
        elif same_original is True:
            result.update(outcome="original_confirmed")
        elif same_original is False:
            result.update(outcome="partial_state", controller_sync_verified=False)
    return result
