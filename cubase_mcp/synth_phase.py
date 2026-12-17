"""Phase Plant 2.3. Snap-in ids belong to their immediate host, not to their lane."""

from copy import deepcopy
from pathlib import Path
from math import isfinite

from .synth_codec import phase_read, split, PP
from . import synth_snapins as catalog, synth_ppwave, synth_ppslot, synth_envelopes


def val(v):
    if v is None or isinstance(v, (dict, list)) or isinstance(v, float) and not isfinite(v):
        raise ValueError("Expected a finite scalar")
    return ("true" if v else "false") if type(v) is bool else str(v)


def child(obj, k):
    if isinstance(obj, list):
        if not str(k).isdecimal():
            raise ValueError(f"Use a non-negative list index for {k!r}")
        return obj[int(k)]
    return obj[k]


def lookup(t, keys):
    for k in keys:
        t = child(t, k)
    return t


def assign(obj, params, *, effect_mode=False):
    for name, value in params.items():
        keys = name.split(".")
        t = lookup(obj, keys[:-1])
        k = keys[-1]
        if (
            k in ("$type", "type_id", "license_lock", "instance_id", "parent_group")
            or len(keys) == 1
            and (k in ("index", "parent_group_modulator") or k == "type" and not effect_mode)
            or isinstance(t, dict)
            and k not in t
            or isinstance(child(t, k), (dict, list))
        ):
            raise ValueError(
                f"Use a non-structural leaf for {name}. Available: "
                + (", ".join(t) if isinstance(t, dict) else f"{len(t)} items")
            )
        t[int(k) if isinstance(t, list) else k] = val(value)


def lane(m, i):
    if type(i) is not int or not 1 <= i <= len(m["lanes"]):
        raise ValueError(f"Use lane 1 to {len(m['lanes'])}")
    return m["lanes"][i - 1]


def rack(m, b):
    return lane(m, b)["snapins"]["snapins"]


def effects(m):
    for n, x in enumerate(m["lanes"], 1):
        for i, v in enumerate(x["snapins"]["snapins"]):
            yield n, i, v


def inst(m, ident):
    hits = [x for x in effects(m) if x[2]["instance_id"] == str(ident)]
    if len(hits) != 1:
        raise ValueError(f"Expected one instance {ident}, found {len(hits)}")
    return hits[0]


def model(v):
    s = v["state"]
    return s.get("proxy", s)["model"]


def inside(v):
    return v["state"].get("main", {}).get("model")


def group(v):
    return model(v).get("defaults", {}).get("parent_group", "0")


def join(scope, r):
    return f"{scope}/{r}" if scope else str(r)


def container(m, scope):
    if scope:
        for k in scope.split("/"):
            m = inside(inst(m, k)[2])
            if not m or "lanes" not in m:
                raise ValueError(f"{k} is not an effect container")
    return m


def nodes(m, key):
    return m["voice"]["modules"] if key == "generator" else m["modulators"]


def used(m, key):
    return [dict(t, array_index=n) for n, t in enumerate(nodes(m, key)) if t["type"] != "none"]


def route_keys(src):
    return src.get("path", {}).get("entries", [])


def route_name(target, scope=""):
    module = target.get("module", "local")
    name = ".".join(route_keys(target))
    if module != "local":
        return f"fx:{join(scope, module)}.{name}"
    return f"rack:{scope}.{name}" if scope else name


def active(m):
    g = m["globals"]
    return g["modulations"][: int(g["numModulations"])]


def review(o):
    m = o["model"]
    fx = []
    containers = {}
    links = {}
    reverse = {}

    def walk(node, scope):
        root = {
            "lanes": [{k: v for k, v in x.items() if k != "snapins"} for x in node["lanes"]],
            "modulators": used(node, "modulator"),
            "macros": node["macros"],
            "routing": active(node),
            "automation": [
                dict(x, slot=i + 1)
                for i, x in enumerate(node.get("automation", {}).get("slots", []))
                if x.get("target_path", {}).get("data")
            ],
        }
        if scope:
            root["params"] = {
                k: v
                for k, v in node.items()
                if k not in ("lanes", "globals", "modulators", "macros", "automation")
            }
            containers[scope] = root
        for j, x in enumerate(root["routing"]):
            route = join(scope, j)
            address = route_name(x["target"], scope)
            links[route] = dict(
                x, container=scope, target_address=address, source_address=route_name(x["source"], scope)
            )
            reverse.setdefault(address, []).append(route)
        for b, i, v in effects(node):
            q = model(v)
            ref = join(scope, v["instance_id"])
            g = group(v)
            fx.append(
                dict(
                    ref=ref,
                    type_id=v["type_id"],
                    type=q.get("$type"),
                    label=catalog.choices().get(v["type_id"], v["type_id"]),
                    lane=b,
                    index=i,
                    container=scope,
                    group=None if g == "0" else join(scope, g),
                    bypass=q.get("defaults", {}).get("enabled") == "false",
                    params=q,
                )
            )
            if inside(v) is not None:
                walk(inside(v), ref)
        return root

    head = walk(m, "")
    return dict(
        head,
        version=o.get("version"),
        resources=o.get("_resources", {}),
        wavetables=list(synth_ppwave.describe(o)),
        fx=fx,
        containers=containers,
        generators=used(m, "generator"),
        automation_slots=synth_ppslot.review(m),
        modulations=links,
        modulators_by_target=reverse,
        voice_settings={k: v for k, v in m["voice"].items() if k != "modules"},
        master=m.get("master"),
    )


def copied(e, *, family=False):
    data = Path(e["copy_file"]).read_bytes()
    cid, ch = split(data)
    if cid != PP:
        raise ValueError("Choose a Phase Plant .vstpreset snapshot")
    _, resources, patch = phase_read(ch[b"Comp"])
    source = patch["model"]
    scope, _, ref = resolve_ref(e["copy_ref"], {}).rpartition("/")
    source = container(source, scope)
    row = deepcopy(_family(source, ref) if family else inst(source, ref)[2])
    if family and e.get("clone_children") is False:
        row = row[:1]
    if any(k != "state.json" and k in str(row) for k in resources):
        raise ValueError(
            "Selected module references external ZIP resources. Use clone_ref in the source patch."
        )
    return row


def fxnew(e):
    if "copy_file" in e:
        return copied(e)
    name = e["type"]
    nested = catalog.nested(name)
    if nested:
        return nested
    typ, version, q = catalog.template(name)
    # Retain the established gentle settings for the two original shorthands.
    # init='native' requests the plug-in's own new module verbatim.
    if e.get("init") != "native":
        if typ == "ksdl":
            q.update(delay_time="0.25", feedback="0.25", mix="0.15", tone="0.5")
        elif typ == "ksrv":
            q.update(size="0.5", early="0.1", decay="1.2", damping="0.25", width="1", mix="0.15")
    return {
        "$type": "snapin_instance",
        "type_id": typ,
        "state": {
            "meta": {},
            "version": {"format": "1", "plugin": version, "sdk": "24"},
            "preset": {"path": "", "name": "", "edited": "false"},
            "model": q,
        },
    }


def address(path, source=False):
    keys = path.split(".") if isinstance(path, str) else list(map(str, path))
    if not keys or any(not k for k in keys):
        raise ValueError("Supply a complete modulation path")
    if source and keys[-1] != "modulation_source":
        keys.append("modulation_source")
    result = {
        "path": {"entries": keys, "$type": "item_path"},
        "$type": "modulation_source_id" if source else "modulation_target_id",
    }
    if not source:
        result["module"] = "local"
    return result


def resolve_ref(value, aliases, scope=""):
    """Addresses returned by review are absolute. Bare numbers are local to their owner."""
    if value is None or value == "":
        return ""
    key = str(value).removeprefix("fx:")
    absolute = key.startswith("/")
    if absolute:
        key = key[1:]
    if not key:
        return ""
    if any(not label for label in key.split("/")):
        raise ValueError("Use an FX address such as 6/1, or /1 for root instance 1")
    if "/" not in key and not absolute and key.isdecimal():
        key = join(scope, key)
    elif "/" in key:
        # A named container may be followed by a path. Numeric remaps are
        # exact: replacing a container cannot confer identity on its children.
        prefix, tail = key.split("/", 1)
        if not prefix.isdecimal() and prefix in aliases:
            key = join(aliases[prefix], tail)
    return aliases.get(key, key)


def leaf_ref(value, aliases, parent):
    ref = resolve_ref(value, aliases, parent)
    target, _, ident = ref.rpartition("/")
    if parent != target:
        raise ValueError(
            f"{value} belongs to {target or 'root'}. Use container={target!r} "
            "or specify to_container on an FX move."
        )
    return ident


def _redirect(aliases, changes):
    """Keep named handles and old full addresses following a single live instance."""
    for name, ref in list(aliases.items()):
        if ref in changes:
            if changes[ref] is None:
                del aliases[name]
            else:
                aliases[name] = changes[ref]
    aliases.update({old: new for old, new in changes.items() if new is not None and old != new})


def _subtree(ref, v):
    yield ref
    sub = inside(v)
    if sub is not None:
        for _, _, child_fx in effects(sub):
            yield from _subtree(join(ref, child_fx["instance_id"]), child_fx)


def _new_name(e, aliases, j):
    name = str(e.get("ref", "new:" + str(j))).removeprefix("fx:")
    if (
        not name
        or name.startswith("fx:")
        or name.isdecimal()
        or name in aliases
        or "." in name
        or "/" in name
    ):
        raise ValueError("Use a distinct nonnumeric temporary FX name such as ref='echo', or omit ref")
    return name


def _scope(e, aliases):
    arg = e.get("container")
    scope = resolve_ref(arg, aliases)
    if e["op"] != "fx" or e.get("action") == "add":
        return scope, scope, None
    move = e.get("action") == "move"
    source = resolve_ref(e.get("source_container", arg), aliases) if move else scope
    ref = resolve_ref(e.get("ref", ""), aliases, source)
    owner = ref.rpartition("/")[0]
    if move:
        if "source_container" in e and owner != source:
            raise ValueError(f"The specified source_container does not own {ref}")
        destination = e.get(
            "to_container", e.get("destination_container", arg if "container" in e else owner)
        )
        return owner, resolve_ref(destination, aliases), ref
    if "container" in e and owner != scope and resolve_ref(e.get("ref", ""), {}, scope) not in aliases:
        raise ValueError(f"Use container={owner!r} with FX {ref}, or omit container")
    return owner, owner, ref


def modulation_id(m, path, source, aliases, scope):
    if isinstance(path, str):
        prefix, _, tail = path.partition(".")
        if not source and prefix.startswith("fx:"):
            ref = leaf_ref(prefix, aliases, scope)
            snap = inst(m, ref)[2]
            q = address(tail)
            if isinstance(lookup(model(snap), route_keys(q)), (list, dict)):
                raise ValueError("Modulation requires a leaf target")
            q["module"] = ref
            return q
        if source and prefix.startswith(("macro:", "mod:")):
            key, idx = prefix.split(":", 1)
            field = "macros" if key == "macro" else "modulators"
            pos = int(idx) - 1 if key == "macro" else int(idx)
            if not 0 <= pos < len(m[field]) or m[field][pos].get("type") == "none":
                raise ValueError("No such source. macro:1 is Macro 1, mod:0 is modulation slot 0")
            path = [field, str(pos)]
    q = address(path, source)
    return q


def forget(m, indices):
    g = m["globals"]
    pool = g["modulations"]
    for i in sorted(indices, reverse=True):
        if not 0 <= i < int(g["numModulations"]):
            raise ValueError("No such modulation")
        item = pool.pop(i)
        # Inactive cells are recycled. Retire the removed row identity permanently.
        pool.append(dict(item, source={}, target={}, amount="0", curve="0", enabled="true"))
        g["numModulations"] = str(int(g["numModulations"]) - 1)


def edit_route(m, e, props, aliases, scope):
    g = m["globals"]
    n = int(g["numModulations"])
    pool = g["modulations"]
    a = e.get("action", "set")
    i = e.get("index", n)
    if type(i) is not int or not 0 <= i <= n or i >= len(pool):
        raise ValueError("Invalid modulation index or modulation pool full")
    if a == "delete":
        forget(m, [i])
        return i
    if a not in ("set", "add"):
        raise ValueError("Use set, add or delete")
    if a == "add" and i < n:
        if n >= len(pool):
            raise ValueError("Phase Plant modulation pool full")
        pool.insert(i, pool.pop())
    if a == "add" or i == n:
        g["numModulations"] = str(n + 1)
    cur = pool[i]
    for k in ("source", "target"):
        if k in e:
            cur[k] = modulation_id(m, e[k], k == "source", aliases, scope)
        if not cur[k]:
            raise ValueError("Supply both source and target")
    for k in ("amount", "curve", "enabled"):
        if k in e:
            props[k] = e[k]
    assign(cur, props)
    return i


def members(items, identity):
    refs = {identity}
    for item in items:
        if group(item) in refs:
            refs.add(item["instance_id"])
    return [it for it in items if it["instance_id"] in refs]


class _Routes:
    """Resolve observed indices despite pool compaction, including implicit FX/node deletes."""

    def __init__(self, m, scope):
        self.m = m
        self.original_scope = self.scope = scope
        self.seen = list(active(m))
        self.removed = {}
        self.names = {}

    def track(self, j):
        current = {id(row) for row in active(self.m)}
        for stable, row in enumerate(self.seen):
            if id(row) not in current:
                self.removed.setdefault(stable, j)

    def apply(self, e, props, aliases, scope, j):
        rows = active(self.m)
        pos = {id(row): i for i, row in enumerate(rows)}
        action = e.get("action", "set")
        key = e.get("ref")
        mode = e.get("index_mode", "current" if action == "add" else "stable")
        fields = [k for k in ("index", "stable_index", "current_index") if k in e]
        if len(fields) > 1:
            raise ValueError("Choose one modulation index: index, stable_index or current_index")
        index = e.get(fields[0]) if fields else None
        if fields and fields[0] != "index":
            mode = fields[0].removesuffix("_index")
        if mode in ("original", "observed"):
            mode = "stable"
        if mode not in ("current", "stable"):
            raise ValueError("Use index_mode='stable' for observed indices or 'current' for live order")
        if fields and (type(index) is not int or index < 0):
            raise ValueError("Use a non-negative modulation index")
        if key is not None:
            if not isinstance(key, str) or not key:
                raise ValueError("Use a nonempty temporary modulation name")
            if action == "add":
                if key in self.names:
                    raise ValueError(f"Modulation ref {key!r} already used")
            else:
                if fields or key not in self.names:
                    raise ValueError("Use ref from a prior mod add in this container, or a single index")
                mode, index = "stable", self.names[key]
        if index is None:
            i = len(rows)
        elif mode == "current":
            i = index
        elif index == len(self.seen) and (action == "add" or "source" in e and "target" in e):
            i = len(rows)
        elif index >= len(self.seen):
            raise ValueError(f"No stable modulation {index}. Use current_index for the live order.")
        else:
            i = pos.get(id(self.seen[index]))
            if i is None:
                raise ValueError(
                    f"Modulation {join(scope, index)} was removed in edit[{self.removed[index]}]. "
                    "Use current_index to select by live position."
                )
        append = action == "add" or action == "set" and i == len(rows)
        if append and ("target" not in e or "source" not in e):
            raise ValueError("Supply both source and target for a new modulation")
        if not append and i >= len(rows):
            raise ValueError(f"No modulation at {i}")
        item = None if append else rows[i]
        edit_route(self.m, dict(e, index=i), props, aliases, scope)
        if append:
            item = active(self.m)[i]
            self.seen.append(item)
        stable = next(k for k, row in enumerate(self.seen) if row is item)
        if key is not None:
            self.names[key] = stable
        return dict(
            edit=j,
            modulation=join(scope, i),
            action=action,
            stable_index=stable,
            index_mode=mode,
            current_index=i,
            container=scope,
        )


def _route_map(books):
    """Only scopes reached by edits participate. A retired container has no surviving routes."""
    changed, names = {}, {}
    for book in books.values():
        scope = book.scope
        if scope is None:
            positions = {}
        else:
            positions = {id(x): join(scope, i) for i, x in enumerate(active(book.m))}
        for original, row in enumerate(book.seen):
            now = positions.get(id(row))
            old = join(book.original_scope, original)
            if old != now:
                changed[old] = now
        for name, index in book.names.items():
            names[join(book.original_scope, name)] = positions.get(id(book.seen[index]))
    return changed, names


def _links_after(m, scope, changes, old_type, new_type, notes):
    """Local routes cannot acquire a different source just because its index exists elsewhere."""
    lost = {}
    for n, link in enumerate(active(m)):
        target = link.get("target", {})
        old = join(scope, target.get("module", "local"))
        if old not in changes:
            continue
        ref = changes[old]
        if ref and ref.rpartition("/")[0] == scope and old_type == new_type:
            if ref != old:
                target["module"] = ref.rpartition("/")[2]
                notes.append(dict(rebound_route=join(scope, n), target=route_name(target, scope)))
        else:
            lost[n] = dict(target=route_name(target, scope), source=route_name(link["source"], scope))
    if lost:
        notes.append(
            dict(
                disconnected_routes=[join(scope, k) for k in lost],
                removed=next(iter(changes)),
                removed_links=list(lost.values()),
            )
        )
        forget(m, lost)


def dest_pos(items, e, fallback):
    dest = e.get("index", fallback)
    if type(dest) is not int or not 0 <= dest <= len(items):
        raise ValueError(f"Use insertion index 0 to {len(items)}")
    return dest


def _placement(items, e, index, parent):
    """A gap may close one or more groups, but cannot split an open family."""
    ancestry = {"0": ()}
    for v in items:
        if v["type_id"] == "grup":
            ident = v["instance_id"]
            ancestry[ident] = (*ancestry[group(v)], ident)
    following = group(items[index]) if index < len(items) else "0"
    previous = "0"
    if index:
        v = items[index - 1]
        previous = v["instance_id"] if v["type_id"] == "grup" else group(v)
    opened = ("0", *ancestry[previous])
    if following not in opened:
        raise ValueError("Non-contiguous group at this position. Use a group or lane boundary.")
    allowed = opened[opened.index(following) :]
    if parent in allowed:
        return parent
    if "group" in e:
        raise ValueError(f"Index {index} splits a group. Omit index or use one of {allowed!r}.")
    return following


def _family(m, ref):
    b, index, item = inst(m, ref)
    if item["type_id"] == "grup":
        return members(rack(m, b), ref)
    return [item]


def _clone(root, scope, e, aliases):
    if "clone_ref" not in e:
        if "copy_file" in e:
            return copied(e, family=True), None
        return [fxnew(e)], None
    source = resolve_ref(e.get("source_container", scope), aliases)
    ref = resolve_ref(e["clone_ref"], aliases, source)
    owner, _, local = ref.rpartition("/")
    block = _family(container(root, owner), local)
    return deepcopy(block[:1] if e.get("clone_children") is False else block), owner


def _renumber(items, used):
    last = max(map(int, used), default=0)
    mapping = {}
    for k, v in enumerate(items, last + 1):
        old = v.get("instance_id")
        if old is not None:
            mapping[old] = str(k)
        v["instance_id"] = str(k)
        used.add(str(k))
    for v in items[1:]:
        model(v)["defaults"]["parent_group"] = mapping[group(v)]
    return mapping


def _sync_sub(sub, proxy, fields):
    if proxy is None:
        return
    for name in fields:
        keys = name.split(".")
        if name in ("master.mix", "master.gain"):
            proxy[keys[1]] = sub["master"][keys[1]]
        elif len(keys) == 3 and keys[0] == "macros" and keys[2] == "value":
            idx = int(keys[1])
            proxy["macro_modulation_sources"][idx]["macro_value"] = sub["macros"][idx]["value"]


def _apply_fx(v, e, props):
    if "bypass" in e:
        if type(e["bypass"]) is not bool:
            raise ValueError("bypass is a boolean")
        props["defaults.enabled"] = not e["bypass"]
    if "mix" in e:
        props["mix"] = e["mix"]
    proxy = model(v)
    # Only here, "type" can be a Filter or Distortion mode. A module's
    # structural type and the serialized $type remain protected.
    mode = (v.get("type_id"), proxy.get("$type")) in {("ksfi", "filter"), ("ksdt", "distortion")}
    assign(proxy, props, effect_mode=mode)
    sub = inside(v)
    if sub is not None:
        for field in ("mix", "gain"):
            if field in props:
                sub["master"][field] = proxy[field]
        for field in props:
            keys = field.split(".")
            if len(keys) == 3 and keys[0] == "macro_modulation_sources" and keys[2] == "macro_value":
                index = int(keys[1])
                sub["macros"][index]["value"] = proxy["macro_modulation_sources"][index]["macro_value"]


def edit_fx(root, scope, dest, ref, e, props, aliases, used, notes, j, assigns):
    a = e.get("action", "set")
    if a not in ("move", "add", "delete", "replace", "set"):
        raise ValueError("Unknown FX action")
    m = container(root, scope)
    target = m if scope == dest else container(root, dest)
    key = _new_name(e, aliases, j) if a == "add" else None
    i, b, parent, origin = None, 1, "0", []
    if a != "add":
        b, i, orig = inst(m, ref.rpartition("/")[2])
        if a == "set":
            _apply_fx(orig, e, props)
            return ref, {}
        parent = group(orig)
        origin = _family(m, orig["instance_id"])
    if a in ("add", "replace"):
        block, from_scope = _clone(root, scope, e, aliases)
        ids = _renumber(block, used)
        if from_scope is not None:
            notes.append(dict(edit=j, cloned={join(from_scope, k): join(dest, z) for k, z in ids.items()}))
    elif a == "move":
        block = origin
    else:
        block = []
    v = block[0] if block else None
    changes, old_slots = {}, []
    if origin:
        old, src = orig["instance_id"], rack(m, b)
        keep_children = a == "replace" or a == "delete" and not e.get("delete_children")
        removed = origin[:1] if keep_children else origin
        old_refs = [join(scope, x["instance_id"]) for x in removed]
        if a == "move" and any(dest == r or dest.startswith(r + "/") for r in old_refs):
            raise ValueError("Move a container outside its own descendants")
        if a != "move" or scope != dest:
            old_slots = assigns.affected(old_refs)
        for pr, x in zip(old_refs, removed, strict=True):
            changes.update({z: None for z in _subtree(pr, x)})
        if keep_children:
            owner = v["instance_id"] if v and v["type_id"] == "grup" else parent
            for x in origin[1:]:
                if group(x) == old:
                    model(x)["defaults"]["parent_group"] = owner
        remove = {x["instance_id"] for x in removed}
        src[:] = [x for x in src if x["instance_id"] not in remove]
        if a == "move":
            if scope != dest:
                _renumber(block, used)
            for pr, x in zip(old_refs, block, strict=True):
                now = join(dest, x["instance_id"])
                for z in _subtree(pr, x):
                    changes[z] = now + z[len(pr) :]
        elif a == "replace":
            changes[ref] = join(dest, v["instance_id"])
        _links_after(m, scope, changes, orig["type_id"], v and v["type_id"], notes)
        _redirect(aliases, changes)
        notes.append(
            dict(
                edit=j,
                input_ref=str(e.get("ref", "")),
                input_container=str(e.get("container", "")),
                removed_or_moved=ref,
                action=a,
                result_ref=changes[ref],
                address_changes=changes,
            )
        )
        if a == "delete":
            assigns.after(old_slots, {}, j)
            return None, changes
    dest_lane = e.get("lane", b if scope == dest and a != "add" else 1)
    same_lane = scope == dest and b == dest_lane
    old_parent = parent
    if not same_lane:
        parent = "0"
    if "group" in e:
        group_ref = e["group"]
        if group_ref in (None, "", 0, "0"):
            parent = "0"
        else:
            parent = leaf_ref(group_ref, aliases, dest)
            group_lane, _, parent_item = inst(target, parent)
            if parent_item["type_id"] != "grup" or ("lane" in e and group_lane != dest_lane):
                raise ValueError("Specify a Group in the destination lane")
            dest_lane = group_lane
    items = rack(target, dest_lane)
    fallback = i if i is not None and same_lane and b == dest_lane else len(items)
    if parent != "0" and "group" in e:
        family = members(items, parent)
        fallback = items.index(family[-1]) + 1
    elif "group" in e and old_parent != "0" and same_lane:
        seen = set()
        while old_parent not in seen:
            seen.add(old_parent)
            ancestor = group(inst(target, old_parent)[2])
            if ancestor == "0":
                break
            old_parent = ancestor
        else:
            raise ValueError("Cyclic group in this lane")
        fallback = items.index(members(items, old_parent)[-1]) + 1
    # A Group replacement retains the old members as a single block.
    carried = []
    if a == "replace" and v["type_id"] == "grup" and len(origin) > 1:
        carried = origin[1:]
        members_old = {x["instance_id"] for x in carried}
        src[:] = [x for x in src if x["instance_id"] not in members_old]
    index = dest_pos(items, e, min(fallback, len(items)))
    parent = _placement(items, e, index, parent)
    model(v)["defaults"]["parent_group"] = parent
    items[index:index] = [*block, *carried]
    new_ref = join(dest, v["instance_id"])
    if key is not None:
        aliases[key] = new_ref
    notes.append(
        dict(
            edit=j,
            action=a,
            ref=new_ref,
            lane=dest_lane,
            index=index,
            group=None if parent == "0" else join(dest, parent),
        )
    )
    _apply_fx(v, e, props)
    assigns.after(old_slots, changes, j, moved=scope != dest)
    return new_ref, changes


def clear_node_links(m, op, slot, scope, notes):
    head = ["voice", "modules", str(slot)] if op == "generator" else ["modulators", str(slot)]
    found = [
        i
        for i, q in enumerate(active(m))
        if any(
            v.get("module", "local") == "local" and route_keys(v)[: len(head)] == head
            for v in [q["source"], q["target"]]
        )
    ]
    if found:
        notes.append(dict(disconnected_routes=[join(scope, k) for k in found], removed=".".join(head)))
        forget(m, found)


def module_type(op, value):
    k = catalog.key(value)
    if op == "modulator":
        return {"env": "envelope", "envelope": "envelope", "lfo": "lfo", "random": "random"}.get(k, value)
    return {
        "analog": "analog_generator",
        "wavetable": "wavetable_generator",
        "noise": "noise_generator",
        "sampler": "sampler_generator",
        "filter": "filter_fx",
        "nonlinearfilter": "nonlinear_filter_fx",
        "distortion": "distortion_fx",
        "mix": "mix_fx",
        "group": "group",
        "env": "env_output",
        "envelope": "env_output",
        "output": "env_output",
    }.get(k, value)


def arrange_node(m, scope, op, e, props, notes):
    seq = nodes(m, op)
    a = e.get("action", "set")
    idx = e.get("index")
    if a == "add" and idx is None:
        idx = next((i for i, x in enumerate(seq) if x["type"] == "none"), None)
    if type(idx) is not int or not 0 <= idx < len(seq):
        raise ValueError("Use a free array_index from the current module list")
    v = seq[idx]
    active_slots = [k for k, w in enumerate(seq) if w["type"] != "none"]
    active_slots.sort(key=lambda k: int(seq[k]["index"]))
    if a == "add" and v["type"] != "none":
        raise ValueError("Occupied. Use replace to change this module.")
    if a not in ("add", "set", "replace", "delete", "move"):
        raise ValueError("Use add, move, replace, set or delete")
    if a not in ("add", "replace") and v["type"] == "none":
        raise ValueError(f"No {op} in slot {idx}")
    if a in ("delete", "replace"):
        clear_node_links(m, op, idx, scope, notes)
    if a != "set":
        before = active_slots.index(idx) if idx in active_slots else len(active_slots)
        if idx in active_slots:
            active_slots.remove(idx)
        if a == "delete":
            v["type"] = "none"
            v["index"] = "0"
        else:
            if a != "move":
                v["type"] = module_type(op, e["type"])
                v["enabled"] = "true"
                if v["type"] == "wavetable_generator" and not v["wavetable"]["wavetable"]["data"]:
                    v["wavetable"]["wavetable_name"] = "Default Wavetable"
                    v["wavetable"]["wavetable"]["data"] = {
                        "$type": "wavetable_reference",
                        "path": ["factory", "Morphs", "Default Wavetable.flac"],
                        "edited": "false",
                    }
            dest = e.get("position", before)
            if type(dest) is not int or not 0 <= dest <= len(active_slots):
                raise ValueError(f"Use a display position from 0 to {len(active_slots)}")
            active_slots.insert(dest, idx)
        for pos, k in enumerate(active_slots):
            seq[k]["index"] = str(pos)
        notes.append({op: idx, "action": a, "position": None if a == "delete" else int(v["index"])})
    if "group" in e and op == "modulator":
        parent = -1 if e["group"] is None else int(e["group"])
        if parent != -1 and (not 0 <= parent < len(seq) or seq[parent]["type"] != "group" or parent == idx):
            raise ValueError("Specify the slot of a modulator group")
        v["parent_group_modulator"] = str(parent)
    assign(v, props)
    return idx


def _edit(o, edits, protected):
    root = o["model"]
    assigns = synth_ppslot.Assignments(root, protected)
    aliases, ids, books = {}, {}, {}
    notes = []
    range_warnings = []
    topology_changed = False

    def routes(m, scope):
        if id(m) not in books:
            books[id(m)] = _Routes(m, scope)
        return books[id(m)]

    def descend(v, owner):
        sub = inside(v)
        if sub is not None:
            routes(sub, owner)
            for _, _, x in effects(sub):
                descend(x, join(owner, x["instance_id"]))

    for j, e in enumerate(edits):
        try:
            op = e["op"]
            props = dict(e.get("params", {}))
            scope, dest, ref = _scope(e, aliases)
            m = container(root, scope)
            if not scope and o.get("version") == {"format": "1", "plugin": "1046", "sdk": "24"}:
                if op in ("generator", "modulator"):
                    prefix = "output.envelope." if op == "generator" else "envelope."
                    synth_envelopes.phase(range_warnings, j, props, prefix)
                elif op == "layer":
                    synth_envelopes.phase(range_warnings, j, dict(e.get("output", {})), "output.envelope.")
            parent_proxy = None
            if scope and op in ("container", "macro", "master"):
                owner, _, iid = scope.rpartition("/")
                parent_proxy = model(inst(container(root, owner), iid)[2])
            action = e.get("action", "set")
            if op == "wave":
                if scope:
                    raise ValueError("Use a voice generator's array index for Phase Plant wavetables")
                info = synth_ppwave.bind(o, e)
                assign(root["voice"]["modules"][info["generator"]], props)
                notes.append(dict(edit=j, **info))
            elif op in ("expose", "automate"):
                assigns.change(e, aliases, scope, j)
            elif op == "fx":
                if action != "set":
                    topology_changed = True
                target = container(root, dest)
                if id(target) not in ids:
                    ids[id(target)] = {v["instance_id"] for _, _, v in effects(target)}
                remote = scope != dest
                if remote and id(m) not in ids:
                    ids[id(m)] = {v["instance_id"] for _, _, v in effects(m)}
                if remote or action in ("delete", "replace"):
                    routes(m, scope)
                    block = _family(m, ref.rpartition("/")[2])
                    if not remote and not (action == "delete" and e.get("delete_children")):
                        block = block[:1]
                    for x in block:
                        descend(x, join(scope, x["instance_id"]))
                result, changes = edit_fx(
                    root, scope, dest, ref, e, props, aliases, ids[id(target)], notes, j, assigns
                )
                if changes and (remote or action in ("delete", "replace")):
                    routes(m, scope).track(j)
                    for book in books.values():
                        if book.scope in changes:
                            book.scope = changes[book.scope] if remote else None
                if "expose" in e and result is not None:
                    assigns.inline(e, aliases, dest, j, "fx:" + result)
            elif op in ("generator", "modulator"):
                if action != "set":
                    topology_changed = True
                old = []
                if action in ("delete", "replace"):
                    routes(m, scope)
                    old = assigns.affected_node(scope, op, e.get("index"))
                idx = arrange_node(m, scope, op, e, props, notes)
                if action in ("delete", "replace"):
                    routes(m, scope).track(j)
                    assigns.after(old, {}, j)
                if "expose" in e:
                    assigns.inline(e, aliases, scope, j, op + ":" + str(idx))
            elif op == "layer":
                topology_changed = True
                if scope:
                    raise ValueError("Add voice layers to the synthesizer, not to an FX container")
                if e.get("action", "add") != "add":
                    raise ValueError("Use generator for existing layer slots")
                entries = [
                    ("group", {"group.group_name": e.get("name", "")}),
                    (e["type"], props),
                    ("env_output", dict(e.get("output", {}))),
                ]
                if "lane" in e:
                    lane(m, e["lane"])
                    entries[2][1]["output.target"] = "lane_" + str(e["lane"] - 1)
                slots = [
                    arrange_node(m, scope, "generator", {"action": "add", "type": kind}, values, notes)
                    for kind, values in entries
                ]
                notes.append(dict(layer=slots))
                if "wave" in e:
                    arg = e["wave"]
                    wave = dict(arg) if isinstance(arg, dict) else {"path": arg}
                    info = synth_ppwave.bind(o, dict(wave, index=slots[1]))
                    notes.append(dict(edit=j, **info))
            elif op == "lane":
                assign(lane(m, e["lane"]), props)
            elif op == "macro":
                if type(e["index"]) is not int or e["index"] < 0:
                    raise ValueError("Use a zero-based macro index")
                for k in ("name", "value", "range_mode"):
                    if k in e:
                        props[k] = e[k]
                assign(m["macros"][e["index"]], props)
                _sync_sub(m, parent_proxy, (f"macros.{e['index']}.{k}" for k in props))
            elif op == "mod":
                book = routes(m, scope)
                notes.append(book.apply(e, props, aliases, scope, j))
                book.track(j)
            elif op == "voice":
                assign(m["voice"], props)
            elif op == "master":
                assign(m["master"], props)
                _sync_sub(m, parent_proxy, ("master." + k for k in props))
            elif op == "container" and scope:
                assign(m, props)
                _sync_sub(m, parent_proxy, props)
            else:
                raise ValueError(
                    "Use generator, wave, layer, modulator, lane, macro, fx, mod, voice, container or master"
                )
        except Exception as err:
            name = e.get("op") if isinstance(e, dict) else "invalid edit"
            raise ValueError(f"edit[{j}] {name}: {err or type(err).__name__}") from err
    result = dict(handles=aliases, automation_changes=assigns.events, changes=notes)
    if range_warnings:
        result["range_warnings"] = range_warnings
    if assigns.local_changes:
        result["container_automation_changes"] = assigns.local_changes
    if topology_changed:
        result["external_automation"] = "verify_track_lane_targets_after_topology_change"
    remap, names = _route_map(books)
    if remap:
        result["modulation_index_changes"] = remap
    if names:
        result["modulation_handles"] = names
    return result


def edit(o, edits, *, protected=()):
    """Stage one patch in memory. No partial edits or escaped embedded assets on errors."""
    if not edits:
        return _edit(o, edits, protected)
    staged = dict(o, model=deepcopy(o["model"]))
    for name in ("_resources", "_new_assets"):
        if name in o:
            staged[name] = o[name].copy()
    result = _edit(staged, edits, protected)
    for name in ("model", "_resources", "_new_assets"):
        if name in staged:
            dst = o.setdefault(name, {})
            dst.clear()
            dst.update(staged[name])
    return result
