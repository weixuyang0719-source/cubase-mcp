"""Edit the ordered branch runs in a Serum rack by object identity.

Native FX positions are flat. A splitter owns the immediately following N slots in
each branch. Group moves carry their children. Deleting a splitter only ungroups.
"""


def kind(x):
    return next(k for k in x if k.startswith("FX"))


def width(x):
    return {"FXSplit": 2, "FXSplit3": 3, "FXSplitMS": 2}.get(kind(x), 0)


def branch_size(x, no):
    params = x[kind(x)].get("plainParams")
    n = params.get(f"kParamModuleCount{no}", 0) if isinstance(params, dict) else 0
    if not isinstance(n, (int, float)) or not n >= 0 or int(n) != n:
        raise ValueError("Invalid split size")
    return int(n)


def hierarchy(items):
    groups = {}
    order = []
    p = 0
    while p < len(items):
        item = items[p]
        order.append(item)
        p += 1
        if not width(item):
            continue
        branches = []
        for no in range(1, width(item) + 1):
            n = branch_size(item, no)
            entries = items[p : p + n]
            if len(entries) != n or any(width(e) for e in entries):
                raise ValueError(
                    "Nested or incomplete split counts. Use layout='flat' with explicit native module counts."
                )
            branches.append(entries)
            p += n
        groups[id(item)] = branches
    return order, groups


def emit(order, groups):
    out = []
    for item in order:
        out.append(item)
        if id(item) not in groups:
            continue
        node = item[kind(item)]
        data = node.get("plainParams")
        params = dict(data) if isinstance(data, dict) else {}
        for no, group in enumerate(groups[id(item)], 1):
            name = f"kParamModuleCount{no}"
            if group:
                params[name] = float(len(group))
            else:
                params.pop(name, None)
            out.extend(group)
        node["plainParams"] = params or "default"
    return out


def address(items, item):
    return next((i for i, x in enumerate(items) if x is item), None)


def location(root, groups, item):
    for b, r in enumerate(root):
        for v in r or ():
            if item is v:
                return b, r, address(r, item)
            for branch in groups.get(id(v), []):
                ix = address(branch, item)
                if ix is not None:
                    return b, branch, ix
    raise ValueError("No such FX instance in rack")


def rearrange(o, handles, e, old, new, bus):
    act = e["action"]
    racks = [o[f"FXRack{i}"] for i in range(3)]
    # Only the racks this edit reads or writes are parsed. The others are left byte-for-byte.
    root = [None, None, None]
    groups = {}

    def load(i):
        if root[i] is None:
            items, children = hierarchy(racks[i]["FX"])
            root[i] = items
            groups.update(children)
        return root[i]

    def load_rack_of(item):
        for i, r in enumerate(racks):
            if address(r["FX"], item) is not None:
                load(i)
                return

    if old is not None:
        load_rack_of(old)
    b, origin, ix = location(root, groups, old) if old is not None else (0, None, None)
    if origin is not None:
        origin.pop(ix)
    if act in {"delete", "replace"} and width(old):
        prev = groups.pop(id(old))
        if act == "replace" and width(new) == len(prev):
            groups[id(new)] = prev
        else:
            origin[ix:ix] = [x for branch in prev for x in branch]
    if act != "delete":
        if "before" in e or "after" in e:
            if "before" in e and "after" in e:
                raise ValueError("Choose a single insertion reference, before or after")
            anchor = handles[e["before"] if "before" in e else e["after"]]
            if anchor is old:
                raise ValueError("Use a different effect as the insertion reference")
            load_rack_of(anchor)
            target_bus, dest, at = location(root, groups, anchor)
            if "bus" in e and bus(e["bus"]) != target_bus:
                raise ValueError("The insertion reference is on another bus")
            if "split" in e or "branch" in e or "index" in e:
                raise ValueError("The insertion reference already selects the branch and position")
            if width(new) and not any(dest is r for r in root):
                raise ValueError("A splitter needs the main level of the destination rack")
            e = dict(e, index=at + int("after" in e))
        elif "split" in e and e["split"] is not None:
            owner = handles[e["split"]]
            load_rack_of(owner)
            if id(owner) not in groups or owner is old:
                raise ValueError("Use the ref of a separate, existing Split, Split3 or SplitMS")
            if width(new):
                raise ValueError("Use layout='flat' and explicit counts for nested splits")
            group = groups[id(owner)]
            n = e.get("branch")
            if type(n) is not int or not 1 <= n <= len(group):
                raise ValueError(f"Use branch 1..{len(group)}")
            if "bus" in e and location(root, groups, owner)[0] != bus(e["bus"]):
                raise ValueError("Destination branch belongs to a different bus")
            dest = group[n - 1]
        else:
            if "branch" in e:
                raise ValueError("Specify split by ref along with its 1-based branch")
            dest = load(bus(e.get("bus", b))) if origin is None or "bus" in e or "split" in e else origin
        if width(new):
            if not any(dest is r for r in root):
                raise ValueError("Move splitter to a bus or use native flat layout")
            groups.setdefault(id(new), [[] for _ in range(width(new))])
        p = e.get("index", ix if dest is origin else len(dest))
        if type(p) is not int or not 0 <= p <= len(dest):
            raise ValueError(f"Insert at index 0..{len(dest)} of selected chain")
        dest.insert(p, new)
    for rack, r in zip(racks, root):
        if r is not None:
            rack["FX"] = emit(r, groups)
