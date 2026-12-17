"""Local sync client for Cubase MCP. One stdio session per script, no daemon."""
from __future__ import annotations

import argparse
import atexit
from contextlib import ExitStack
from datetime import datetime
import json
import os
from pathlib import Path
import sys
from threading import RLock
from time import perf_counter_ns

from anyio.from_thread import start_blocking_portal
from mcp import ClientSession, StdioServerParameters, types
from mcp.client.stdio import stdio_client


def _params(mailbox, source):
    root = Path(__file__).resolve().parents[1]
    source = source or os.getenv("CUBASE_MCP_SOURCE")
    if source:
        root = Path(source).resolve()
        if not (root / "cubase_mcp/__main__.py").is_file():
            raise ValueError("source must contain cubase_mcp/__main__.py")
    args = ["-B", "-X", "utf8", "-m", "cubase_mcp", "--profile", "full", "--timeout", "30"]
    if mailbox := mailbox or os.getenv("CUBASE_BRIDGE_ROOT"):
        args.extend(["--mailbox", str(Path(mailbox).resolve())])
    env = {k: os.environ[k] for k in (
        "LOCALAPPDATA", "APPDATA", "SYSTEMROOT", "WINDIR", "USERPROFILE", "CUBASE_MCP_EMPTY_TEMPLATE"
    ) if k in os.environ}
    if not (root / "cubase_mcp/__main__.py").is_file():
        args.insert(0, "-P")  # installed package, no import from the caller's cwd
        root = None
    return StdioServerParameters(command=sys.executable, args=args, cwd=str(root) if root else None, env=env)


def _value(reply):
    data = getattr(reply, "structured_content", None)
    if data is not None:
        return data
    items = []
    for c in reply.content:
        if c.type != "text":
            items.append({"type": c.type})
            continue
        try:
            items.append(json.loads(c.text))
        except ValueError:
            items.append(c.text)
    return items[0] if len(items) == 1 else items


def _failed(value):
    if not isinstance(value, dict):
        return False
    return (value.get("status") in (
        "failed", "incomplete", "unknown", "error", "refused", "unconfirmed", "partial",
        "blocked_by_dialog", "timeout", "not_loadable", "not_loaded", "unavailable_on_bridge",
        "not_submitted", "not_found", "exited_early", "not_applied", "not_run", "needs_user",
        "applied_pending", "restored_pending", "receipt_pending")
        or value.get("ok") is False or value.get("busy") is True
        or bool(value.get("result_unknown") or value.get("receipt_pending")))


class Client:
    """One serialized session. Use as a context manager or explicitly close()."""

    def __init__(self, mailbox=None, *, source=None, log=None):
        self.params = _params(mailbox, source)
        self.log = log or os.getenv("CUBASE_MCP_LOG")
        self._lock = RLock()
        self._stack = None

    def _record(self, **fields):
        if self.log:
            print(json.dumps(dict(when=datetime.now().isoformat(), **fields), ensure_ascii=False),
                  file=self._journal, flush=True)

    def __enter__(self):
        with self._lock:
            if self._stack is None:
                # AnyIO cancel scopes must enter and exit in the same task.
                start = perf_counter_ns()
                with ExitStack() as stack:
                    if self.log:
                        self._journal = stack.enter_context(Path(self.log).open("a", encoding="utf-8"))
                    self.portal = stack.enter_context(start_blocking_portal())
                    def enter(cm):
                        return stack.enter_context(self.portal.wrap_async_context_manager(cm))

                    rd, wr = enter(stdio_client(self.params))
                    self.session = enter(ClientSession(rd, wr))
                    self.greeting = self.portal.call(self.session.initialize)
                    self._record(startup_ms=round((perf_counter_ns() - start) / 1e6, 2))
                    self._stack = stack.pop_all()
            return self

    def close(self):
        with self._lock:
            if self._stack is not None:
                stack, self._stack = self._stack, None
                stack.close()

    def __exit__(self, *exc):
        self.close()

    def catalog(self, export=None):
        with self._lock:
            self.__enter__()
            tools = {}
            page = self.portal.call(self.session.list_tools)
            while True:
                for t in page.tools:
                    tools[t.name] = t.model_dump(mode="json", by_alias=True, exclude_none=True)
                if not page.next_cursor:
                    break
                params = types.PaginatedRequestParams(cursor=page.next_cursor)
                page = self.portal.call(lambda: self.session.list_tools(params=params))
            if export:
                dest = Path(export)
                dest.mkdir(exist_ok=True, parents=True)
                (dest / "tools.json").write_text(json.dumps(tools, ensure_ascii=False, indent=2), encoding="utf-8")
                sample = "midi_add_notes" if "midi_add_notes" in tools else next(iter(tools), "tool_name")
                hint = ("In this local export, tools.json is a root object mapping tool names to definitions. "
                        f'After parsing it as tools, use tools[{json.dumps(sample)}]["inputSchema"].\n\n')
                (dest / "instructions.txt").write_text(hint + (self.greeting.instructions or ""), encoding="utf-8")
            return tools

    def request(self, tool, args):
        with self._lock:
            self.__enter__()
            stamp = perf_counter_ns()
            self._record(start=stamp, tool=tool, args=args)
            start = perf_counter_ns()
            # A transport failure leaves the journal entry open. Never replay.
            reply = self.portal.call(self.session.call_tool, tool, args)
            elapsed = round((perf_counter_ns() - start) / 1e6, 2)
            value = _value(reply)
            try:
                self._record(end=stamp, tool=tool, elapsed_ms=elapsed, error=reply.is_error, result=value)
            except OSError:
                print("Local journal failed after dispatch. Keep this result and do not repeat the write.",
                      file=sys.stderr)
            return value, bool(reply.is_error or _failed(value))

    def call(self, tool, **args):
        return self.request(tool, args)[0]


_default = None
_lock = RLock()


def close():
    global _default
    with _lock:
        if _default is not None:
            _default.close()
            _default = None


def call(tool, **args):
    """Retain one connection across calls in this process. No automatic retry."""
    global _default
    with _lock:
        if _default is None:
            _default = Client()
        return _default.call(tool, **args)


atexit.register(close)


def _jobs(name):
    data = sys.stdin.buffer.read() if name == "-" else Path(name).read_bytes()
    obj = json.loads(data.decode("utf-8-sig"))
    batch = isinstance(obj, list)
    jobs = obj if batch else [obj]
    for i, job in enumerate(jobs):
        if not (isinstance(job, dict) and isinstance(job.get("tool"), str)
                and isinstance(job.get("args", {}), dict)):
            raise ValueError(f'job {i} must have a "tool" name and optional "args" object')
    return jobs, batch


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("input", help="list, a UTF-8 JSON file, or - for UTF-8 stdin")
    cli.add_argument("--source", type=Path, help="Explicit server checkout")
    cli.add_argument("--mailbox", type=Path)
    cli.add_argument("--log", type=Path, help="Append private timings, inputs and results as JSONL")
    cli.add_argument("--export", type=Path, help="Write tools.json and instructions.txt on list")
    args = cli.parse_args()
    if args.input != "list":
        try:
            jobs, batch = _jobs(args.input)
        except (OSError, ValueError) as exc:
            cli.error(f"{exc}. No requests sent. Use UTF-8 JSON and C:/dir/file or Python call().")
    sys.stdout.reconfigure(encoding="utf-8")
    with Client(args.mailbox, source=args.source, log=args.log) as client:
        if args.input == "list":
            print(json.dumps(list(client.catalog(args.export)), ensure_ascii=False))
            return 0
        failed = False
        results = []
        for job in jobs:
            result, failed = client.request(job["tool"], job.get("args", {}))
            results.append(result)
            if failed:
                break
        print(json.dumps(results if batch else results[0], ensure_ascii=False))
        return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
