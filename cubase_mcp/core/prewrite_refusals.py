"""Native refusals that the bridge returns before it changes anything in Cubase.

`prewrite_refusals.json` lists, per bridge operation, the error codes that the native handler emits ahead of its
first state-changing call (each with the exact native source line, built by tools/build_prewrite_refusals.py).
A reply is also pre-write when it attests so itself: ok=false, submitted=false, submit_count=0.

`MailboxSession.call` uses `refusal_for` to turn such a reply into `PreWriteRefusal` — a plain tool error that says
nothing was written and what to do instead — when it is the first write of an MCP tool call. Adapters that branch
on particular refusal codes keep the raw reply (`ADAPTER_HANDLED`, `RAW_OPERATIONS`).
"""
from __future__ import annotations

from contextlib import contextmanager
from contextvars import ContextVar
from functools import lru_cache
import json
from pathlib import Path
from typing import Any, Iterator

REGISTRY_PATH = Path(__file__).with_name("prewrite_refusals.json")

# Zero-effect answers that adapters report as "no change", never as errors.
ZERO_EFFECT_CODES = frozenset({"no_change_requested"})

# (operation -> codes) whose raw reply an adapter needs: it retries, falls back or words a better message itself.
ADAPTER_HANDLED: dict[str, frozenset[str]] = {
    # audio_event_ops.explain_audio_edit_refusal words the volume-model refusals (deploy 33: fades are copied natively).
    "duplicate_audio_event": frozenset({"source_audio_duplicate_requires_exact_owned_empty_volume_curve_model"}),
    "split_audio_event": frozenset({"source_audio_split_requires_exact_owned_empty_volume_curve_model"}),
    # d58py: audio_event_ops._extend_audio_event clamps to the reply's extend.max_end_seconds / min_start_seconds.
    "edit_audio_event_geometry": frozenset({"Audio_extend_beyond_clip_bounds"}),
    # track_ops.remove_project_tracks re-previews once on this code.
    "remove_project_tracks": frozenset({"removal_preview_conflict_repreview_required"}),
    # plugin_ops._PARAMETER_NOT_WRITTEN already raises a tailored message (deploy 33: duplicate track names allowed).
    "set_instrument_parameter": frozenset({"instrument_parameter_identity_or_value_unverified"}),
    # Deploy 28 (blind r36c): facade.audio_import converts the WAV to the project rate / 24-bit PCM and imports that copy.
    "import_wav_to_track_headless": frozenset({
        "WAV_sample_rate_differs_from_active_project_and_conversion_not_supported",
        "headless_WAV_sample_conversion_not_supported",
    }),
}

# Operations whose adapter (or the facade) owns every refusal reply.
RAW_OPERATIONS = frozenset({
    # tempo_ops.tempo_refusal_message words every attested tempo refusal.
    "set_tempo", "set_fixed_tempo", "edit_tempo_node", "add_tempo_node", "delete_tempo_node",
    # project lifecycle: the facade cleans up staged files / reports not_submitted on BridgeError outcomes.
    "open_native_project", "activate_native_project", "save_native_project", "save_project_copy",
})
# Settlement of an earlier write (retain/undo/reconcile...) is never the "first write" this module is about.
_SETTLE_PREFIXES = ("retain_", "undo_", "reconcile_", "release_", "acknowledge_", "control_", "redo_")

_GENERIC_HINT = "Re-read the current state (project_overview, or the tool's read action) and adjust the request."


@lru_cache(maxsize=1)
def load_registry() -> dict[str, dict[str, dict[str, str]]]:
    """{operation: {code: {"source": "file:line", "hint": str}}} from prewrite_refusals.json."""
    document = json.loads(REGISTRY_PATH.read_text(encoding="utf-8"))
    operations = document.get("operations") if isinstance(document, dict) else None
    if not isinstance(operations, dict):
        raise ValueError("prewrite_refusals.json has no 'operations' table.")
    for op, codes in operations.items():
        if not isinstance(codes, dict) or not all(
                isinstance(row, dict) and isinstance(row.get("source"), str) and isinstance(row.get("hint"), str)
                for row in codes.values()):
            raise ValueError(f"prewrite_refusals.json entry {op!r} is malformed.")
    return operations


def operation_of(command: str) -> str:
    return command.partition(":")[0]


def attests_not_submitted(reply: dict) -> bool:
    """The reply itself states the bridge submitted nothing to Cubase."""
    return (reply.get("ok") is False and reply.get("submitted") is False and reply.get("submit_count") == 0
            and reply.get("effect_verified") is not True)


def _holds_receipt(reply: dict) -> bool:
    for key in ("receipt_id", "receipt"):
        value = reply.get(key)
        if (type(value) is int and value > 0) or (isinstance(value, str) and value.strip("0")):
            return True
    return reply.get("receipt_preserved") is True or reply.get("failed_effect_undo_restored_before") is True


def is_prewrite_refusal(operation: str, reply: dict) -> bool:
    """True when this ok=false reply proves nothing was written: registry code for the op, or self-attested."""
    if not isinstance(reply, dict) or reply.get("ok") is not False or _holds_receipt(reply):
        return False
    code = reply.get("error")
    if isinstance(code, str) and code in ZERO_EFFECT_CODES:
        return True
    return (isinstance(code, str) and code in load_registry().get(operation, {})) or attests_not_submitted(reply)


# Wording only. Never qualify a refusal from this table: the bridge must already
# have attested zero submissions or match the historical source registry.
_COLOR_HINTS = {
    "qualified_attached_track_and_existing_palette_choice_required":
        "This older bridge combines track type, history and palette errors. It may not recognize FX or "
        "Group tracks. A new ID will not change that. Use a bridge with mixer track colors.",
    "track_color_track_directory_unavailable": "The current track list could not be read.",
    "track_color_track_ref_not_found": "The track was removed or moved to another project. Resolve the track again.",
    "track_color_target_class_unverified": "This bridge cannot verify this track type for color edits. Use Cubase directly.",
    "track_color_event_identity_changed": "The original track identity changed. Check the current target.",
    "track_color_collection_unverified": "The target's color collection could not be identified.",
    "track_color_palette_unavailable": "The current project palette is unavailable.",
    "track_color_palette_index_out_of_range": "Use a listed index from track_organize(action='read_palette').",
    "track_color_history_scope_unverified": "The active project history could not be identified.",
    "track_color_palette_changed_before_submit": "The palette changed. Check the color index in the current palette.",
    "track_color_state_changed_before_submit": "Track state changed during the edit. Inspect the target first.",
    "idle_project_history_required": "Another project edit is in progress. Leave it intact.",
}


def refusal_for(operation: str, reply: dict) -> tuple[str, str] | None:
    """(code, hint) when the reply should surface as PreWriteRefusal; None to hand the raw reply to the adapter."""
    if operation in RAW_OPERATIONS or operation.startswith(_SETTLE_PREFIXES):
        return None
    if not is_prewrite_refusal(operation, reply):
        return None
    code = reply.get("error") if isinstance(reply.get("error"), str) and reply.get("error") else "refused"
    if code in ZERO_EFFECT_CODES or code in ADAPTER_HANDLED.get(operation, ()):
        return None
    if operation == "set_project_track_color" and code in _COLOR_HINTS:
        return code, _COLOR_HINTS[code]
    row = load_registry().get(operation, {}).get(code)
    if row is not None:
        return code, row["hint"]
    # Self-attested refusal not (yet) in the registry: reuse the op's hint when one exists.
    hints = [entry["hint"] for entry in load_registry().get(operation, {}).values()]
    return code, (hints[0] if hints and len(set(hints)) == 1 else _GENERIC_HINT)


class PreWriteRefusal(ValueError):
    """Cubase refused a write before changing anything. Surfaces as a normal (non-retryable-as-is) tool error."""

    def __init__(self, operation: str, code: str, hint: str, request_id: int | None, reply: dict[str, Any]):
        self.operation, self.code, self.hint, self.request_id, self.reply = operation, code, hint, request_id, reply
        request = f" (request {request_id})" if request_id is not None else ""
        super().__init__(
            f"Nothing was written: Cubase refused {operation}{request} before changing anything ({code}). {hint}")


# Writes made so far in the current MCP tool call (None outside a tool call): a refusal is only reported as
# "nothing was written" when it is the first possibly-effective write of the call.
_TOOL_WRITES: ContextVar[list[str] | None] = ContextVar("cubase_mcp_tool_writes", default=None)


@contextmanager
def tool_call_scope() -> Iterator[list[str]]:
    writes: list[str] = []
    token = _TOOL_WRITES.set(writes)
    try:
        yield writes
    finally:
        _TOOL_WRITES.reset(token)


def current_tool_writes() -> list[str] | None:
    return _TOOL_WRITES.get()
