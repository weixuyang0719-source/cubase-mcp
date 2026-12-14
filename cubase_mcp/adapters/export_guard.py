"""Compare two observations across a synchronous export, without taking over manual playback."""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from ..core import batch_scope
from ..core.mailbox import BridgeError


def _pause(out: dict, reason: str) -> None:
    note = out.setdefault("collaboration", {})
    note["pause"] = True
    reasons = note.setdefault("reasons", [])
    if reason not in reasons:
        reasons.append(reason)


def _observation_error(out: dict, exc: Exception, *, resume_attempted: bool = False) -> None:
    _pause(out, "post_export_state_unconfirmed")
    note = out["collaboration"]
    memory = isinstance(exc, MemoryError) or isinstance(exc.__cause__, MemoryError)
    note["observation_error"] = "insufficient_memory" if memory else str(exc)
    if resume_attempted:
        _pause(out, "playback_unconfirmed")
        note["playback_hint"] = "Check transport before acting. The resume request may have reached Cubase."
        if getattr(exc, "request_id", None):
            note["transport_request_id"] = str(exc.request_id)


def signal_unavailable(out: dict) -> None:
    # Keep the native receipt. No second print or replacement of the existing product.
    out["signal_check"] = "insufficient_memory"
    out["signal_hint"] = "WAV already exported. Check the existing file when memory is available."
    _pause(out, "signal_check_unconfirmed")


def signal_report(out: dict, expect_sound: bool | None, *, expected_path: str | None = None) -> None:
    """Add independent content evidence. An explicit export's status is the native receipt."""
    from ..facade import _wav_signal_summary
    if out.get("terminal") is False or out.get("status") in ("running", "finishing"):
        _pause(out, "export_pending")
        return
    if out.get("status", out.get("state")) != "completed":
        return
    target = out.get("target_path")
    if out.get("verified_poll", {}).get("product_unchanged_since_finish") is False:
        out["signal_check"] = "product_changed"
        return
    if (out.get("verified_poll_error") == "insufficient_memory"
            or out.get("collaboration", {}).get("observation_error") == "insufficient_memory"):
        signal_unavailable(out)
        return
    try:
        if not isinstance(target, str) or (expected_path and Path(target) != Path(expected_path)):
            out["signal_check"] = "target_unconfirmed"
            return
        signal = _wav_signal_summary(Path(target))
    except MemoryError:
        signal_unavailable(out)
        return
    except (OSError, ValueError, ArithmeticError, EOFError):
        signal = None
    if signal is None:
        out["signal_check"] = "unavailable"
        return
    out["signal"] = signal
    if signal["silent"]:
        if expect_sound is False:
            out["silence_expected"] = True
            return
        warning = "WAV completed with all samples zero."
        out["warning"] = " ".join(filter(None, [out.get("warning"), warning]))
        out["silence_hint"] = "If sound was intended, check the range, channel, mute and solo before printing again."
        if expect_sound is True:
            _pause(out, "unexpected_silence")


class _TakenOver(Exception):
    pass


class _TransportSession:
    """Use the native transport adapter's own last read. Do not turn a late Record into Stop."""
    def __init__(self, session, stopped_at: float | None = None):
        self.session = session
        self.stopped_at = stopped_at
        self.submitted = False

    def call(self, command, *args, **kwargs):
        self.submitted |= bool(kwargs.get("writes"))
        frame = self.session.call(command, *args, **kwargs)
        if not self.submitted and command == "transport_status":
            if frame.get("recording") is not False:
                raise _TakenOver
            if self.stopped_at is not None and (frame.get("playing") is not False
                                               or frame.get("position_seconds") != self.stopped_at):
                raise _TakenOver
        return frame


_FIELDS = ("name", "role", "mute", "solo", "solo_defeat", "monitor", "record_enable", "automation_read",
           "automation_write", "volume_db", "pan_normalized")


def _changed_controls(before: dict, after: dict) -> list[dict]:
    a, b = ({row["id"]: row for row in mixer["channels"]} for mixer in (before, after))
    changed = []
    for cid in sorted(a.keys() | b.keys()):
        if cid not in a or cid not in b:
            changed.append({"id": cid, "channel": "added" if cid in b else "removed"})
        else:
            delta = {key: [a[cid].get(key), b[cid].get(key)] for key in _FIELDS
                     if a[cid].get(key) != b[cid].get(key)}
            if delta:
                changed.append({"id": cid, "name": b[cid].get("name"), "before_after": delta})
    return changed


@dataclass
class ExportGuard:
    """One synchronous call. No deferred playback, mutation of mixer controls or ownership across polls."""
    mixer: dict
    transport: dict = field(default_factory=dict)
    stopped: bool = False
    transferred: bool = False

    def prepare(self, session, project, checkpoint) -> None:
        from ..facade import extended_transport, read_native_transport

        try:
            self.transport = read_native_transport(session)
        except (BridgeError, KeyError, TypeError, AttributeError):
            return
        if self.transport.get("recording"):
            self.transferred = True
            return
        if not self.transport.get("playing"):
            return
        try:
            with batch_scope.fresh_reads():
                acted = extended_transport(_TransportSession(session), "stop", checkpoint=checkpoint,
                                           expected_root=project.root, project=project)
        except _TakenOver:
            self.transferred = True
            return
        # Even a successful no-op gives us no ownership of playback.
        self.stopped = (acted.get("status") == "applied" and acted.get("playing") is False
                        and acted.get("recording") is False and acted.get("position_seconds") is not None)
        self.transferred = not self.stopped
        self.transport = acted

    def finish_late(self, out: dict, studio, project_id: str) -> None:
        """Only after the matching archived terminal receipt. Never restart playback after a handoff."""
        from ..facade import active_project
        if out.get("active_project_unchanged") is not True:
            _pause(out, "project_unconfirmed")
            return
        if out.get("signal_check") == "insufficient_memory":
            _pause(out, "post_export_state_unconfirmed")
            return
        try:
            with studio.mailbox.session() as session:
                with batch_scope.fresh_reads():
                    project = active_project(session)
                if project.id != project_id:
                    _pause(out, "project_changed")
                    return
                self.finish(out, studio, session, project, None, late=True)
        except (MemoryError, OSError, RuntimeError, ValueError, AttributeError, KeyError, TypeError) as exc:
            _observation_error(out, exc)

    def finish(self, out: dict[str, Any], studio, session, project, checkpoint, *, late: bool = False) -> None:
        from ..facade import extended_transport, mixer_raw_of, read_mixer_state, read_native_transport
        from ..core.mixer_temporary import observe

        if self.transferred:
            _pause(out, "recording_in_progress" if self.transport.get("recording") else "transport_changed")
        if out.get("status") == "running" or out.get("terminal") is False:
            _pause(out, "export_pending")
            if self.stopped:
                out["playback_note"] = "Stopped for export. No deferred restart after handoff to mixdown_poll."
            return
        if self.stopped:
            out["stopped_for_export_and_resumed_playback"] = False
        if out.get("active_project_unchanged") is False:
            _pause(out, "project_unconfirmed")
            return
        # Refresh only these frames, leaving them valid for subsequent reads in
        # the current batch. The mixer read verifies pid/thread/build/root.
        resume_session = None
        try:
            batch_scope.forget("inspect_mixer_channel_state")
            batch_scope.forget("transport_status")
            if out.get("verified_poll_error") == "insufficient_memory":
                _pause(out, "post_export_state_unconfirmed")
                out["collaboration"]["observation_error"] = "insufficient_memory"
                return
            batch_scope.prefetch(session, "inspect_mixer_channel_state", "transport_status")
            mixer = read_mixer_state(session, project)
            observe(studio, project, mixer, mixer_raw_of(mixer))
            now = read_native_transport(session)
            delta = _changed_controls(self.mixer, mixer)
            if delta:
                _pause(out, "mixer_changed")
                out["collaboration"]["mixer_changes"] = delta
            keys = ("playing", "recording", "position_seconds")
            if not self.transport or any(key not in self.transport or key not in now for key in keys):
                _pause(out, "transport_unconfirmed")
            elif any(self.transport[key] != now[key] for key in keys):
                _pause(out, "transport_changed")
                out["collaboration"]["transport_before_after"] = {
                    key: [self.transport[key], now[key]] for key in keys if self.transport[key] != now[key]}
            if self.stopped and not (self.mixer.get("complete") and mixer.get("complete")):
                _pause(out, "mixer_unconfirmed")
            if self.stopped and not late and not out.get("collaboration", {}).get("pause"):
                with batch_scope.fresh_reads():
                    resume_session = _TransportSession(session, self.transport["position_seconds"])
                    resume = extended_transport(resume_session, "play", checkpoint=checkpoint,
                                                expected_root=project.root, project=project)
                if resume.get("status") == "applied" and resume.get("playing") is True:
                    out["stopped_for_export_and_resumed_playback"] = True
                else:
                    _pause(out, "playback_unconfirmed")
        except _TakenOver:
            _pause(out, "transport_changed")
        except (MemoryError, OSError, RuntimeError, ValueError, AttributeError, KeyError, TypeError) as exc:
            _observation_error(out, exc, resume_attempted=resume_session is not None and resume_session.submitted)
