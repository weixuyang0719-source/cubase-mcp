"""Incremental reader for native JSON object replies. Only frame the root and its lists.

The standard JSON decoder still parses every member/element, including all nested
containers, constants, strings and numbers. The largest single element and the
requested result must fit. No response cropping or regex-based identity guesses.
"""
from __future__ import annotations

from json import JSONDecoder, JSONDecodeError
from json.decoder import WHITESPACE

BLOCK = 16384
IDENTITY = frozenset(("id", "pid", "thread", "protocol"))


class _Window:
    def __init__(self, source, pairs, constant):
        self.source = source
        self.buf = source.read(BLOCK)
        self.prefix = self.buf[:256]
        self.at = 0
        self.end = not self.buf
        self.decoder = JSONDecoder(object_pairs_hook=pairs, parse_constant=constant)

    def more(self):
        # Drop consumed data before growing. Double only for an incomplete large element.
        self.buf = self.buf[self.at:]
        self.at = 0
        chunk = self.source.read(max(BLOCK, len(self.buf)))
        if not chunk:
            self.end = True
        else:
            self.buf += chunk

    def peek(self):
        while True:
            self.at = WHITESPACE.match(self.buf, self.at).end()
            if self.at < len(self.buf):
                return self.buf[self.at]
            if self.end:
                return ""
            self.more()

    def take(self, token):
        if self.peek() != token:
            raise ValueError("Invalid response delimiter")
        self.at += 1

    def value(self):
        if not self.peek():
            raise ValueError("Missing response value")
        while True:
            try:
                result, stop = self.decoder.raw_decode(self.buf, self.at)
            except JSONDecodeError:
                if self.end:
                    raise
            else:
                # A valid numeric prefix can end just before a split decimal/exponent.
                if type(result) not in (float, int) or self.end or (
                        stop < len(self.buf) and self.buf[stop] not in ".eE"):
                    self.at = stop
                    return result
            self.more()

    def array(self, retain):
        self.take("[")
        items = []
        if self.peek() != "]":
            while True:
                if retain:
                    items.append(self.value())
                else:
                    self.value()
                if self.peek() != ",":
                    break
                self.at += 1
        self.take("]")
        return items


def read_object(source, pairs, constant, *, identity_only=False):
    # JSONDecoder clears its key memo after each raw_decode. Share repeated field
    # names across rows without keeping a global intern table alive.
    names = {}
    def shared(items):
        row = {names.setdefault(k, k): v for k, v in items}
        # Delegate any duplicate to the same diagnostic path as a full reply.
        return row if len(row) == len(items) else pairs(items)

    window = _Window(source, pairs if identity_only else shared, constant)
    window.take("{")
    root = []
    if window.peek() != "}":
        while True:
            if window.peek() != '"':
                raise ValueError("Expected JSON key")
            key = window.value()
            window.take(":")
            keep = not identity_only or key in IDENTITY
            if window.peek() == "[":
                value = window.array(keep)
            else:
                value = window.value()
            root.append((key, value if keep else None))
            del value
            if window.peek() != ",":
                break
            window.at += 1
    window.take("}")
    if window.peek():
        raise ValueError("Trailing response data")
    result = pairs(root)
    if identity_only:
        result = {k: result[k] for k in IDENTITY if k in result}
    return result, window.prefix
