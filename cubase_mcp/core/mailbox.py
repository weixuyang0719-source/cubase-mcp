"""Transport for the existing Windows bridge. Product tools use a typed host adapter."""

from collections.abc import Callable
from contextlib import contextmanager, suppress
from dataclasses import dataclass
import json
import msvcrt
import os
from pathlib import Path
import re
import sqlite3
from tempfile import NamedTemporaryFile
from threading import Lock
from time import monotonic, sleep, time_ns

from . import batch_scope
from . import cooperation
from .reply_stream import read_object
from . import transaction as _txn
from typing import Iterator

from .prewrite_refusals import PreWriteRefusal, current_tool_writes, is_prewrite_refusal, refusal_for
from .recovery import OriginalRequest, classify_recorded_response
from .request_journal import JournalEntry, RequestJournal


class BridgeError(RuntimeError):
    def __init__(self, message: str, *, outcome: str = "not_submitted", request_id: int | None = None,
                 pending_batch: dict | None = None) -> None:
        super().__init__(message)
        self.outcome = outcome
        self.request_id = request_id
        self.pending_batch = pending_batch


MODAL_REFUSAL = "host_or_plugin_modal_dialog_up_write_refused"


class ModalDialogUp(RuntimeError):
    """A single native request was refused before dispatch. This says nothing about
    preceding requests or who opened the dialog. Never infer permission to answer it."""

    def __init__(self, request_id: int, reply: dict) -> None:
        raw = reply.get("modal_windows")
        self.dialogs = [w for w in raw if isinstance(w, dict)] if isinstance(raw, list) else []
        self.names = [str(w.get("title") or w.get("class") or "untitled") for w in self.dialogs]
        names = ", ".join(map(repr, self.names)) or "a dialog"
        super().__init__(f"Cubase busy (modal_dialog_open): {names}. Request {request_id} was not submitted. "
                         "Leave the dialog to the user. Wait for the user to finish before resuming.")
        self.outcome = "not_submitted"
        self.request_id = request_id
        self.pending_batch = None


@dataclass(frozen=True)
class HostIdentity:
    pid: int
    thread: int


@dataclass(frozen=True)
class RecordedWrite:
    project_root: str
    part_id: str
    expected: dict


@dataclass(frozen=True)
class TransactionRecord:
    """Pass 4: a recorded write sent as item `item_index` of a `transaction:` exchange. The journal keys it by the
    transaction's request id (its archive is the transaction reply); retain_index names its retain item, if any."""
    write: RecordedWrite
    operation: str
    item_index: int
    retain_index: int | None = None


# d55 Round 23 R99 / STOP 7: replies are parsed strictly. A duplicate key or a NaN/Infinity token is a bridge bug: the
# reply is still used (last key wins, as before) but the violation is recorded here once per reply, so a live run can
# stop at the first one. A reply that is not JSON at all is answered at once as a bridge bug (see _unparsable_reply).
REPLY_FAULTS: list[dict] = []
_FAULT_SEEN: set = set()


class _StrictViolation(ValueError):
    pass


def _unique_pairs(pairs: list) -> dict:
    unique = dict(pairs)
    if len(unique) == len(pairs):
        return unique
    seen: dict = {}
    for key, value in pairs:
        if key in seen:
            same = "same value" if seen[key] == value else "different values"
            raise _StrictViolation(f"duplicate key {key!r} ({same})")
        seen[key] = value
    return seen


_SCAN: list = []


def _keep_all_pairs(pairs: list) -> dict:
    """d55 decision 2: a reply that repeats a key with DIFFERENT values (live: the mixed-kind create_tracks reply repeats
    "track_name") is a bridge bug; read it without losing an occurrence: the key keeps its last value (as before) and
    "_duplicate_keys" lists every value in order, e.g. {"track_name": ["Au1", "Syn"]}."""
    out: dict = {}
    dups: dict = {}
    for key, value in pairs:
        if key in out:
            same = out[key] == value and key not in dups
            _SCAN.append(f"duplicate key {key!r} ({'same value' if same else 'different values'})")
            if not same:
                dups.setdefault(key, [out[key]]).append(value) if key not in dups else dups[key].append(value)
        out[key] = value
    if dups:
        out["_duplicate_keys"] = dups
    return out


def _no_constant(name: str):
    raise _StrictViolation(f"non-JSON token {name}")


def _note_fault(path: Path, request_id, reason: str, text: str) -> None:
    key = (path.name, request_id, reason)
    if key in _FAULT_SEEN:
        return
    _FAULT_SEEN.add(key)
    REPLY_FAULTS.append({"file": path.name, "id": request_id, "reason": reason, "raw": text[:4000]})


def strict_loads(text: str):
    """json.loads that rejects duplicate keys and NaN/Infinity (raises ValueError)."""
    return json.loads(text, object_pairs_hook=_unique_pairs, parse_constant=_no_constant)


def _file_key(stream) -> tuple | None:
    """An open file's identity, never a timestamp alone. Missing IDs disable the shortcut."""
    try:
        stat = os.fstat(stream.fileno())
    except (OSError, ValueError, AttributeError):
        return None
    if not stat.st_ino or not stat.st_dev:
        return None
    return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns


@dataclass
class _PreviousResponse:
    """Per exchange only. D83 publishes by atomic replacement, under a fresh request ID.

    Watch only large, successfully decoded native responses. A changed file,
    an unfamiliar header or unavailable metadata always takes the normal parser.
    No response handle is held across polls (it would prevent replacement).
    """
    key: tuple | None = None
    prefix: bytes = b""

    def remember(self, key: tuple, text: str, reply: dict) -> None:
        identity = _reply_identity(reply)
        previous = reply.get("id")
        if not identity or type(previous) is not int or not 0 < previous < 2**64:
            return
        prefix = (f'{{"id":{previous},"pid":{identity.pid},"thread":{identity.thread},"protocol":1,')
        if text.startswith(prefix):
            self.key = key
            self.prefix = prefix.encode("ascii")

    def unchanged(self, path: Path) -> bool:
        if self.key is None:
            return False
        try:
            with path.open("rb", buffering=0) as stream:
                return self.key == _file_key(stream) and stream.read(len(self.prefix)) == self.prefix
        except (OSError, ValueError):
            return False


_STREAM_AT = 256 * 1024


def _decode_reply(stream, *, large: bool, identity_only: bool):
    """Retry only decoding, once, on the same open file. Never resubmit a command."""
    if not large:
        try:
            text = stream.read()
            return strict_loads(text), text
        except MemoryError:
            # Leave the exception handler (including the failed parser's traceback)
            # before allocating the incremental reader.
            text = None
        stream.seek(0)
    return read_object(stream, _unique_pairs, _no_constant, identity_only=identity_only)


def _read_reply(path: Path, *, remember: _PreviousResponse | None = None, identity_only=False) -> dict:
    try:
        with path.open(encoding="utf-8", buffering=8192) as stream:
            key = _file_key(stream)
            try:
                value, header = _decode_reply(stream, large=key is not None and key[2] >= _STREAM_AT,
                                              identity_only=identity_only)
            except _StrictViolation as exc:
                # Preserve the existing complete duplicate-key and invalid constant
                # diagnostics, even when reading a previous response for its ID.
                stream.seek(0)
                text = stream.read()
                _SCAN.clear()
                value = json.loads(text, object_pairs_hook=_keep_all_pairs,
                                   parse_constant=lambda name: (_SCAN.append(f"non-JSON token {name}"), float(name))[1])
                rid = value.get("id") if isinstance(value, dict) else None
                for reason in dict.fromkeys(_SCAN or [str(exc)]):
                    _note_fault(path, rid, reason, text)
            else:
                if remember is not None and key is not None and key[2] >= 65536 and isinstance(value, dict):
                    remember.remember(key, header, value)
    except (OSError, ValueError):
        return {}
    return value if isinstance(value, dict) else {}


_ID_HEAD = re.compile(r'"id"\s*:\s*(\d{1,20})')


def _unparsable_reply(path: Path, request_id: int) -> str | None:
    """The raw text when the response file is OUR reply (its "id" is request_id) but is not JSON; else None."""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None
    match = _ID_HEAD.search(text[:400])
    if match is None or int(match.group(1)) != request_id:
        return None
    try:
        json.loads(text)
    except ValueError:
        return text
    return None


def _reply_identity(reply: dict) -> HostIdentity | None:
    pid, thread = reply.get("pid"), reply.get("thread")
    if reply.get("protocol") == 1 and all(type(value) is int and value > 0 for value in (pid, thread)):
        return HostIdentity(pid, thread)
    return None


RUNNING_REQUEST_CAP_SECONDS = 300.0


class _EventPickup:
    """Build 30 opt-in event pickup: Local\\CodexMultiBridge.<pid>.Request (set by us after publishing a request) and
    .Response (set by the bridge after publishing a reply). The 50 ms timer stays the fallback on the bridge side; here the
    wait for the reply is a short wait on .Response followed by the same file check, so a missing or stale event only
    costs one bounded wait (never slower than polling, never a hang). Off with CUBASE_MCP_EVENT_PICKUP=0."""

    _SYNCHRONIZE, _MODIFY = 0x00100000, 0x0002

    def __init__(self) -> None:
        self._pairs: dict[int, tuple[int, int] | None] = {}
        self._lock = Lock()
        self._k32 = None
        if os.name == "nt":
            import ctypes
            from ctypes import wintypes
            k32 = ctypes.WinDLL("kernel32", use_last_error=True)
            k32.OpenEventW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
            k32.OpenEventW.restype = wintypes.HANDLE
            k32.SetEvent.argtypes = [wintypes.HANDLE]
            k32.SetEvent.restype = wintypes.BOOL
            k32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
            k32.WaitForSingleObject.restype = wintypes.DWORD
            k32.CloseHandle.argtypes = [wintypes.HANDLE]
            k32.CloseHandle.restype = wintypes.BOOL
            self._k32 = k32

    @staticmethod
    def enabled() -> bool:
        return os.environ.get("CUBASE_MCP_EVENT_PICKUP", "1") != "0"

    def pair(self, pid: int | None) -> tuple[int, int] | None:
        if self._k32 is None or not pid or not self.enabled():
            return None
        with self._lock:
            if pid not in self._pairs:
                access = self._SYNCHRONIZE | self._MODIFY
                req = self._k32.OpenEventW(access, False, f"Local\\CodexMultiBridge.{pid}.Request")
                resp = self._k32.OpenEventW(access, False, f"Local\\CodexMultiBridge.{pid}.Response")
                # On failure (older bridge, kill switch file) this pid uses timer pickup.
                if not (req and resp):
                    for handle in (req,resp):
                        if handle:self._k32.CloseHandle(handle)
                self._pairs[pid] = (req, resp) if req and resp else None
            return self._pairs[pid]

    def close(self):
        with self._lock:
            for pair in self._pairs.values():
                if pair:
                    for handle in pair:self._k32.CloseHandle(handle)
            self._pairs.clear()

    def signal(self, pair: tuple[int, int]) -> None:
        self._k32.SetEvent(pair[0])

    def wait(self, pair: tuple[int, int], seconds: float) -> None:
        self._k32.WaitForSingleObject(pair[1], max(1, int(seconds * 1000)))


EVENTS = _EventPickup()


# Last transport state any reply reported (recording flag for results; server._recording_now reuses it within a call).
TRANSPORT_SEEN: dict = {"ns": 0, "recording": None}


def _note_transport(reply: dict) -> None:
    if turn := cooperation.current():
        turn.transport_seen(reply)
    value = reply.get("recording")
    if type(value) is not bool:
        after = reply.get("after") if isinstance(reply.get("after"), dict) else {}
        value = after.get("recording")
    if type(value) is bool:
        TRANSPORT_SEEN["ns"], TRANSPORT_SEEN["recording"] = time_ns(), value


class MailboxSession:
    def __init__(self, root: Path, timeout: float, journal: RequestJournal | None = None,
                 expected_project_id: str | None = None) -> None:
        self.request = root / "bridge-request.txt"
        self.response = root / "bridge-response.json"
        self.archives = root / "bridge-results"
        self.journal = journal
        self.timeout = timeout
        self.expected_project_id = expected_project_id
        self.identity: HostIdentity | None = None
        self.last_id = 0

    # Optional absolute response deadline for one synchronous job in a multi-channel export.
    # When reached the request remains observable through its own archive and status token.
    export_deadline: float | None = None
    capabilities: frozenset = frozenset()  # set by host.active_project from the status reply
    build52 = False  # host.active_project: midi_caps.engine52 (build-52-only deferrable writes, transaction.LIVE_WRITES_52)
    _queue = None

    def call(self, command: str, *, writes: bool = False, checkpoint: Callable[[], None] | None = None,
             record: RecordedWrite | None = None, defer: bool | None = None) -> dict:
        """One native op. Inside a deferral scope on a bridge with `transaction`, a deferrable op is queued and a
        LazyReply comes back (core/transaction.py); first use of any queued reply sends the queue as one exchange.
        defer=None (default): reads are queued, writes go at once (exceptions stay where adapters catch them);
        defer=True: a write is queued too (converted adapters); defer=False: immediate exchange."""
        if not command or not command.isascii() or any(char.isspace() for char in command):
            raise ValueError("Native commands must be single ASCII tokens.")
        queue = self._deferral_queue(command, writes, record, defer)
        if queue is not None:
            if checkpoint is not None:
                checkpoint()
            return queue.add(command, writes, record=record)
        if self._queue is not None and self._queue.pending:
            self._queue.flush()  # keep the order: everything queued runs before this op
        return self._exchange(command, writes=writes, checkpoint=checkpoint, record=record)

    def flush(self) -> None:
        if self._queue is not None and self._queue.pending:
            self._queue.flush()

    def discard(self, why: str) -> None:
        """Queued ops that were never sent answer `why` (nothing was written by them)."""
        if self._queue is not None:
            self._queue.discard(why)

    def _deferral_queue(self, command: str, writes: bool, record, defer: bool | None):
        if defer is False or (record is not None and defer is not True) or not _txn.enabled():
            return None  # a recorded write is queued only by converted adapters (journal keyed by transaction)
        if writes and defer is not True:
            return None  # writes are queued only by adapters that settle them after use (they force inside their try)
        scope = _txn.current()
        if scope is None or "transaction" not in self.capabilities or not _txn.deferrable(command):
            return None
        if not writes and (self._queue is None or not self._queue.pending_writes) and batch_scope.has_cached_read(command):
            return None  # served from the batch cache below, nothing queued before it can change it
        receipts = bool({"transaction_receipt", "retain_transaction"} & set(self.capabilities))
        if writes and not _txn.write_deferrable(command, receipts, getattr(self, "build52", False)):
            return None  # not (yet) verified live inside a shared transaction: one exchange, as before
        if self._queue is None:
            self._queue = _txn.TransactionQueue(
                lambda c, w, r=None: self._exchange(c, writes=w, record=r) if r is not None else self._exchange(c, writes=w),
                self._after_item, scope)
            self._queue.transaction_receipts = bool({"transaction_receipt", "retain_transaction"} & set(self.capabilities))
        self._queue.read_batch = "read_batch" in self.capabilities  # build 44: reads-only batches as read_batch
        # build 46 (the build that added inspect_mixconsole_history) takes :retain=1 on standalone writes
        self._queue.retain_on_write = "inspect_mixconsole_history" in self.capabilities
        return self._queue

    def _after_item(self, command: str, writes: bool, reply: dict) -> BaseException | None:
        """Bookkeeping for one op that ran inside a transaction (what call() does for a single exchange)."""
        operation = command.partition(":")[0]
        if "transport" in operation or "recording" in reply:
            _note_transport(reply)
        if reply.get("error") == MODAL_REFUSAL and reply.get("write_attempted") is False:
            return ModalDialogUp(reply.get("id") or 0, reply)
        if not writes:
            batch_scope.store_read(command, reply)
            return None
        if _txn.menu_only(command, reply):
            return None
        zero = is_prewrite_refusal(operation, reply) or reply.get("deferred_not_run") is True
        error = None
        tool_writes = current_tool_writes()
        if tool_writes is not None and not tool_writes:
            refusal = refusal_for(operation, reply)
            if refusal is not None:
                error = PreWriteRefusal(operation, refusal[0], refusal[1], reply.get("id") or 0, reply)
        if not zero:
            batch_scope.note_write(operation)
            if tool_writes is not None:
                tool_writes.append(f"{operation} (request {reply.get('id')}, in transaction)")
        return error

    def _exchange(self, command: str, *, writes: bool = False, checkpoint: Callable[[], None] | None = None,
                  record: "RecordedWrite | TransactionRecord | None" = None) -> dict:
        item = record if isinstance(record, TransactionRecord) else None
        if item is not None:
            record = item.write
        if not writes:
            cached = batch_scope.cached_read(command)
            if cached is not None:
                if self.identity is None:
                    self.identity = _reply_identity(cached)  # the same Cubase answered it earlier in this batch
                return cached
        previous_file = _PreviousResponse()
        try:
            latest = _read_reply(self.response, remember=previous_file, identity_only=True)
        except MemoryError as exc:
            raise BridgeError("Insufficient memory reading the earlier reply. No new request was submitted.") from exc
        previous = latest.get("id")
        previous_host = _reply_identity(latest)
        del latest  # Never keep the previous reply tree alive during the next exchange.
        if type(previous) is not int or previous <= 0 or previous_host is None:
            previous = None
        try:
            # The previous request can contain a very large edit. Only its ID is needed here.
            with self.request.open("rb") as stream:
                head = stream.read(22)
                if head[:1].isspace():
                    # Legacy leading whitespace, outside the current writer's format.
                    head += stream.read()
                pending = head.split(maxsplit=1)
        except FileNotFoundError:
            pending = []
        except MemoryError as exc:
            raise BridgeError("Insufficient memory checking the request file. No new request was submitted.") from exc
        except OSError as exc:
            raise BridgeError("Could not read the Cubase request mailbox. No new request was submitted.") from exc
        if pending:
            pending_id = int(pending[0]) if len(pending[0]) <= 20 and pending[0].isdigit() else None
            if pending_id is None or (pending_id != previous and not self._archived_reply(pending_id)):
                detail = f" Request {pending_id}." if pending_id is not None else ""
                raise BridgeError("The bridge mailbox still has an unresolved earlier request." + detail)
        else:
            pending_id = None
        self.last_id = max(time_ns(), self.last_id + 1, (previous or 0) + 1, (pending_id or 0) + 1)
        request_id = self.last_id
        payload = f"{request_id} {command}\n".encode("ascii")
        deadline = monotonic() + self.timeout
        export_deadline = self.export_deadline if command.startswith("start_headless_audio_export:") else None
        if export_deadline is not None:
            deadline = min(deadline, export_deadline)
        staged = None
        published = False
        zero_effect = False
        menu_prepared = False
        entry = None
        staged_ns = published_ns = 0
        host = self.identity or previous_host
        events = EVENTS.pair(host.pid if host else None)
        try:
            staged_ns = time_ns()
            with NamedTemporaryFile(dir=self.request.parent, prefix="mcp-request-", delete=False) as temporary:
                staged = Path(temporary.name)
                temporary.write(payload)
            if record is not None and self.journal is not None:
                if not writes or self.identity is None:
                    raise ValueError("A recorded write needs a verified Cubase session.")
                original = OriginalRequest(request_id, self.identity.pid, self.identity.thread,
                                           item.operation if item else command.partition(":")[0],
                                           record.project_root, record.part_id, "uncertain")
                archive = self.archives / f"p{original.pid}-t{original.thread}-r{request_id}.json"
                try:
                    self.journal.prepare(original, archive_path=archive, expected=record.expected,
                                         item_index=item.item_index if item else None,
                                         retain_index=item.retain_index if item else None)
                except (OSError, sqlite3.Error) as exc:
                    raise BridgeError("Could not record the edit for recovery. Cubase did not receive it.") from exc
                entry = original
            while True:
                if checkpoint is not None:
                    checkpoint()
                try:
                    os.replace(staged, self.request)
                    published = True
                    published_ns = time_ns()
                    if events is not None:
                        EVENTS.signal(events)
                    break
                except PermissionError as exc:
                    if monotonic() >= deadline:
                        raise BridgeError("Cubase's request file is busy. The request was not submitted.") from exc
                    sleep(0.025)
                except OSError as exc:
                    raise BridgeError("Could not publish the Cubase request. The request was not submitted.") from exc
            # Deploy 22: a handler that is provably still running THIS request (the bridge UI lane reports the main
            # lane busy with exactly this id) is waited for instead of being reported as "outcome unknown" after
            # the normal timeout (measured live: edit_audio_event_fades 26 s on a 40-event project). Hard cap below.
            hard_deadline = monotonic() + max(self.timeout, RUNNING_REQUEST_CAP_SECONDS)
            if export_deadline is not None:
                hard_deadline = min(hard_deadline, export_deadline)
            # Deploy 29 D4: most replies land within ~80 ms (DLL 50 ms timer + handler); poll finely for the first
            # 150 ms, then every 25 ms as before.
            fine_until = monotonic() + 0.15
            reply = {}
            bad_text, bad_at = None, 0.0
            check_configuration_dialog = (monotonic() + .65 if writes and
                command.startswith("set_project_track_channel_settings:") else None)
            while True:
                # None means the known previous file is still published. Preserve
                # timeout, modal, malformed-reply and archive handling below.
                candidate = None if previous_file.unchanged(self.response) else _read_reply(self.response)
                if candidate is not None and candidate.get("id") == request_id:
                    reply = candidate
                    break
                missing = candidate is not None and not candidate
                del candidate
                now = monotonic()
                if check_configuration_dialog is not None and now >= check_configuration_dialog:
                    check_configuration_dialog = now + 1.0
                    if self._configuration_dialog(request_id):
                        # The setter could be inside Cubase's own confirmation loop. Only
                        # the host knows the outcome. Do not answer or send a second request.
                        if _read_reply(self.response).get("id") == request_id:
                            continue
                        _txn.note_history(command, True, {"write_attempted": True})
                        raise BridgeError("Cubase is awaiting a channel configuration decision. "
                                          "Resolve its dialog, then read the format. Do not repeat this edit.",
                                          outcome="unknown", request_id=request_id)
                if missing:
                    # d55: our reply is there but is not JSON (54.1 shipped two such ops). The same text twice, 100 ms
                    # apart, is a finished reply, not one being written: answer now instead of waiting the timeout.
                    text = _unparsable_reply(self.response, request_id)
                    if text is None or text != bad_text:
                        bad_text, bad_at = text, now
                    elif now - bad_at >= 0.1:
                        _note_fault(self.response, request_id, "not_json", text)
                        detail = "Write outcome unknown: do not repeat this edit. " if writes else ""
                        raise BridgeError(f"{detail}Cubase answered request {request_id} with a reply that is not "
                                          "valid JSON (a bridge bug; the raw reply is kept in mailbox.REPLY_FAULTS).",
                                          outcome="unknown" if writes else "not_submitted", request_id=request_id)
                if now >= deadline:
                    if now < hard_deadline and self._main_lane_running(request_id):
                        deadline = min(hard_deadline, now + 1.0) if export_deadline is not None else now + 1.0
                    else:
                        break
                if events is not None:
                    EVENTS.wait(events, 0.025)  # woken when the bridge publishes; the file check above decides
                else:
                    sleep(0.005 if now < fine_until else 0.025)
            if not reply:
                reply = self._archived_reply(request_id)
            if reply:
                batch_scope.record_timing(command.partition(":")[0], published_ns, time_ns(), staged_ns, reply)
                verified = self._check(reply, request_id, writes)
                cooperation.observed(verified, self.identity)
                if writes:
                    _txn.note_history(command, writes, verified, self.capabilities)  # build 42 fold bookkeeping
                if "transport" in command.partition(":")[0] or "recording" in verified:
                    _note_transport(verified)  # build 37 write replies carry `recording`
                if not writes:
                    batch_scope.store_read(command, verified)
                if entry is not None:
                    outcome = classify_recorded_response(entry, record.expected, verified,
                                                         item_index=item.item_index if item else None,
                                                         retain_index=item.retain_index if item else None)
                    if outcome != "unknown":
                        # An archive with the exact result still supports recovery if this write fails.
                        with suppress(OSError, sqlite3.Error):
                            self.journal.record_result(request_id, outcome)
                if verified.get("error") == MODAL_REFUSAL and verified.get("write_attempted") is False:
                    zero_effect = True
                    raise ModalDialogUp(request_id, verified)
                if writes:
                    menu_prepared = _txn.menu_only(command, verified)
                    zero_effect = menu_prepared or is_prewrite_refusal(command.partition(":")[0], verified)
                    self._raise_prewrite_refusal(command, request_id, verified)
                return verified
            message = "Write outcome unknown. Do not repeat this edit." if writes else "Cubase did not reply."
            raise BridgeError(f"{message} Request {request_id}.",
                              outcome="unknown" if writes else "not_submitted", request_id=request_id)
        except BridgeError as exc:
            if writes and getattr(exc, "outcome", None) == "unknown":
                cooperation.unresolved(getattr(exc, "request_id", None))
            raise
        except (OSError, MemoryError) as exc:
            why = "Insufficient memory. " if isinstance(exc, MemoryError) else ""
            if published and writes:
                cooperation.unresolved(request_id)
                raise BridgeError(why + "Cubase request was published, but its write outcome is unknown. "
                                  f"Request {request_id}. Do not repeat this edit.",
                                  outcome="unknown", request_id=request_id) from exc
            if published and isinstance(exc, MemoryError):
                raise BridgeError(f"Insufficient memory reading request {request_id}. "
                                  "No read result is available. Avoid overlapping heavy loads and refresh this read.",
                                  request_id=request_id) from exc
            raise BridgeError(why + "Could not exchange the Cubase request.",
                              request_id=request_id if published else None) from exc
        finally:
            if staged is not None:
                with suppress(OSError, MemoryError):
                    staged.unlink(missing_ok=True)
            if entry is not None and not published:
                # If storage fails here, the original entry remains uncertain.
                with suppress(OSError, sqlite3.Error, MemoryError):
                    self.journal.mark_not_published(request_id)
            if published:
                is_txn = command.startswith(("transaction:", "apply_to_set:"))
                if writes and not is_txn and not menu_prepared:
                    batch_scope.note_write(command.partition(":")[0])
                self._remove_own_request(payload)
                tool_writes = current_tool_writes()
                if writes and not zero_effect and tool_writes is not None and not is_txn:
                    tool_writes.append(f"{command.partition(':')[0]} (request {request_id})")

    def _configuration_dialog(self, request_id: int) -> bool:
        from .ui_lane import UiLane
        lane = UiLane(self.request.parent, .65)
        try:
            state = lane.call("ui_status")
            if (state.get("main_lane_busy") is not True or
                    str(state.get("main_lane_last_request")) != str(request_id)):
                return False
            reply = lane.call("ui_windows")
            return reply.get("ok") is True and any(
                w.get("visible") and w.get("likely_modal") for w in reply.get("windows") or [] if isinstance(w, dict))
        except BridgeError:
            return False

    def _main_lane_running(self, request_id: int) -> bool:
        """True only when the bridge UI lane answers that its main lane is busy inside exactly this request."""
        root = self.request.parent
        if not (root / "bridge-ui-response.json").exists():
            return False  # no UI lane on this bridge
        try:
            from .ui_lane import UiLane
            status = UiLane(root, 2.0).call("ui_status")
        except BridgeError as exc:
            # The UI lane is served by the same UI thread: a handler that does not pump messages (measured: the Audio
            # edits) leaves it unanswered. That counts as "still running" only while the Cubase process that owns this
            # session is alive and nothing else could hold its UI thread for us (our request is the one published).
            if "did not answer the UI lane" not in str(exc) or self.identity is None:
                return False
            try:
                from ..adapters.host_lifecycle import list_cubase_processes
                return (self.identity.pid in list_cubase_processes()
                        and self.request.read_bytes().startswith(f"{request_id} ".encode("ascii")))
            except Exception:  # noqa: BLE001
                return False
        except Exception:  # noqa: BLE001 - any doubt ends the wait as before
            return False
        return status.get("main_lane_busy") is True and str(status.get("main_lane_last_request")) == str(request_id)

    @staticmethod
    def _raise_prewrite_refusal(command: str, request_id: int, reply: dict) -> None:
        """Inside an MCP tool call, a first write that Cubase refused before changing anything becomes a tool error."""
        tool_writes = current_tool_writes()
        if tool_writes is None or tool_writes:
            return  # outside a tool call, or an earlier write of this call may have changed Cubase: adapter decides
        operation = command.partition(":")[0]
        refusal = refusal_for(operation, reply)
        if refusal is not None:
            raise PreWriteRefusal(operation, refusal[0], refusal[1], request_id, reply)

    def _remove_own_request(self, payload: bytes) -> None:
        deadline = monotonic() + 0.15
        while True:
            try:
                with self.request.open("rb") as stream:
                    view = memoryview(payload)
                    for offset in range(0, len(view), 16384):
                        expected = view[offset:offset + 16384]
                        if stream.read(len(expected)) != expected:
                            return
                    if stream.read(1):
                        return
                self.request.unlink()
                return
            except PermissionError:
                if monotonic() >= deadline:
                    return
                sleep(0.025)
            except (OSError, MemoryError):
                return

    def _archived_reply(self, request_id: int) -> dict:
        if self.identity:
            candidates = [self.archives / f"p{self.identity.pid}-t{self.identity.thread}-r{request_id}.json"]
        else:
            candidates = list(self.archives.glob(f"p*-t*-r{request_id}.json"))
        if len(candidates) == 1:
            reply = _read_reply(candidates[0])
            identity = _reply_identity(reply)
            if (identity and reply.get("id") == request_id
                    and candidates[0].name == f"p{identity.pid}-t{identity.thread}-r{request_id}.json"):
                return reply
        return {}

    def archived_result(self, request_id: int) -> dict:
        """Read the exact original response within an already identified session."""
        if self.identity is None or type(request_id) is not int or not 1 <= request_id < 10**20:
            return {}
        return self._archived_reply(request_id)

    def _check(self, reply: dict, request_id: int, writes: bool) -> dict:
        identity = _reply_identity(reply)
        if identity is None:
            raise BridgeError(f"Invalid native response. Request {request_id}.",
                              outcome="unknown" if writes else "not_submitted", request_id=request_id)
        if self.identity and identity != self.identity:
            detail = "Write outcome unknown. " if writes else ""
            raise BridgeError(f"{detail}Cubase restarted during request {request_id}.",
                              outcome="unknown" if writes else "not_submitted", request_id=request_id)
        self.identity = identity
        return reply


class NativeMailbox:
    def __init__(self, root: Path, timeout: float = 6.0, *, journal: RequestJournal | None = None,
                 expected_project_id: str | None = None) -> None:
        self.root = root.resolve()
        self.timeout = timeout
        self.journal = journal
        self.expected_project_id = expected_project_id
        self._lock = Lock()

    def request_evidence(self, request_id: str) -> tuple[JournalEntry | None, dict | None]:
        if self.journal is None:
            return None, None
        try:
            entry = self.journal.lookup(request_id)
        except (OSError, sqlite3.Error) as exc:
            raise BridgeError("The Cubase request record could not be read.") from exc
        if entry is None or entry.archive_path.parent != self.root / "bridge-results":
            return None, None
        request = entry.request
        if (self.expected_project_id is not None
                and self.expected_project_id != f"{request.pid}.{request.thread}.{request.project_root}"):
            return None, None
        reply = _read_reply(entry.archive_path) or _read_reply(self.root / "bridge-response.json")
        if type(reply.get("id")) is not int or reply["id"] != entry.request.request_id:
            reply = None
        return entry, reply

    def request_status(self, request_id: str) -> dict:
        result = {"request_id": request_id, "status": "unknown"}
        entry, reply = self.request_evidence(request_id)
        if entry is None:
            return result
        request = entry.request
        expected = entry.expected or {}
        if expected.get("kind") == "note_insert":
            result["operation"] = "add_midi_notes"
        elif expected.get("kind") == "note_values":
            result["operation"] = "edit_midi_notes"
        elif expected.get("kind") == "control_values":
            result["operation"] = "edit_midi_controls"
        elif expected.get("kind") == "midi_event_channels":
            result["operation"] = "midi_set_event_channels"
        elif expected.get("kind") == "retention":
            result["operation"] = "finalize_midi_edit"
            result["mutation_request_id"] = expected["mutation_request_id"]
        if entry.item_index is not None:
            result["transaction_item"] = entry.item_index  # keyed by the transaction's request id
        result["status"] = (entry.outcome if reply is None and entry.outcome is not None
                            else classify_recorded_response(request, expected, reply, item_index=entry.item_index,
                                                            retain_index=entry.retain_index))
        return result

    @contextmanager
    def session(self) -> Iterator[MailboxSession]:
        if not self.root.is_dir():
            raise BridgeError("The configured Cubase bridge mailbox directory does not exist.")
        with self._lock, (self.root / "bridge-client.lock").open("a+b") as lock:
            lock.seek(0)
            try:
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            except OSError as exc:
                raise BridgeError("Another Cubase client is using the bridge. Try again once it finishes.") from exc
            session = MailboxSession(self.root, self.timeout, self.journal, self.expected_project_id)
            try:
                try:
                    yield session
                except BaseException:
                    session.discard("not_sent_the_tool_call_failed_before_use")
                    raise
                session.flush()  # queued ops are sent while this client still holds the mailbox
            finally:
                lock.seek(0)
                msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)
