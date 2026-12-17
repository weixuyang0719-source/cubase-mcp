"""One isolated NEXUS editor on a copy. No cubase mailbox or system input."""

import json
import subprocess
import time
from contextlib import contextmanager
from queue import Empty, Queue
from threading import Thread

from . import synth_desk as desk, synth_paths
from . import synth_wire_sdk as sdk
from .synth_codec import NEXUS, fresh, split, wrap

BUILD = "5c55e1361e699ec68d02bf069e9bd0d8062df93e55fe339f2c00820e4b4ce6b4"


def program():
    return synth_paths.helper("NexusGraph.exe", BUILD, desk._home)[0]


def _receive(stream, queue):
    try:
        for ln in iter(stream.readline, b""):
            if ln.startswith(b"{"):
                queue.put(ln)
    except (OSError, ValueError):
        pass
    finally:
        queue.put(None)


class View:
    """Private, short-lived worker. Read the plugin's own response once per transition."""

    def __init__(self, d, cp):
        self.d = d
        self.proc = None
        self.cp = cp
        self.queue = Queue()
        self.reader = None
        self.size = None
        self.version = None
        self.failed = False

    def _read(self, timeout=45.0, *, cleanup=False):
        deadline = time.monotonic() + timeout
        while True:
            if self.cp and not cleanup:
                self.cp()
            if time.monotonic() >= deadline:
                self.failed = True
                raise ValueError("The isolated NEXUS view did not respond. No sound submitted.")
            try:
                obj = self.queue.get(timeout=0.1)
            except Empty:
                continue
            if obj is None:
                self.failed = True
                raise ValueError("Isolated NEXUS view closed before completing the request.")
            try:
                response = json.loads(obj)
            except ValueError:
                continue
            if not isinstance(response, dict) or "ok" not in response:
                continue
            if response["ok"] is not True:
                self.failed = True
                raise ValueError("NEXUS view: " + str(response.get("error") or "no result"))
            return response

    def start(self, raw):
        raw, _ = sdk.sound_file(raw)
        cid, chunks = split(raw)
        if cid != NEXUS or not chunks.get(b"Comp"):
            raise ValueError("Expected NEXUS 5 with a complete component state.")
        # The routing helper consumes only Comp. A separate, nonempty controller state
        # must not be silently discarded or overlaid on a newly edited component.
        if chunks.get(b"Cont"):
            raise ValueError("This sound has separate controller data that the NEXUS graph cannot edit.")
        self.raw, self.chunks = raw, chunks
        fresh(self.d / "input.comp", chunks[b"Comp"])
        if self.cp:
            self.cp()
        self.proc = subprocess.Popen(
            [str(program()), str(desk._plugin(cid))],
            cwd=self.d,
            env=desk._env(),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        self.reader = Thread(target=_receive, args=(self.proc.stdout, self.queue), daemon=True)
        self.reader.start()
        reply = self._read()
        self.version = reply["version"]
        self.size = (reply["w"], reply["h"])

    def _issue(self, line):
        if self.cp:
            self.cp()
        if not line or not line.isascii() or not line.isprintable():
            raise ValueError("Invalid private view instruction.")
        if self.failed:
            raise ValueError("The isolated view is closed.")
        try:
            self.proc.stdin.write((line + "\n").encode("ascii"))
            self.proc.stdin.flush()
        except (OSError, ValueError) as exc:
            self.failed = True
            raise ValueError("NEXUS helper did not accept the request.") from exc
        return self._read()

    def save(self):
        reply = self._issue("save")
        component = desk._read(self.d, "result.comp")
        if not component or reply["bytes"] != len(component):
            raise ValueError("The isolated component save was incomplete.")
        return wrap(self.raw, {**self.chunks, b"Comp": component})

    def close(self, *, report=False):
        proc = self.proc
        if not proc:
            return
        failure = None
        try:
            if proc.poll() is None and not self.failed:
                try:
                    proc.stdin.write(b"quit\n")
                    proc.stdin.flush()
                except (ValueError, OSError) as exc:
                    failure = exc
            try:
                proc.stdin.close()
            except OSError as exc:
                failure = exc
            try:
                if proc.wait(timeout=6) != 0:
                    failure = RuntimeError(f"exit {proc.returncode}")
            except subprocess.TimeoutExpired as exc:
                failure = exc
                # The process was created by this object for this one temporary copy.
                proc.kill()
                proc.wait(timeout=5)
        finally:
            if self.reader and self.reader.ident is not None:
                self.reader.join(2)
            proc.stdout.close()
            self.proc = None
        if report and failure is not None:
            raise ValueError(f"The isolated NEXUS view did not shut down cleanly ({failure}).") from failure


@contextmanager
def open_view(raw, cp=None):
    with desk.transient() as d:
        view = View(d, cp)
        completed = False
        try:
            view.start(raw)
            yield view
            completed = True
        finally:
            view.close(report=completed)
