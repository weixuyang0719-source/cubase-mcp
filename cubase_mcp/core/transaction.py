"""Deferred exchanges: consecutive native ops of one tool call sent as ONE `transaction:` (bridge build 34+).

How it works
- Inside `deferral()` (server._run opens one per tool call, cubase_batch one per batch) a MailboxSession whose bridge
  advertises `transaction` does not send `session.call(...)` at once: it queues the op and returns a `LazyReply`.
- A LazyReply is a dict that fills itself on first use: ANY access (get, [], in, len, iteration, ==, repr, items...)
  flushes the queue up to and including that op as one transaction and then behaves as the plain reply would have.
  Code that never looks at a reply before issuing the next op therefore batches automatically; code that decides on
  a reply's content flushes exactly there. Adapters keep building the same op strings.
- `ref(reply, "field")` names a field of an earlier, still-queued reply without flushing: it becomes the bridge's
  `${j.field}` (first `"field":` member of reply j), so write + retain pairs can travel together, e.g.
  `session.call(f"retain_x:expected_request_id={ref(w, 'geometry_request_id')}", writes=True)`.
- Semantics stay those of one exchange per op: the transaction is sent with on_error=keep (what ran stays), it stops
  at the first item that is not ok; items after it that do not depend on it are queued again and sent on next use
  (as they would have been sent one by one); items that reference a failed item get a not-run reply.
- Ops that must go alone: undo/redo/history (refused inside a shared transaction), recorded (journaled) writes,
  project open/close/switch, nested transactions. A non-deferrable call flushes the queue first (order is kept).
- Fallback: a bridge without `transaction` (build 33 and older) never defers - every call is one exchange as before.
- One transaction carries <= 256 ops and <= 1 MiB of hex; a full queue flushes itself.
"""
from __future__ import annotations

from contextlib import contextmanager
from contextvars import ContextVar
from dataclasses import dataclass, field
import json
import os
import re
from typing import Any, Callable, Iterator

MAX_ITEMS = 256
MAX_HEX_BYTES = 1 << 20

# operations never deferred (they must run alone or decide what runs next)
_ALONE_PREFIXES = ("undo_", "redo_", "transaction", "read_batch", "apply_to_set", "project_open", "project_close", "project_switch",
                   "project_create", "activate_", "save_project", "status", "dispatch_command", "ui_",
                   "query_command_state")  # build 37: command/UI ops are refused as transaction items
_ALONE_FRAGMENTS = ("history", "_undo", "_redo")
_TOKEN = re.compile(r"\$\{#(\d+)\.([A-Za-z0-9_]+)\}")


# Build 38 rule (coordinator, until build 39): a transaction may carry reads and JOINING writes only. Every adapter
# write here is followed by its own receipt retain (a non-joining op), and build 38 has no one-receipt-per-transaction
# mode, so adapter writes are not deferred unless the bridge keeps one receipt per transaction. Reads still bundle.
JOIN_ONLY = os.environ.get("CUBASE_MCP_TXN_JOIN_ONLY", "0") != "0"  # build 40: non-joining items allowed

# Build 40 (d40 live, build 6b5d4b0ba4e7e8b4): adapter writes verified inside shared transactions with content read-back,
# one Undo and one Redo. Other writes still go one by one. CUBASE_MCP_TXN_ALL_WRITES=1 (or LIVE_ONLY=False) lifts it.
LIVE_WRITES = frozenset({
    "rename_track_by_ref", "set_project_track_color", "edit_audio_event_properties", "edit_audio_event_fades",
    "duplicate_audio_event", "edit_channel_automation_points", "edit_midi_controller_event", "split_midi_part",
    "insert_into_existing_midi_part",
})
LIVE_ONLY = os.environ.get("CUBASE_MCP_TXN_ALL_WRITES", "0") == "0"
# Build 52 prep (x1 under 100 exchanges): these writes may also wait in the queue, ON BUILD 52 ONLY (session.build52,
# set from midi_caps.engine52). The bridge admits any item but nested transactions / read_batch / dispatch / ui_
# (bridge-transaction.inc itemRefusal); what is not yet proven live is each family's own receipt + History inside a
# shared transaction. With a History-backed retain the pair goes as ONE plain write with :retain=1 (build 46);
# create_tracks batches share one transaction (one History entry, no fold). d52 LIVE-PLAN step 4 proves each.
LIVE_WRITES_52 = frozenset({
    "create_tracks", "edit_existing_automation_points", "edit_plugin_automation_points",
    "ensure_channel_automation_lane", "edit_audio_event_geometry", "split_audio_event",
    "delete_audio_events", "import_wav_to_track_headless", "create_midi_part",
})
# Native until build 41: a second item of these families is refused inside the same transaction (the first item's
# receipt gates it), so the queue sends at most one of each per transaction. Marker ops are never deferred at all
# (not in LIVE_WRITES): a rolled-back create_marker leaks its receipt until Cubase restarts (build 40).
ONE_PER_TRANSACTION = frozenset({"edit_channel_automation_points", "create_marker", "edit_marker", "delete_marker"})
# Build 38+: a committed transaction retires the receipts of its items (reply `receipts.retired`). A per-item retain
# queued behind its write is then held back and answered from that reply instead of being sent.
RETIRE_HOLD = os.environ.get("CUBASE_MCP_TXN_RETIRE_HOLD", "1") != "0"
# Build 44 (R31): `read_batch:items=<hex>,...` runs read-only ops in one exchange with no History session, no receipt
# filter and no seal (a reads-only transaction opens all three). The bridge admits only the exact registry in
# bridge-read-only-ops.inc (read_only_ops.json, tools/build_read_only_ops.py); a reads-only queue batch whose ops are
# all listed goes as read_batch when the bridge advertises it, else (or when refused) as a transaction as before.
READ_BATCH = os.environ.get("CUBASE_MCP_READ_BATCH", "1") != "0"
# Build 46: a standalone write may carry `:retain=1` (the bridge retires the NEW receipts of a kind with no earlier
# receipt after a top-level ok:true). Used only for kinds whose change is in Cubase's project History (Edit > Undo
# stays the undo route): NEVER for clip tempo, strip parameters, insert bypass/power/move or plug-in loads, whose
# receipt is their only undo (review R56). Keyed by the paired retain op.
RETAIN_ON_WRITE = os.environ.get("CUBASE_MCP_RETAIN_ON_WRITE", "1") != "0"
HISTORY_BACKED_RETAINS = frozenset({
    "retain_marker_edit", "retain_time_signature_edit", "retain_tempo_edit", "retain_track_rename_by_ref",
    "retain_root_track_rename", "retain_track_color_edit", "retain_project_track_move", "retain_track_folder_creation",
    "retain_track_removal", "retain_midi_part_geometry", "retain_midi_part_split", "retain_midi_parts_glue",
    "retain_midi_part_slip_delta", "retain_midi_part_stretch_content", "retain_existing_midi_part_insert",
    "retain_existing_part_event_delete", "retain_midi_notes_batch_native_planned", "retain_native_note_expression_values",
    "retain_audio_event_geometry", "retain_audio_event_geometry_owned", "retain_duplicate_audio_event",
    "retain_audio_event_properties", "retain_audio_event_fades", "retain_split_audio_event", "retain_deleted_audio_events",
    "retain_crossfade", "retain_channel_automation_points", "retain_channel_automation_curve",
    "retain_channel_automation_lane", "retain_existing_automation_points", "retain_wav_import", "retain_midi_file_import",
})
# Build 46: History entry of a standalone write (its fold_entry) by request id, for undo_edit by request id.
WRITE_ENTRY: dict[str, str] = {}
_READ_ONLY_OPS: frozenset[str] | None = None


def read_batchable(command: str) -> bool:
    """The op of `command` is in the bridge's exact read_batch registry (build 44)."""
    global _READ_ONLY_OPS
    if _READ_ONLY_OPS is None:
        from pathlib import Path
        try:
            data = json.loads(Path(__file__).with_name("read_only_ops.json").read_text(encoding="utf-8"))
            _READ_ONLY_OPS = frozenset(data.get("ops") or ())
        except (OSError, ValueError):
            _READ_ONLY_OPS = frozenset()
    return command.partition(":")[0] in _READ_ONLY_OPS


def encode_read_batch(commands: list[str]) -> str:
    return "read_batch:items=" + ",".join(c.encode("ascii").hex() for c in commands)


def read_items(session: Any, commands: list[str]) -> tuple[dict, list | None]:
    """Read-only items in ONE exchange: read_batch when the bridge advertises it and lists every op (build 44), else a
    read-only transaction (as since d40). Returns (reply, one reply per command or None when not answered as a whole).
    A refused read_batch (nothing ran) is followed by the transaction."""
    if READ_BATCH and "read_batch" in set(getattr(session, "capabilities", None) or ())             and all(read_batchable(c) for c in commands):
        reply = session.call(encode_read_batch(commands), defer=False)
        items = reply.get("items")
        if reply.get("read_batch") is True and isinstance(items, list) and len(items) == len(commands):
            return reply, items
    reply = session.call(encode_transaction(commands, undo=None, label=None, on_error=None))
    items = reply.get("items")
    ok = reply.get("transaction") is True and isinstance(items, list) and len(items) == len(commands)
    return reply, (items if ok else None)


def writes_deferrable(transaction_receipts: bool) -> bool:
    return transaction_receipts or not JOIN_ONLY


def write_deferrable(command: str, transaction_receipts: bool, build52: bool = False) -> bool:
    """May this adapter write wait in the queue (and so share a transaction)?"""
    if transaction_receipts:
        return True
    if JOIN_ONLY:
        return False
    op = command.partition(":")[0]
    return not LIVE_ONLY or op in LIVE_WRITES or (build52 and op in LIVE_WRITES_52)


def receipts_settled(reply: dict) -> bool:
    """A committed transaction whose receipts all retired: nothing of it is left pending, no per-item retain needed."""
    r = reply.get("receipts")
    if reply.get("state") != "committed" or not isinstance(r, dict):
        return False
    before, after = r.get("before"), r.get("after")
    retired = (r.get("retired") if isinstance(r.get("retired"), list) else []) + (
        r.get("retired_between_items") if isinstance(r.get("retired_between_items"), list) else [])
    return (r.get("invariant_held") is True and type(before) is int and type(after) is int and after <= before
            and not r.get("still_pending") and not r.get("kept_pending_not_provably_covered") and bool(retired))


def enabled() -> bool:
    return os.environ.get("CUBASE_MCP_TRANSACTIONS", "1") != "0"


def deferrable(command: str) -> bool:
    op = command.partition(":")[0]
    return not (op.startswith(_ALONE_PREFIXES) or any(f in op for f in _ALONE_FRAGMENTS))


@dataclass
class DeferralScope:
    """One per tool call or batch: options for the transactions sent inside it, and counters."""
    undo: str = "single"
    label: str | None = None
    on_error: str = "keep"     # "rollback" when the scope is one logical edit (one tool call), "keep" for scripts
    transactions: int = 0
    items: int = 0
    plain: int = 0
    read_batches: int = 0  # build 44: reads-only queue batches sent as read_batch
    history: list[dict] = field(default_factory=list)  # per transaction: count, run, undo_mode, one_host_undo_bracket
    # build 42 fold: `history_entry` of each committed one-entry transaction of this scope since the last write the
    # bridge cannot list (`unfoldable` names it). The bridge folds only its own transaction entries (d42 live n3: a
    # create_tracks entry is refused as top_entry_is_not_one_of_this_bridges_listed_transaction_entries), so such a
    # write splits the scope: the entries before it and the write itself stay separate Undo steps (`separate_steps`),
    # the run of transaction entries after it is folded into one.
    entries: list[str] = field(default_factory=list)
    unfoldable: str | None = None
    separate_steps: int = 0
    can_fold: bool = False
    entry_txns: dict[str, list[str]] = field(default_factory=dict)  # History entry -> transaction request ids in it


# Regress d2d: transaction request id -> the History entry it ended in (its own, or the entry a fold made of it), so
# an undo by request id can check that this entry is the top one before it uses Cubase's Undo.
TXN_ENTRY: dict[str, str] = {}


_SCOPE: ContextVar[DeferralScope | None] = ContextVar("cubase_deferral_scope", default=None)
_HEX_ENTRY = re.compile(r"[0-9a-fA-F]{1,16}")
# writes that never push a project History entry of their own (receipt bookkeeping, the fold itself)
_NO_ENTRY_PREFIXES = ("retain_", "acknowledge_", "release_", "reconcile_", "fold_history_entries", "inspect_",
                      "resolve_plugin_parameter_display")  # d54.1: probe set + restore, host_undo_entry false
FOLD = os.environ.get("CUBASE_MCP_FOLD", "1") != "0"


def menu_only(command: str, reply: dict) -> bool:
    """A verified native UI preparation adds no project edit. Unknown outcomes still count."""
    return (command.partition(":")[0] in ("prepare_mixer_routing_destinations", "prepare_plugin_sidechain_sender")
            and reply.get("ok") is True and reply.get("UI_cache_preparation_requested") is True
            and reply.get("menu_preparation_called") is True and reply.get("routing_setter_called") is False
            and type(reply.get("project_writes")) is int and reply["project_writes"] == 0
            and reply.get("same_project_and_history_verified") is True
            and reply.get("controlled_project_state_unchanged") is True
            and reply.get("known_MIDI_payload_snapshot_unchanged") is True)


def note_history(command: str, writes: bool, reply: dict, capabilities: Any = ()) -> None:
    """Every exchange of a write (mailbox._exchange) reports here: a committed transaction with one History entry
    adds its `history_entry`; any other write that may have added an entry makes the scope unfoldable."""
    scope = _SCOPE.get()
    if scope is None or not writes or not isinstance(reply, dict):
        return
    if "fold_history_entries" in set(capabilities or ()):
        scope.can_fold = True
    op = command.partition(":")[0]
    if op.startswith(_NO_ENTRY_PREFIXES) or menu_only(command, reply):
        return
    if op == "transaction":
        state, n = reply.get("state"), reply.get("undo_entries")
        entry = reply.get("history_entry")
        if state == "committed" and n == 1 and isinstance(entry, str) and _HEX_ENTRY.fullmatch(entry):
            if entry not in scope.entries:
                scope.entries.append(entry)
            if reply.get("id") is not None:
                TXN_ENTRY[str(reply["id"])] = entry
                scope.entry_txns.setdefault(entry, []).append(str(reply["id"]))
        elif state == "rolled_back" or (state == "committed" and n == 0):
            pass                                  # nothing of it is left in the History
        else:
            _split(scope, f"transaction state={state!r} undo_entries={n!r}", n if type(n) is int and n > 0 else 1)
        return
    if reply.get("ok") is not True and reply.get("write_attempted") is False:
        return                                    # refused before writing
    entry = reply.get("fold_entry")
    if (reply.get("fold_entry_registered") is True and isinstance(entry, str) and _HEX_ENTRY.fullmatch(entry)
            and reply.get("ok") is True):
        # build 45+: a standalone write registered its one new History entry as foldable (and as ours)
        if entry not in scope.entries:
            scope.entries.append(entry)
        if reply.get("id") is not None:
            WRITE_ENTRY[str(reply["id"])] = entry
            TXN_ENTRY[str(reply["id"])] = entry
            scope.entry_txns.setdefault(entry, []).append(str(reply["id"]))
        return
    _split(scope, op, 1)


def _split(scope: DeferralScope, why: str, steps: int) -> None:
    """A write whose History entry the bridge cannot list: what came before it can no longer join what comes after."""
    scope.separate_steps += len(scope.entries) + steps
    scope.entries = []
    scope.entry_txns = {}
    scope.unfoldable = why


def fold_label(label: str | None) -> str:
    """1..200 printable characters, never a Cubase stock label: always prefixed 'MCP '."""
    text = "".join(ch for ch in (label or "") if ch.isprintable()).strip() or "edits"
    if not text.startswith("MCP"):
        text = f"MCP {text}"
    return text[:200]


def handoff() -> None:
    scope = current()
    if scope is not None and scope.entries:
        _split(scope, "manual_handoff", 0)


def fold_wire(entries: list[str], label: str | None) -> str:
    if len(entries) < 2 or len(set(entries)) != len(entries) or not all(_HEX_ENTRY.fullmatch(e) for e in entries):
        raise ValueError("fold_history_entries needs two or more distinct hex History entry ids.")
    return f"fold_history_entries:entries={','.join(entries)}:label={fold_label(label).encode('utf-8').hex()}"


def fold_plan(scope: DeferralScope | None) -> dict[str, Any] | None:
    """What a fold at the end of `scope` would do: None = nothing to fold; {'skipped': why} = not folded."""
    if scope is None or len(scope.entries) < 2:
        return None
    if not FOLD:
        return {"skipped": "CUBASE_MCP_FOLD=0", "entries": len(scope.entries)}
    if not scope.can_fold:
        return {"skipped": "the bridge has no fold_history_entries", "entries": len(scope.entries)}
    if scope.unfoldable:
        return {"entries": list(scope.entries), "after": scope.unfoldable, "separate_steps": scope.separate_steps}
    return {"entries": list(scope.entries)}


def fold_result(scope: DeferralScope, reply: dict) -> dict[str, Any]:
    """Read the fold reply; on success the scope keeps only the resulting entry. Nothing is assumed."""
    keys = ("ok", "folded", "entries_listed", "entries_before", "entries_after", "resulting_entry", "label", "error",
            "blocking_position_from_top")
    out = {k: reply.get(k) for k in keys if reply.get(k) is not None}
    if reply.get("ok") is True and reply.get("folded") is True and isinstance(reply.get("resulting_entry"), str):
        new = reply["resulting_entry"]
        ids = [t for ts in scope.entry_txns.values() for t in ts]
        for t in ids:
            TXN_ENTRY[t] = new
        scope.entries = [new]
        scope.entry_txns = {new: ids}
        # Undo steps this scope left in the History: the folded entry plus writes the bridge cannot fold
        out["undo_steps"] = 1 + scope.separate_steps
        if scope.unfoldable:
            out["not_folded"] = f"{scope.separate_steps} earlier step(s) up to and including {scope.unfoldable}"
    return out


def current() -> DeferralScope | None:
    return _SCOPE.get()


@contextmanager
def deferral(*, undo: str = "single", label: str | None = None, on_error: str = "keep") -> Iterator[DeferralScope]:
    outer = _SCOPE.get()
    if outer is not None:  # a tool call inside a batch shares the batch's scope
        yield outer
        return
    scope = DeferralScope(undo=undo, label=label, on_error=on_error)
    token = _SCOPE.set(scope)
    try:
        yield scope
    finally:
        _SCOPE.reset(token)


# ---- lazy replies -------------------------------------------------------------------------------------------------

class LazyReply(dict):
    """A reply not received yet. First use sends the queue up to this op, then it is the plain reply dict."""

    __slots__ = ("_queue", "_gid", "_command", "_resolved", "_raise")

    def __init__(self, queue: "TransactionQueue", gid: int, command: str) -> None:
        # one placeholder member: C-level readers that look only at the size (json's encoder) take the items() path,
        # which forces the reply, instead of writing "{}"
        super().__init__({"__pending_native_reply__": True})
        self._queue, self._gid, self._command = queue, gid, command
        self._resolved = False
        self._raise: BaseException | None = None

    # resolution ------------------------------------------------------------------------------------------------
    def _fill(self, reply: dict, error: BaseException | None = None) -> None:
        dict.clear(self)
        dict.update(self, reply)
        self._resolved, self._raise = True, error

    def _force(self) -> None:
        if not self._resolved:
            self._queue.flush_through(self._gid)
        if self._raise is not None:
            error, self._raise = self._raise, None
            raise error

    @property
    def pending(self) -> bool:
        return not self._resolved

    # every read path forces -----------------------------------------------------------------------------------
    def __getitem__(self, key):
        self._force()
        return dict.__getitem__(self, key)

    def get(self, key, default=None):
        self._force()
        return dict.get(self, key, default)

    def __contains__(self, key):
        self._force()
        return dict.__contains__(self, key)

    def __iter__(self):
        self._force()
        return dict.__iter__(self)

    def __len__(self):
        self._force()
        return dict.__len__(self)

    def keys(self):
        self._force()
        return dict.keys(self)

    def values(self):
        self._force()
        return dict.values(self)

    def items(self):
        self._force()
        return dict.items(self)

    def copy(self):
        self._force()
        return dict(dict.items(self))

    def __eq__(self, other):
        self._force()
        return dict.__eq__(self, other)

    def __ne__(self, other):
        return not self.__eq__(other)

    __hash__ = None  # type: ignore[assignment]

    def __repr__(self):
        self._force()
        return dict.__repr__(self)

    def __reduce_ex__(self, protocol):  # copy / deepcopy / pickle see the plain reply
        self._force()
        return (dict, (dict(dict.items(self)),))


def ref(reply: Any, name: str) -> str:
    """A field of an earlier reply as text for the next op: `${j.field}` while that reply is still queued (no flush),
    the value itself once it is known."""
    if isinstance(reply, LazyReply) and not reply._resolved:
        return f"${{#{reply._gid}.{name}}}"
    value = first_field(dict(dict.items(reply)) if isinstance(reply, dict) else {}, name)
    if value is None:
        raise KeyError(f"The reply has no field {name!r}.")
    return value


def first_field(reply: dict, name: str) -> str | None:
    """The bridge's rule: the first `"name":` member of the reply text, strings without quotes, scalars verbatim."""
    text = json.dumps(reply, ensure_ascii=False, separators=(",", ":"))
    key = f'"{name}":'
    at = text.find(key)
    if at < 0:
        return None
    rest = text[at + len(key):]
    if rest.startswith('"'):
        end, i = None, 1
        while i < len(rest):
            if rest[i] == "\\":
                i += 2
                continue
            if rest[i] == '"':
                end = i
                break
            i += 1
        return None if end is None else rest[1:end]
    m = re.match(r"[^,}\]]+", rest)
    value = m.group(0) if m else ""
    return None if not value or value == "null" else value


# ---- wire --------------------------------------------------------------------------------------------------------

def encode_transaction(ops: list[str], *, undo: str | None = "single", label: str | None = None,
                       on_error: str | None = "keep") -> str:
    if not 1 <= len(ops) <= MAX_ITEMS:
        raise ValueError(f"A transaction carries 1..{MAX_ITEMS} ops.")
    items = ",".join(op.encode("ascii").hex() for op in ops)
    tail = ""
    if undo:
        tail += f":undo={undo}"
    if label:
        tail += ":label=" + label.encode("utf-8").hex()
    if on_error:
        tail += f":on_error={on_error}"
    return f"transaction:items={items}{tail}"


def encode_apply_to_set(targets: list[str], template: str, *, undo: str | None = "single", label: str | None = None,
                        on_error: str | None = "keep") -> str:
    if "${target}" not in template:
        raise ValueError("The template must contain ${target}.")
    if not 1 <= len(targets) <= MAX_ITEMS:
        raise ValueError(f"apply_to_set takes 1..{MAX_ITEMS} targets.")
    tail = (f":undo={undo}" if undo else "") + (":label=" + label.encode("utf-8").hex() if label else "")
    tail += f":on_error={on_error}" if on_error else ""
    return f"apply_to_set:targets={','.join(targets)}:template={template.encode('ascii').hex()}{tail}"


_OLD_BRIDGE_OPTION_ERRORS = ("transaction_unknown_or_repeated_trailing_field", "transaction_unknown_trailing_field")


# ---- the queue ---------------------------------------------------------------------------------------------------

@dataclass
class _Item:
    gid: int
    command: str
    writes: bool
    lazy: LazyReply
    deps: frozenset[int]
    retain: bool = False   # a per-item receipt retain: skipped when the bridge keeps one receipt per transaction
    keep: bool = False     # forces on_error=keep for the transaction that carries it
    record: Any = None     # a journaled write (mailbox.RecordedWrite): at most one per transaction


class TransactionQueue:
    """Ops of one MailboxSession waiting to be sent. `send(command, writes)` is the session's plain exchange."""

    def __init__(self, send: Callable[[str, bool], dict], after_item: Callable[[str, bool, dict], BaseException | None],
                 scope: DeferralScope | None) -> None:
        self._send = send
        self._after_item = after_item  # per-item bookkeeping (tool writes, caches); returns an error to raise on use
        self.scope = scope
        self.items: list[_Item] = []
        self._next = 1
        self._resolved: dict[int, LazyReply] = {}
        self._failed: set[int] = set()
        self._options = True  # cleared when the bridge does not know undo/on_error (build 34)
        # Build 37 direction: one receipt for the whole transaction, items leave none -> per-item retains are skipped.
        # Detected from the advertised op or from a transaction reply (tolerant of both forms).
        self.transaction_receipts = False
        self.read_batch = False  # build 44: set by the session when the bridge advertises read_batch
        self.retain_on_write = False  # build 46: standalone writes take :retain=1 (set by the session)

    @property
    def pending(self) -> bool:
        return bool(self.items)

    @property
    def pending_writes(self) -> bool:
        return any(item.writes for item in self.items)

    def add(self, command: str, writes: bool, *, retain: bool = False, after: int | None = None,
            record: Any = None) -> LazyReply:
        deps = frozenset(int(g) for g, _ in _TOKEN.findall(command)) | ({after} if after else set())
        if any(d >= self._next for d in deps):
            raise ValueError("A reference names a later op.")
        op = command.partition(":")[0]
        if op in ONE_PER_TRANSACTION and any(i.command.partition(":")[0] == op for i in self.items):
            self.flush()  # native (build 40): same-family items block each other inside one transaction
        gid = self._next
        self._next += 1
        lazy = LazyReply(self, gid, command)
        item = _Item(gid, command, writes, lazy, deps, retain, record=record)
        if self.items and (len(self.items) >= MAX_ITEMS or self._hex_size(self.items + [item]) > MAX_HEX_BYTES
                           or (record is not None and any(i.record is not None for i in self.items))):
            self.flush()  # the journal keys one recorded write per transaction (by the transaction's request id)
        self.items.append(item)
        return lazy

    @staticmethod
    def _hex_size(items: list[_Item]) -> int:
        return sum(2 * len(i.command) + 1 for i in items)

    def discard(self, why: str) -> None:
        for item in self.items:
            self._not_run(item, why)
        self.items = []

    def flush_through(self, gid: int) -> None:
        while any(i.gid <= gid for i in self.items):
            self.flush()

    def flush(self) -> None:
        """Send everything queued (one transaction; or one exchange per op on fallback)."""
        while self.items:
            batch = self.items[:MAX_ITEMS]
            self._send_batch(batch)
            if not any(i.lazy._resolved for i in batch):  # no progress (should not happen): first op alone
                self._plain(batch[0], self._resolve_tokens(batch[0], {}) or batch[0].command)
            self.items = [i for i in self.items if not i.lazy._resolved]
            # items after a failed one that do not depend on it are still queued: they go next, as one by one they
            # would have been sent anyway

    # ------------------------------------------------------------------------------------------------------------
    def _resolve_tokens(self, item: _Item, position: dict[int, int]) -> str | None:
        """Rewrite #gid tokens: queued in this transaction -> ${j.field}; known -> the value. None: a dependency failed."""
        failed = False

        def swap(m: re.Match) -> str:
            nonlocal failed
            gid, name = int(m.group(1)), m.group(2)
            if gid in position:
                return f"${{{position[gid]}.{name}}}"
            done = self._resolved.get(gid)
            value = first_field(dict(dict.items(done)), name) if done is not None and gid not in self._failed else None
            if value is None:
                failed = True
                return ""
            return value

        text = _TOKEN.sub(swap, item.command)
        return None if failed else text

    def _not_run(self, item: _Item, why: str) -> None:
        item.lazy._fill({"ok": False, "executed": False, "submitted": False, "error": why, "deferred_not_run": True})
        self._failed.add(item.gid)
        self._resolved[item.gid] = item.lazy

    def _send_batch(self, batch: list[_Item]) -> int:
        if (RETAIN_ON_WRITE and self.retain_on_write and len(batch) == 2 and batch[0].writes and not batch[0].retain
                and batch[0].record is None and batch[1].retain and batch[1].deps == {batch[0].gid}
                and not (batch[0].deps & self._failed) and not self.transaction_receipts
                and batch[1].command.partition(":")[0] in HISTORY_BACKED_RETAINS):
            op = self._resolve_tokens(batch[0], {})
            if op is not None and "${" not in op and ":retain=" not in op:
                # build 46: exactly one History-backed write and its retain: one plain exchange with :retain=1
                self._write_with_retain_flag(batch[0], op, batch[1])
                return len(batch)
        # an item whose dependency already failed never goes out
        position: dict[int, int] = {}
        ops: list[str] = []
        members: list[_Item] = []
        held: list[_Item] = []  # retains whose write rides in this transaction: answered from its receipts
        # d40 live: a write later in the same transaction may need its predecessor's receipt released first (a
        # second Duplicate chunk: fresh_active_project_and_empty_mutation_receipts_required). Only retains after the
        # last write are held; earlier ones ride in the transaction as before.
        # DeepSeek d4 (build 44): a bracketed transaction retires earlier items' receipts BEFORE each later item
        # (reply receipts.retired_between_items, native build 41 B), so a retain riding between two writes finds no
        # receipt (exact_audio_duplicate_receipt_identity_required_no_control) and fails the transaction. Every retain
        # whose write is in this batch is held (unless a later item needs its reply) and answered from the receipts.
        referenced = {d for it in batch for d in it.deps}
        for k, item in enumerate(batch):
            if item.retain and self.transaction_receipts:
                item.lazy._fill({"ok": True, "receipt_released": True, "retained_by_transaction": True,
                                 "deferred_not_run": True})
                self._resolved[item.gid] = item.lazy
                continue
            if (item.retain and RETIRE_HOLD and item.deps and item.deps <= position.keys()
                    and item.gid not in referenced):
                held.append(item)
                continue
            if item.deps & self._failed:
                self._not_run(item, "not_run_referenced_item_failed")
                continue
            text = self._resolve_tokens(item, position)
            if text is None:
                self._not_run(item, "not_run_referenced_field_absent")
                continue
            position[item.gid] = len(ops) + 1
            ops.append(text)
            members.append(item)
        if not members:
            return len(batch)
        if (READ_BATCH and self.read_batch and not held
                and all(not m.writes and not m.retain and m.record is None for m in members)
                and all(read_batchable(op) for op in ops)):
            if len(members) == 1 and "${" not in ops[0]:
                self._plain(members[0], ops[0])
                return len(batch)
            if self._send_read_batch(members, ops):
                return len(batch)
            # refused as a whole (nothing ran): the same reads go as a transaction, as before build 44
        if len(members) == 1 and not any("${" in op for op in ops) and not self.transaction_receipts and not held:
            self._plain(members[0], ops[0])
            return len(batch)

        scope = self.scope
        on_error = (("keep" if any(m.keep for m in members) else scope.on_error) if scope else "keep")             if self._options else None
        command = encode_transaction(ops, undo=scope.undo if scope and self._options else None,
                                     label=scope.label if scope and self._options else None,
                                     on_error=on_error)
        recorded = next((m for m in members if m.record is not None), None)
        try:
            if recorded is not None:
                from .mailbox import TransactionRecord
                retain = next((m for m in members if m.retain and recorded.gid in m.deps), None)
                reply = self._send(command, any(m.writes for m in members), TransactionRecord(
                    recorded.record, recorded.command.partition(":")[0], position[recorded.gid],
                    position[retain.gid] if retain is not None else None))
            else:
                reply = self._send(command, any(m.writes for m in members))
        except BaseException as exc:  # the whole exchange failed: every member gets that error on use
            for m in members:
                m.lazy._fill({"ok": False, "executed": "unknown", "error": str(exc)}, exc)
                self._failed.add(m.gid)
                self._resolved[m.gid] = m.lazy
            return len(batch)
        if reply.get("error") in _OLD_BRIDGE_OPTION_ERRORS and self._options and reply.get("transaction") is not True:
            self._options = False  # build 34: no undo/on_error/label fields; same ops again without them
            return self._send_batch(batch)
        if reply.get("transaction") is not True or not isinstance(reply.get("items"), list):
            # refused as a whole (nothing ran): send these ops one by one, as before
            for m, op in zip(members, ops):
                if "${" in op:
                    op = self._resolve_tokens(m, {}) or op
                self._plain(m, op)
            return len(batch)
        if scope is not None:
            scope.transactions += 1
            scope.items += len(members)
            scope.history.append({k: reply.get(k) for k in ("count", "run", "ok_count", "failed_at", "items_us",
                                                            "undo_mode", "one_host_undo_bracket", "undo_entries")})
        if reply.get("transaction_receipt") or reply.get("receipt_mode") == "transaction":
            self.transaction_receipts = True
        replies = reply["items"]
        state = reply.get("state")  # build 37: committed | rolled_back | anything else = outcome not proven
        rolled_back = reply.get("rolled_back") is True or state == "rolled_back"
        # Live d49/d50 (owner: recording never blocks): during a take the bridge cannot bracket History. A transaction
        # whose items all ran is "applied_unbracketed_while_recording" (reply ok:true; each item verified by read-back);
        # one whose later item failed is "partially_applied_unbracketed_while_recording" (nothing is rolled back; the
        # bridge lists what stays applied and what has an unknown effect, 1-based). Neither is an unknown outcome as a
        # whole; only items_effect_unknown_while_recording are.
        take = state in _TAKE_STATES and reply.get("host_fault") is None
        take_unknown = {str(k) for k in (reply.get("items_effect_unknown_while_recording") or [])} if take else set()
        unknown = (reply.get("host_fault") is not None) or (
            isinstance(state, str) and state not in ("committed", "rolled_back") and not take)
        base = {k: reply.get(k) for k in ("id", "pid", "thread", "protocol") if k in reply}
        meta = {"transaction_request_id": reply.get("id"), "transaction_undo_mode": reply.get("undo_mode")}
        if state is not None:
            meta["transaction_state"] = state
        if rolled_back and not unknown:
            meta["transaction_rolled_back"] = True  # nothing of this transaction stayed (on_error=rollback)
        if unknown:
            # a named protection: the write result is truly unknown (fault, drift, incomplete rollback). Nothing is
            # undone on top of it; the reply says what Cubase reported.
            meta.update(transaction_outcome_unknown=True, transaction_host_fault=reply.get("host_fault"),
                        transaction_undo_available=reply.get("undo_available"))
        if take:
            meta.update(transaction_recording=True, undo_bracket="unavailable_while_recording",
                        items_left_applied_while_recording=reply.get("items_left_applied_while_recording"))
        if scope is not None and scope.undo == "single" and isinstance(reply.get("undo_entries"), int)                 and reply["undo_entries"] > 1:
            meta["transaction_history_entries"] = reply["undo_entries"]  # N7: not folded into one entry
        for index, (m, item_reply) in enumerate(zip(members, replies), 1):
            body = item_reply if isinstance(item_reply, dict) else {"ok": False, "error": "invalid_item_reply"}
            body = {**base, **body, **meta}
            if str(index) in take_unknown and m.writes:
                body.update(ok=False, executed="unknown", error="take_effect_unknown_while_recording")
            if unknown and m.writes:
                body.update(ok=False, executed="unknown",
                            error=f"transaction_outcome_unknown:{state or 'host_fault'}")
            error = None if rolled_back else self._after_item(m.command, m.writes, body)
            m.lazy._fill(body, error)
            self._resolved[m.gid] = m.lazy
            if body.get("ok") is not True:
                self._failed.add(m.gid)
        # members not run (stopped at failed_at): those depending on a failed item are not run, the rest stay queued
        for m in members[len(replies):]:
            if rolled_back:
                self._not_run(m, "not_run_transaction_rolled_back")  # one logical edit: nothing of it is resent
            elif m.deps & self._failed:
                self._not_run(m, "not_run_referenced_item_failed")
        if rolled_back:
            for m in members[:len(replies)]:
                self._failed.add(m.gid)
        # a take keeps no receipts (take_applied: receipt_kept false): the held retains have nothing to release
        take_clean = take and all(take_applied(r) for m, r in zip(members, replies)
                                  if m.writes and isinstance(r, dict) and r.get("ok") is True)
        settled = not unknown and not rolled_back and (receipts_settled(reply) or take_clean)
        for h in held:
            if h.deps & self._failed:
                self._not_run(h, "not_run_referenced_item_failed")
            elif settled and all(d in self._resolved for d in h.deps):
                # the transaction retired its items' receipts: the per-item retain would find nothing to release
                # d40 live: callers read the retain reply's id (retain_request_id; it is the transaction's) and
                # compare the request ids a retain echoes (rename: mutation_request_id). Echo them from the retain
                # wire as it would have been sent (references resolved from the committed write replies).
                text = self._resolve_tokens(h, {}) or ""
                echo = {k: v for k, v in (p.partition("=")[::2] for p in text.split(":")[1:] if "=" in p)
                        if k.endswith("request_id")}
                h.lazy._fill({**base, **echo, "ok": True, "receipt_released": True, "retained_by_transaction": True,
                              "deferred_not_run": True,
                              "retired": list(((reply.get("receipts") or {}).get("retired")) or []),
                              **({"recording_note": TAKE_NOTE} if take_clean else {})})
                self._resolved[h.gid] = h.lazy
            # else: left queued; the next flush sends it on its own (as before)
        return len(batch)

    def _write_with_retain_flag(self, item: _Item, op: str, retain: _Item) -> None:
        """Build 46: one History-backed write and its receipt retain as ONE plain exchange (`:retain=1`). The retain
        is answered from the write reply when the bridge retired this write's receipt; otherwise (kept: an earlier
        receipt of that kind, a refusal, an unknown result) it stays queued and is sent on its own as before."""
        self._plain(item, f"{op}:retain=1")
        reply = dict(dict.items(item.lazy)) if item.lazy._resolved else {}
        entry = reply.get("fold_entry")
        if reply.get("fold_entry_registered") is True and isinstance(entry, str) and reply.get("id") is not None:
            WRITE_ENTRY[str(reply["id"])] = entry
        retained = reply.get("retained")
        if (reply.get("ok") is True and reply.get("retain_requested") is True and isinstance(retained, list) and retained
                and not reply.get("retain_kept")):
            text = self._resolve_tokens(retain, {}) or ""
            echo = {k: v for k, v in (p.partition("=")[::2] for p in text.split(":")[1:] if "=" in p)
                    if k.endswith("request_id")}
            base = {k: reply.get(k) for k in ("id", "pid", "thread", "protocol") if k in reply}
            retain.lazy._fill({**base, **echo, "ok": True, "receipt_released": True, "retained_by_write": True,
                               "deferred_not_run": True, "retired": list(retained)})
            self._resolved[retain.gid] = retain.lazy
        # else: the retain stays queued; the next flush sends it on its own

    def _send_read_batch(self, members: list[_Item], ops: list[str]) -> bool:
        """Reads only, every op in the registry: one read_batch exchange. False: refused as a whole, nothing ran."""
        try:
            reply = self._send(encode_read_batch(ops), False)
        except BaseException as exc:  # the whole exchange failed: every member gets that error on use
            for m in members:
                m.lazy._fill({"ok": False, "executed": "unknown", "error": str(exc)}, exc)
                self._failed.add(m.gid)
                self._resolved[m.gid] = m.lazy
            return True
        replies = reply.get("items")
        if reply.get("read_batch") is not True or not isinstance(replies, list):
            return False
        if self.scope is not None:
            self.scope.read_batches += 1
            self.scope.items += len(members)
        base = {k: reply.get(k) for k in ("id", "pid", "thread", "protocol") if k in reply}
        meta = {"read_batch_request_id": reply.get("id")}
        for m, item_reply in zip(members, replies):
            body = item_reply if isinstance(item_reply, dict) else {"ok": False, "error": "invalid_item_reply"}
            body = {**base, **body, **meta}
            m.lazy._fill(body, self._after_item(m.command, False, body))
            self._resolved[m.gid] = m.lazy
            if body.get("ok") is not True:
                self._failed.add(m.gid)
        for m in members[len(replies):]:  # after a host fault the bridge runs nothing further
            self._not_run(m, "not_run_read_batch_stopped_after_host_fault" if reply.get("host_fault") is True
                          else "not_run_read_batch_incomplete")
        return True

    def _plain(self, item: _Item, op: str) -> None:
        if self.scope is not None:
            self.scope.plain += 1
        try:
            reply = self._send(op, item.writes, item.record) if item.record is not None else self._send(op, item.writes)
        except BaseException as exc:
            item.lazy._fill({"ok": False, "executed": "unknown", "error": str(exc)}, exc)
            self._failed.add(item.gid)
            self._resolved[item.gid] = item.lazy
            return
        error = self._after_item(op, item.writes, reply)
        item.lazy._fill(reply, error)
        self._resolved[item.gid] = item.lazy
        if reply.get("ok") is not True:
            self._failed.add(item.gid)


def bundle_reads(session: Any, commands: list[str]) -> list[dict]:
    """The reads a tool needs, as one exchange when the bridge has transactions (else one by one)."""
    replies = [session.call(c, defer=True) for c in commands]
    for r in replies:
        if isinstance(r, LazyReply):
            r._force()
            break
    return [dict(dict.items(r)) if isinstance(r, LazyReply) else r for r in replies]


def rolled_back(reply: Any) -> bool:
    """The op ran inside a transaction that was rolled back as a whole: nothing of it stayed, nothing to undo."""
    return isinstance(reply, dict) and reply.get("transaction_rolled_back") is True


def outcome_unknown(reply: Any) -> bool:
    """Build 37: the transaction's state was not committed/rolled_back (or a host fault): the write result is unknown.
    Nothing is undone on top of it; the caller reports Cubase's state."""
    return isinstance(reply, dict) and reply.get("transaction_outcome_unknown") is True


def unknown_text(reply: dict) -> str:
    return (f"Cubase reported transaction state {reply.get('transaction_state')!r}"
            + (f" (host fault {reply.get('transaction_host_fault')!r})" if reply.get("transaction_host_fault") else "")
            + "; whether this edit stayed is not proven, so nothing was undone on top of it. Check with a read, "
              "or ask the user to look at Edit > History.")


def pre_retain(session: Any, reply: Any, build: Callable[[Callable[[str], str]], str]) -> "LazyReply | None":
    """Queue the receipt retain of a write that is still queued, with its fields by reference, so write and retain
    travel in one transaction. Returns None when the write already ran (fallback: the adapter settles as before).
    `build(field)` gets a function that names a field of the write reply."""
    if not isinstance(reply, LazyReply) or not reply.pending:
        return None
    queue = reply._queue
    if queue.transaction_receipts:  # one receipt per transaction: the item leaves none to retain
        return {"ok": True, "receipt_released": True, "retained_by_transaction": True, "id": None}  # type: ignore[return-value]
    command = build(lambda name: ref(reply, name))
    return queue.add(command, True, retain=True, after=reply._gid)  # never runs without its write


_TAKE_STATES = ("applied_unbracketed_while_recording", "partially_applied_unbracketed_while_recording")


def take_applied(reply: Any) -> bool:
    """Live d49 take (build 46+ take paths): a write made while Cubase records answers ok:true with
    undo_bracket "unavailable_while_recording", verified_by "content_read_back" and receipt_kept:false. The edit is
    applied and verified by content; it has no receipt to retain and no bridge undo (it is inside the take's History
    group: Cubase Edit > Undo after the take reverts it together with the take). Never undo such an edit."""
    return (isinstance(reply, dict) and reply.get("ok") is True and reply.get("recording") is True
            and reply.get("undo_bracket") == "unavailable_while_recording"
            and reply.get("verified_by") == "content_read_back" and reply.get("receipt_kept") is False
            and reply.get("take_effect_unknown") is not True and reply.get("effect_unknown_no_receipt") is not True
            and reply.get("cubase_did_not_apply_while_recording") is not True)


TAKE_NOTE = ("Applied during a recording take: Cubase verified it by reading the content back. It has no separate "
             "undo while the take runs; after the take, Cubase Edit > Undo reverts it together with the take.")


def retained(kept: Any) -> bool:
    return isinstance(kept, dict) and kept.get("ok") is True and kept.get("receipt_released") is True


def by_transaction(kept: Any) -> bool:
    """Build 37 form: the transaction kept one receipt for all its items; the per-item retain never ran."""
    return isinstance(kept, dict) and kept.get("retained_by_transaction") is True


def settled_text(reply: Any) -> str | None:
    """The answer for a write whose transaction did not commit, else None."""
    if outcome_unknown(reply):
        return unknown_text(reply)
    if rolled_back(reply):
        return (str(reply.get("error") or "Cubase refused part of this edit")
                + " - the whole edit was rolled back; nothing changed.")
    return None


def force(reply: Any) -> Any:
    """Send the queue through this reply now (inside the caller's try, so its exceptions are caught there)."""
    if isinstance(reply, LazyReply):
        reply._force()
    return reply


def queued_write(session: Any, command: str, checkpoint: Callable[[], None] | None = None, *,
                 after: Any = None, keep: bool = False, record: Any = None) -> Any:
    """A write that may wait in the queue (real MailboxSession); test doubles get the plain call.
    after: an earlier queued reply this write must not run without (sequential stop-at-first-refusal);
    keep: the transaction carrying it uses on_error=keep (families outside the shared edit aggregate, e.g. MixConsole
    controls, are not rolled back by Cubase, so the reply must report exactly what stayed)."""
    extra = {"record": record} if record is not None else {}  # a journaled write: keyed by its transaction
    if hasattr(type(session), "_deferral_queue"):
        reply = session.call(command, writes=True, checkpoint=checkpoint, defer=True, **extra)
        if isinstance(reply, LazyReply) and reply.pending:
            item = next(i for i in reply._queue.items if i.lazy is reply)
            if isinstance(after, LazyReply) and after._queue is reply._queue:
                item.deps = item.deps | {after._gid}
            item.keep = keep
        return reply
    return session.call(command, writes=True, checkpoint=checkpoint, **extra)


def _usable(pre: Any) -> bool:
    return isinstance(pre, dict) and (pre.get("deferred_not_run") is not True or retained(pre))


def write_with_retain(session: Any, command: str, build: Callable[[Callable[[str], str]], str],
                      checkpoint: Callable[[], None] | None = None) -> tuple[Any, Any]:
    """Write + its receipt retain in one transaction when available. Returns (write reply, retain reply or None)."""
    reply = queued_write(session, command, checkpoint)
    pre = pre_retain(session, reply, build)
    force(reply)
    return reply, pre


def retain_now(session: Any, pre: Any, command: str) -> Any:
    """The retain reply: the one that ran in the write's transaction, else this retain sent now (as before)."""
    return pre if _usable(pre) else session.call(command, writes=True)


def undo_unless(session: Any, reply: Any, pre: Any, command: str) -> Any:
    """Undo an unverified write - unless its transaction was rolled back (nothing stayed) or its receipt was already
    retained in the same transaction (an undo would then step another history entry)."""
    if rolled_back(reply) or retained(pre) or (isinstance(reply, dict) and reply.get("transaction_outcome_unknown")):
        return {}
    return session.call(command, writes=True)
