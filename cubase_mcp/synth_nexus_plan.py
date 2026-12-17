"""Optional offline Nexus editor plan. No UI, plugin, preset or host calls.

Indices are zero-based and refer to the chain at that step. References and
one-based occurrence numbers belong to instances and survive moves during a
batch. Posterior labels describe the requested chain, never verified state.
"""

from bisect import bisect_left
from collections import defaultdict
from copy import deepcopy
from dataclasses import dataclass, field


class _Issue(ValueError):
    def __init__(self, message, status="needs_detail", **fields):
        super().__init__(message)
        self.status = status
        self.fields = fields


def _name(value, key="type"):
    if not isinstance(value, str) or not value.strip():
        raise _Issue(f"Supply a nonempty effect {key}")
    return value.strip()


def _group(name):
    group = _name(name, "group").casefold()
    return "main" if group in ("main", "main fx") else group


@dataclass(eq=False)
class _Fx:
    type: str
    ref: str
    instance: int
    source: int | None = None
    bypass: bool | None = None
    params: dict = field(default_factory=dict)
    replacement: bool = False

    def entry(self):
        row = dict(type=self.type, ref=self.ref)
        if self.bypass is not None:
            row["bypass"] = self.bypass
        if self.params:
            row["params"] = dict(self.params)
        return row

    def change(self, edit):
        if "bypass" in edit:
            if type(edit["bypass"]) is not bool:
                raise _Issue("Use bypass=true or false")
            self.bypass = edit["bypass"]
        if "params" in edit:
            if not isinstance(edit["params"], dict):
                raise _Issue("Use params as a mapping of effect controls")
            self.params.update(deepcopy(edit["params"]))
        return self


def _stable(items):
    """Indices in an LIS. The complement contains just the effects that must move."""
    tails = []
    positions = []
    previous = []
    for i, item in enumerate(items):
        p = bisect_left(tails, item)
        previous.append(positions[p - 1] if p else None)
        if p < len(tails):
            tails[p], positions[p] = item, i
        else:
            tails.append(item)
            positions.append(i)
    result = set()
    i = positions[-1] if positions else None
    while i is not None:
        result.add(items[i])
        i = previous[i]
    return result


def position(edit, target):
    """Anchor an insertion to a named neighbour in the destination, after removing a moved instance."""
    which = [k for k in ("before", "after") if k in edit]
    if not which:
        return
    if len(which) > 1:
        raise _Issue("Give one neighbour, before or after")
    if edit.get("action") == "delete":
        raise _Issue("Delete by ref without a position")
    relation = which[0]
    ref = _name(edit[relation], relation)
    exact = [i for i, item in enumerate(target) if item.get("ref") == ref]
    choices = exact or [i for i, item in enumerate(target) if item["type"].casefold() == ref.casefold()]
    if len(choices) != 1:
        available = [item.get("ref", item["type"]) for item in target]
        raise _Issue(
            f"Choose {relation} by a unique destination ref. Available: {available}",
            "ambiguous" if choices else "needs_detail",
            choices=available,
        )
    index = choices[0] + int(relation == "after")
    if "index" in edit and (type(edit["index"]) is not int or edit["index"] != index):
        raise _Issue(f"{relation} {ref} gives index {index} in this group. Supplied index differs.")
    edit.pop(relation)
    edit["index"] = index


class _Plan:
    def __init__(self, scope):
        self.scope = _group(scope)
        self.issued = set()
        self.reserved = set()
        self.seq = 0
        self.counts = defaultdict(int)
        self.chain = []
        self.at = {}

    def build(self, before, edits, goal):
        for row in before:
            if isinstance(row, dict) and isinstance(row.get("ref"), str):
                self.reserved.add(row["ref"].strip())
        for row in edits or []:
            if isinstance(row, dict):
                key = "ref" if row.get("action") in ("add", "insert") else "new_ref"
                if isinstance(row.get(key), str):
                    self.reserved.add(row[key].strip())
        for i, raw in enumerate(before):
            self.at = {"before_index": i}
            e = self.row(raw)
            self.chain.append(self.fresh(e, e.get("ref"), i))
        self.old = deepcopy(self.chain)
        self.at = {}
        if goal is not None:
            self.target(goal)
        else:
            for i, raw in enumerate(edits):
                self.at = {"edit_index": i}
                self.edit(self.row(raw, action=True))
        self.at = {}

    def row(self, raw, action=False):
        if isinstance(raw, str) and not action:
            return {"type": raw}
        if not isinstance(raw, dict):
            raise _Issue("Supply an effect name or a rack entry")
        if "group" in raw and _group(raw["group"]) != self.scope:
            raise _Issue("Plan one known effects group at a time", group=raw["group"])
        if raw.get("op", "fx") != "fx":
            raise _Issue("This optional plan accepts op=fx. Use a named variant for a full preset.")
        if action or "goal_index" in self.at:
            allowed = {"op", "ref", "type", "instance", "bypass", "params", "group"}
            if action:
                allowed.update(("action", "index", "new_ref", "before", "after"))
            extra = sorted(set(raw) - allowed, key=str)
            if extra:
                raise _Issue("Some settings require manual editing", manual_fields=extra)
        entry = raw.copy()
        if entry.get("action") == "insert":
            entry["action"] = "add"
        for key in ("type", "ref", "new_ref"):
            if key in entry:
                entry[key] = _name(entry[key], key)
        if entry.get("bypass") is None and "before_index" in self.at:
            entry.pop("bypass", None)
        return entry

    def fresh(self, e, ref=None, source=None, replacing=None):
        name = _name(e.get("type"))
        if ref is None:
            while f"fx:{self.seq}" in self.issued or f"fx:{self.seq}" in self.reserved:
                self.seq += 1
            ref = f"fx:{self.seq}"
            self.seq += 1
        else:
            ref = _name(ref, "ref")
            if any(x.ref == ref and x is not replacing for x in self.chain):
                raise _Issue(f"Duplicate active ref {ref!r}. Give each instance its own ref.", "ambiguous")
        self.issued.add(ref)
        self.counts[name.casefold()] += 1
        return _Fx(
            name, ref, self.counts[name.casefold()], source, replacement=replacing is not None
        ).change(e)

    def choices(self, pool):
        return [
            dict(ref=x.ref, type=x.type, instance=x.instance, index=i)
            for i, x in enumerate(self.chain)
            if x in pool
        ]

    def find(self, e):
        ref = _name(e["ref"], "ref") if "ref" in e else None
        exact = next((x for x in self.chain if x.ref == ref), None)
        occ = e.get("instance")
        if "instance" in e and (type(occ) is not int or occ < 1):
            raise _Issue("Use a one-based instance number within this effect type")
        if exact and (occ is None or occ == exact.instance):
            return exact
        if exact and exact.type.casefold() != ref.casefold():
            raise _Issue(
                "The supplied ref and instance point to different effects", choices=self.choices([exact])
            )
        if ref and ref in self.issued and not exact:
            raise _Issue(f"Ref {ref!r} has left the chain", choices=self.choices(self.chain))
        label = ref or _name(e.get("type"))
        pool = [x for x in self.chain if x.type.casefold() == label.casefold()]
        found = [x for x in pool if occ is None or x.instance == occ]
        if len(found) == 1:
            return found[0]
        if not found:
            raise _Issue(f"No such effect {label!r} in this plan", choices=self.choices(pool or self.chain))
        raise _Issue(
            "Identify a duplicate with ref or a one-based instance", "ambiguous", choices=self.choices(found)
        )

    def edit(self, e):
        action = e.get("action", "set")
        if action not in ("add", "move", "set", "delete", "replace"):
            raise _Issue("Use add, move, set, delete or replace")
        if "new_ref" in e and action != "replace":
            raise _Issue("Use ref on add, new_ref on replace")
        if action == "add":
            item = self.fresh(e, e.get("ref"))
            if "instance" in e and (type(e["instance"]) is not int or e["instance"] != item.instance):
                raise _Issue(f"The next {item.type} has instance {item.instance}. Use ref to assign a name.")
            pos = len(self.chain)
        else:
            if action == "replace" and "ref" not in e:
                raise _Issue("Identify the old effect with ref and the new effect with type")
            item = self.find(e)
            pos = self.chain.index(item)
            if action == "delete":
                if any(k in e for k in ("bypass", "params", "index", "before", "after")):
                    raise _Issue("Delete by ref or instance. Settings on a deleted effect are ambiguous.")
                self.chain.pop(pos)
                return
            if action == "replace":
                new = self.fresh(e, e.get("new_ref"), item.source, item)
                self.chain.pop(pos)
                item = new
            else:
                if "type" in e and item.type.casefold() != _name(e["type"]).casefold():
                    raise _Issue("Use replace to switch the effect type")
                self.chain.pop(pos)
                item.change(e)
        if "before" in e or "after" in e:
            position(e, [v.entry() for v in self.chain])
        index = e.get("index", pos)
        if type(index) is not int or not 0 <= index <= len(self.chain):
            raise _Issue(f"Use a zero-based insertion index from 0 through {len(self.chain)}")
        self.chain.insert(index, item)

    def target(self, goal):
        desired = []
        entries = []
        free = defaultdict(list)
        requests = defaultdict(list)
        pinned = set()
        for i, raw in enumerate(goal):
            self.at = {"goal_index": i}
            e = self.row(raw)
            entries.append(e)
            x = None
            if "ref" in e and any(item and item.ref == e["ref"] for item in desired):
                raise _Issue("Use a different ref for each instance", "ambiguous")
            if "ref" in e and e["ref"] not in self.issued and "type" in e and "instance" not in e:
                x = self.fresh(e, e["ref"])
            elif "ref" in e or "instance" in e:
                x = self.find(e)
                if x.source in pinned:
                    raise _Issue(
                        "An existing instance may occupy only one destination",
                        "ambiguous",
                        choices=self.choices([x]),
                    )
                pinned.add(x.source)
                if "type" in e and _name(e["type"]).casefold() != x.type.casefold():
                    x = self.fresh(e, x.ref, x.source, x)
            else:
                requests[_name(e.get("type")).casefold()].append(i)
            desired.append(x)
        for x in self.chain:
            if x.source not in pinned:
                free[x.type.casefold()].append(x)
        for key, indices in requests.items():
            if len(indices) < len(free[key]):
                self.at = {"goal_index": indices[0]}
                raise _Issue(
                    "Which duplicate should remain? Give its ref or instance.",
                    "ambiguous",
                    choices=self.choices(free[key]),
                )
            controls = [{k: entries[i][k] for k in ("bypass", "params") if k in entries[i]} for i in indices]
            if len(free[key]) > 1 and any(q != controls[0] for q in controls[1:]):
                self.at = {
                    "goal_index": next(
                        i for i in indices if "params" in entries[i] or "bypass" in entries[i]
                    )
                }
                raise _Issue(
                    "Identify which duplicate receives these controls with ref or instance.",
                    "ambiguous",
                    choices=self.choices(free[key]),
                )
        # Repeated bare names request a layout, not a particular instance.
        # Let a stationary copy win before allocating or moving other copies.
        if any(free[k] and len(v) > 1 for k, v in requests.items()):
            self.align(entries, desired, pinned, free)
        for i, item in enumerate(desired):
            self.at = {"goal_index": i}
            e = entries[i]
            if item is None:
                available = free[_name(e["type"]).casefold()]
                item = available.pop(0) if available else self.fresh(e)
            desired[i] = item.change(e)
        self.chain = desired

    def align(self, entries, desired, pinned, free):
        """An LCS with exact references anchored to their legitimate sources."""
        n, m = len(self.chain), len(desired)

        def can(i, j):
            if desired[j] is not None:
                return desired[j].source == i
            return i not in pinned and self.chain[i].type.casefold() == _name(entries[j]["type"]).casefold()

        rows = [[0] * (m + 1) for _ in range(n + 1)]
        for i in reversed(range(n)):
            for j in reversed(range(m)):
                rows[i][j] = 1 + rows[i + 1][j + 1] if can(i, j) else max(rows[i + 1][j], rows[i][j + 1])
        i = j = 0
        while i < n and j < m:
            if can(i, j):
                if desired[j] is None:
                    item = self.chain[i]
                    desired[j] = item
                    free[item.type.casefold()].remove(item)
                i += 1
                j += 1
            elif rows[i + 1][j] > rows[i][j + 1]:
                i += 1
            else:
                j += 1

    def steps(self):
        old = self.old
        final = self.chain
        by_source = {x.source: x for x in final if x.source is not None}
        current = list(range(len(old)))
        out = []
        for i in reversed(range(len(old))):
            if i not in by_source:
                out.append(dict(action="delete", ref=old[i].ref, index=i))
                current.pop(i)
        # Explicitly reusing a just-retired alias is permitted. Free that
        # alias before using it again, irrespective of final visual order.
        pending = {
            old[i].ref: (pos, by_source[i]) for pos, i in enumerate(current) if by_source[i].replacement
        }
        while pending:
            ready = [k for k, (_, x) in pending.items() if x.ref == k or x.ref not in pending]
            if not ready:
                raise _Issue(
                    "The replacements exchange live refs. Supply distinct new_ref names.", "ambiguous"
                )
            for key in ready:
                pos, x = pending.pop(key)
                row = x.entry()
                row["new_ref"] = row.pop("ref")
                out.append(dict(action="replace", ref=key, index=pos, **row))
        target = list(by_source)
        keep = _stable(target)
        right = None
        for i in reversed(target):
            if i not in keep:
                start = current.index(i)
                current.pop(start)
                end = len(current) if right is None else current.index(right)
                current.insert(end, i)
                if start != end:
                    out.append(dict(action="move", ref=by_source[i].ref, from_index=start, index=end))
            right = i
        for pos, x in enumerate(final):
            if x.source is None:
                out.append(dict(action="add", index=pos, **x.entry()))
            elif not x.replacement:
                orig = old[x.source]
                change = {}
                if orig.bypass != x.bypass:
                    change["bypass"] = x.bypass
                params = {k: v for k, v in x.params.items() if k not in orig.params or v != orig.params[k]}
                if params:
                    change["params"] = params
                if change:
                    out.append(dict(action="set", ref=x.ref, index=pos, **change))
        return out


def plan(before=None, edits=None, goal=None, *, scope="main"):
    """Describe optional native editor steps. Does not inspect or change a plugin.

    before=None means an unknown chain. [] means a known empty group.
    goal entries may name effect types, existing refs or explicit instances.
    """
    result = dict(scope=scope, verified=False, steps=[], expected=None, refs={})
    worker = None
    try:
        if before is None:
            raise _Issue("Observe this group first. Use [] only for a known empty chain.", "unknown_start")
        if not isinstance(before, list) or (edits is None) == (goal is None):
            raise _Issue("Supply before plus either edits or goal")
        if not isinstance(edits if goal is None else goal, list):
            raise _Issue("Use an ordered list for edits or goal")
        worker = _Plan(scope)
        worker.build(before, edits, goal)
        return dict(
            result,
            status="ok",
            steps=worker.steps(),
            expected=[x.entry() for x in worker.chain],
            refs={x.ref: i for i, x in enumerate(worker.chain)},
        )
    except _Issue as issue:
        return dict(
            result, status=issue.status, error=str(issue), **getattr(worker, "at", {}), **issue.fields
        )
