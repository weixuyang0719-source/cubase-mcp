"""Local controls for the private NEXUS instance, never a system-wide UI client.

Only the plugin's own names, component hierarchy, exposed ranges and menu
choices address a control. A command consumes a reference from the current
snapshot. The reference is never valid after the menu/page has changed.
"""

from __future__ import annotations

import math
import re
from collections import defaultdict

from . import synth_nexus_graph as graph


def words(s):
    if not isinstance(s, str) or not s.strip():
        raise ValueError("Supply a nonempty control or module name")
    return " ".join(s.split())


def norm(s):
    return " ".join(str(s).casefold().split())


def label(s):
    return re.sub(r"[\s_\-]+", "", norm(s))


def name(row):
    return row.get("name", "")


def choose(rows, what, *, optional=False):
    choices = list(rows)
    if len(choices) == 1:
        return choices[0]
    if not choices and optional:
        return None
    reason = "not found" if not choices else "ambiguous"
    raise ValueError(f"NEXUS {what} {reason}")


def flag(value):
    if type(value) is not bool:
        raise ValueError("Use true or false for a switch")
    return value


def finite(value):
    if type(value) not in (float, int) or not math.isfinite(value):
        raise ValueError("Supply a finite number in the control's own units")
    return value


def whole(n, what="index"):
    if type(n) is not int or n < 0:
        raise ValueError(f"{what} must be a nonnegative integer")
    return n


def only(data, allowed):
    extra = sorted(data.keys() - set(allowed))
    if extra:
        raise ValueError("Unrecognized NEXUS field(s): " + ", ".join(extra))


def node_id(value, kind=None):
    if kind and (type(value) is int or (isinstance(value, str) and value.strip().isdigit())):
        value = f"{kind}:{value}"
    tag = graph.node(value)
    if tag == "main" and kind in ("group", "layer", None):
        return tag
    if kind == "group" and tag.startswith("fx:"):
        tag = "group:" + tag[3:]
    m = re.fullmatch(r"(group|osc|layer):(\d+)", tag)
    if not m or (kind and m[1] != kind):
        raise ValueError(f"Name a numbered NEXUS {kind or 'node'} (received {value!r})")
    return m[1] + ":" + str(int(m[2]))


def titled(s):
    match = re.fullmatch(r"\s*(\d+)\s*[•·]\s*(.+?)\s*", s)
    return (int(match[1]), match[2]) if match else (None, s)


def center(row):
    return row["x"] + row["w"] // 2, row["y"] + row["h"] // 2


def read_value(row):
    if "range" in row:
        obj = {k: row[k] for k in ("min", "max") if k in row}
        obj["value"] = row["range"]
        if row.get("value") not in (None, str(row["range"])):
            obj["display"] = row["value"]
    elif "toggle" in row:
        obj = {"value": bool(row["toggle"])}
    else:
        obj = {"value": row.get("text", row.get("value"))}
    if not row.get("enabled") or row.get("fixed"):
        obj["enabled"] = False
    return obj


def present(row):
    if row is None:
        raise ValueError("Missing native control")
    if "range" in row:
        return row["range"]
    if row.get("toggle") in (0, 1):
        return bool(row["toggle"])
    if "text" in row:
        return row["text"]
    raise ValueError(f"{name(row)!r} has no readable native value")


def quantity(row, value):
    if "range" not in row:
        raise ValueError(f"{name(row)} has no numeric range")
    lo, hi = row["min"], row["max"]
    if isinstance(value, dict):
        if set(value) != {"normalized"} or not 0 <= finite(value["normalized"]) <= 1:
            raise ValueError("Use a control value or {normalized:0..1}")
        return lo + value["normalized"] * (hi - lo)
    n = finite(value)
    if not lo <= n <= hi:
        raise ValueError(f"{name(row)} native range is {lo} to {hi}")
    return n


class Controls:
    def __init__(self, view):
        self.view = view
        self.calls = 0
        self.ms = 0
        self.rows = []
        self.refresh()
        self.start_page = self.active_page()

    def refresh(self):
        response = self.view._issue("list")
        self.calls += 1
        self.ms += response["elapsed"]
        self.rows = response["nodes"]
        self.children = defaultdict(list)
        self.labels = defaultdict(list)
        self.items = []
        for i, r in enumerate(self.rows):
            if not -1 <= r["p"] < i:
                raise ValueError("Incomplete NEXUS accessibility hierarchy")
            self.children[r["p"]].append(r)
            self.labels[norm(name(r))].append(r)
            if r.get("kind") == 50011:
                self.items.append(r)
            r["_id"] = i
        return self

    def under(self, root):
        if root is None:
            return self.rows
        return self.children[self.index(root)]

    def index(self, row):
        i = row["_id"]
        if not 0 <= i < len(self.rows) or self.rows[i] is not row:
            raise ValueError("Stale control reference after NEXUS layout change")
        return i

    def one(self, key, *, parent=None, include=None, kind=None, optional=False):
        rows = self.labels[norm(key)]
        if parent is not None:
            pid = self.index(parent)
            rows = [r for r in rows if r["p"] == pid]
        if include:
            rows = [r for r in rows if include in r.get("aid", "")]
        if kind:
            rows = [r for r in rows if r.get("kind") == kind]
        return choose(rows, key, optional=optional)

    def active_page(self):
        return choose(
            (name(r) for r in self.rows if r.get("selected") and ".navGrp." in r.get("aid", "")),
            "active page",
            optional=True,
        )

    def page(self, tab):
        if self.active_page() == tab:
            return
        self.fx_target = None
        row = self.one(tab, include=".navGrp.")
        self.invoke(row)
        if self.active_page() != tab:
            raise ValueError(f"Could not select NEXUS {tab}")

    def dispatch(self, row, method, argument=None):
        key = self.index(row)
        if not row.get("enabled"):
            raise ValueError(f"NEXUS has disabled {name(row)}")
        reply = self.view._issue(f"{method} {key}" + ("" if argument is None else " " + str(argument)))
        if reply["hr"] < 0:
            raise ValueError(f"NEXUS rejected {method} on {name(row)} (HRESULT {reply['hr']:#x})")
        self.refresh()

    def invoke(self, row):
        if not row.get("invoke"):
            raise ValueError(f"No direct command at {name(row)}")
        self.dispatch(row, "invoke")

    def menu(self, choice, *, by=None):
        key = norm(choice)
        options = [r for r in self.items if (by(r) if by else norm(name(r)) == key)]
        if not options:
            available = [name(r) for r in self.items if r.get("enabled")]
            raise ValueError(f"Menu choice {choice!r} unavailable. Available: {available}")
        self.invoke(choose(options, choice))

    def range(self, resolve, value):
        row = resolve()
        desired = quantity(row, value)
        old = present(row)
        if old == desired:
            return old
        self.dispatch(row, "range", format(desired, ".17g"))
        current = resolve()
        actual = present(current)
        if actual == old and abs(desired - old) > max(1e-6, abs(old) * 1e-7):
            # The plugin may have quantized to the same step. The unchanged
            # state is reported as such. Never replace the observed value.
            return old
        return actual

    def switch(self, resolve, desired):
        row = resolve()
        if flag(desired) == present(row):
            return desired
        self.dispatch(row, "toggle", int(desired))
        if present(resolve()) is not desired:
            raise ValueError(f"{name(row)} did not change to {desired}")
        return desired

    def reopen(self):
        self.fx_target = None
        self.view._issue("reopen")
        self.refresh()
        if self.items:
            raise ValueError("The isolated NEXUS menu stayed open")

    def move_fx(self, start, end, mode):
        self.view._issue(f"movefx {self.index(start)} {self.index(end)} {mode}")
        self.refresh()

    def cards(self):
        if self.active_page() != "routing":
            raise ValueError("Expected the routing page")
        found = {}
        for r in self.rows:
            value = norm(name(r))
            match = re.fullmatch(r"(osc|layer|effects group)\s*(\d+)", value)
            if value == "main effects":
                tag = "main"
            elif match:
                tag = {"effects group": "group"}.get(match[1], match[1]) + ":" + str(int(match[2]))
            else:
                continue
            if r.get("kind") != 50025 or ".viewport." not in r.get("aid", ""):
                continue
            if tag in found:
                raise ValueError(f"Duplicate NEXUS card ID {tag}")
            found[tag] = r
        if "main" not in found:
            raise ValueError("Routing page has no accessible Main FX card")
        return found

    def card(self, key):
        cards = self.cards()
        if key not in cards:
            raise ValueError(f"{key} not present in this patch. Available: {list(cards)}")
        return cards[key]

    def macro_names(self):
        result = {}
        for r in self.rows:
            m = re.fullmatch(r"macro(\d+) label", name(r))
            if m:
                result["macro:" + m[1]] = r.get("text") or "Macro " + m[1]
        return result

    def rows_in(self, list_name):
        group = self.one(list_name, kind=50008)
        return [r for r in self.under(group) if r.get("kind") == 50007 and name(r)]

    def search(self, section, query):
        # The NEXUS browser implements a JUCE text editor, not a Value slider.
        # Address its own new, focused query only, using text (no global keys).
        def field():
            return self.one("Search", include=f".{section}.", kind=50004)

        row = field()
        if not row.get("enabled") or not row.get("state", 0) & 4 or row.get("text") != "":
            raise ValueError("The private NEXUS browser has no empty, focused Search control")
        phrase = words(query)
        if any(ord(c) < 32 or ord(c) == 127 for c in phrase):
            raise ValueError("Invalid browser query")
        self.view._issue(f"search {self.index(row)} " + phrase.encode("utf-8").hex())
        self.refresh()
        if norm(field().get("text")) != norm(phrase):
            raise ValueError("NEXUS did not accept the search text")
