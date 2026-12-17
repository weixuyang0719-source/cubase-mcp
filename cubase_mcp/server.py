"""Agent-first MCP server for autonomous music production in Cubase 15.0.30."""

from __future__ import annotations

import argparse
import asyncio

import anyio
from collections.abc import Callable
from contextvars import ContextVar
from datetime import datetime
import json
import os
from math import isfinite
from pathlib import Path
import re
import threading
import time
from typing import Annotated, Any, Literal
import weakref

from anyio.from_thread import check_cancelled
from mcp.server import MCPServer
from mcp.server.mcpserver import Context
from mcp.server.mcpserver.exceptions import ToolError
from mcp.types import CallToolResult, Icon, TextContent, ToolAnnotations
from mcp.server.mcpserver.utilities.types import Image
from pydantic import BeforeValidator, Field, StrictBool, ValidationError

from .core.automation_edits import AutomationValueEdit
from .adapters.audio_event_ops import AudioEditAction
from .core import batch as _batch
from .core import batch_scope as _batch_scope
from .core import cooperation as _coop
from .core import resource_pressure as _pressure
from .core import script as _script
from .core import transaction as _txn
from .core.batch import BatchStep
from .core.expression_map import Selector as SoundSlotSelector, SlotTiming
from .adapters.automation_ops import ChannelAutoCurveShape, ChannelAutoKey
from .adapters.export_ops import ExportBitDepth, RenderInPlaceType
from .adapters.mixdown_status import PROJECT_ID_PATTERN, TOKEN_PATTERN
from .adapters.midi_event_channels import EditMidiEventChannelsResult, MidiEventChannelEdit
from .adapters.midi_transform import TransformKind
from .adapters.mix_coach import LoudnessProfileAlias, LoudnessTargetProfile
from .adapters.part_ops import CrossingNotePolicy, PartEditAction
from .adapters.tempo_ops import TempoAction, TempoCurveKind, TimeSigAction
from .adapters.transport_ops import DirectTransportAction, ExtendedTransportAction, MarkerType, StopObservationChanged
from .adapters.wav_verify_ops import TerminalSignal
from .core.aci_errors import enrich_error_message, kontakt_result, receipt as _receipt
from .core.mailbox import BridgeError, ModalDialogUp, NativeMailbox
from .core.media import LocalMedia, MediaKind
from .core.prewrite_refusals import PreWriteRefusal, tool_call_scope
from .core.midi_lanes import MidiLaneKind
from .core.music import Tick
from .core.music_theory import PatternKind, VelocityContour, normalize_pattern
from .core.request_journal import RequestJournal
from .core.repeat import Follow, Repeat
from .core.routing import RouteKind
from .core.track_create import TrackSpec
from .lean_schema import is_trivial_output_schema, lean_input_schema
from .facade import (
    AgentAutomationPointInput,
    AutomationPositionSpec,
    AutomationRepeat,
    AutomationSeconds,
    AgentControlEditInput,
    AgentControlInput,
    AgentLaneAddInput,
    AgentLaneEditInput,
    AgentMixerEditInput,
    AgentNoteEditInput,
    AgentNoteExpressionEditInput,
    AgentNoteExpressionPointInput,
    AgentNoteInput,
    AgentPluginParamInput,
    AgentStripParamInput,
    CubaseStudio,
    PositionSpec,
    ProjectPositionSpec,
    discover_default_mailbox,
)

# MIDI read tools are where agents probe with invented part values (Stage E r1: part='__none__'), so their
# `part` parameter says where valid values come from. Kept to the read tools to stay inside the schema budget.
PartRef = Annotated[
    str | None,
    Field(
        description=(
            "Part ID/name from arrangement_read or part_create; never invent one."
        )
    ),
]

_WINDOW_OPENING_TOOLS = {"audio_import", "plugin_load"}

# In-process UI layer maintenance tools: only in `--profile maintenance` (= full + these), so the full and
# core schemas keep their budgets. They are fallbacks for tests/maintenance, not the verified background path.
_MAINTENANCE_TOOLS = frozenset({"cubase_ui", "cubase_window_capture", "cubase_command"})

# Curated 48-tool RAG-MCP / Anthropic lean core workflow profile (~35% smaller schema for fast/small-context agents).
_CORE_PROFILE_TOOLS = frozenset({
    "cubase_status",
    "cubase_launch",
    "project_create",
    "project_overview",
    "arrangement_read",
    "project_history",
    "project_save",
    "project_switch",
    "undo_edit",
    "transport_read",
    "transport_control",
    "tempo_edit",
    "time_signature_edit",
    "markers_edit",
    "tracks_create",
    "track_rename",
    "track_organize",
    "tracks_group_to_folder",
    "tracks_delete",
    "part_create",
    "part_edit",
    "parts_glue",
    "parts_delete",
    "audio_event_edit",
    "audio_import",
    "audio_export_render",
    "wav_export_verify",
    "midi_read_notes",
    "midi_compose",
    "midi_add_notes",
    "midi_edit_notes",
    "midi_transform_notes",
    "midi_delete_events",
    "midi_add_controls",
    "mixer_read",
    "mixer_meters_read",
    "mixer_edit",
    "routing_read",
    "routing_set",
    "plugins_search",
    "plugins_read_slots",
    "plugin_load",
    "plugin_slot_control",
    "plugin_parameters_read",
    "plugin_parameters_set",
    "channel_strip_read",
    "automation_read",
    "automation_edit",
    "cubase_batch",
})

# Set while cubase_batch dispatches its steps: nested calls skip the per-server call gate the batch already holds.
_IN_BATCH: ContextVar[bool] = ContextVar("cubase_in_batch", default=False)
# Deploy 29: a nested (batch/script) call reports whether it wrote to Cubase, so a stopped script can say
# "nothing written" vs "unknown" for the call that failed. Holder list set by the batch dispatcher.
_NESTED_WRITES: ContextVar[list | None] = ContextVar("cubase_nested_writes", default=None)
NOTHING_WRITTEN_MARK = "[no Cubase write was made by this call]"

_ALWAYS_LOAD_TOOLS = frozenset({"cubase_status", "project_overview", "arrangement_read"})

_QUICKSTART_GUIDE_MD = """# Cubase 15.0.30 MCP Agent Quickstart

## 1. Golden Rules
- **Start with `project_overview`** (or `cubase_status` when unsure if Cubase is running or at the Hub; if Cubase is not running, call **`cubase_launch(wait_for_bridge=true)`**; if at the Hub with no open project, call **`project_create(name=..., template=..., bpm=...)`** to create & open a new project from a local seed or the idle Hub, or `project_switch(open_path=...)` to open an existing `.cpr`—never retry blindly while offline).
- **Coordinates**: as Cubase shows them, `bar.beat.16th.tick` (`'3.2.3.0'` = bar 3, beat 2, third 16th; 120 ticks per 16th by default, 480 per quarter). Also `'bar:beat'` (`'2:1'`), `'bar:beat:tick'` (`'2:1:240'`, tick from the beat), `'tick:960'`, or `'4.0s'` where a tool takes seconds; told apart by field count. Steps: grid values `'1/16'`, `'1/8T'`, `'1/8D'`.
- **Pitch**: Cubase/Yamaha convention — **Middle C (MIDI 60) = `'C3'`** (not C4).
- **Targets**: Pass exact IDs OR unique names for tracks, channels, parts, audio events, plugins, and routing destinations.
- **Token & Turn Efficiency**: Put calls whose arguments you already know into ONE `cubase_batch` (ordered steps, `${id.path}` refs to earlier results, `for_each` for one action over many targets/positions, `fields` to trim results, `always=true` for cleanup like transport stop; stops at the first failure and reports every step). E.g. load a plug-in and set its parameters, or play -> mixer_meters_read -> stop, in one call; use `midi_read_notes(limit=...)` when sampling large parts; use `midi_compose(track=..., create_track_if_missing=True)` to create track + part + notes in ONE call!
- **Receipts**: All native writes verify readback and settle receipts automatically. Follow any `[Recovery Hint]` on errors or `status='incomplete'`—never repeat an identical failing call.

## 2. Recommended High-Leverage Workflows
1. **One-Shot Multi-Track Composition**: Preview offline with `midi_compose(chords=['i7','VI','III','VII'], key='D minor', pattern='comp_syncopated', dry_run=true)`, then call `midi_compose(..., track='Synth Pad', create_track_if_missing=true)` to create track + MIDI Part + voice-led notes in a single call!
2. **Shape Mix & Effect Chain**: `plugins_search` -> `plugin_load` -> `plugin_parameters_read(query=...)` -> `plugin_parameters_set` -> reorder losslessly with `plugin_slot_control(action='move_to_empty'|'reorder')`.
3. **Automation**: `automation_edit(target='channel_lane', channel='Piano', parameter_key='volume', action='add_points', points=[{'position':'50.000s','db':-6}])`. Reuse a numeric project_seconds from automation_read directly as position. Bare strings without a unit remain musical. For individual values on existing points use `automation_edit(target='channel_volume', channel='Piano', action='edit_points', edits=[{'point_id':'a1','db':-5},{'point_id':'a2','db':-3}])` with IDs from automation_read. Pass revision or frame as expected_revision for a versioned edit.
4. **Closed-Loop Loudness & Mastering**: Play (`transport_control(action='play')`) -> `mixer_meters_read(target_profile='spotify'|'club'|'ebu_r128'|'tracking_headroom')` (sample twice within 500 ms for live witness) -> adjust faders/limiter -> stop -> `audio_export_render(action='mixdown_start'|'render_in_place')` -> `project_save(mode='headless_save'|'headless_save_copy')`.
"""

# Server instructions: what tool-search clients load up front (Claude Code: "what category of tasks your tools
# handle, when to search for them, key capabilities"). Conventions every tool shares live here and in the
# quickstart resource instead of in each tool. Clients that drop instructions still get them from the tools.
_SERVER_INSTRUCTIONS = (
    "Cubase 15 music production: create/open/save projects; tracks, MIDI parts and audio events; compose and edit "
    "MIDI notes/CC; tempo, time signature, markers, transport; MixConsole levels/pan/mute, plug-ins, routing, sends, "
    "channel strip, automation, loudness meters; mixdown/render export and WAV checks. Use these tools for any "
    "request about the user's Cubase song (歌曲/工程/轨道/混音/导出).\n"
    "Start: project_overview (cubase_status if unsure Cubase is running; cubase_launch starts it; project_create or "
    "project_switch opens a project).\n"
    "Positions, as Cubase shows them: bar.beat.16th.tick, 120 ticks per 16th by default (480 per quarter); e.g. "
    "'3.2.3.0' = bar 3, beat 2, third 16th (a beat is the signature's denominator note: an eighth in 6/8). Also "
    "accepted, told apart by field count: 'bar:beat' ('5:1'), 'bar:beat:tick' ('3:2:240' = 3.2.3.0, tick from the "
    "beat), 'tick:960', {'bar':3,'beat':2,'sixteenth':3,'tick':0}; seconds ('12.5s') only where a tool takes them. "
    "Lengths: '1 bar', '240 ticks', '1/8', '1/8T', '1/8D', or bars.beats.16ths.ticks. In 6/8, '0.1.0.0' = "
    "one eighth. Numeric duration, duration_beats, repeat.every and delta_beats always count quarter notes. "
    "Result rows carry at={bbt, tick, seconds}. Reuse bbt for the displayed location. For sub-tick precision "
    "use raw project ticks or seconds where accepted. See position_format for the display resolution. "
    "MIDI note pitch: C3 = sci:C4 = 60. Tracks, channels, parts, events, plug-ins and destinations "
    "take an exact ID or a unique name; omit part to use the selected MIDI part.\n"
    "One call per goal: midi_compose(track=..., create_track_if_missing=true) makes track, part and notes.\n"
    "Many of one action: give the tool a list or repeat, e.g. audio_event_edit(action='duplicate', event=E, "
    "repeat={'every': 1, 'count': 31}) or position=['2:1','3:1']; mixer_edit(edits=[...]) for all channels.\n"
    "Known calls in one go: cubase_batch(steps=[{'id': 'eq', 'tool': 'plugin_load', 'args': {...}}, "
    "{'tool': 'plugin_parameters_read', 'args': {'plugin_id': '${eq.plugin_id}'}}]).\n"
    "Calls that depend on results (pick, compute, loop): cubase_batch(code=\"ps = plugin_parameters_read("
    "plugin_id=P, query='Cutoff')['parameters']\\nreturn plugin_parameters_set(plugin_id=P, parameters="
    "[{'parameter_id': p['parameter_id'], 'normalized': 0.4} for p in ps])['status']\").\n"
    "Results are facts: act on their ids, status and warnings instead of re-reading; a 'hint' says how to do the rest "
    "in one call. Writes verify Cubase readback. Follow any [Recovery Hint]; never repeat a write whose outcome is "
    "'unknown'. "
    "Workflow map: resource cubase://guide/quickstart."
)


def _compact_json_schema(node: Any, *, in_properties: bool = False) -> Any:
    """Strip Pydantic's redundant auto-generated JSON Schema 'title' metadata (~12% fewer tool tokens) and
    '"default": null' (deploy 27: an optional field already says that by being absent from 'required'; non-null
    defaults are kept because they carry information)."""
    if isinstance(node, dict):
        out: dict[str, Any] = {}
        for k, v in node.items():
            if not in_properties and k == "title" and isinstance(v, str):
                continue
            if not in_properties and k == "default" and v is None:
                continue
            out[k] = _compact_json_schema(v, in_properties=(k == "properties" and not in_properties))
        return out
    if isinstance(node, list):
        return [_compact_json_schema(item, in_properties=False) for item in node]
    return node


class CubaseAgentServer(MCPServer):
    def __init__(
        self,
        *args,
        background_only: bool = False,
        profile: Literal["full", "core", "maintenance"] = "full",
        **kwargs,
    ):
        self.profile = profile
        super().__init__(*args, **kwargs)
        self.background_only = background_only
        # Optional harness hook: called as guard(tool, args) for every cubase_batch step, before the batch runs (steps
        # without refs) and again with resolved args right before the step is dispatched. Raise to refuse; return a
        # dict to replace the arguments. A harness that checks direct calls registers the same check here.
        self.batch_step_guard: Callable[[str, dict[str, Any]], dict[str, Any] | None] | None = None
        # Deploy 29: told about every successful nested call (a harness keeps its own books for project/file tools).
        self.batch_step_after: Callable[[str, dict[str, Any], Any], None] | None = None
        self._call_gates: weakref.WeakKeyDictionary = weakref.WeakKeyDictionary()
        self._repeat_run: list[tuple[tuple, dict[str, Any]]] = []  # deploy 28: same-shape write calls in a row

    def _call_gate(self) -> asyncio.Lock:
        """One top-level tool call at a time per server (per event loop). Tools already serialise on _TOOL_LOCK; the
        gate also keeps another call from landing between the steps of a cubase_batch."""
        loop = asyncio.get_running_loop()
        gate = self._call_gates.get(loop)
        if gate is None:
            gate = self._call_gates[loop] = asyncio.Lock()
        return gate

    def batch_validate(self, name: str, args: dict[str, Any], partial: bool) -> tuple[str, dict[str, Any]]:
        """cubase_batch step check: same names, aliases, gates and argument rules as a direct call (raises ValueError)."""
        if name in _AUDIO_EVENT_ALIASES and "action" not in args:
            name, args = "audio_event_edit", {**args, "action": _AUDIO_EVENT_ALIASES[name]}
        if name in _TOOL_NAME_HINTS:
            raise ValueError(f"Unknown tool: {name}. Use {_TOOL_NAME_HINTS[name]}.")
        if name in _batch.NOT_BATCHABLE:
            raise ValueError(f"'{name}' is not batchable (Cubase launch / UI fallback tools need their own call); call it on its own.")
        tool = self._tool_manager.get_tool(name)
        if tool is None or self._is_hidden(name):
            raise ValueError(f"Unknown or unavailable tool '{name}' in this profile.")
        args = _apply_arg_aliases(name, args)
        props = tool.parameters.get("properties", {})
        unknown = set(args) - set(props)
        if unknown:
            raise ValueError(f"Unknown arguments: {', '.join(sorted(unknown))}. Valid parameters for '{name}': "
                             f"{', '.join(sorted(props)) or '(none)'}.")
        if not partial:
            try:
                checked = tool.fn_metadata.validate_arguments(args)
                if name in ("automation_read", "automation_edit"):
                    _facade._automation_lane_key(checked["target"], checked["parameter_key"], checked["send_number"])
            except ValidationError as exc:
                raise ValueError("; ".join(
                    f"{'.'.join(str(p) for p in err['loc'])}: {err['msg']}" for err in exc.errors()[:6]
                )) from None
        return name, args

    def add_tool(
        self,
        fn: Callable[..., Any],
        name: str | None = None,
        title: str | None = None,
        description: str | None = None,
        annotations: ToolAnnotations | None = None,
        icons: list[Icon] | None = None,
        meta: dict[str, Any] | None = None,
        structured_output: bool | None = None,
    ) -> None:
        if self.profile == "core" and (name or fn.__name__) not in _CORE_PROFILE_TOOLS:
            return
        if self.profile != "maintenance" and (name or fn.__name__) in _MAINTENANCE_TOOLS:
            return
        super().add_tool(
            fn, name=name, title=title, description=description, annotations=annotations,
            icons=icons, meta=meta, structured_output=structured_output,
        )

    def _is_hidden(self, name: str) -> bool:
        if self.profile == "core" and name not in _CORE_PROFILE_TOOLS:
            return True
        if self.profile != "maintenance" and name in _MAINTENANCE_TOOLS:
            return True
        if not self.background_only:
            return False
        if name in _WINDOW_OPENING_TOOLS:
            return True
        return False

    async def list_tools(self):
        out = []
        for tool in await super().list_tools():
            if self._is_hidden(tool.name):
                continue
            compact_in = lean_input_schema(_compact_json_schema({**tool.input_schema, "additionalProperties": False}))
            updates: dict[str, Any] = {"input_schema": compact_in}
            if getattr(tool, "output_schema", None) is not None:
                compact_out = _compact_json_schema(tool.output_schema)
                # An open-object outputSchema tells no client anything; results still carry structuredContent.
                updates["output_schema"] = None if is_trivial_output_schema(compact_out) else compact_out
            if tool.name in _ALWAYS_LOAD_TOOLS:
                # Tool-search clients (Claude Code) defer MCP tools; the orientation tools every session starts
                # with load up front. Other clients ignore this vendor-prefixed _meta key.
                updates["meta"] = {**(tool.meta or {}), "anthropic/alwaysLoad": True}
            out.append(tool.model_copy(update=updates))
        return out

    async def call_tool(self, name, arguments, context=None):
        if name in _AUDIO_EVENT_ALIASES and isinstance(arguments, dict) and "action" not in arguments:
            # Blind r26: the model asked for 'audio_event_duplicate' (a capability flag) three times; the intent is
            # clear, so route it to the real tool instead of refusing.
            return await self.call_tool("audio_event_edit", {**arguments, "action": _AUDIO_EVENT_ALIASES[name]}, context)
        if name in _TOOL_NAME_HINTS:
            raise ToolError(f"Unknown tool: {name}. Use {_TOOL_NAME_HINTS[name]}.")
        if self._is_hidden(name):
            if self.profile == "core" and name not in _CORE_PROFILE_TOOLS:
                raise ToolError(
                    f"Tool '{name}' is outside the lean '--profile core' toolset. Restart with '--profile full' to access all tools."
                )
            raise ToolError(
                f"Tool '{name}' may open a Cubase window and is disabled in --background-only mode."
            )
        if isinstance(arguments, dict):
            arguments = _apply_arg_aliases(name, arguments)
        # Same advertised schema, just for the tool being dispatched. Rebuilding
        # the entire catalogue on every step stalled even in-flight status reads.
        tool = self._tool_manager.get_tool(name)
        if tool is not None:
            props = _dispatch_properties(tool)
            if isinstance(arguments, dict):
                arguments = _normalize_positions(arguments, props)
            unknown = (arguments or {}).keys() - props.keys()
            if unknown:
                valid_str = ", ".join(sorted(props.keys())) or "(none)"
                raise ToolError(
                    enrich_error_message(
                        f"Unknown arguments: {', '.join(sorted(unknown))}. Valid parameters for '{name}': {valid_str}."
                    )
                )
        try:
            if _IN_BATCH.get() or (name == "audio_export_render" and type(arguments) is dict
                                   and arguments.get("action") == "mixdown_status"):
                return await super().call_tool(name, arguments, context)
            async with self._call_gate():
                result = await super().call_tool(name, arguments, context)
        except ToolError as exc:
            # The SDK wraps ToolError once. Preserve isError and a typed reason across
            # the SDK boundary, including nested calls. Never parse a window title.
            busy = exc if isinstance(exc, _ModalBusy) else exc.__cause__
            if not isinstance(busy, (_ModalBusy, _UnsettledWrite)):
                raise
            return CallToolResult(is_error=True, structured_content=busy.detail,
                                  content=[TextContent(type="text", text=str(busy))])
        return self._with_repeat_hint(name, arguments or {}, result)

    def _with_repeat_hint(self, name: str, arguments: dict[str, Any], result: Any) -> Any:
        """Blind r36c: 30 single audio_event_edit calls, cubase_batch used twice. When the model makes the 3rd call in a
        row of the same write tool with the same argument names (and action), the result gets one line saying how to do
        the rest in one call. Read-only tools, errors and calls inside a batch are not counted."""
        tool = self._tool_manager.get_tool(name)
        annotations = getattr(tool, "annotations", None)
        # The SDK's ToolAnnotations field is read_only_hint (readOnlyHint is only its JSON alias).
        read_only = bool(getattr(annotations, "read_only_hint", None) or getattr(annotations, "readOnlyHint", None))
        if tool is None or read_only or getattr(result, "is_error", False) or self._is_hidden("cubase_batch"):
            return result  # reads and failed calls in between do not break a run of the same write
        if name in _batch.NOT_BATCHABLE or _batch.failure_of(getattr(result, "structured_content", None)):
            self._repeat_run = []
            return result
        shape = (name, tuple(sorted(arguments)), arguments.get("action") if isinstance(arguments.get("action"), str) else None)
        run = getattr(self, "_repeat_run", [])
        run = run + [(shape, arguments)] if run and run[-1][0] == shape else [(shape, arguments)]
        self._repeat_run = run[-12:]
        n = len(run)
        if n != _REPEAT_HINT_AT and (n < _REPEAT_HINT_AT or (n - _REPEAT_HINT_AT) % 10):
            return result
        varying = [k for k in shape[1] if len({json.dumps(a.get(k), sort_keys=True, default=str) for _, a in run[-3:]}) > 1]
        each = ", ".join(f"'{k}': [...]" for k in varying[:3]) or "'<argument>': [...]"
        own = _REPEAT_FORMS.get((name, shape[2])) or _REPEAT_FORMS.get((name, None))
        hint = (f"This is call {n} in a row of {name}" + (f"(action='{shape[2]}')" if shape[2] else "") + ". One call can do "
                "the rest: " + (f"{own}; or " if own else "") + "cubase_batch(steps=[{tool, args}, ...]) - one step with "
                f"for_each={{{each}}} runs it once per value; or cubase_batch(code=...) with a loop when each call "
                "depends on a result.")
        sc = getattr(result, "structured_content", None)
        if not isinstance(sc, dict):
            return result
        try:
            from mcp.types import TextContent
            content = list(getattr(result, "content", None) or []) + [TextContent(type="text", text=f"hint: {hint}")]
            return result.model_copy(update={"structured_content": {**sc, "hint": hint}, "content": content})
        except Exception:  # noqa: BLE001 - a hint must never break a result
            return result


_AUDIO_EVENT_ALIASES = {"audio_event_duplicate": "duplicate", "audio_event_split": "split", "audio_event_move": "move",
                         "audio_event_fades": "set_fades", "audio_event_properties": "set_properties",
                         "audio_crossfade": "crossfade"}
_TOOL_NAME_HINTS = {"audio_event_delete": "audio_events_delete(events=[...])"}
_REPEAT_HINT_AT = 3
# Tool-own ways to do many in one call (the repeat hint names them before cubase_batch).
_REPEAT_FORMS = {
    ("audio_event_edit", "duplicate"): "position=[...] or repeat={every, count}",
    ("part_duplicate", None): "start=[...] or repeat={every, count}",
    ("midi_add_notes", None): "all notes in one notes=[...], or repeat={every, count}",
    ("automation_edit", "edit_point"): "for different values on one lane use action='edit_points', edits=[{point_id, db|linear_gain|normalized|option}, ...]",
    ("automation_edit", "add_points"): "all points in one points=[...], or offset + repeat/follow",
    ("mixer_edit", None): "edits=[...] with every channel",
    ("plugin_parameters_set", None): "parameters=[...] with every parameter",
    ("tracks_create", None): "tracks=[...]",
}


_NON_RETRIABLE_NEEDLES = (
    "effective_priority_mismatch",
    "complete_selected_root_midi_or_folder_midi_subtree",
    "unsupported_operation",
    "does not advertise",
    "does not support",
    "overwrite_refused",
    "unnamed_project_refused",
    "native_application_singleton_type_mismatch",
    "has no audio mixer channel",
    "source_track_has_no_renderable_audio_events",
    "previous_render_in_place_receipt_must_be_retained_or_undone",
    "channel_automation_unqualified_mixer_owner",
)


_TOOL_LOCK = threading.RLock()


from . import __version__
from . import facade as _facade  # noqa: E402


_STUDIOS: list = []  # fallback for ID resolution and history when a tool is not a bound method


def _fallback_studio():
    return _STUDIOS[-1] if _STUDIOS else None


class _UnsettledWrite(ToolError):
    """Preserve the bridge's own outcome instead of presenting an unsafe generic retry hint."""

    def __init__(self, error, earlier=()):
        detail = {"status": "incomplete", "outcome": getattr(error, "outcome", None) or "unknown",
                  "automatic_retry_allowed": False, "retryable": False}
        if getattr(error, "request_id", None) is not None:
            detail["request_id"] = str(error.request_id)
        if getattr(error, "pending_batch", None):
            detail["pending_batch"] = error.pending_batch
        side_effect = getattr(error, "detail", None) if type(error).__name__ == "ProbeSideEffect" else None
        if isinstance(side_effect, dict) and side_effect:
            # param_display.ProbeSideEffect: the raw native evidence (restore_failures with original/current values,
            # setter_called, instance difference) stays machine-readable next to the message.
            detail["display_probe"] = side_effect
            if side_effect.get("restore_failures"):
                detail.update(written=True, restored=False)
        # A direct plugin request is logged on publication, before the adapter can
        # report a pre-setter refusal. Keep the actual write log intact for retry guards.
        rid = detail.get("request_id")
        if (earlier and not side_effect and isinstance(error, BridgeError) and error.outcome == "not_submitted"
                and not error.pending_batch and rid and rid.isascii() and rid.isdecimal() and int(rid) > 0
                and earlier[-1] in (f"set_plugin_parameters (request {rid})", f"set_plugin_parameter (request {rid})")
                and earlier[-1] not in earlier[:-1]):
            earlier = earlier[:-1]
            detail["request_outcome"] = "not_submitted"
            if not earlier:
                detail.update(written=False, result_unknown=False)
        if earlier:
            detail["earlier_writes"] = list(earlier)
            if detail["outcome"] == "not_submitted":
                detail.update(outcome="unknown", request_outcome="not_submitted")
        risk = _receipt(detail)
        detail.update(risk.flags(), error=f"{error} {risk.advice()}")
        self.detail = detail
        super().__init__(detail["error"])


class _ModalBusy(ToolError):
    """Keep a refused native request separate from earlier work in a composite tool."""

    def __init__(self, exc: ModalDialogUp, writes: list):
        if turn := _coop.current():
            turn.modal_handoff()
        message = str(exc)
        if writes:
            _coop.unresolved()
            message += f" {len(writes)} earlier write request(s) may have taken effect. Read back before resuming."
        else:
            message += " " + NOTHING_WRITTEN_MARK
        self.detail = {"status": "incomplete" if writes else "busy", "busy": True,
                       "reason": "modal_dialog_open", "request_id": str(exc.request_id),
                       "request_outcome": exc.outcome, "dialogs": exc.names, "error": message,
                       "deferred_by_user_activity": not writes, "earlier_writes": list(writes),
                       "result_unknown": bool(writes)}
        super().__init__(message)


def _history_label(fn) -> str:
    """Name of the one Cubase History entry a transaction leaves (bridge build 35+)."""
    return f"MCP {getattr(fn, '__name__', 'edit')}"[:200]


def _recording_now(since_ns: int = 0) -> bool:
    """True when this call already saw Cubase recording: a transport read made inside the call, or a native write reply
    that carries `recording` (bridge build 37+). Never an extra exchange (pass 3 decision). Writes are never refused
    for recording (owner decision); the result only says so."""
    from .core.mailbox import TRANSPORT_SEEN
    return bool(since_ns) and TRANSPORT_SEEN["ns"] >= since_ns and TRANSPORT_SEEN["recording"] is True


# Blind regress (d2): argument names models used for an existing parameter of the same tool. Applied only when the
# real parameter is not given too; a value map turns the model's word into the parameter's value.
_ARG_ALIASES: dict[str, dict[str, tuple[str, dict[str, str] | None]]] = {
    "audio_import": {"sound_id": ("media_id", None), "file_path": ("source_path", None), "path": ("source_path", None)},
    # blind d6 (C5): media_search returns sound_id; media_preview takes the same id
    "media_preview": {"sound_id": ("media_id", None)},
    # blind d5 (52.1): duplicate with repeat + start='9:2:240' meant the first copy's position
    "audio_event_edit": {"start": ("position", None), "positions": ("position", None)},
    "plugin_slot_control": {"kind": ("section", {"instrument": "Instrument", "instruments": "Instrument",
                                                 "effect": "Inserts", "insert": "Inserts", "inserts": "Inserts",
                                                 "strip": "Strips", "strips": "Strips"})},
}


_POSITION_ARGS = frozenset({"position", "positions", "start", "end", "left", "right", "play_from", "at", "to", "from_"})
_POS_KEYS = frozenset({"bar", "beat", "sixteenth", "tick"})


def _schema_accepts(schema: Any, kind: str) -> bool:
    """Does a (compacted) JSON schema accept a value of JSON type `kind` (also through anyOf/oneOf)?"""
    if not isinstance(schema, dict):
        return False
    t = schema.get("type")
    if t == kind or (isinstance(t, list) and kind in t):
        return True
    return any(_schema_accepts(x, kind) for key in ("anyOf", "oneOf") for x in schema.get(key) or [])


def _array_items(schema: Any) -> list[dict]:
    if not isinstance(schema, dict):
        return []
    out = [schema["items"]] if schema.get("type") == "array" and isinstance(schema.get("items"), dict) else []
    for key in ("anyOf", "oneOf"):
        for x in schema.get(key) or []:
            out += _array_items(x)
    return out


def _int_like(v: Any) -> int | None:
    if isinstance(v, bool):
        return None
    if isinstance(v, int):
        return v
    if isinstance(v, float) and v.is_integer():
        return int(v)
    if isinstance(v, str) and v.strip().isdigit():
        return int(v.strip())
    return None


def _bbt(v: Any) -> Any:
    """{bar, beat, tick} -> 'bar:beat:tick'; {bar, beat, sixteenth, tick} -> Cubase's 'bar.beat.16th.tick' (ints,
    integral floats or digit strings); anything else unchanged."""
    if not isinstance(v, dict) or "bar" not in v or not set(v) <= _POS_KEYS:
        return v
    bar, beat, tick = _int_like(v.get("bar")), _int_like(v.get("beat", 1)), _int_like(v.get("tick", 0))
    if bar is None or beat is None or tick is None:
        return v
    if "sixteenth" in v:
        s = _int_like(v.get("sixteenth"))
        return v if s is None else f"{bar}.{beat}.{s}.{tick}"
    return f"{bar}:{beat}:{tick}"


def _normalize_positions(args: dict[str, Any], props: dict[str, Any]) -> dict[str, Any]:
    """Blind d5 (52.1): a position given as {bar, beat, tick}, or a list of them, where the tool takes 'bar:beat:tick'
    strings (e.g. audio_event_edit position=[{...}, {...}]) is read as those strings instead of failing validation."""
    out = None
    for key, value in args.items():
        schema = props.get(key)
        if key not in _POSITION_ARGS or schema is None:
            continue
        new = value
        if isinstance(value, dict) and _schema_accepts(schema, "string"):
            new = _bbt(value)
        elif isinstance(value, list) and any(isinstance(x, dict) for x in value):
            if any(_schema_accepts(it, "string") for it in _array_items(schema)):
                new = [_bbt(x) for x in value]
        if new is not value:
            out = dict(args) if out is None else out
            out[key] = new
    return args if out is None else out


def _apply_arg_aliases(name: str, args: dict[str, Any]) -> dict[str, Any]:
    aliases = _ARG_ALIASES.get(name)
    if not aliases or not any(k in args for k in aliases):
        return args
    out = dict(args)
    for alias, (real, values) in aliases.items():
        if alias not in out:
            continue
        value = out.pop(alias)
        if real in out:
            continue  # the real parameter wins; the alias is dropped
        if values is not None:
            value = values.get(str(value).strip().casefold())
            if value is None:
                continue  # a word we do not map: dropped, the tool's own default applies
        out[real] = value
    return out


def _dispatch_properties(tool):
    return lean_input_schema(_compact_json_schema({
        **tool.parameters, "additionalProperties": False})).get("properties", {})


def _call_with_fresh_project_retry(fn, writes: list, *args, _check_reply=None, **kwargs):
    """Deploy 33: tools reuse the remembered active project (no status + activation census per call). When Cubase
    refuses an op because that project is no longer the active one, and this call has written nothing yet, re-run the
    call once after a fresh census."""
    from .core import host as _host

    def invoke():
        answer = fn(*args, **kwargs)
        return _check_reply(answer) if _check_reply else answer

    token = _host.CACHED_PROJECT_USED.set(False)
    try:
        try:
            out = invoke()
        except (BridgeError, ValueError) as exc:
            if isinstance(exc, BridgeError) and (exc.outcome != "not_submitted" or exc.pending_batch):
                raise
            if (turn := _coop.current()) and turn.write and (
                    turn.refresh or turn.refreshes or turn.unknown or getattr(exc, "outcome", None) == "unknown"
                    or (turn.project_id and _host.stale_project_error(str(exc)))):
                if getattr(exc, "outcome", None) == "unknown":
                    turn.unknown = True
                raise
            if _host.CACHED_PROJECT_USED.get() and not writes and _host.stale_project_error(str(exc)):
                _host.forget_active_project()
                _batch_scope.note_failure()  # this call's cached reads came from the project that is no longer active
                return invoke()
            code = _stale_snapshot_code(exc)
            if code is None or writes or getattr(exc, "no_rerun", False):
                # no_rerun: the caller named an explicit object that is gone or replaced (a stale plugin_id / channel
                # ID); the same arguments would only be refused again, and a write tool is not sent twice for it.
                raise
            # DeepSeek d4: Cubase refused only because what this call read went stale (nothing written). The call
            # reads everything again on a re-run: once, with the batch cache dropped; never surfaced as a model error.
            _batch_scope.note_failure()
            return _note_stale_retry(invoke(), code)
        if isinstance(out, dict) and _receipt(out).no_retry:
            return out
        if (turn := _coop.current()) and turn.write and (
                turn.refresh or turn.refreshes or turn.unknown or (isinstance(out, dict) and (
                    out.get("result_unknown") or out.get("outcome") == "unknown" or
                    (turn.project_id and _host.stale_project_error(str(out.get("error") or "")))))):
            return out
        if (isinstance(out, dict) and out.get("status") in ("incomplete", "refused") and not writes
                and _host.CACHED_PROJECT_USED.get() and _host.stale_project_error(str(out.get("error") or ""))):
            _host.forget_active_project()
            _batch_scope.note_failure()
            return invoke()
        if isinstance(out, dict) and out.get("status") in ("incomplete", "refused") and not writes \
                and not out.get("result_unknown") and not out.get("retried_after"):
            code = _stale_snapshot_code(out.get("error"))
            if code is not None:
                _batch_scope.note_failure()
                return _note_stale_retry(invoke(), code)
        return out
    finally:
        _host.CACHED_PROJECT_USED.reset(token)


# DeepSeek d4 sweep: native refusals (prewrite_refusals.json) that only mean "the snapshot/token this call read is no
# longer current" - a fresh re-run of the same call is the fix. Pending-receipt gates are not here (a re-run does
# not settle a receipt); neither are refusals about the request itself.
STALE_SNAPSHOT_REFUSALS = frozenset({
    "fresh_formal_track_and_name_snapshot_required", "track_or_history_changed_before_rename",
    "stale_or_unqualified_audio_duplicate_source", "stale_or_unqualified_audio_split_source",
    "stale_session_track_id", "stale_ordinary_insert_None_session",
    "invalid_or_stale_scoped_SetFx_request", "invalid_or_stale_scoped_insert_request",
    "invalid_or_stale_scoped_Insert_power_request", "invalid_or_stale_scoped_Strip_power_request",
    "insert_plugin_or_expected_bypass_changed_no_setter",
    "mixer_volume_expected_raw_or_display_changed", "mixer_field_session_changed", "mixer_volume_session_changed",
    "track_color_event_identity_changed", "time_signature_or_history_changed_during_read",
    "tempo_owner_payload_or_history_changed_before_staging", "transport_local_owner_or_state_changed",
    "transport_active_project_changed_during_inspect", "routing_assignment_precommit_changed_no_setter",
    "routing_assignment_session_changed_no_setter",
    "routing_assignment_CAS_tree_or_recoverable_current_option_changed_no_setter",
    "preview_context_changed_no_Remove", "parent_time_mapping_changed_repreview_no_factory",
    "preview_token_or_owner_conflict_repreview_required_zero_factory",
    "current_PID_root_plan_required_or_expired_repreview_no_Remove", "plugin_point_pending_ownership_changed",
})


def _stale_snapshot_code(value) -> str | None:
    code = getattr(value, "code", None)
    if isinstance(code, str) and code in STALE_SNAPSHOT_REFUSALS:
        return code
    text = str(value or "")
    return next((c for c in STALE_SNAPSHOT_REFUSALS if c in text), None)


def _note_stale_retry(out, code: str):
    if isinstance(out, dict):
        out = {**out, "retried_after_stale_refusal": code}
    return out


def _translate_ids(fn, value, notes: list):
    """Pass 4 (blind g6): every argument of every tool that is a plugin id or a mixer channel id handed out before
    Cubase re-issued the channel IDs (EQ re-sync, activation cycle, slot move) is translated to the current id here,
    once, for every consumer (sidechain, routing, automation, batch steps...)."""
    if isinstance(value, str):
        studio = getattr(fn, "__self__", None) or _fallback_studio()
        if _facade._PLUGIN_ID_RE.fullmatch(value) and (value in _facade._PLUGIN_ID_ALIAS or (
                _facade._proven_remap(_facade._PLUGIN_ID_RE.fullmatch(value)["ch"]))) and studio is not None:
            new, _ = studio._refresh_plugin_id_outside(value)
            if new and new != value:
                notes.append({"from": value, "to": new, "kind": "plugin_id"})
                return new
            return value
        head, sep, tail = value.partition("/")
        proven = _facade._proven_remap(head)  # only a natively proven re-issue; a name-only entry is dropped
        if proven:
            new = proven + sep + tail
            notes.append({"from": value, "to": new, "kind": "channel_id"})
            return new
        return value
    if isinstance(value, list):
        return [_translate_ids(fn, v, notes) for v in value]
    if isinstance(value, tuple):
        return tuple(_translate_ids(fn, v, notes) for v in value)
    if isinstance(value, dict):
        return {k: _translate_ids(fn, v, notes) for k, v in value.items()}
    if hasattr(value, "model_dump") and hasattr(value, "model_copy"):
        fields = {k: getattr(value, k) for k in getattr(type(value), "model_fields", {})}
        moved = {k: _translate_ids(fn, v, notes) for k, v in fields.items()}
        changed = {k: v for k, v in moved.items() if v is not fields[k]}
        return value.model_copy(update=changed) if changed else value
    return value


from .core.tick_inputs import POSITION_FORMAT as _POSITION_FORMAT  # noqa: E402
_POSITION_READS = frozenset({"transport_read", "arrangement_read", "audio_event_read", "automation_read", "midi_read_notes",
                             "midi_read_controls", "midi_read_lanes"})


def _refresh_display_resolution(fn) -> None:
    """d54.1: Cubase's MIDI Display Resolution for the 4-field positions (one exchange at most every 2 minutes)."""
    studio = getattr(fn, "__self__", None)
    mailbox = getattr(studio, "mailbox", None)
    if mailbox is None:
        return
    try:
        from .core import display_resolution
        from .core.host import active_project
        with mailbox.session() as session:
            display_resolution.refresh(session, active_project(session))
    except ModalDialogUp:
        raise
    except Exception:  # noqa: BLE001 - a display preference never blocks the read itself
        return


# d54.1 A2: per-call timing only on request (env CUBASE_MCP_TIMING=1): a compact block, never in normal results.
_TIMING_ON_REQUEST = os.environ.get("CUBASE_MCP_TIMING") == "1"


def _compact_timing(started_ns: int, rows: list[dict]) -> dict[str, Any]:
    timing = _batch_scope.Timing()
    for row in rows:
        timing.add(row)
    return {**timing.summary(), "wall_ms": round((time.time_ns() - started_ns) / 1e6, 1)}


def _run(fn, *args, **kwargs):
    id_notes: list[dict] = []
    # A mixdown and its untouched remainder bind to the captured IDs. A channel reissued
    # under the same name during an activation cycle may belong to a different project.
    exact_export = getattr(fn, "__name__", "") == "audio_export_render" and (
        args[0] if args else kwargs.get("action")) == "mixdown_start"
    if not exact_export and (_facade._CHANNEL_ID_REMAP or _facade._PLUGIN_ID_ALIAS):
        try:
            args = tuple(_translate_ids(fn, a, id_notes) for a in args)
            kwargs = {k: _translate_ids(fn, v, id_notes) for k, v in kwargs.items()}
        except ModalDialogUp as exc:
            raise _ModalBusy(exc, []) from exc
        except Exception:  # noqa: BLE001 - translation is a convenience; the tool still answers for the ids given
            id_notes = []
    # Sync tools run on worker threads, so a client's parallel calls would interleave between a tool's mailbox
    # sessions (blind r26). One tool at a time: each tool's before/after reads see only its own writes.
    holder = _NESTED_WRITES.get()
    started_ns = time.time_ns()
    clock = time.monotonic_ns()
    owns_scope = _txn.current() is None  # outermost: this call's History entries are folded at its end (build 42)
    try:
        with (_batch_scope.timing_capture(_TIMING_ON_REQUEST and holder is None) as timing,
              _TOOL_LOCK, tool_call_scope() as writes, _batch_scope.tool_call(),
              _txn.deferral(label=_history_label(fn), on_error="rollback") as tscope):
            if holder is not None:
                holder.append(writes)  # the same list object: it fills as the call writes
            _facade._CHANNEL_RESOLUTIONS.clear()
            _facade._NAME_RESOLUTIONS.clear()
            if getattr(fn, "__name__", "") in _POSITION_READS:
                _refresh_display_resolution(fn)
            out = _call_with_fresh_project_retry(fn, writes, *args, **kwargs)
            unsettled = isinstance(out, dict) and _receipt(out).hold
            if unsettled or (isinstance(out, dict) and out.get("busy") and out.get("reason") == "modal_dialog_open"):
                _txn.handoff()
            if owns_scope and not unsettled and len(tscope.entries) >= 2:
                fold_owner = getattr(fn, "__self__", None) or _fallback_studio()
                fold = fold_owner.fold_scope_history(tscope)
                if fold is not None and isinstance(out, dict):
                    out = {**out, "history_fold": fold}
                    # The lane writer counts its own commits. Only a confirmed native
                    # fold knows how many history steps remain for this public call.
                    if (getattr(fn, "__name__", "") == "automation_edit"
                            and (args[1] if len(args) > 1 else kwargs.get("action")) == "edit_points"
                            and fold.get("ok") is True and fold.get("folded") is True
                            and type(fold.get("undo_steps")) is int and "undo_steps" in out):
                        out.update(pre_fold_undo_steps=out["undo_steps"], undo_steps=fold["undo_steps"])
            if getattr(fn, "__name__", "") in _POSITION_READS and isinstance(out, dict):
                # d52b: once per result, what the positions in it mean (d54.1: the display resolution as read)
                from .core.tick_inputs import position_format
                out = {**out, "position_format": position_format()}
            if getattr(fn, "__name__", "") in _batch_scope.PROJECT_TOOLS:
                from .core.host import forget_active_project
                forget_active_project()
            if _facade._CHANNEL_RESOLUTIONS and isinstance(out, dict):
                # Blind r34: a re-issued mixer channel ID was resolved to the channel it named.
                out = {**out, "channel_id_resolved": list(_facade._CHANNEL_RESOLUTIONS)}
            if _facade._NAME_RESOLUTIONS and isinstance(out, dict):
                # Blind r36c: a track's former name was resolved to the same (renamed) track.
                out = {**out, "name_resolved": list(_facade._NAME_RESOLUTIONS)}
    except PreWriteRefusal as exc:
        if locals().get("writes"):
            raise _UnsettledWrite(exc, writes) from exc
        raise ToolError(str(exc)) from exc
    except ModalDialogUp as exc:
        # A modal classification never identifies the operator who opened it.
        # Do not send input, dismiss, inspect again, or resubmit the refused command.
        raise _ModalBusy(exc, writes) from exc
    except (BridgeError, ValueError, RuntimeError, FileNotFoundError) as exc:
        earlier = locals().get("writes") or []
        if earlier or (isinstance(exc, BridgeError) and (exc.outcome != "not_submitted" or exc.pending_batch)):
            raise _UnsettledWrite(exc, earlier) from exc
        if isinstance(exc, StopObservationChanged) and (turn := _coop.current()) and turn.takeover and not turn.unknown:
            # Only the read-only check ran. Do not mark an unsent edit unknown
            # or clear an already submitted write when reporting the handover.
            handover = turn.hand_back(getattr(fn, "__name__", "edit"), turn.takeover)
            if exc.request_id is not None:
                handover["guard_request_id"] = str(exc.request_id)
            return handover
        raise ToolError(enrich_error_message(str(exc))) from exc
    except ToolError:
        raise
    except Exception as exc:  # noqa: BLE001 - blind g4-b31: never let the client see a bare "Error executing tool X"
        written = len(writes) if isinstance(locals().get("writes"), list) else 0
        if written:
            raise _UnsettledWrite(exc, writes) from exc
        tail = NOTHING_WRITTEN_MARK
        raise ToolError(f"{getattr(fn, '__name__', 'tool')} failed inside the MCP server ({type(exc).__name__}: "
                        f"{exc or 'no message'}). {tail}") from exc
    if id_notes and isinstance(out, dict):
        out = {**out, "ids_translated": id_notes}
    if timing is not None and isinstance(out, dict):
        out = {**out, "timing": {**timing.summary(), "wall_ms": round((time.monotonic_ns() - clock) / 1e6, 1)}}
    if holder is None and writes and isinstance(out, dict) and _recording_now(started_ns):
        out = {**out, "recording_in_progress": True}  # owner: never blocked, only noted
    if isinstance(out, dict):
        risk = _receipt(out)
        patch = risk.flags()
        if out.get("status") == "incomplete" and isinstance(out.get("error"), str):
            raw_err = out["error"]
            if any(needle in raw_err.casefold() for needle in _NON_RETRIABLE_NEEDLES):
                patch["retryable"] = False
            if not risk.no_retry:
                enriched = enrich_error_message(raw_err)
                if enriched != raw_err:
                    patch["error"] = enriched
        if patch:
            out = {**out, **patch}
    return out


def create_server(
    studio: CubaseStudio,
    *,
    background_only: bool = False,
    profile: Literal["full", "core", "maintenance"] = "full",
) -> MCPServer:
    _STUDIOS.append(studio)
    server = CubaseAgentServer(
        "Cubase MCP",
        version=__version__,
        background_only=background_only,
        profile=profile,
        instructions=_SERVER_INSTRUCTIONS,
    )

    ro = ToolAnnotations(readOnlyHint=True, openWorldHint=False)
    wr = ToolAnnotations(destructiveHint=False, idempotentHint=False, openWorldHint=False)
    wr_idem = ToolAnnotations(destructiveHint=False, idempotentHint=True, openWorldHint=False)
    destr = ToolAnnotations(destructiveHint=True, idempotentHint=False, openWorldHint=False)

    # ======================================================================
    # DOMAIN A: Studio Status, Project Overview, Arrangement & Persistence
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def cubase_status() -> dict[str, Any]:
        """Check Cubase bridge connection, PID, loaded build ID, capabilities, and whether a project is active. Safe to call even at the Cubase Hub."""
        return _run(studio.status)

    @server.tool(annotations=wr_idem, structured_output=True)
    def cubase_launch(
        project_path: str | None = None,
        wait_for_bridge: bool = True,
        timeout_seconds: Annotated[float, Field(ge=5.0, le=300.0)] = 120.0,
        executable_path: str | None = None,
    ) -> dict[str, Any]:
        """Launch Cubase 15 if not already running (idempotent; never spawns a duplicate instance), wait until the bridge responds, report Safe Mode / startup blockers, and optionally open a .cpr project."""
        return _run(
            studio.launch_cubase,
            project_path=project_path,
            wait_for_bridge=wait_for_bridge,
            timeout_seconds=timeout_seconds,
            executable_path=executable_path,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def project_create(
        name: str | None = None,
        directory: str | None = None,
        path: str | None = None,
        template: str | None = None,
        template_path: str | None = None,
        bpm: Annotated[float, Field(ge=6.0, le=60000.0, allow_inf_nan=False)] | None = None,
        tracks: list[TrackSpec] | None = None,
        save_after_setup: bool = True,
        list_templates: bool = False,
        detail: bool = False,
    ) -> dict[str, Any]:
        """Create by name + directory or .cpr path. Blank by default (local empty project or Create Empty Project in idle Hub). Optional bpm, tracks, template or template_path. list_templates=true lists templates. detail=true for native tempo data."""
        result = _run(
            studio.project_create,
            path=path,
            name=name,
            directory=directory,
            template=template,
            template_path=template_path,
            bpm=bpm,
            tracks=tracks,
            save_after_setup=save_after_setup,
            list_templates=list_templates,
            allow_hub=not background_only,
            checkpoint=check_cancelled,
        )
        from .adapters.project_templates import create_receipt
        return create_receipt(result, detail=detail)

    @server.tool(annotations=ro, structured_output=True)
    def project_overview(
        identity_only: bool = False,
        include_mixer: bool = True,
        include_inserts: bool = True,
    ) -> dict[str, Any]:
        """Get a one-shot studio snapshot: project ID/name/path, tempo map, meter, PPQ, transport (bar:beat + sec), tracks joined with mixer channels & inserts, MIDI parts, audio items, and selection."""
        return _run(
            studio.project_overview,
            identity_only=identity_only,
            include_mixer=include_mixer,
            include_inserts=include_inserts,
        )

    @server.tool(annotations=ro, structured_output=True)
    def arrangement_read(
        tracks: list[str] | None = None,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1)] = 32,
    ) -> dict[str, Any]:
        """List clips with bar.beat.16th.tick, ticks and seconds. Audio events include their own muted flag (null if unknown). Filter by track IDs or names."""
        return _run(studio.arrangement_read, tracks, offset, limit)

    @server.tool(annotations=ro, structured_output=True)
    def project_history(
        request_id: Annotated[str, Field(pattern=r"^[1-9][0-9]{0,19}$")] | None = None,
    ) -> dict[str, Any]:
        """Check native Cubase undo/redo availability, or pass a decimal request_id to inspect the durable journaled outcome of a prior MIDI write without contacting Cubase."""
        return _run(studio.project_history, request_id)

    @server.tool(annotations=wr, structured_output=True)
    def project_save(
        name: str | None = None,
        mode: Literal["save", "save_copy", "preserve_auto_save", "headless_save", "headless_save_copy"] = "save_copy",
        target_path: str | None = None,
        project_id: str | None = None,
        after_utc: datetime | None = None,
    ) -> dict[str, Any]:
        """In place: mode='save' (alias headless_save). New copy: name='Mix.cpr' (default save_copy), or headless_save_copy + target_path. preserve_auto_save keeps a backup."""
        return _run(
            studio.project_save,
            mode,
            name,
            target_path=target_path,
            project_id=project_id,
            after_utc=after_utc,
            allow_foreground_ui=not background_only,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr_idem, structured_output=True)
    def project_switch(
        target_root: str | None = None,
        open_path: str | None = None,
    ) -> dict[str, Any]:
        """Switch to an already-open project (target_root from cubase_status.open_projects) OR open and activate a .cpr file directly without the activation prompt (open_path)."""
        return _run(studio.project_switch, target_root, open_path=open_path, checkpoint=check_cancelled)

    # ======================================================================
    # DOMAIN B: Transport & Markers
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def transport_read(include_markers: bool = False) -> dict[str, Any]:
        """Read current playback state (playing, recording), playhead ('bar.beat.16th.tick', seconds), active BPM, and optionally enabled marker slots."""
        return _run(studio.transport_read, include_markers=include_markers)

    @server.tool(annotations=wr_idem, structured_output=True)
    def transport_control(
        action: ExtendedTransportAction | DirectTransportAction,
        marker_slot: Annotated[int, Field(ge=1, le=9)] | None = None,
        position: ProjectPositionSpec | None = None,
        left: ProjectPositionSpec | None = None,
        right: ProjectPositionSpec | None = None,
        seconds: float | None = None,
        left_seconds: float | None = None,
        right_seconds: float | None = None,
    ) -> dict[str, Any]:
        """Control playback, cursor, and locators. set_position takes musical position ('5:1', preferred) or seconds; set_locators takes left/right ('5:1','9:1') or left_seconds/right_seconds (also while playing)."""
        return _run(
            studio.transport_control,
            action,
            marker_slot=marker_slot,
            position=position,
            left=left,
            right=right,
            seconds=seconds,
            left_seconds=left_seconds,
            right_seconds=right_seconds,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def tempo_edit(
        action: TempoAction,
        bpm: Annotated[float, Field(ge=6.0, le=60000.0)] | None = None,
        position: ProjectPositionSpec | None = None,
        curve_type: TempoCurveKind | None = None,
    ) -> dict[str, Any]:
        """Edit fixed tempo (set_tempo/set_fixed_tempo) or add/edit/delete tempo-track nodes (add_node/edit_node/delete_node) with musical position (preferred) or seconds and curve_type ('jump'|'ramp')."""
        return _run(
            studio.tempo_edit,
            action,
            bpm=bpm,
            position=position,
            curve_type=curve_type,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def time_signature_edit(
        action: TimeSigAction,
        bar: Annotated[int, Field(ge=1)],
        numerator: Annotated[int, Field(ge=1, le=64)] | None = None,
        denominator: Literal[1, 2, 4, 8, 16, 32, 64, 128] | None = None,
    ) -> dict[str, Any]:
        """Add, edit, or delete a time-signature event at 1-based musical bar number (e.g. bar=5, numerator=3, denominator=4). Bar 1 only supports action='edit'."""
        return _run(
            studio.time_signature_edit,
            action,
            bar,
            numerator=numerator,
            denominator=denominator,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def markers_edit(
        action: Literal["read", "create", "edit", "delete"],
        track: str | None = None,
        marker: str | int | None = None,
        marker_type: MarkerType | None = None,
        start: ProjectPositionSpec | None = None,
        end: ProjectPositionSpec | None = None,
        description: str | None = None,
    ) -> dict[str, Any]:
        """Read, create, edit, or delete Position or Cycle markers on native Marker Tracks (musical positions preferred, sent as ticks; or seconds; UTF-8 description, and auto-selects sole Marker Track). A cycle marker needs start and end."""
        return _run(
            studio.markers_edit,
            action,
            track=track,
            marker=marker,
            marker_type=marker_type,
            start=start,
            end=end,
            description=description,
            checkpoint=check_cancelled,
        )

    # ======================================================================
    # DOMAIN C: Tracks, Parts & Audio Timeline
    # ======================================================================

    @server.tool(annotations=wr, structured_output=True)
    def tracks_create(
        tracks: Annotated[list[TrackSpec], Field(min_length=1)],
        project_id: str | None = None,
    ) -> dict[str, Any]:
        """Create named tracks. Synths need kind='instrument'. Returns track IDs and undoable batch request_id."""
        return _run(studio.tracks_create, tracks, project_id=project_id, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def track_rename(
        track: str,
        new_name: str,
        occurrence_index: Annotated[int, Field(ge=0)] | None = None,
    ) -> dict[str, Any]:
        """Rename a track by its current name or exact project track ID. Use occurrence_index (0-based) when names repeat."""
        return _run(studio.track_rename, track, new_name, occurrence_index=occurrence_index, checkpoint=check_cancelled)

    @server.tool(annotations=wr_idem, structured_output=True)
    def project_select(
        tracks: list[str] | None = None,
        parts: list[str] | None = None,
    ) -> dict[str, Any]:
        """Select mixed Project tracks (including Group/FX) or MIDI Parts by ID or unique name. Returns requested and actual selections."""
        return _run(studio.project_select, tracks=tracks, parts=parts, checkpoint=check_cancelled)

    @server.tool(annotations=destr, structured_output=True)
    def tracks_delete(
        tracks: Annotated[list[str], Field(min_length=1)],
        content_policy: Literal["refuse_contents", "include_contents", "include_folder_contents"] = "refuse_contents",
    ) -> dict[str, Any]:
        """Delete tracks of any kind, nested too (Group/FX/VCA, Marker/Chord/Tempo...). Default refuses tracks holding parts, events, plugins, automation or child tracks; include_contents deletes them; folders with tracks need include_folder_contents."""
        return _run(studio.tracks_delete, tracks, content_policy=content_policy, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def tracks_group_to_folder(
        tracks: Annotated[list[str], Field(min_length=1)],
    ) -> dict[str, Any]:
        """Move one or more root tracks (MIDI, Instrument, Audio, or Folder) into a newly created Folder track."""
        return _run(studio.tracks_group_to_folder, tracks, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def track_organize(
        action: Literal[
            "read_channel_configuration", "set_channel_configuration",
            "read_palette", "read_color", "set_color", "move_to_folder", "reorder",
            "show_used_automation", "expand_automation", "collapse_automation",
            "expand_folder", "collapse_folder",
        ],
        track: str | None = None,
        tracks: list[str] | None = None,
        palette_index: Annotated[int, Field(ge=0, le=511)] | None = None,
        target_folder: str | None = None,
        before_track: str | None = None,
        scope: Literal["selection", "tracks", "all"] | None = None,
        channel_configuration: Literal["mono", "stereo"] | None = None,
    ) -> dict[str, Any]:
        """set_color(track,palette_index) incl. FX and folders. read_color(track or tracks) reads assigned indices. Move (no target_folder for root), reorder. Automation/folder display and Audio/Group/FX channel_configuration use track, tracks, selection (default) or all. Uses native control or visible lower MixConsole icon."""
        return _run(
            studio.track_organize,
            action,
            channel_configuration=channel_configuration,
            track=track,
            tracks=tracks,
            palette_index=palette_index,
            target_folder=target_folder,
            before_track=before_track,
            scope=scope,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def part_create(
        name: str,
        start: ProjectPositionSpec,
        end: ProjectPositionSpec,
        track: str | None = None,
        allow_overlap: bool = True,
    ) -> dict[str, Any]:
        """Create an empty MIDI Part on a MIDI or Instrument track (by ID, unique name, or current selection). Example: name='Chorus Chords', start='5:1', end='9:1'."""
        return _run(
            studio.part_create,
            name,
            start,
            end,
            track=track,
            allow_overlap=allow_overlap,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def part_edit(
        action: PartEditAction,
        position: ProjectPositionSpec,
        part: str | None = None,
        crossing_note_policy: CrossingNotePolicy | None = None,
    ) -> dict[str, Any]:
        """Edit an existing MIDI Part's timeline geometry: move, resize_left, resize_right, slip, stretch_left, stretch_right, or split (cut at position; optional crossing_note_policy='split'|'keep_left'). Omit part to use selected MIDI part.
        position is absolute: resize_right = new END (start and notes stay); resize_left = new start; move = new start."""
        return _run(
            studio.part_edit,
            part,
            action,
            position,
            crossing_note_policy=crossing_note_policy,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def parts_batch_move(
        parts: Annotated[list[str], Field(min_length=1)],
        mode: Literal["move", "slip"] = "move",
        delta_beats: float | None = None,
        delta_seconds: float | None = None,
    ) -> dict[str, Any]:
        """Move or slip MIDI Parts together (any count, one transaction) by delta_beats (+later, -earlier) or delta_seconds."""
        return _run(
            studio.parts_batch_move,
            parts,
            mode=mode,
            delta_beats=delta_beats,
            delta_seconds=delta_seconds,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def part_duplicate(
        start: PositionSpec | list[PositionSpec] | None = None,
        source_part: str | None = None,
        target_track: str | None = None,
        name: str | None = None,
        include_controls: bool = True,
        allow_overlap: bool = True,
        repeat: Repeat | None = None,
    ) -> dict[str, Any]:
        """Duplicate a MIDI Part (notes, optional CCs) to start ('5:1'; a list or repeat makes many copies), optionally on target_track."""
        return _run(
            studio.part_duplicate,
            source_part,
            start,
            target_track=target_track,
            name=name,
            include_controls=include_controls,
            allow_overlap=allow_overlap,
            repeat=repeat,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def parts_glue(
        parts: Annotated[list[str], Field(min_length=2, max_length=512)],
    ) -> dict[str, Any]:
        """Glue same-track MIDI Parts into one merged Part (64 per Cubase step; more are glued in chunks)."""
        return _run(studio.parts_glue, parts, checkpoint=check_cancelled)

    @server.tool(annotations=destr, structured_output=True)
    def parts_delete(
        parts: Annotated[list[str], Field(min_length=1)],
        include_contents: bool = False,
    ) -> dict[str, Any]:
        """Delete one or more MIDI Parts by ID or unique name. Non-empty parts require include_contents=true to prevent accidental deletion."""
        return _run(studio.parts_delete, parts, include_contents=include_contents, checkpoint=check_cancelled)

    @server.tool(annotations=ro, structured_output=True)
    def audio_event_read(event: str) -> dict[str, Any]:
        """Inspect an Audio event's exact timeline geometry (musical start/end + seconds), source WAV path, sample rate, clip gain/mute properties & linear fades. Pass event ID or unique name."""
        return _run(studio.audio_event_read, event)

    @server.tool(annotations=wr, structured_output=True)
    def audio_event_edit(
        event: str | list[str],
        action: Literal[
            "move",
            "trim_left",
            "trim_right",
            "set_properties",
            "set_fades",
            "duplicate",
            "split",
            "crossfade",
        ],
        position: ProjectPositionSpec | list[ProjectPositionSpec] | None = None,
        right_event: str | None = None,
        gain_db: float | None = None,
        muted: bool | None = None,
        fade_in_seconds: Annotated[float, Field(ge=0.0, le=1_000_000.0)] | None = None,
        fade_out_seconds: Annotated[float, Field(ge=0.0, le=1_000_000.0)] | None = None,
        repeat: Repeat | None = None,
    ) -> dict[str, Any]:
        """Audio event: move/trim_left: new start, trim_right: new end (lists pair up), set_properties/set_fades (event list ok; gain_db -60..+24, muted; fades s, 0 clears), split (position list ok), crossfade (right_event). duplicate: a copy per position; repeat = a series from each position (else after the event); an event list copies as a group."""
        return _run(
            studio.audio_event_edit,
            event,
            action,
            position=position,
            right_event=right_event,
            gain_db=gain_db,
            muted=muted,
            fade_in_seconds=fade_in_seconds,
            fade_out_seconds=fade_out_seconds,
            repeat=repeat,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=destr, structured_output=True)
    def audio_events_delete(events: list[str]) -> dict[str, Any]:
        """Delete explicit audio events by ID or unique name. Use arrangement_read to identify the events."""
        return _run(studio.audio_events_delete, events, checkpoint=check_cancelled)

    # ======================================================================
    # DOMAIN D: Piano Roll — MIDI Notes, CC & Controller Lanes
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def midi_read_notes(
        part: PartRef = None,
        scope: Literal["part", "editor_selection"] = "part",
        start: PositionSpec | None = None,
        end: PositionSpec | None = None,
        include_mute: bool = False,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1, le=500)] | None = None,
    ) -> dict[str, Any]:
        """Read notes in a MIDI Part (or Key Editor selection). Returns ID, pitch, note_name (C3=60), velocity, channel, position ('bar.beat.16th.tick'), duration_beats, project ticks. Filter by start/end; paginate with offset/limit."""
        return _run(
            studio.midi_read_notes,
            part,
            scope=scope,
            start=start,
            end=end,
            include_mute=include_mute,
            offset=offset,
            limit=limit,
        )

    @server.tool(annotations=wr, structured_output=True, meta={"cubase/settlesBeforeCancellation": True})
    def midi_add_notes(
        notes: Annotated[list[AgentNoteInput], Field(min_length=1)],
        part: str | None = None,
        track: str | None = None,
        default_channel: Annotated[int, Field(ge=1, le=16)] = 1,
        default_velocity: Annotated[int, Field(ge=1, le=127)] = 100,
        repeat: Repeat | None = None,
        receipt: Literal["full", "ids", "summary"] = "full",
    ) -> dict[str, Any]:
        """Add to a part (ID/name/selected) or track= (find/create part). C3 = sci:C4 = 60. Example {'pitch':'sci:D4','start':'2:1','duration':'1/8'}. Numeric duration and repeat.every count quarters. repeat includes group 1. receipt=ids/summary keeps counts, optional IDs and anomalies."""
        result = _run(
            studio.midi_add_notes,
            notes,
            part=part,
            track=track,
            default_channel=default_channel,
            default_velocity=default_velocity,
            repeat=repeat,
            checkpoint=check_cancelled,
        )
        return _batch.midi_receipt(result, receipt)

    @server.tool(annotations=wr, structured_output=True, meta={"cubase/settlesBeforeCancellation": True})
    def midi_compose(
        chords: Annotated[list[str], Field(min_length=1, max_length=64)],
        part: str | None = None,
        track: str | None = None,
        part_name: str | None = None,
        create_track_if_missing: bool = False,
        color_index: Annotated[int, Field(ge=0, le=511)] | None = None,
        start: PositionSpec = "1:1",
        key: str = "C major",
        pattern: Annotated[PatternKind, BeforeValidator(normalize_pattern)] = "block",
        beats_per_chord: Annotated[float, Field(gt=0.0, le=32.0)] = 4.0,
        octave: Annotated[int, Field(ge=0, le=7)] = 3,
        velocity: Annotated[int, Field(ge=1, le=127)] | list[Annotated[int, Field(ge=1, le=127)]] = 92,
        velocity_contour: VelocityContour = "accent_downbeat",
        gate: Annotated[float, Field(gt=0.05, le=1.5)] = 0.92,
        swing: Annotated[float, Field(ge=0.0, le=0.5)] = 0.0,
        humanize_velocity: Annotated[int, Field(ge=0, le=32)] = 6,
        humanize_timing_beats: Annotated[float, Field(ge=0.0, le=0.25)] = 0.0,
        voice_lead: bool = True,
        channel: Annotated[int, Field(ge=1, le=16)] = 1,
        seed: int = 42,
        dry_run: bool = False,
    ) -> dict[str, Any]:
        """Compose voice-led chords ('Cmaj7','Dm7:2','NC:2' or Roman 'I','vi','ii7','V7'), piano ballad, melody motif, arps, basslines, or GM drums (incl. trap/pop_rock). Pass track + create_track_if_missing=true (+ optional color_index) to create track, color, part and notes in one call."""
        return _run(
            studio.midi_compose,
            chords,
            part=part,
            track=track,
            part_name=part_name,
            create_track_if_missing=create_track_if_missing,
            color_index=color_index,
            start=start,
            key=key,
            pattern=pattern,
            beats_per_chord=beats_per_chord,
            octave=octave,
            velocity=velocity,
            velocity_contour=velocity_contour,
            gate=gate,
            swing=swing,
            humanize_velocity=humanize_velocity,
            humanize_timing_beats=humanize_timing_beats,
            voice_lead=voice_lead,
            channel=channel,
            seed=seed,
            dry_run=dry_run,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def midi_edit_notes(
        edits: Annotated[list[AgentNoteEditInput], Field(min_length=1)],
        part: str | None = None,
    ) -> dict[str, Any]:
        """Edit notes by ID. Pitch (C3 = sci:C4 = 60), velocity, start, duration ('1/8T', '1 bar', '240 ticks' or quarter count), duration_beats/duration_ticks/end or muted."""
        return _run(studio.midi_edit_notes, edits, part=part, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def midi_transform_notes(
        action: TransformKind,
        part: str | None = None,
        event_ids: list[str] | None = None,
        start: PositionSpec | None = None,
        end: PositionSpec | None = None,
        grid_division: str = "1/16",
        strength: Annotated[float, Field(ge=0.0, le=1.0)] = 1.0,
        swing: Annotated[float, Field(ge=0.0, le=1.0)] = 0.0,
        quantize_ends: bool = False,
        semitones: Annotated[int, Field(ge=-127, le=127)] = 0,
        scale: str | None = None,
        factor: float = 1.0,
        offset: int = 0,
        start_velocity: Annotated[int, Field(ge=1, le=127)] | None = None,
        end_velocity: Annotated[int, Field(ge=1, le=127)] | None = None,
        timing_ticks: Annotated[int, Field(ge=0, le=480)] = 12,
        velocity_range: Annotated[int, Field(ge=0, le=64)] = 8,
        seed: int = 42,
        gap_ticks: Annotated[int, Field(ge=0)] = 1,
        duration_beats: Annotated[float, Field(gt=0)] | None = None,
    ) -> dict[str, Any]:
        """Piano Roll transforms: quantize (grid_division='1/4'..'1/64' or triplets '1/8T'/'1/16T', strength, swing), transpose (semitones + optional scale snap like 'C major' / 'A minor' / 'D dorian'), velocity_scale, velocity_ramp, humanize, legato (chord-aware), fixed_length, or scale_length."""
        return _run(
            studio.midi_transform_notes,
            action,
            part=part,
            event_ids=event_ids,
            start=start,
            end=end,
            grid_division=grid_division,
            strength=strength,
            swing=swing,
            quantize_ends=quantize_ends,
            semitones=semitones,
            scale=scale,
            factor=factor,
            offset=offset,
            start_velocity=start_velocity,
            end_velocity=end_velocity,
            timing_ticks=timing_ticks,
            velocity_range=velocity_range,
            seed=seed,
            gap_ticks=gap_ticks,
            duration_beats=duration_beats,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def note_expression_read(
        part: PartRef = None,
        channel: str | None = None,
        include_catalog: bool = False,
        bus_index: Annotated[int, Field(ge=0, le=63)] = 0,
        midi_channel: Annotated[int, Field(ge=1, le=16)] = 1,
    ) -> dict[str, Any]:
        """Read per-note Note Expression streams/points in a MIDI Part (with musical positions) and/or query VST3 Note Expression types supported by an Instrument channel (set include_catalog=true and channel)."""
        return _run(
            studio.note_expression_read,
            part=part,
            channel=channel,
            include_catalog=include_catalog,
            bus_index=bus_index,
            midi_channel=midi_channel,
        )

    @server.tool(annotations=wr, structured_output=True)
    def note_expression_edit(
        action: Literal["initialize", "add_parameter", "add_points", "delete_points", "edit_points"],
        part: str | None = None,
        note_id: str | None = None,
        parameter_id: Annotated[int, Field(ge=0)] | None = None,
        points: list[AgentNoteExpressionPointInput] | None = None,
        delete_point_ids: list[str] | None = None,
        edits: list[AgentNoteExpressionEditInput] | None = None,
    ) -> dict[str, Any]:
        """Initialize, add/delete, or edit per-note VST3 Note Expression points at musical positions."""
        return _run(
            studio.note_expression_edit,
            action,
            part=part,
            note_id=note_id,
            parameter_id=parameter_id,
            points=points,
            delete_point_ids=delete_point_ids,
            edits=edits,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=destr, structured_output=True)
    def midi_delete_events(
        event_ids: Annotated[list[str], Field(min_length=1)],
        part: str | None = None,
    ) -> dict[str, Any]:
        """Delete existing MIDI events (notes, CC, pitch bend, program, pressure, SysEx) by exact event IDs from midi_read_*. Auto-batched up to 128 events per transaction."""
        return _run(studio.midi_delete_events, event_ids, part=part, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def midi_set_event_channels(
        edits: Annotated[list[MidiEventChannelEdit], Field(min_length=1)],
        part: str | None = None,
    ) -> EditMidiEventChannelsResult:
        """Change the stored MIDI channel (1–16) of existing Notes or CC points in an unshared part. Use their IDs and current channels from a MIDI read. Omit part to use the selected part. Returns retain_request_id per native Undo batch. Requires the native event channel capability."""
        return _run(studio.midi_set_event_channels, edits, part=part, checkpoint=check_cancelled)

    @server.tool(annotations=ro, structured_output=True)
    def midi_read_controls(
        part: PartRef = None,
        controller: Annotated[int, Field(ge=0, le=127)] | None = None,
        scope: Literal["part", "editor_selection"] = "part",
    ) -> dict[str, Any]:
        """Read MIDI Control Change (CC) points with IDs, controller number/name, value, channel, curve shape, musical position, and project_tick."""
        return _run(studio.midi_read_controls, part, controller=controller, scope=scope)

    @server.tool(annotations=wr, structured_output=True)
    def midi_add_controls(
        controls: Annotated[list[AgentControlInput], Field(min_length=1)],
        part: str | None = None,
        default_channel: Annotated[int, Field(ge=1, le=16)] = 1,
        receipt: Literal["full", "ids", "summary"] = "full",
    ) -> dict[str, Any]:
        """Add MIDI Control Change points at musical positions (e.g. {'controller': 1, 'value': 80, 'position': '2:1'}). Omit part to use selected MIDI part. receipt=ids/summary keeps counts, optional IDs and anomalies."""
        result = _run(
            studio.midi_add_controls,
            controls,
            part=part,
            default_channel=default_channel,
            checkpoint=check_cancelled,
        )
        return _batch.midi_receipt(result, receipt)

    @server.tool(annotations=wr, structured_output=True)
    def midi_edit_controls(
        edits: Annotated[list[AgentControlEditInput], Field(min_length=1)],
        part: str | None = None,
    ) -> dict[str, Any]:
        """Edit existing MIDI CC points by ID: change value (0..127), move to a new musical position, and/or change curve shape ('linear', 'hold', 'bezier')."""
        return _run(studio.midi_edit_controls, edits, part=part, checkpoint=check_cancelled)

    @server.tool(annotations=ro, structured_output=True)
    def midi_read_lanes(
        part: PartRef = None,
        kind: MidiLaneKind | None = None,
        scope: Literal["part", "editor_selection"] = "part",
    ) -> dict[str, Any]:
        """Read non-CC MIDI lanes (pitch_bend, program_change, channel_pressure, poly_pressure, sysex) with decoded values and musical positions."""
        return _run(studio.midi_read_lanes, part, kind=kind, scope=scope)

    @server.tool(annotations=wr, structured_output=True, meta={"cubase/settlesBeforeCancellation": True})
    def midi_add_lane_points(
        points: Annotated[list[AgentLaneAddInput], Field(min_length=1)],
        part: str | None = None,
        default_channel: Annotated[int, Field(ge=1, le=16)] = 1,
        receipt: Literal["full", "ids", "summary"] = "full",
    ) -> dict[str, Any]:
        """Add Pitch Bend, Program Change, Channel Pressure, or Poly Pressure points at musical positions in an unshared MIDI Part. receipt=ids/summary keeps counts, optional IDs and anomalies."""
        result = _run(
            studio.midi_add_lane_points,
            points,
            part=part,
            default_channel=default_channel,
            checkpoint=check_cancelled,
        )
        return _batch.midi_receipt(result, receipt)

    @server.tool(annotations=wr, structured_output=True)
    def midi_edit_lane_points(
        edits: Annotated[list[AgentLaneEditInput], Field(min_length=1)],
        part: str | None = None,
    ) -> dict[str, Any]:
        """Edit existing Pitch Bend, Program Change, Pressure, or SysEx events: update value/sysex_hex, move position, change channel/poly key, or set curve shape."""
        return _run(studio.midi_edit_lane_points, edits, part=part, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def track_preset(
        action: Literal["search", "load", "inspect", "job"] = "search",
        preset: str | list[str] | None = None,
        roots: list[str] | None = None, query: str = "", preview: StrictBool = False,
        offset: int = 0, limit: int = 20, track_ids: list[str] | None = None,
        channel_ids: list[str] | None = None, job_id: str | None = None,
        timeout: float = 15.,
    ) -> dict[str, Any]:
        """Cubase .trackpreset. Search Multi and extra roots offline by query, preview=true for saved tracks, inserts and routing. Load preset by unique name, full path or ordered list (repeat for separate instances). Uses active MediaBay, creates new tracks, no overlay. Check per-instance new IDs and issues before retrying. Inspect one preset with its track_ids and channel_ids. Job reads a pending MediaBay command by job_id."""
        if background_only and action == "load":
            raise ToolError("Loading through MediaBay requires a foreground-capable profile.")
        return _run(studio.track_preset, action, preset=preset, roots=roots, query=query, preview=preview,
                    offset=offset, limit=limit, track_ids=track_ids, channel_ids=channel_ids, job_id=job_id,
                    timeout=timeout, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def expression_map(
        action: Literal["read", "preview", "edit", "setup_state", "open_setup"] = "read",
        file_path: str | None = None,
        slots: SoundSlotSelector | list[SoundSlotSelector] | None = None,
        edits: list[SlotTiming] | None = None,
        output_path: str | None = None,
        in_place: StrictBool = False,
        source_sha256: str | None = None,
        track_delay_ms: float | None = None,
        note_shift_ms: float | None = None,
    ) -> dict[str, Any]:
        """Cubase 15 .expressionmap Sound Slots. read slots by name, 1-based index or slot_id. preview/edit edits=[{slot:['Long',2],attack_compensation_ms:80,separation_ms:12}], '*' for all. Absolute note advance and earlier switch lead respectively. For total target_advance_ms supply track_delay_ms and note_shift_ms (negative=early). Edit writes a new file and reads it back, in_place makes a backup. No MIDI moves or live assignment. setup_state/open_setup only inspect/open the setup window."""
        if background_only and action == "open_setup":
            raise ToolError("Opening the Expression Map Setup window requires a foreground-capable profile. "
                            "File actions and setup_state are available in background-only mode.")
        return _run(studio.expression_map, action, file_path=file_path, slots=slots, edits=edits,
                    output_path=output_path, in_place=in_place, source_sha256=source_sha256,
                    track_delay_ms=track_delay_ms, note_shift_ms=note_shift_ms, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def midi_file_io(
        action: Literal["export_part", "import_into_part"],
        file_path: str,
        part: str | None = None,
        position: PositionSpec | None = None,
        source_track: Annotated[int, Field(ge=0)] = 0,
    ) -> dict[str, Any]:
        """Export one MIDI Part to a new Type 0 480-PPQN .mid file, with events timed from project zero. Import adds the supplied position to each file tick and requires all resulting events to fit the target Part. To place an exported Part at a later start, use the destination Part start minus the source Part start as position (in project ticks). Export refuses overwrite."""
        return _run(
            studio.midi_file_io,
            action,
            file_path,
            part=part,
            position=position,
            source_track=source_track,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def smf_file_exchange(
        action: Literal["inspect", "split", "bundle"],
        source_path: str | None = None,
        target_dir: str | None = None,
        conductor_path: str | None = None,
        part_paths: list[str] | None = None,
        dest_path: str | None = None,
    ) -> dict[str, Any]:
        """Offline multi-track Standard MIDI File tool (works even when Cubase is offline): inspect any Type 0/1 PPQ .mid, split a Type 1 SMF (with explicit meta-only conductor) into single-track Type 0 files + manifest.json, or bundle a Type 0 conductor + Type 0 parts into a lossless Type 1 SMF with exact LCM PPQ."""
        return _run(
            studio.smf_file_exchange,
            action,
            source_path=source_path,
            target_dir=target_dir,
            conductor_path=conductor_path,
            part_paths=part_paths,
            dest_path=dest_path,
        )

    # ======================================================================
    # DOMAIN E: Mixer, Routing, Sends, Plugins, Channel Strip & Automation
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def mixer_read(channel: str | None = None, fields: list[str] | None = None) -> dict[str, Any]:
        """All channels or one by channel/track ID or name. fields=[pan,mute,solo] keeps id/name. pan=pan_normalized (0 left, .5 center, 1 right). Default all controls."""
        if fields is not None:
            return _run(studio.mixer_read, channel, fields=fields)
        return _run(studio.mixer_read, channel)

    @server.tool(annotations=ro, structured_output=True)
    def mixer_meters_read(
        scope: Literal["both", "channels", "master_loudness", "range_loudness"] = "both",
        channel: str | None = None,
        offset: Annotated[int, Field(ge=0, le=65535)] = 0,
        limit: Annotated[int, Field(ge=1, le=64)] = 32,
        target_profile: LoudnessTargetProfile | LoudnessProfileAlias | None = None,
        samples: Annotated[int, Field(ge=1, le=3)] = 1,
        sample_interval_ms: Annotated[int, Field(ge=50, le=1000)] = 250,
        compact: bool = False,
        play_from: ProjectPositionSpec | None = None,
        play_seconds: Annotated[float, Field(gt=0, le=3600)] | None = None,
    ) -> dict[str, Any]:
        """Channel Peak/Clip meters and/or Main LUFS (M/S/I), LRA, True Peak. target_profile = trim diagnosis (spotify -14 LUFS, apple_music -16, club -9, ebu_r128 -23, ...). Now: samples=1..3. Audition: play_from+play_seconds (0.5..600 s). scope='range_loudness'+play_from+play_seconds: exact LUFS + true peak (offline)."""
        return _run(
            studio.mixer_meters_read,
            scope,
            channel=channel,
            offset=offset,
            limit=limit,
            target_profile=target_profile,
            samples=samples,
            sample_interval_ms=sample_interval_ms,
            compact=compact,
            play_from=play_from,
            play_seconds=play_seconds,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def mixer_edit(
        edits: Annotated[list[AgentMixerEditInput], Field(min_length=1)] | None = None,
        action: Literal["unsolo_all", "unmute_all"] | None = None,
        temporary: bool = False,
        restore_token: str | None = None,
        preview: bool = False,
    ) -> dict[str, Any]:
        """Edit channels, optional native unsolo_all/unmute_all. temporary for mute/solo/pan/volume_db returns restore_token. Pass it alone to restore still-owned fields once, or with preview to inspect."""
        if temporary or restore_token is not None or preview:
            return _run(studio.mixer_edit, edits, action=action, temporary=temporary, restore_token=restore_token,
                        preview=preview, checkpoint=check_cancelled)
        if action is None:
            return _run(studio.mixer_edit, edits, checkpoint=check_cancelled)
        return _run(studio.mixer_edit, edits, action=action, checkpoint=check_cancelled)

    @server.tool(annotations=wr_idem, structured_output=True)
    def routing_read(
        target: str,
        route: Literal["input", "output", "send", "midi_track"],
        send_number: Annotated[int, Field(ge=1, le=8)] | None = None,
        prepare_choices: bool = True,
    ) -> dict[str, Any]:
        """Read input, output or send (1..8), including send gain and switch. Refresh the source's native menu in place by default. False reads the existing cache. Use midi_track for MIDI I/O."""
        return _run(
            studio.routing_read,
            target,
            route,
            send_number=send_number,
            prepare_choices=prepare_choices,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def routing_set(
        channel: str,
        route: RouteKind,
        destination: str,
        send_number: Annotated[int, Field(ge=1, le=8)] | None = None,
    ) -> dict[str, Any]:
        """Refresh this source's menu in place and route by name or current choice_id. Use cubase_batch to route several channels to a new Group or FX."""
        return _run(
            studio.routing_set,
            channel,
            route,
            destination,
            send_number=send_number,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr_idem, structured_output=True)
    def mixer_send_edit(
        channel: str,
        send_number: Annotated[int, Field(ge=1, le=8)],
        enabled: bool | None = None,
        level_db: float | None = None,
        pre_fader: bool | None = None,
        pan: Annotated[float, Field(ge=0.0, le=1.0)] | None = None,
    ) -> dict[str, Any]:
        """Enable/disable a mixer send (1..8), set gain in dB, toggle pre_fader (true=pre, false=post) or set send pan (0..1)."""
        return _run(
            studio.mixer_send_edit,
            channel,
            send_number,
            enabled=enabled,
            level_db=level_db,
            pre_fader=pre_fader,
            pan=pan,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def plugins_search(
        kind: Literal["effect", "instrument"] = "effect",
        query: str = "",
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1, le=200)] = 32,
    ) -> dict[str, Any]:
        """Search installed VST3 effects or instruments in Cubase's local scan cache by name, vendor, or class_id."""
        return _run(studio.plugins_search, kind, query, offset=offset, limit=limit)

    @server.tool(annotations=ro, structured_output=True)
    def plugins_read_slots(
        channel: str | None = None,
        kind: Literal["inserts", "instruments", "both"] = "both",
    ) -> dict[str, Any]:
        """Read effect inserts (0..15) or primary instrument slots for one channel or the mixer. Loaded instances include a plugin_id when the bridge verifies the controller."""
        return _run(studio.plugins_read_slots, channel=channel, kind=kind)

    @server.tool(annotations=wr, structured_output=True)
    def plugin_load(
        kind: Literal["effect", "instrument"],
        channel: str,
        plugin: str,
        slot_index: Annotated[int, Field(ge=0, le=15)] | None = None,
        suppress_editor_window: bool = True,
    ) -> dict[str, Any]:
        """Load a VST3 effect (insert slot 0..15; omit for the first empty one) or instrument by class_id or unique name, from plugins_search. An occupied slot is replaced. Check MixConsole history before undo. Strip EQ/Comp/Gate: channel_strip_edit."""
        return _run(
            studio.plugin_load,
            kind,
            channel,
            plugin,
            slot_index=slot_index,
            suppress_editor_window=suppress_editor_window,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=destr, structured_output=True)
    def plugin_remove(
        channel: str,
        slot_index: Annotated[int, Field(ge=0, le=15)] | None = None,
        kind: Literal["effect", "instrument"] = "effect",
        allow_foreground_ui: bool = False,
        expected_plugin_id: str | None = None,
    ) -> dict[str, Any]:
        """Clear an insert slot or instrument. Pass expected_plugin_id from plugins_read_slots to remove only that instance in this slot."""
        return _run(
            studio.plugin_remove,
            channel,
            slot_index,
            kind=kind,
            allow_foreground_ui=allow_foreground_ui,
            checkpoint=check_cancelled,
            **({"expected_plugin_id": expected_plugin_id} if expected_plugin_id is not None else {}),
        )

    @server.tool(annotations=wr, structured_output=True)
    def plugin_slot_control(
        action: Literal[
            "inspect_controls",
            "set_bypass",
            "inspect_power",
            "set_power",
            "inspect_preset",
            "apply_preset",
            "move",
            "move_to_empty",
            "reorder",
        ],
        channel: str,
        slot_index: Annotated[int, Field(ge=0, le=15)],
        section: Literal["Inserts", "Strips", "Instrument"] = "Inserts",
        target_slot_index: Annotated[int, Field(ge=0, le=15)] | None = None,
        bypassed: bool | None = None,
        power: bool | None = None,
        preset_path: str | None = None,
    ) -> dict[str, Any]:
        """Bypass, processor power, presets: Inserts (0–15), qualified Strips (0–5; power needs a stock module) or Instrument (power only; off = silent). Inserts move/reorder (others between shift)."""
        return _run(
            studio.plugin_slot_control,
            action,
            channel,
            slot_index,
            section=section,
            target_slot_index=target_slot_index,
            bypassed=bypassed,
            power=power,
            preset_path=preset_path,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def plugin_parameters_read(
        plugin_id: str,
        query: str = "",
        automatable_only: bool = False,
        include_hidden: bool = False,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1, le=200)] = 40,
    ) -> dict[str, Any]:
        """Search instrument/effect parameters. Plug-in display, units, options when available. plain may use another scale. normalized_only uses 0..1. current_only text applies to the knob only."""
        return _run(
            studio.plugin_parameters_read,
            plugin_id,
            query=query,
            automatable_only=automatable_only,
            include_hidden=include_hidden,
            offset=offset,
            limit=limit,
        )

    @server.tool(annotations=wr, structured_output=True)
    def plugin_parameters_set(
        plugin_id: str,
        parameters: Annotated[list[AgentPluginParamInput], Field(min_length=1)],
    ) -> dict[str, Any]:
        """Set parameters. parameter_id: id or exact title. normalized|display|delta|steps|factor|to. Compare display_target and display_after. exact|nearest|refused|unconfirmed."""
        return _run(studio.plugin_parameters_set, plugin_id, parameters, checkpoint=check_cancelled)

    @server.tool(annotations=ro, structured_output=True)
    def sidechain_read(plugin_id: str) -> dict[str, Any]:
        """Read an insert plugin's sidechain activation state and available sidechain input numbers."""
        return _run(studio.sidechain_read, plugin_id)

    @server.tool(annotations=wr, structured_output=True)
    def sidechain_connect(
        plugin_id: str,
        source_channel: str,
        send_number: Annotated[int, Field(ge=1, le=8)],
        input_number: Annotated[int, Field(ge=1)] = 1,
        level_db: float | None = None,
    ) -> dict[str, Any]:
        """Connect a source channel's send (1..8) to an insert plugin's sidechain input and enable both ends. Optionally set send level_db."""
        return _run(
            studio.sidechain_connect,
            plugin_id,
            source_channel,
            send_number,
            input_number=input_number,
            level_db=level_db,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def channel_strip_read(
        channel: str,
        slot_index: Annotated[int, Field(ge=0, le=5)] | None = None,
        include_parameters: bool = False,
        include_options: bool = False,
        param_query: str = "",
        max_parameters: Annotated[int, Field(ge=1, le=128)] = 32,
    ) -> dict[str, Any]:
        """Inspect a mixer channel's built-in Cubase Channel Strip slots (0..5: Gate, Comp, EQ, Tools, Sat, Limiter), optionally read/search their parameters, and optionally list loadable module options (include_options=true). Loaded modules carry a plugin_id for automation."""
        return _run(
            studio.channel_strip_read,
            channel,
            slot_index=slot_index,
            include_parameters=include_parameters,
            include_options=include_options,
            param_query=param_query,
            max_parameters=max_parameters,
        )

    @server.tool(annotations=wr, structured_output=True)
    def channel_strip_edit(
        channel: str,
        slot_index: Annotated[int, Field(ge=0, le=5)],
        action: Literal["load_empty_module", "set_parameters", "clear_module"],
        module: int | str | None = None,
        parameters: list[AgentStripParamInput] | None = None,
        allow_foreground_ui: bool = False,
    ) -> dict[str, Any]:
        """Load a built-in Channel Strip module into an EMPTY slot (0..5), batch-edit parameters, OR clear a strip slot (action='clear_module'; occupied slot requires allow_foreground_ui=true)."""
        return _run(
            studio.channel_strip_edit,
            channel,
            slot_index,
            action,
            module=module,
            parameters=parameters,
            allow_foreground_ui=allow_foreground_ui,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def midi_routing_read(
        track: str | list[str],
        mode: Literal["vst_instrument", "mme"] = "vst_instrument",
    ) -> dict[str, Any]:
        """Read MIDI inputs, output channel and destinations for one track or a list. Default lists instruments and insert MIDI inputs. mode='mme' lists hardware."""
        return _run(studio.midi_routing_read, track, mode=mode)

    @server.tool(annotations=wr, structured_output=True)
    def midi_routing_set(
        track: str | list[str],
        destinations: list[str] | None = None,
        mode: Literal["vst_instrument", "mme"] = "vst_instrument",
        input_port: str | None = None,
        output_channel: Annotated[int, Field(ge=1, le=16)] | Literal["any", "Any"] | None = None,
    ) -> dict[str, Any]:
        """Route one MIDI track or a list alike, stopping at first failure. Use names or refs from midi_routing_read. [] clears destinations, input_port='none' disconnects, output_channel='any' follows notes."""
        return _run(studio.midi_routing_set, track, destinations, mode=mode, input_port=input_port,
                    output_channel=output_channel, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def synth_patch(jobs: dict[str, Any] | list[dict[str, Any]]) -> dict[str, Any]:
        """Inspect and design synth patches. Start with jobs={"action":"guide","plugin":"Nexus"} or Serum 2, Vital, Phase Plant, Spire. One job or list. From Init use plugin='Serum 2', source='init' (optional without a track) with inspect, edit or audition. action=init saves the startup preset. Reuse output as source. Or use track (name/ID/list/@selected), source (preset path) or rack_from (Nexus). inspect, capabilities, params, plan, edit (new file), apply (to track), restore, snapshot, compare, export, search, preview, map, bank, arp. edits=[{"op":"set","target":"ENV 1","params":{"Release":"85ms"}}]. Use detail=brief, fields, trace or display_query. Nexus edits address osc, layer, route, arp, fx, macro and bind on a private copy. inspect fields=['routes','matrix','fx']. Use variant only to switch sounds. editor opens a native copy, editor_result captures it. audition takes MIDI, variants or against, optional sound_report. Use a fresh output path. reload_check optional."""
        return _run(studio.synth_patch, jobs, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def instrument_preset_load(
        track: str | None = None,
        preset_path: str | None = None,
        sound_id: str | None = None,
        action: Literal["load", "save_snapshot", "finish_load", "close_browser"] = "load",
        name: str | None = None,
        position: str = "1:1",
        foreground: Literal["auto", "allow", "refuse"] = "auto",
        keep_browser_open: bool = False,
    ) -> dict[str, Any]:
        """Load a sound_id from media_search or track+preset_path (.vstpreset, .vital, .SerumPreset/.fxp, or Kontakt .nki/.nksn/.nkm) onto track (or a new track if omitted). track+name resolves exact Kontakt sounds (returning ambiguous candidates on duplicates) or searches the plug-in's preset browser. In cubase_batch, keep_browser_open=true reuses the parked browser for the next preset switch on the same track/plug-in. save_snapshot saves the track's full instrument state (.vstpreset). After needs_user, let the user handle dialogs and call finish_load on the same track, even after reconnect."""
        return _run(studio.instrument_preset_load, track, preset_path, sound_id=sound_id, action=action, name=name,
                    position=position, foreground=foreground, keep_browser_open=keep_browser_open,
                    checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def kontakt_rack(
        action: Literal[
            "inspect", "controls", "load_slot", "load_snapshot", "load_multi",
            "map_control", "unmap_control", "set_routing",
        ] = "inspect",
        track: str | list[str] | None = None,
        tracks: list[str] | None = None,
        slot: Annotated[int, Field(ge=1)] | str = 1,
        mode: Literal["replace_slot", "append_slot", "replace_multi", "append_multi", "single_slot"] | None = None,
        sound_id: str | None = None,
        preset_path: str | None = None,
        name: str | None = None,
        library: str | None = None,
        midi_channel: Annotated[int, Field(ge=1, le=16)] | Literal["omni", "Omni"] | None = None,
        output: str | None = None,
        key_range: dict[str, int] | None = None,
        routes: list[dict] | None = None,
        control_name: str | None = None,
        host_automation_id: Annotated[int, Field(ge=0)] | None = None,
        midi_cc: Annotated[int, Field(ge=0, le=127)] | None = None,
        query: str | None = None,
        control_kind: Literal["all", "host", "midi_cc", "keyswitch"] = "all",
        param_limit: Annotated[int, Field(ge=1)] = 64,
        param_offset: Annotated[int, Field(ge=0)] = 0,
        include_unbound: bool = False,
        read_state: bool = False,
        read_panel: bool = False,
        replace_existing: bool = False,
        record_observed: bool = False,
        auto_load_parent: bool = False,
        configure_track_channel: bool = False,
    ) -> dict[str, Any]:
        """Kontakt 8, one/many tracks or @selected. inspect/controls: read_state for live slots, read_panel for visible labels. load_slot or load_snapshot: slot=1-based ID or exact header name. append_slot adds. set_routing: slot + midi_channel/output or routes=[{slot,midi_channel,output}] in one rack edit. Multi and mapping use the same tracks."""
        return _run(
            studio.kontakt_rack,
            action,
            _check_reply=lambda value: kontakt_result(
                value, write=action not in ("inspect", "controls"),
                need_routing=action == "load_slot" and (
                    midi_channel is not None or output is not None or configure_track_channel),
                verify_routes=routes is not None or midi_channel is not None or output is not None),
            track=track,
            tracks=tracks,
            slot=slot,
            mode=mode,
            sound_id=sound_id,
            preset_path=preset_path,
            name=name,
            library=library,
            midi_channel=midi_channel,
            output=output,
            key_range=key_range,
            routes=routes,
            control_name=control_name,
            host_automation_id=host_automation_id,
            midi_cc=midi_cc,
            query=query,
            control_kind=control_kind,
            param_limit=param_limit,
            param_offset=param_offset,
            include_unbound=include_unbound,
            read_state=read_state,
            read_panel=read_panel,
            replace_existing=replace_existing,
            record_observed=record_observed,
            auto_load_parent=auto_load_parent,
            configure_track_channel=configure_track_channel,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def automation_read(
        target: Literal["channel_volume", "plugin_parameter", "channel_keys", "channel_lane"] = "channel_lane",
        channel: str | None = None,
        parameter_key: ChannelAutoKey | None = None,
        plugin_id: str | None = None,
        parameter_id: int | None = None,
        send_number: Annotated[int, Field(ge=1, le=8, strict=True)] | None = None,
        detail: bool = False,
    ) -> dict[str, Any]:
        """For sends use channel + send_number (1..8). Reuse point_id, project_seconds and frame/revision. Omit parameter_id to list plugin lanes. detail=true for raw fields."""
        from .core.automation_receipt import automation_receipt
        result = _run(
            studio.automation_read,
            target,
            channel=channel,
            parameter_key=parameter_key,
            plugin_id=plugin_id,
            parameter_id=parameter_id,
            send_number=send_number,
        )
        return automation_receipt(result, detail=detail)

    @server.tool(annotations=wr, structured_output=True)
    def automation_edit(
        target: Literal["channel_volume", "plugin_parameter", "channel_lane"] = "channel_lane",
        *,
        action: Literal["ensure_lane", "add_points", "edit_point", "edit_points", "delete_points", "set_curve", "offset_points"],
        channel: str | None = None,
        parameter_key: ChannelAutoKey | None = None,
        plugin_id: str | None = None,
        parameter_id: int | None = None,
        points: list[AgentAutomationPointInput] | None = None,
        edits: list[AutomationValueEdit] | None = None,
        point_id: str | None = None,
        point_ids: list[str] | None = None,
        position: AutomationPositionSpec | None = None,
        project_seconds: AutomationSeconds | None = None,
        project_tick: Tick | None = None,
        normalized: Annotated[float, Field(ge=0.0, le=1.0)] | None = None,
        db: float | Literal["negative_infinity"] | None = None,
        linear_gain: Annotated[float, Field(ge=0.0)] | None = None,
        curve_shape: ChannelAutoCurveShape | None = None,
        bezier_xyw: tuple[float, float, float] | None = None,
        expected_revision: str | None = None,
        delta: float | None = None,
        scale: float | None = None,
        end: AutomationPositionSpec | None = None,
        repeat: AutomationRepeat | None = None,
        follow: Follow | None = None,
        send_number: Annotated[int, Field(ge=1, le=8, strict=True)] | None = None,
        detail: bool = False,
    ) -> dict[str, Any]:
        """Sends: channel + send_number (1..8). edit_points keeps times/shapes via edits=[{point_id,db|linear_gain|normalized|option}]. Pan (.5 center)/plugins normalized, mute 0/1, volume/sends dB or gain. offset_points scales then adds to values. detail=true for raw fields."""
        from .core.automation_receipt import automation_receipt
        if project_seconds is not None or project_tick is not None:
            position = AgentAutomationPointInput(position=position, project_seconds=project_seconds,
                                                 project_tick=project_tick).position
        result = _run(
            studio.automation_edit,
            target,
            action,
            channel=channel,
            parameter_key=parameter_key,
            send_number=send_number,
            plugin_id=plugin_id,
            parameter_id=parameter_id,
            points=points,
            edits=edits,
            point_id=point_id,
            point_ids=point_ids,
            position=position,
            normalized=normalized,
            db=db,
            linear_gain=linear_gain,
            curve_shape=curve_shape,
            bezier_xyw=bezier_xyw,
            expected_revision=expected_revision,
            delta=delta,
            scale=scale,
            end=end,
            repeat=repeat,
            follow=follow,
            checkpoint=check_cancelled,
        )
        return automation_receipt(result, detail=detail)

    def _write_call(name: str, args: dict[str, Any]) -> bool:
        # Resolve actual actions after validation and references, including mixed read/write tools.
        tool = server._tool_manager.get_tool(name)
        if tool and getattr(tool.annotations, "read_only_hint", None):
            return False
        if name == "kontakt_rack":
            # The panel explicitly opens and closes a native editor. State/controls alone are reads.
            return (args.get("action", "inspect") not in ("inspect", "controls")
                    or str(args.get("read_panel", False)).casefold() in ("true", "1", "y", "yes", "on", "t"))
        if name == "track_preset":
            return args.get("action", "search") == "load"
        if name == "expression_map":
            return args.get("action", "read") not in ("read", "preview", "setup_state")
        if name == "routing_read":
            return args.get("prepare_choices", True) is not False
        reads = {"audio_export_render": ("mixdown_status", "mixdown_poll"), "markers_edit": ("read",),
                 "smf_file_exchange": ("inspect",), "track_organize": ("read_palette", "read_color", "read_channel_configuration"),
                 "plugin_slot_control": ("inspect_controls", "inspect_power", "inspect_preset")}
        return args.get("action") not in reads.get(name, ())

    def _nested_dispatch(ctx: Context):
        """(call, progress) for cubase_batch steps and scripts: each nested call goes through server.call_tool - same
        aliases, profile gates, argument checks and validation as a direct call - without re-taking the call gate the
        outer call holds."""
        nested = ctx._nested_invocation() if getattr(ctx, "_request_context", None) is not None else None

        async def call(name: str, args: dict[str, Any]) -> Any:
            turn = _coop.current()
            if turn is not None:
                write = _write_call(name, args)
                if hold := await turn.before(name, args, write):
                    return hold
            reply = await invoke(name, args)
            if turn is not None:
                turn.finish(name, args, reply)
            return reply

        async def invoke(name: str, args: dict[str, Any]) -> Any:
            # Deploy 30: no per-write modal probe here any more; build 30 refuses every write while a host or
            # plug-in modal is up (host_or_plugin_modal_dialog_up_write_refused -> ModalDialogUp, translated in _run).
            token = _IN_BATCH.set(True)
            holder: list = []
            wtoken = _NESTED_WRITES.set(holder)
            try:
                res = await server.call_tool(name, args, nested)
            except BaseException:
                _batch_scope.note_failure()
                raise
            finally:
                _IN_BATCH.reset(token)
                _NESTED_WRITES.reset(wtoken)
            if getattr(res, "is_error", False):
                _batch_scope.note_failure()  # resolve the project and context reads again before the next call
                if isinstance(getattr(res, "structured_content", None), dict) and (
                        res.structured_content.get("reason") == "modal_dialog_open" or _receipt(res.structured_content).hold
                        or (res.structured_content.get("outcome") == "not_submitted"
                            and res.structured_content.get("automatic_retry_allowed") is False)):
                    return res.structured_content
                text = " ".join(getattr(b, "text", "") for b in (res.content or [])) or "tool error"
                if holder and not any(holder):
                    text += " " + NOTHING_WRITTEN_MARK
                failed_census = await _census_text()
                if failed_census:
                    text += " " + failed_census
                raise ToolError(text)
            if name in _batch_scope.PROJECT_TOOLS:
                _batch_scope.note_failure()  # not a failure: the active project may have changed
            if res.structured_content is not None:
                if server.batch_step_after is not None:
                    server.batch_step_after(name, args, res.structured_content)
                return res.structured_content
            text = " ".join(getattr(b, "text", "") for b in (res.content or []))
            try:
                return json.loads(text)
            except ValueError:
                return {"text": text}

        async def progress(done: int, total: int | None, message: str) -> None:
            if nested is None:
                return
            try:
                await ctx.report_progress(done, total, message)
            except Exception:  # noqa: BLE001 - progress is best effort (clients without a progress token)
                pass

        return call, progress

    def _planned_dispatch(call):
        """d40 public-path speed: (plannable, plan) for scripts and step lists. Consecutive audio_event_edit /
        markers_edit(create) calls go to Cubase as one set (studio.plan_edits: one context read, one state read, the
        writes as few transactions as the bridge allows, one read-back). A set the planner cannot take (nothing
        written) runs call by call exactly as before. Off with CUBASE_MCP_PLAN=0."""
        if os.environ.get("CUBASE_MCP_PLAN", "1") == "0":
            return None, None
        from .adapters.audio_plan import plannable as _plannable

        def plannable(name: str, args: dict[str, Any]) -> bool:
            return not server._is_hidden(name) and _plannable(name, args)

        async def one_by_one(calls):
            out, stopped = [], False
            for name, args in calls:
                if stopped:
                    out.append((None, "not run: an earlier call of this set failed", False))
                    continue
                try:
                    res = await call(name, args)
                    failed = _batch.failure_of(res)
                except ToolError as exc:
                    res, failed = None, str(exc) or "ToolError"
                except MemoryError:
                    _coop.unresolved()
                    failed = "MemoryError during this edit. Read back the target. Do not replay."
                    res = {"status": "incomplete", "error": failed, "result_unknown": True, "plan_result_unknown": True}
                out.append((res, failed, not _coop.paused(res)))
                stopped = bool(failed)
            return out

        async def plan(calls):
            if len(calls) < 2:
                return await one_by_one(calls)
            turn = _coop.current()
            if turn is not None:
                if hold := await turn.before(*calls[0], True):
                    return [({**hold, "collaboration": {**hold["collaboration"], "tool": name}},
                             hold["error"], False) for name, _ in calls]
            token = _IN_BATCH.set(True)
            holder: list = []
            wtoken = _NESTED_WRITES.set(holder)
            try:
                got = await anyio.to_thread.run_sync(
                    lambda: _run(studio.plan_edits, list(calls), label="MCP cubase_batch", checkpoint=check_cancelled))
            except _ModalBusy as exc:
                _batch_scope.note_failure()
                detail = exc.detail
                if detail["earlier_writes"]:
                    # This is a refusal of one request *inside* the grouped plan.
                    # No item-level outcomes survived. Never relabel its tail as unsent.
                    error = ("Cubase busy (modal_dialog_open). Some writes in this plan may have completed. "
                             "Leave the dialog to the user. Check all affected items before resuming.")
                    group = {"status": "incomplete", "busy": True, "reason": detail["reason"],
                             "plan_result_unknown": True, "result_unknown": True, "group_size": len(calls),
                             "blocked_request_id": detail["request_id"], "error": error}
                    return [({**group, "earlier_writes": detail["earlier_writes"], "dialogs": detail["dialogs"]},
                             error, True)] + [(dict(group), error, True) for _ in calls[1:]]
                skipped = {"status": "not_run", "deferred_by_user_activity": True, "busy": True,
                           "reason": "modal_dialog_open", "error": "Not submitted. Cubase is busy with a dialog."}
                return [(detail, str(exc), not _coop.paused(detail))] + [
                    (dict(skipped), skipped["error"], False) for _ in calls[1:]]
            except _UnsettledWrite as exc:
                _batch_scope.note_failure()
                group = {**exc.detail, "plan_result_unknown": True, "result_unknown": True, "group_size": len(calls)}
                if turn is not None:
                    turn.finish(*calls[0], group)
                return [(dict(group), str(exc), True) for _ in calls]
            except ToolError as exc:
                _batch_scope.note_failure()
                cause = exc.__cause__
                memory = isinstance(cause, MemoryError) or isinstance(getattr(cause, "__cause__", None), MemoryError)
                unknown = (turn is not None and turn.unknown) or getattr(cause, "outcome", None) == "unknown"
                if (memory and not unknown and isinstance(cause, BridgeError) and cause.outcome == "not_submitted"
                        and cause.request_id is None and holder and not any(holder)):
                    error = f"Plan not submitted. {cause}"
                    return [({"status": "not_submitted", "error": error}, error, False) for _ in calls]
                if unknown or memory:
                    # A transaction can have reached Cubase without filling any
                    # per-tool write list. No item in this set can be replayed.
                    request = getattr(cause, "request_id", None) or getattr(turn, "unknown_request", None)
                    _coop.unresolved(request)
                    error = "Plan outcome unconfirmed. Do not replay." + (
                        " Insufficient memory." if memory else f" {exc}")
                    group = {"status": "incomplete", "plan_result_unknown": True, "result_unknown": True,
                             "group_size": len(calls), "error": error}
                    if request is not None:
                        group["request_id"] = str(request)
                    return [(dict(group), error, True) for _ in calls]
                if holder and not any(holder):
                    return await one_by_one(calls)  # nothing was written: the calls run one by one
                return [(None, f"{exc}", True)] + [(None, "not run: an earlier call of this set failed", False)
                                                    for _ in calls[1:]]
            finally:
                _IN_BATCH.reset(token)
                _NESTED_WRITES.reset(wtoken)
            if not isinstance(got, dict):
                got = {}
            if (got.get("fallback") is not None and not got.get("results")
                    and not _receipt(got).no_retry and not any(holder)):
                return await one_by_one(calls)
            plan_info = got.get("plan") or {}
            rows = got.get("results") or []
            if not isinstance(rows, list):
                rows = []
            plan_error = _batch.failure_of(got)
            # Preserve individual receipts if a grouped writer also reports an unresolved envelope.
            # If all available rows succeeded, put the unassigned group failure on the last response.
            target = next((i for i, row in enumerate(rows[:len(calls)]) if _batch.failure_of(row)),
                          len(calls) - 1) if plan_error else None
            out = []
            for index, (name, args) in enumerate(calls):
                res = rows[index] if index < len(rows) else None
                if not isinstance(res, dict) or not isinstance(res.get("status"), str):
                    res = {**({"raw_receipt": res} if isinstance(res, dict) else {}),
                           **_receipt(res).flags(), **_receipt(got).flags(), "status": "incomplete", "result_unknown": True,
                           "plan_result_unknown": True, "error": "Missing plan receipt. Do not replay this group."}
                if index == target:
                    envelope = {k: v for k, v in got.items() if k not in ("plan", "results")}
                    res = {**res, **_receipt(got).flags(), "plan_failure": envelope}
                    if not _batch.failure_of(rows[index] if index < len(rows) else None):
                        res.update(item_status=res.get("status"),
                                   status="partial" if got.get("status") == "partial" else "incomplete",
                                   error=plan_error)
                    if res.get("status") in ("not_run", "not_submitted") and _receipt(got).hold:
                        res.update(item_status=res["status"], status="incomplete", error=plan_error)
                status = res.get("status")
                ran = status not in ("not_run", "not_submitted")
                if turn is not None and ran:
                    turn.finish(name, args, res)
                failed = _batch.failure_of(res)
                if failed is None and status not in ("applied", "no_change"):
                    failed = res.get("error") or f"status {status}"
                if ran and failed is None and server.batch_step_after is not None:
                    server.batch_step_after(name, args, res)
                out.append(({**res, "planned_set": {k: plan_info.get(k) for k in ("exchanges", "undo_entries")}}, failed, ran))
            if any(f for _, f, _ in out):
                _batch_scope.note_failure()
            return out

        return plannable, plan

    async def _census() -> dict[str, Any]:
        """One state check (pending receipts / blocking window / active project); {} when all is well."""
        try:
            return await anyio.to_thread.run_sync(lambda: _run(studio.batch_census))
        except Exception as exc:  # noqa: BLE001 - the check itself failed: say so, do not hide the batch result
            return {"note": f"The end-of-batch state check could not run: {exc}"}

    async def _census_text() -> str:
        if (turn := _coop.current()) and turn.busy:
            return ""
        scope = _batch_scope.current()
        if scope is None or not scope.exchanges:
            return ""  # nothing reached Cubase in this batch
        found = await _census()
        return ("Cubase state after the failure: " + json.dumps(found, ensure_ascii=False)) if found else ""

    async def _scoped_batch(run) -> dict[str, Any]:
        """Deploy 29 Part D: one project census for the whole batch (at the first call). Deploy 33: the state check at
        the end runs only after a failure (the DLL itself refuses writes while a receipt is pending or a modal is up)."""
        started_ns = time.time_ns()
        clock = time.monotonic_ns()
        before = _pressure.snapshot()
        with (_batch_scope.batch() as scope, _txn.deferral(label="MCP cubase_batch") as tscope,
              _batch_scope.timing_capture(_TIMING_ON_REQUEST) as timing, _coop.handoffs() as turn):
            try:
                out = await run()
            finally:
                if turn.refresh:
                    turn.invalidate()
                if turn.busy:
                    _txn.handoff()
                if getattr(studio, "_browser_contexts", None) and not turn.busy:
                    with anyio.CancelScope(shield=True):
                        await anyio.to_thread.run_sync(studio._close_cached_browsers)
            if not turn.busy and len(tscope.entries) >= 2:
                fold = await anyio.to_thread.run_sync(lambda: _run(studio.fold_scope_history, tscope))
                if fold is not None and isinstance(out, dict):
                    out = {**out, "history_fold": fold}
            if isinstance(out, dict) and scope.writes and await anyio.to_thread.run_sync(_recording_now, started_ns):
                out = {**out, "recording_in_progress": True}
            if (isinstance(out, dict) and not out.get("nothing_ran") and out.get("status") not in ("valid", "completed")
                    and scope.exchanges and not turn.busy):
                found = await _census()
                if found:
                    out = {**out, "cubase_needs_attention": found}
            if timing is not None:
                out["timing"] = {**timing.summary(), "wall_ms": round((time.monotonic_ns() - clock) / 1e6, 1)}
            if turn.modal_open:
                out.update(busy=True, reason="modal_dialog_open")
                if turn.unknown:
                    out.update(result_unknown=True, note="Some writes may have taken effect. Leave the dialog to "
                               "the user. Read back the affected targets before resuming. Do not replay the batch.")
            if turn.unknown or turn.receipt_pending or turn.review_write:
                out.update(automatic_retry_allowed=False, retryable=False)
                if turn.unknown:
                    out["result_unknown"] = True
                if turn.receipt_pending:
                    out["receipt_pending"] = True
                if out.get("status") in ("completed", "completed_with_handled_failures"):
                    out["status"] = "incomplete"
                if not turn.modal_open and "Do not replay" not in str(out.get("note") or ""):
                    out["note"] = _receipt(out).advice()
            if summary := turn.summary():
                if turn.busy and getattr(studio, "_browser_contexts", None):
                    summary["browser_cleanup_deferred"] = True
                out["collaboration"] = summary
                if turn.takeover and turn.deferred:
                    out.update(automatic_retry_allowed=False,retryable=False)
                if turn.unknown and turn.unknown_request:
                    out["unresolved_request_id"]=turn.unknown_request
            return _pressure.annotate(out, before)

    async def _script_mode(code: str, call, progress, validate_only: bool) -> dict[str, Any]:
        """cubase_batch(code=...): the script's tool calls use the same validation, harness guard and dispatch as
        batch steps; the interpreter (core/script.py) never exec()s the code."""
        visible = {t.name for t in server._tool_manager.list_tools() if not server._is_hidden(t.name)}

        def is_write(name: str) -> bool:
            tool = server._tool_manager.get_tool(name)
            return not (tool is not None and getattr(tool.annotations, "read_only_hint", None))

        async def script_progress(done: int, message: str) -> None:
            await progress(done, None, message)

        aliases = set(_AUDIO_EVENT_ALIASES) if "audio_event_edit" in visible else set()
        planned = _planned_dispatch(call)
        host = _script.Host(
            names=(visible | aliases) - _script.NOT_SCRIPTABLE, validate=server.batch_validate, call=call,
            is_write=is_write, is_write_call=_write_call, guard=server.batch_step_guard, progress=script_progress,
            plannable=planned[0], plan=planned[1],
        )
        try:
            if validate_only:
                _script.check(code, host)
                return {"status": "valid", "note": "Nothing was run: the script parses, its names exist and its "
                                                   "literal tool calls validate."}
            return await _script.run(code, host)
        except _script.ScriptInvalid as exc:
            # Deploy 29 (blind d1): an invalid script is an answer, not a crash - nothing ran, here is why.
            return {"status": "refused", "nothing_ran": True, "problems": list(exc.problems),
                    "error": str(exc), "note": "Scripts can only call the MCP tools: no imports, files or OS access."}

    @server.tool(annotations=destr, structured_output=True)
    async def cubase_batch(
        ctx: Context,
        steps: list[BatchStep] | None = None,  # MAX_STEPS is checked in plan()
        code: str = "",
        validate_only: bool = False,
        stop_on_error: bool = False,
        receipt: Literal["full", "ids", "summary"] = "full",
    ) -> dict[str, Any]:
        """Ordered steps=[{tool,args}]. '${id.path}' uses prior results. for_each={'position':[..]} repeats. receipt=ids/summary trims MIDI inserts to counts, optional IDs and anomalies. Refs stay full. Step fields override. Independent steps continue on error (stop_on_error leaves always=true). Resume deferred items at resume_at. Or code= Python subset returning tool dicts:
ps = plugin_parameters_read(plugin_id=pid, query='Cutoff')['parameters']
plugin_parameters_set(plugin_id=pid, parameters=[{'parameter_id': p['parameter_id'], 'normalized': .4} for p in ps])
Builtins: type isinstance len range min max abs round sorted enumerate zip str int float bool any all sum math.*
Only return/print/statuses shown. Script stops on error (try/except ToolFailed). Writes stay."""
        call, progress = _nested_dispatch(ctx)
        if code.strip():
            if steps:
                raise ToolError("Give steps or code, not both.")
            return await _scoped_batch(lambda: _script_mode(code, call, progress, validate_only))
        if not steps:
            raise ToolError("Give steps=[{tool, args}, ...] or code='...'.")

        async def run_steps() -> dict[str, Any]:
            try:
                planned = _planned_dispatch(call)
                return await _batch.run(
                    steps, validate=server.batch_validate, call=call, guard=server.batch_step_guard,
                    progress=progress, validate_only=validate_only, plannable=planned[0], plan_set=planned[1],
                    stop_on_error=stop_on_error, is_write_call=_write_call, midi_report=receipt,
                )
            except _batch.BatchInvalid as exc:
                return {"status": "refused", "nothing_ran": True, "problems": list(exc.problems), "error": str(exc)}
        return await _scoped_batch(run_steps)

    # ======================================================================
    # DOMAIN F: Local Media, MediaBay Cache, WAV Verifier, Audio Import & Undo
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def media_search(
        query: str = "",
        kind: MediaKind | None = None,
        min_bpm: Annotated[float, Field(gt=0, allow_inf_nan=False)] | None = None,
        max_bpm: Annotated[float, Field(gt=0, allow_inf_nan=False)] | None = None,
        limit: Annotated[int, Field(ge=1, le=20)] = 20,
        cursor: str | None = None,
        sound_types: list[Literal["sample", "preset", "patch", "kit", "midi"]] | None = None,
        plugin: str | None = None,
        key: str | None = None,
        refresh: bool = False,
        offset: Annotated[int, Field(ge=0)] | None = None,
        folder: str | None = None,
    ) -> dict[str, Any]:
        """Search local samples/presets/patches/kits (English or Chinese words; type, plugin, key 'Am', BPM, loop/one_shot). Results: sound_id, auto_loadable (else why_not), use = the tool that takes the id. folder=<absolute path> or 'project' searches only there (scanned now; empty query lists it). refresh re-indexes."""
        return _run(
            studio.media_search,
            query,
            kind=kind,
            min_bpm=min_bpm,
            max_bpm=max_bpm,
            limit=limit,
            cursor=cursor,
            sound_types=sound_types,
            plugin=plugin,
            key=key,
            refresh=refresh,
            offset=offset,
            folder=folder,
        )

    @server.tool(annotations=ro, structured_output=True)
    def mediabay_cache_search(
        query: str = "",
        media_type: str | None = None,
        plugin_name: str | None = None,
        category: str | None = None,
        style: str | None = None,
        min_bpm: Annotated[float, Field(gt=0, allow_inf_nan=False)] | None = None,
        max_bpm: Annotated[float, Field(gt=0, allow_inf_nan=False)] | None = None,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1, le=100)] = 25,
    ) -> dict[str, Any]:
        """Read-only search over Steinberg MediaBay Server's local SQLite cache (mediabay3.db) for Audio loops, VstPreset, Midi, StripPreset, etc. Offline catalog snapshot only (does not open F5 MediaBay or extract vstsound:// archives)."""
        return _run(
            studio.mediabay_cache_search,
            query,
            media_type=media_type,
            plugin_name=plugin_name,
            category=category,
            style=style,
            min_bpm=min_bpm,
            max_bpm=max_bpm,
            offset=offset,
            limit=limit,
        )

    @server.tool(annotations=ro, structured_output=True)
    def wav_export_verify(
        action: Literal["baseline", "verify", "inspect"],
        path: str | None = None,
        baseline_id: str | None = None,
        owner: str | None = None,
        attempt: str | None = None,
        terminal: TerminalSignal = "UNKNOWN",
    ) -> dict[str, Any]:
        """Offline WAV check. path is always one .wav FILE, never a folder: inspect it with action='inspect' (e.g. a mixdown's target_path); or action='baseline' on the future .wav before export, then action='verify' with baseline_id (frames, SHA-256). host_success_verified is always false."""
        return _run(
            studio.wav_export_verify,
            action,
            path=path,
            baseline_id=baseline_id,
            owner=owner,
            attempt=attempt,
            terminal=terminal,
        )

    @server.tool(annotations=wr_idem, structured_output=True)
    def media_preview(
        action: Literal["start", "stop"],
        media_id: str | None = None,
    ) -> dict[str, Any]:
        """Start (media_id = the sound_id from media_search) or stop local Windows auditioning of that WAV."""
        if action == "start" and not media_id:
            raise ToolError("action='start' requires media_id from media_search.")
        return _run(studio.media_preview, action, media_id)

    @server.tool(annotations=wr, structured_output=True)
    def audio_import(
        media_id: str | None = None,
        position: ProjectPositionSpec = "1:1",
        track: str | None = None,
        source_path: str | None = None,
        copy_to_project_audio: bool = False,
        convert_sample_rate: bool = False,
        convert_bit_depth: bool = False,
    ) -> dict[str, Any]:
        """Import WAV by path or media_id to Audio ID/name at musical position or seconds. Reports source_channels and target_channels without changing format."""
        return _run(
            studio.audio_import,
            media_id,
            position,
            source_path=source_path,
            track=track,
            copy_to_project_audio=copy_to_project_audio,
            convert_sample_rate=convert_sample_rate,
            convert_bit_depth=convert_bit_depth,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def audio_export_render(
        action: Literal["mixdown_start", "mixdown_status", "mixdown_poll", "mixdown_cancel", "render_in_place", "render_in_place_undo"],
        directory: str | None = None,
        file_stem: str | None = None,
        sample_rate: Annotated[int, Field(ge=8000, le=768000)] = 48000,
        bit_depth: ExportBitDepth = "24",
        channel: str | None = None,
        channels: list[str] | str | None = None,
        start: ProjectPositionSpec | None = None,
        end: ProjectPositionSpec | None = None,
        start_seconds: Annotated[float, Field(ge=0.0)] | None = None,
        length_seconds: Annotated[float, Field(gt=0.0)] | None = None,
        auto_verify: bool = True,
        job_id: Annotated[int, Field(ge=1)] | None = None,
        status_token: Annotated[str, Field(pattern=f"^{TOKEN_PATTERN}$")] | None = None,
        project_id: Annotated[str, Field(pattern=f"^{PROJECT_ID_PATTERN}$")] | None = None,
        expect_sound: bool | None = None,
        track: str | None = None,
        render_type: RenderInPlaceType | None = None,
        mute_source_events: Annotated[bool, Field(description="RIP only. Mute source events (MIDI notes, else channel)")] = True,
        auto_retain: bool = True,
        receipt: Annotated[int, Field(ge=1)] | None = None,
    ) -> dict[str, Any]:
        """Mixdown WAV. channel or channels=[IDs/names], 'selected' (Project tracks) or 'all' for separate stems without Mute/Solo edits. render_type selects processing. start/end (no start = bar 1), seconds, none = locators. Verified, no overwrite. Watch mixdown_status. running -> mixdown_poll(job_id). Resume with remaining_args. expect_sound flags silence. RIP uses the project rate, defaults dry. RIP of a non-Audio track prints its channel to a new Audio track."""
        if action == "mixdown_status":
            # No _run here: a purely observational query can run while the
            # writer owns the gate, tool lock, transaction and mailbox.
            from .adapters.mixdown_status import studio_observation
            try:
                return studio_observation(studio, project_id, status_token)
            except (BridgeError, ValueError, OSError) as exc:
                raise ToolError(str(exc)) from exc
        return _run(
            studio.audio_export_render,
            action,
            directory=directory,
            file_stem=file_stem,
            sample_rate=sample_rate,
            bit_depth=bit_depth,
            channel=channel, channels=channels,
            start=start,
            end=end,
            start_seconds=start_seconds,
            length_seconds=length_seconds,
            auto_verify=auto_verify,
            job_id=job_id,
            status_token=status_token,
            project_id=project_id,
            expect_sound=expect_sound,
            track=track,
            render_type=render_type,
            mute_source_events=mute_source_events,
            auto_retain=auto_retain,
            receipt=receipt,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=destr, structured_output=True)
    def undo_edit(
        scope: Literal["midi_batch", "track_creation", "track_removal", "project_undo", "project_redo"],
        request_id: Annotated[str, Field(pattern=r"^[1-9][0-9]{0,19}$")] | None = None,
    ) -> dict[str, Any]:
        """Undo an owned edit by request_id (midi_batch: retain_request_id; track_creation/track_removal: tracks_create/tracks_delete request_id), or dispatch Cubase Edit|Undo/Redo (project_undo/project_redo)."""
        return _run(studio.undo_edit, scope, request_id=request_id, checkpoint=check_cancelled)

    @server.tool(annotations=destr, structured_output=True)
    def project_close(
        unsaved: Literal["refuse", "discard", "save"] = "refuse",
        quit_cubase: bool = False,
        target_root: str | None = None,
    ) -> dict[str, Any]:
        """Close the active project (or target_root from open_projects; an only open inactive one is activated first), or quit Cubase. Save prompts: refuse=Cancel, discard=Don't Save, save=Save. Verified by the open-project list."""
        return _run(studio.project_close, unsaved=unsaved, quit_cubase=quit_cubase, target_root=target_root,
                    checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def project_view_range(
        start: ProjectPositionSpec | None = None,
        end: ProjectPositionSpec | None = None,
        mode: Literal["range", "full"] = "range",
        hide_lower_zone: bool | None = None,
        restore_locators: bool = True,
        verify_capture: bool = True,
    ) -> dict[str, Any]:
        """Show a specified musical range (e.g. start='1:1', end='25:1') or full project (mode='full') in the active Cubase Project window, optionally collapsing the Lower Zone (hide_lower_zone=true). Reports `project_timeline` (arrangement content & locators) and `window_view` (zoom status, Lower Zone state, and window-verified visible ruler bars) separately."""
        return _run(
            studio.project_view_range,
            start=start,
            end=end,
            mode=mode,
            hide_lower_zone=hide_lower_zone,
            restore_locators=restore_locators,
            verify_capture=verify_capture,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=destr, structured_output=True)
    def cubase_ui(
        action: Literal["status", "windows", "dialogs", "answer_dialog", "close_window", "post_input"],
        answer: str | None = None,
        rule: str | None = None,
        window: str | None = None,
        path: str | None = None,
        input_kind: Literal["click", "key", "char"] | None = None,
        x: int | None = None,
        y: int | None = None,
        allow_input: bool = False,
        include_hidden: bool = False,
    ) -> dict[str, Any]:
        """Maintenance: in-process Cubase window layer that works while a modal dialog blocks the bridge. dialogs lists modal dialogs with their whitelist rule/answers; answer_dialog presses only whitelisted answers (path for select_project_folder); close_window posts SC_CLOSE; post_input (click x,y client / key vk / char) needs allow_input=true."""
        return _run(studio.cubase_ui, action, answer=answer, rule=rule, window=window, path=path, input_kind=input_kind,
                    x=x, y=y, allow_input=allow_input, include_hidden=include_hidden)

    @server.tool(annotations=ro)
    def cubase_window_capture(
        window: str | None = None,
        title_contains: str | None = None,
        path: str | None = None,
        max_side: Annotated[int, Field(ge=256, le=4096)] = 1568,
    ) -> list:
        """Maintenance: render one Cubase window (MixConsole, plug-in editor, dialog) to PNG without focus or z-order change and return it as an image. Pick by window handle or a unique title substring; call only when you need to see it."""
        try:
            meta, png = studio.window_capture(window=window, title_contains=title_contains, path=path, max_side=max_side)
        except (BridgeError, ValueError, OSError) as exc:
            raise ToolError(enrich_error_message(str(exc))) from exc
        return [json.dumps(meta, ensure_ascii=False), Image(data=png, format="png")]

    @server.tool(annotations=destr, structured_output=True)
    def cubase_command(
        action: Literal["list", "state", "run", "answer"],
        category: str | None = None,
        command: str | None = None,
        allow_unverified: bool = False,
        answer: str | None = None,
        window: str | None = None,
    ) -> dict[str, Any]:
        """Maintenance: list Cubase key commands (category+name), query one's enabled state, or run one. Any command runs (others than the verified-safe list are marked unverified_command); File Close/Quit go through project_close; the bridge deny list still applies. Effect is read back where possible. A command that opens a dialog returns it with available_answers: pass answer with run to press it when it opens, or action='answer' (answer, optional window handle) to press it on the open dialog and finish the readback."""
        return _run(studio.cubase_command, action, category=category, command=command,
                    allow_unverified=allow_unverified, answer=answer, window=window, checkpoint=check_cancelled)

    # ======================================================================
    # MCP RESOURCES (Live Studio Context)
    # ======================================================================

    @server.resource(
        "cubase://status",
        name="cubase_status",
        title="Cubase Bridge Status",
        description="Live Cubase bridge connection, PID, build ID, capabilities, and active project status.",
        mime_type="application/json",
    )
    def resource_status() -> str:
        return json.dumps(_run(studio.status), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://project/overview",
        name="project_overview",
        title="Active Project Overview",
        description="Complete snapshot of the active Cubase project: tempo, meter, transport, tracks, mixer channels, inserts, parts, and selection.",
        mime_type="application/json",
    )
    def resource_overview() -> str:
        return json.dumps(_run(studio.project_overview), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://project/mixer",
        name="project_mixer",
        title="Active Project Mixer",
        description="Current mixer channel faders, pan, mute, solo, and automation states.",
        mime_type="application/json",
    )
    def resource_mixer() -> str:
        return json.dumps(_run(studio.mixer_read), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://project/arrangement",
        name="project_arrangement",
        title="Active Project Arrangement",
        description="Paginated clip timeline of MIDI parts and audio events with musical positions.",
        mime_type="application/json",
    )
    def resource_arrangement() -> str:
        return json.dumps(_run(studio.arrangement_read), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://guide/quickstart",
        name="quickstart_guide",
        title="Cubase MCP Agent Quickstart",
        description="Concise workflow playbook: coordinates, C3=60 pitch rule, music composition, mixing, metering, and export loops.",
        mime_type="text/markdown",
    )
    def resource_quickstart() -> str:
        return _QUICKSTART_GUIDE_MD

    @server.resource(
        "cubase://capabilities",
        name="bridge_capabilities",
        title="Loaded Bridge Capabilities",
        description="Summary of live Cubase bridge build ID, active capability flags, and unlocked feature families.",
        mime_type="application/json",
    )
    def resource_capabilities() -> str:
        st = _run(studio.status)
        summary = {
            "connected": st.get("connected"),
            "build_id": st.get("build_id"),
            "cubase_pid": st.get("cubase_pid"),
            "native_operation_count": st.get("native_operation_count"),
            "active_project": st.get("active_project"),
            "capabilities": st.get("capabilities"),
            "profile": profile,
            "background_only": background_only,
        }
        return json.dumps(summary, ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://part/{part}/notes",
        name="part_notes",
        title="MIDI Part Notes",
        description="Read all notes in a specific MIDI Part (by ID or unique name) with Cubase bar.beat.16th.tick coordinates.",
        mime_type="application/json",
    )
    def resource_part_notes(part: str) -> str:
        return json.dumps(_run(studio.midi_read_notes, part, include_mute=True), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://channel/{channel}/strip",
        name="channel_strip",
        title="Channel Strip Inspector",
        description="Read built-in Cubase Channel Strip slots (0..5) and key parameters for one mixer channel.",
        mime_type="application/json",
    )
    def resource_channel_strip(channel: str) -> str:
        return json.dumps(_run(studio.channel_strip_read, channel, include_parameters=True), ensure_ascii=False, indent=2)

    # ======================================================================
    # MCP PROMPTS (Reusable Music Production Workflows)
    # ======================================================================

    @server.prompt(
        name="compose_midi_part",
        title="Compose MIDI Part",
        description="Guide the assistant to inspect the project, create or select a MIDI Part, compose expressive notes + CC, and verify readback.",
    )
    def prompt_compose_midi_part(style: str = "", bars: str = "1:1 to 9:1", track: str = "") -> str:
        target_hint = f" on track '{track}'" if track else ""
        style_hint = f" in style '{style}'" if style else ""
        return (
            f"Compose a musical MIDI passage{style_hint} spanning {bars}{target_hint}.\n"
            "1. Call `project_overview` to inspect current tempo, meter, tracks, and existing parts.\n"
            "2. If needed, create an instrument/MIDI track with `tracks_create` (and load an instrument with `plugins_search` + `plugin_load`), "
            "then create a part with `part_create`.\n"
            "3. Write notes using `midi_add_notes` with Cubase note names (C3=60), musical 'bar:beat' positions, varied velocities, and human phrasing.\n"
            "4. Add expressive dynamics (CC1 Modulation, CC11 Expression, or CC64 Sustain) via `midi_add_controls`.\n"
            "5. Re-read with `midi_read_notes` to verify the actual musical result and summarize what was created."
        )

    @server.prompt(
        name="mix_and_automate",
        title="Mix, Route & Automate",
        description="Guide the assistant through balancing the mix, inserting plugins, configuring FX sends/sidechain, and writing automation.",
    )
    def prompt_mix_and_automate(goal: str = "Balance levels, add FX reverb send, and shape dynamics") -> str:
        return (
            f"Mixing goal: {goal}\n"
            "1. Call `project_overview` and `mixer_read` to inspect all tracks, buses, current fader/pan/mute/solo states, and loaded inserts.\n"
            "2. Balance levels and stereo image with `mixer_edit` (using dB and normalized pan 0..1).\n"
            "3. Inspect or load VST3 effects (`plugins_search` -> `plugin_load`), find key parameters via `plugin_parameters_read(query=...)`, "
            "and dial them in with `plugin_parameters_set`.\n"
            "4. For FX sends or sidechain ducking, create an FX track if needed, route sends via `routing_set` + `mixer_send_edit` or `sidechain_connect`.\n"
            "5. Add musical movement with `automation_edit` (Volume dB curves or insert parameter envelopes).\n"
            "6. Audition with `transport_control` and report exact changes made."
        )

    @server.prompt(
        name="inspect_and_revise",
        title="Inspect & Revise Existing Part",
        description="Guide the assistant to audit an existing MIDI part, fix wrong notes or timing, delete clutter, and refine dynamics.",
    )
    def prompt_inspect_and_revise(part: str = "") -> str:
        part_hint = f" '{part}'" if part else " (or the currently selected part)"
        return (
            f"Inspect and musically refine MIDI part{part_hint}.\n"
            "1. Call `project_overview` and `midi_read_notes(include_mute=True)` plus `midi_read_controls`.\n"
            "2. Analyze harmony, voice leading, rhythm, note durations, and dynamics.\n"
            "3. Fix notes in place using `midi_edit_notes` (pitch, velocity, start, duration_beats, muted), "
            "remove unwanted events with `midi_delete_events`, and add counter-melody or harmony with `midi_add_notes`.\n"
            "4. Verify the revised part with `midi_read_notes` and explain the musical improvements."
        )

    @server.prompt(
        name="arrange_chord_progression",
        title="Arrange Multi-Track Progression",
        description="Compose a coordinated multi-track arrangement (chords, bass, arp/pad, drums) using voice-led `midi_compose`.",
    )
    def prompt_arrange_chord_progression(
        chords: str = "I, vi, ii7, V7",
        key: str = "C major",
        style: str = "modern pop / lo-fi",
        bars: int = 8,
    ) -> str:
        return (
            f"Arrange a cohesive {bars}-bar {style} section in {key} over chords [{chords}].\n"
            "1. Call `project_overview` to inspect existing tempo, time signature, and instrument tracks.\n"
            "2. Preview harmony voice-leading offline with `midi_compose(chords=..., key=..., pattern='block', dry_run=True)`.\n"
            "3. Ensure tracks and parts exist (`tracks_create` / `part_create`) for Chords, Bass, Top/Arp, and Drums.\n"
            "4. Write complementary layers via `midi_compose`: e.g. `pattern='comp_syncopated'` (octave 3) for keys, "
            "`pattern='bass_octave'` or `'bass_walking'` (octave 1) for bass, `'arp_updown'` (octave 4) for texture, "
            "and `'drum_boom_bap'` / `'drum_four_on_floor'` for drums.\n"
            "5. Add subtle groove/expression (`midi_transform_notes` or `midi_add_controls` CC1/CC11) and verify readback."
        )

    @server.prompt(
        name="master_loudness_check",
        title="Closed-Loop Loudness & Headroom Check",
        description="Audition the active mix, sample live Ticket 6 channel peaks & master LUFS/True Peak, and iteratively adjust levels to target.",
    )
    def prompt_master_loudness_check(target_profile: str = "spotify") -> str:
        return (
            f"Run a closed-loop loudness and headroom check targeting `{target_profile}`.\n"
            "1. Call `project_overview` and `mixer_read` to inspect channels, Stereo Out inserts/limiter, and locators.\n"
            "2. Start playback over the loudest section (`transport_control(action='locate', ...)` -> `action='play'`).\n"
            f"3. Call `mixer_meters_read(scope='both', target_profile='{target_profile}')` twice ~300 ms apart to verify live movement and inspect `mix_diagnosis`.\n"
            "4. Fix any clipping channels (`mixer_edit`) and apply the recommended master/bus trim or limiter adjustment (`plugin_parameters_set`).\n"
            "5. Stop playback (`transport_control(action='stop')`), re-verify once more, and report final Integrated LUFS, True Peak dBTP, and headroom."
        )

    @server.prompt(
        name="export_and_verify_master",
        title="Headless Mixdown, WAV Verify & Safe Save",
        description="Run a complete headless Ticket 4 Audio Mixdown or Render in Place, verify WAV RIFF/SHA integrity, and save safely with Ticket 5.",
    )
    def prompt_export_and_verify_master(directory: str = "", file_stem: str = "master_mix") -> str:
        dir_hint = f" into '{directory}'" if directory else " into an authorized export directory"
        return (
            f"Export '{file_stem}'{dir_hint}, verify audio file integrity, and save the project safely.\n"
            "1. Call `project_overview` to check active locators/time range and verify transport is stopped.\n"
            "2. Capture a clean pre-export baseline with `wav_export_verify(action='baseline', path=...)`.\n"
            "3. Launch windowless export via `audio_export_render(action='mixdown_start', directory=..., file_stem=..., bit_depth='24')`, "
            "then poll with `action='mixdown_poll'` until completion.\n"
            "4. Cross-check output frames, sample rate, duration, and SHA-256 via `wav_export_verify(action='verify', baseline_id=...)`.\n"
            "5. Save a timestamped backup with `project_save(mode='headless_save_copy', target_path=...)` without disturbing the current working file."
        )

    return server


def configure_instance():
    parser = argparse.ArgumentParser(description="Agent-first MCP server for autonomous Cubase 15.0.30 control.")
    parser.add_argument(
        "--mailbox",
        type=Path,
        default=None,
        help="Bridge mailbox folder (defaults to CUBASE_BRIDGE_ROOT or the per-user Cubase MCP/cubase-internals folder).",
    )
    parser.add_argument("--timeout", type=float, default=6.0, help="Seconds to wait per native bridge response.")
    parser.add_argument("--state-dir", type=Path, help="Directory for durable SQLite write recovery journal.")
    parser.add_argument(
        "--media-root",
        type=Path,
        action="append",
        default=[],
        help="Authorized local WAV sample library folder (repeatable).",
    )
    parser.add_argument(
        "--sound-root",
        type=Path,
        action="append",
        default=[],
        help="Sound library folder for media_search/instrument_preset_load (repeatable; default CUBASE_MCP_SOUND_ROOTS and the standard VST3 Presets folders).",
    )
    parser.add_argument("--project-output-root", type=Path, help="Existing folder authorized for Save As copies.")
    parser.add_argument(
        "--project-backup-source",
        type=Path,
        help="Specific existing .cpr authorized for background Auto Save snapshot copies beside it.",
    )
    parser.add_argument("--project-id", help="Pin host tools to one verified project session ID.")
    parser.add_argument(
        "--cubase-exe",
        type=Path,
        default=None,
        help="Optional path to Cubase15.exe used by cubase_launch (defaults to CUBASE_EXE_PATH or auto-discovered Cubase 15).",
    )
    parser.add_argument(
        "--profile",
        choices=("full", "core", "maintenance"),
        default="full",
        help=f"Tool exposure profile: 'full' (all tools), 'core' ({len(_CORE_PROFILE_TOOLS)} workflow tools) or 'maintenance' (full + in-process UI tools).",
    )
    parser.add_argument(
        "--background-only",
        action="store_true",
        help="Disable plugin_load, audio_import, and the legacy Save As fallback.",
    )
    args = parser.parse_args()

    mailbox_root = args.mailbox or discover_default_mailbox()
    if mailbox_root is None:
        parser.error("Specify --mailbox <bridge_dir> or set CUBASE_BRIDGE_ROOT.")
    if not isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--timeout must be finite and positive.")
    if args.project_id is not None and not re.fullmatch(
        r"[1-9][0-9]*\.[1-9][0-9]*\.[1-9a-f][0-9a-f]{0,15}", args.project_id
    ):
        parser.error("--project-id must match <pid>.<thread>.<root_hex> from project_overview.")

    mailbox = NativeMailbox(
        mailbox_root,
        args.timeout,
        journal=RequestJournal(args.state_dir),
        expected_project_id=args.project_id,
    )
    media = LocalMedia(args.media_root)
    studio = CubaseStudio(
        mailbox,
        media,
        project_output_root=args.project_output_root,
        project_backup_source=args.project_backup_source,
        cubase_exe=args.cubase_exe,
        sound_roots=args.sound_root,
    )
    try:
        return create_server(
            studio,
            background_only=args.background_only,
            profile=args.profile,
        ), studio
    except BaseException:
        media.close()
        raise


def main() -> None:
    instance, studio = configure_instance()
    try:
        instance.run(transport="stdio")
    finally:
        studio.media.close()
