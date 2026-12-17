"""Phase Plant 2.3.0 dynamic automation. Keep child editor identity separate
from the local effect ID, lane order and the host's normalized slot value.
"""

from copy import deepcopy
from . import synth_phase as p
from .synth_snapins import key as compact

# Published in this order by 2.3.0. There is a gap between slots 36 and 37.
IDS = (*range(12610, 12646), *range(12711, 12739))
FIELD_NAMES = {
    ("disperser", "amount"): "order",
    ("disperser", "pinch"): "q",
    ("wavetable_generator", "wtpos"): "wavetable.frame",
    ("wavetable_generator", "position"): "wavetable.frame",
    ("wavetable_generator", "frame"): "wavetable.frame",
}
LABELS = {
    ("disperser", "order"): "Amount",
    ("reverb", "mix"): "Mix",
    ("reverb", "width"): "Width",
    ("reverb", "decay"): "Decay",
    ("delay", "feedback"): "Feedback",
    ("delay", "mix"): "Mix",
    ("host_proxy", "mix"): "Main Mix",
    ("host_proxy", "gain"): "Main Gain",
    ("analog_generator", "analog.sync"): "Sync",
    ("env_output", "output.pan"): "Pan",
    ("envelope", "envelope.attack"): "Attack",
    ("envelope", "envelope.decay"): "Decay",
    ("wavetable_generator", "wavetable.frame"): "Frame",
}


def slot_of(param):
    if type(param) is int and param in IDS:
        return IDS.index(param) + 1


def _leaf(obj, path, kind):
    alias = FIELD_NAMES.get((kind, compact(path)), path)
    fields = alias.split(".")
    # Use only family-specific shorthands whose native subtree is present.
    if len(fields) == 1 and alias not in obj:
        part = {"env_output": "output"}.get(kind, kind.removesuffix("_generator").removesuffix("_fx"))
        sub = obj.get(part)
        if isinstance(sub, dict) and any(compact(k) == compact(alias) for k in sub):
            fields.insert(0, part)
    cur = obj
    result = []
    for field in fields:
        if isinstance(cur, dict) and field not in cur:
            hits = [k for k in cur if compact(k) == compact(field) and not k.startswith("$")]
            if len(hits) != 1:
                raise ValueError(f"Unknown Phase Plant control {field!r}. Inspect the module's params.")
            field = hits[0]
        if field in (
            "$type",
            "type_id",
            "instance_id",
            "parent_group",
            "license_lock",
            "parent_group_modulator",
        ):
            raise ValueError("Choose an automatable control, not module metadata")
        if isinstance(cur, list) and field.isdecimal():
            field = str(int(field))
        cur = p.child(cur, field)
        result.append(field)
    if not result or isinstance(cur, (list, dict)) or cur is None:
        raise ValueError("Choose a control within this module")
    return result


def _data(modules, fields):
    return {
        "$type": "global_parameter_path",
        "module_path": modules,
        "parameter": {"$type": "item_path", "entries": fields},
    }


def _module_path(ref):
    # A nested host has a proxy and a main. Slot 1 of its proxy is the
    # inner host, not child snap-in 1. 6/1.Mix is [6,1,1], not [6,1].
    return [n for part in ref.split("/") if part for n in (part, "1")]


def _live(root, value, aliases, scope=""):
    """Old receipts could contain a shadowed bare numeric key. A live address wins."""
    ref = p.resolve_ref(value, aliases, scope)
    original = p.resolve_ref(value, {}, scope)
    if ref != original and all(k.isdecimal() for k in original.split("/")):
        parent, _, local = original.rpartition("/")
        try:
            p.inst(p.container(root, parent), local)
        except (KeyError, ValueError, IndexError):
            pass
        else:
            return original
    return ref


def path(root, target, aliases=None, scope=""):
    aliases = aliases or {}
    scope = _live(root, scope, aliases)
    name, _, suffix = target.partition(".")
    if not suffix:
        raise ValueError("Use a controllable leaf such as fx:2.mix or mod:1.attack")
    kind, _, identity = name.partition(":")
    # A usable native path (master.mix, lanes..., macros...) has priority over
    # a temporary name. Explicit fx:master.mix is always the named instance.
    native = p.container(root, scope)
    named = (
        name in aliases
        and name not in native
        and kind not in ("rack", "gen", "generator", "mod", "modulator")
    )
    if kind == "fx" or named:
        key = identity if kind == "fx" else name
        ref = _live(root, key, aliases, scope)
        parent, _, local = ref.rpartition("/")
        item = p.inst(p.container(root, parent), local)[2]
        obj = p.model(item)
        owner = _module_path(parent) + [local]
        sub = p.inside(item)
        if sub is not None and suffix.startswith(("master.", "macros.")):
            return _data(owner + ["1"], _leaf(sub, suffix, sub.get("$type", "")))
        keys = _leaf(obj, suffix, obj.get("$type", ""))
        if sub is not None:
            if keys in (["mix"], ["gain"]):
                return _data(owner + ["1"], ["master", *keys])
            if len(keys) == 3 and keys[0] == "macro_modulation_sources" and keys[2] == "macro_value":
                path = ["macros", keys[1], "value"]
                p.lookup(sub, path)
                return _data(owner + ["1"], path)
        return _data(owner, keys)
    if kind == "rack":
        scope = _live(root, identity, aliases)
    obj = p.container(root, scope)
    if kind in ("gen", "generator", "mod", "modulator"):
        domain = ["voice", "modules"] if kind in ("gen", "generator") else ["modulators"]
        if not identity.isdecimal():
            raise ValueError("Use the device array_index in gen:4.frame or mod:1.attack")
        seq = p.lookup(obj, domain)
        k = int(identity)
        slot = seq[k]
        if slot.get("type") == "none":
            raise ValueError("The selected Phase Plant module slot is empty")
        fields = domain + [str(k)] + _leaf(slot, suffix, slot["type"])
    else:
        fields = _leaf(obj, suffix if kind == "rack" else target, obj.get("$type", ""))
    return _data(_module_path(scope), fields)


def resolve(root, data):
    fields = data["parameter"]["entries"]
    ids = data["module_path"]
    if data.get("$type") != "global_parameter_path" or data["parameter"].get("$type") != "item_path":
        raise ValueError("unrecognized_path_kind")
    if not (
        isinstance(ids, list)
        and isinstance(fields, list)
        and fields
        and all(isinstance(k, str) and k for k in [*ids, *fields])
    ):
        raise ValueError("unrecognized_path")
    if any(k != "1" for k in ids[1::2]):
        raise ValueError("unknown_nested_host_path")
    ref = "/".join(ids[::2])
    fxid = None
    address = ".".join(fields)
    module = None
    if len(ids) % 2 or (ref and fields in (["master", "mix"], ["master", "gain"])):
        scope, _, number = ref.rpartition("/")
        fx = p.inst(p.container(root, scope), number)[2]
        obj = p.model(fx)
        if len(ids) % 2 == 0:
            if not p.inside(fx):
                raise ValueError("inner_master_missing")
            fields = fields[1:]
        fxid = fx["type_id"]
        kind = obj.get("$type")
        module = "fx"
        dest = f"fx:{ref}." + ".".join(fields)
    else:
        scope = ref
        obj = p.container(root, scope)
        dest = f"rack:{scope}.{address}" if scope else address
        if fields[:2] == ["voice", "modules"] or fields[0] == "modulators":
            domain = 2 if fields[0] == "voice" else 1
            module = "generator" if domain == 2 else "modulator"
            obj = p.lookup(obj, fields[: domain + 1])
            kind = obj["type"]
            ref = fields[domain]
            if kind == "none":
                raise ValueError("empty_slot")
            fields = fields[domain + 1 :]
        else:
            kind = obj.get("$type")
            module = "rack"
    base = p.lookup(obj, fields)
    if not fields or isinstance(base, (dict, list)):
        raise ValueError("missing_control")
    return dict(
        target=dest,
        module=module,
        ref=ref,
        container=scope,
        type=kind,
        type_id=fxid,
        param=".".join(fields),
        component_value=base,
        resolved=True,
    )


def describe(root, slot, record):
    data = record["target_path"]["data"]
    pid = IDS[slot - 1] if 1 <= slot <= len(IDS) else None
    row = dict(slot=slot, parameter_id=pid, slot_value=record.get("value"), resolved=False, raw_path=data)
    try:
        row.update(resolve(root, data))
    except (AttributeError, TypeError, ValueError, KeyError, IndexError) as exc:
        row["reason"] = str(exc) or "unknown_target"
        return row
    title = LABELS.get((row["type"], row["param"]))
    if row["type"] == "host_proxy" and len(data["module_path"]) % 2:
        row["path_status"] = "proxy_leaf_host_unverified"
    if row["module"] == "rack" and row["container"] and row["param"].startswith("macros."):
        row["path_status"] = "inner_macro_host_unverified"
    if title:
        row.update(control=title, expected_title=f"Automation slot {slot} > {title}")
    return row


def review(root):
    return [
        describe(root, n, r)
        for n, r in enumerate(root.get("automation", {}).get("slots", []), 1)
        if r.get("target_path", {}).get("data")
    ]


def published(studio, pid, rows):
    from .synth_proxy import published as query

    matches = query(studio, pid, rows, query="Automation slot")
    for item in matches:
        host = item.get("host") or {}
        title = host.get("title")
        if item.get("host_status") != "observed":
            continue
        prefix = f"Automation slot {item['slot']} > "
        if not title or not title.startswith(prefix) or title == prefix + f"Slot {item['slot']}":
            item["host_status"] = "unbound_or_unrecognized"
        else:
            item["control"] = title[len(prefix) :]
    return matches


def expose_inline(e):
    arg = e.get("expose")
    if arg is None:
        return []
    if isinstance(arg, str):
        return [(arg, None)]
    if isinstance(arg, list):
        return [(k, None) for k in arg]
    if isinstance(arg, dict):
        return list(arg.items())
    raise ValueError("Use expose='mix', ['mix', 'width'], or {'mix': 3}")


class Assignments:
    def __init__(self, root, protected=()):
        self.root = root
        self.slots = root.get("automation", {}).get("slots", [])
        self.reserved = set(protected)
        self.events = []
        self.local_changes, self.local_slots, self.pending = [], {}, []
        # Keep a local inventory for this batch. Only controls under a changed
        # instance/node need resolving, not all occupied slots in the patch.
        self.bound = {
            n: r["target_path"]["data"]
            for n, r in enumerate(self.slots, 1)
            if r.get("target_path", {}).get("data")
        }

    def _affected(self, match):
        rows = []
        for n, data in self.bound.items():
            if isinstance(data, dict) and match(data):
                row = describe(self.root, n, self.slots[n - 1])
                if row["resolved"]:
                    rows.append(row)
        return rows

    def _ancestors(self, scope):
        # A loaded nested host may itself carry local assignments. Keep those
        # separate from the top-level 64 IDs published to Cubase.
        owner = ""
        node = self.root
        for label in scope.split("/") if scope else ():
            owner = p.join(owner, label)
            node = p.inside(p.inst(node, label)[2])
            if id(node) not in self.local_slots:
                self.local_slots[id(node)] = Assignments(node)
            local = self.local_slots[id(node)]
            if local.bound:
                yield owner, local

    def affected(self, refs):
        for owner, local in self._ancestors(refs[0].rpartition("/")[0]):
            selected = local._fx_rows(q[len(owner) + 1 :] for q in refs)
            if selected:
                self.pending.append((owner, local, selected))
        return self._fx_rows(refs)

    def _fx_rows(self, refs):
        owners = set(refs)

        def matches(data):
            ids = data.get("module_path")
            if not isinstance(ids, list) or not all(isinstance(k, str) for k in ids):
                return False
            parts = ids[::2]
            return any("/".join(parts[:i]) in owners for i in range(1, len(parts) + 1))

        return self._affected(matches)

    def affected_node(self, scope, op, index):
        for owner, local in self._ancestors(scope):
            selected = local._node_rows(scope[len(owner) + 1 :], op, index)
            if selected:
                self.pending.append((owner, local, selected))
        return self._node_rows(scope, op, index)

    def _node_rows(self, scope, op, index):
        parent = _module_path(scope)
        head = ["voice", "modules", str(index)] if op == "generator" else ["modulators", str(index)]

        def matches(data):
            parameter = data.get("parameter")
            keys = parameter.get("entries") if isinstance(parameter, dict) else None
            return data.get("module_path") == parent and isinstance(keys, list) and keys[: len(head)] == head

        return self._affected(matches)

    def _index(self, e):
        pid = e.get("parameter_id")
        k = e.get("slot")
        if pid is not None:
            n = slot_of(pid)
            if n is None or (k is not None and k != n):
                raise ValueError("Use a current Phase Plant slot or its published parameter_id")
            k = n
        if k is not None and (type(k) is not int or not 1 <= k <= min(len(self.slots), len(IDS))):
            raise ValueError("Use an automation slot listed for this Phase Plant instance")
        return k

    def _write(self, index, data, j, action, **info):
        rec = self.slots[index - 1]
        box = rec["target_path"]
        if box.get("$type") != "data_slot":
            raise ValueError("Unrecognized Phase Plant automation slot format")
        if box.get("data"):
            if "previous_target" not in info:
                info["previous_target"] = describe(self.root, index, rec).get("target")
            if IDS[index - 1] in self.reserved:
                info["previous_slot_reserved"] = True
            self.reserved.add(IDS[index - 1])
        if data:
            self.bound[index] = data
        else:
            self.bound.pop(index, None)
        box["data"] = data
        self.events.append(
            dict(
                edit=j,
                slot=index,
                parameter_id=IDS[index - 1],
                action=action,
                host_points_edited=False,
                **info,
            )
        )

    def change(self, e, aliases, scope, j):
        action = e.get("action", "set")
        key = self._index(e)
        dest = e.get("target")
        if dest is None and "ref" in e and "param" in e:
            dest = f"fx:{str(e['ref']).removeprefix('fx:')}.{e['param']}"
        link = path(self.root, dest, aliases, scope) if dest else None
        hits = sorted(n for n, x in self.bound.items() if link and x == link)
        if action in ("delete", "remove", "unassign") or e.get("delete") is True:
            if key is not None:
                if link and key not in hits:
                    raise ValueError("The selected slot belongs to another control")
                hits = [key] if self.slots[key - 1]["target_path"]["data"] else []
            elif not link:
                raise ValueError("Remove by slot, parameter_id or target")
            if not hits:
                self.events.append(dict(edit=j, action="already_unassigned", slot=key, target=dest))
            for n in hits:
                self._write(n, {}, j, "unassigned")
            return
        if not link or action not in ("assign", "add", "move", "set"):
            raise ValueError("Use op='expose', target='fx:2.mix', optional slot, or action='remove'")
        info = resolve(self.root, link)
        explicit = key is not None
        if key is None:
            key = (
                hits[0]
                if hits
                else next(
                    (
                        i
                        for i, x in enumerate(self.slots, 1)
                        if i <= len(IDS) and not x["target_path"]["data"] and IDS[i - 1] not in self.reserved
                    ),
                    None,
                )
            )
        if key is None:
            raise ValueError("No free Phase Plant automation slot. Choose a slot explicitly to reassign it.")
        if key in hits:
            self.events.append(
                dict(
                    edit=j,
                    action="already_exposed",
                    slot=key,
                    target=info["target"],
                    parameter_id=IDS[key - 1],
                )
            )
            return
        for n in hits:
            self._write(n, {}, j, "unassigned", moved_to_slot=key, source_explicit=action == "move")
        used = self.slots[key - 1]["target_path"]["data"]
        self._write(
            key,
            link,
            j,
            "reassigned" if used or hits else "exposed",
            target=info["target"],
            explicit=explicit,
        )

    def after(self, rows, changes, j, *, moved=False):
        self._after(rows, changes, j, moved)
        for owner, local, selected in self.pending:
            prefix = owner + "/"
            relative = {
                k[len(prefix) :]: v[len(prefix) :] if v and v.startswith(prefix) else None
                for k, v in changes.items()
                if k.startswith(prefix)
            }
            local._after(selected, relative, j, moved)
            for record in local.events:
                record.pop("parameter_id", None)
                self.local_changes.append(dict(container=owner, **record))
            local.events.clear()
        self.pending.clear()

    def _after(self, rows, changes, j, moved):
        # Rebase the whole path on a move. A replacement inherits direct
        # same-type controls only, never a similarly numbered descendant.
        for row in rows:
            data = deepcopy(row["raw_path"])
            index = row["slot"]
            ids = data["module_path"]
            owner = "/".join(ids[::2])
            ref = changes.get(owner)
            rebound = False
            if ref and (moved or row["module"] == "fx" and row["ref"] == owner):
                path = _module_path(ref)
                data["module_path"] = path[:-1] if len(ids) % 2 else path
                rebound = True
            try:
                current = resolve(self.root, data)
            except (KeyError, IndexError, TypeError, ValueError):
                current = {}
            if (
                current.get("resolved")
                and current.get("type") == row["type"]
                and current.get("type_id") == row["type_id"]
            ):
                if rebound:
                    self._write(
                        index,
                        data,
                        j,
                        "rebound",
                        previous_target=row["target"],
                        target=current["target"],
                        scope_moved=moved,
                    )
                continue
            self._write(index, {}, j, "destination_removed", previous_target=row["target"])

    def inline(self, e, aliases, scope, j, prefix):
        for name, slot in expose_inline(e):
            self.change(dict(target=f"{prefix}.{name}", slot=slot), aliases, scope, j)


def compare(key, prior, actual, changes, *, loaded=False):
    def get(s):
        return next((q for q in s.get("automation_slots", []) if q.get("parameter_id") == key), None)

    a, b = get(prior), get(actual)
    item = dict(
        scope="phase_dynamic_slot",
        slot=slot_of(key),
        verified=False,
        prior=(a or {}).get("target"),
        now=(b or {}).get("target"),
    )
    if not a and not b:
        return dict(item, verified=True, scope="phase_unassigned_slot")
    if not a or not b or not (a["resolved"] and b["resolved"]):
        return dict(item, reason="slot_target_exposed_or_detached")
    if any(a[k] != b[k] for k in ("module", "type", "type_id", "param")):
        return dict(item, reason="phase_slot_destination_changed")
    previous = a["target"]
    moved = False
    for row in changes:
        if (
            row.get("parameter_id") == key
            and row.get("action") == "rebound"
            and row.get("previous_target") == previous
        ):
            previous = row["target"]
            moved = moved or row.get("scope_moved") is True
    if previous != b["target"] or a["container"] != b["container"] and not moved:
        return dict(item, reason="phase_slot_destination_changed")
    if loaded and b["module"] == "fx":
        from .synth_verify import _effect_match

        proof = _effect_match(prior, actual, a["ref"], a["type_id"], phase=True, controlled=a["param"])
        if not proof or proof["current"] != b["ref"]:
            return dict(item, reason="preset_destination_missing_or_ambiguous")
        item.update(effect_correspondence=proof)
    return dict(item, verified=True)
