"""Native NEXUS layer and oscillator output menus.

Right-to-left or reordered cards have no special cases. Use the numbered
header on the Layers page. The destination menu is the connection list.
"""

from .synth_nexus_controls import (
    choose,
    flag,
    name,
    node_id,
    norm,
    only,
    present,
    titled,
    words,
)


def _route_parts(edit):
    only(edit, {"op", "from", "action", "to"})
    src = node_id(edit.get("from"))
    kind = src.partition(":")[0]
    if kind not in ("osc", "layer"):
        raise ValueError("Use an osc:N or layer:N output. An FX group feeds Main FX.")
    action = edit.get("action", "set")
    if action not in ("connect", "disconnect", "set"):
        raise ValueError("Use route set, connect or disconnect")
    if "to" not in edit:
        raise ValueError("Name a destination or use to=[] for an empty set")
    raw = edit["to"]
    dests = raw if isinstance(raw, list) else [raw]
    result = []
    for dest in dests:
        if isinstance(dest, dict):
            if set(dest) != {"node"}:
                raise ValueError("This output menu selects a destination. It has no separate send gain.")
            dest = dest["node"]
        if kind == "layer" and norm(dest).replace(" ", "_") in {"new_group", "new_fx_group"}:
            dst = "new_group"
        else:
            dst = node_id(dest, "layer" if kind == "osc" else "group")
        if kind == "osc" and dst == "main":
            raise ValueError("An oscillator feeds layers. Select a layer for the connection to Main FX.")
        if dst not in result:
            result.append(dst)
    if not result and action != "set":
        raise ValueError("Specify at least one destination")
    if kind == "layer" and (action == "disconnect" or len(result) != 1):
        raise ValueError("Layer outputs use one destination. Set to main, group:N or new_group.")
    return src, action, result


def groups(c):
    return {
        k: [name(r) for r in c.under(card) if r.get("kind") == 50002]
        for k, card in c.cards().items()
        if k == "main" or k.startswith("group:")
    }


def _selector(c, src):
    kind, number = src.split(":")
    label = "oscillator header" if kind == "osc" else "layer header"
    options = []
    for r in c.labels["menu"]:
        ad = r.get("aid", "")
        if "." + label + "." in ad and titled(ad.partition(".")[2])[0] == int(number):
            options.append(r)
    menu = choose(options, src + " header menu")
    parent = c.rows[menu["p"]]
    if titled(name(parent))[0] != int(number):
        raise ValueError(f"Unexpected NEXUS header for {src}")
    if kind == "layer":
        current = [t for t in c.under(c.one(label)) if t.get("toggle") == 1]
        if len(current) != 1 or current[0] is not parent:
            raise ValueError(f"Expected the active layer {src}")
    return menu


def _header(c, src):
    # A generator may be shared by several layers. Clicking its own editor
    # selects a containing layer. Check the menu's displayed number again.
    c.page("routing")
    editor = c.one("edit", parent=c.card(src))
    c.invoke(editor)
    if c.active_page() != "layers":
        raise ValueError(f"Could not open {src}")
    return _selector(c, src)


def _choices(c, src, selector=None):
    osc = src.startswith("osc:")
    c.invoke(selector or _header(c, src))
    c.menu("Destinations" if osc else "Destination")
    options = {}
    for row in c.items:
        label = norm(name(row))
        if not osc and label in ("main fx", "new fx group"):
            key = "main" if label == "main fx" else "new_group"
        else:
            n, _ = titled(label)
            if n is None:
                continue
            key = ("layer:" if osc else "group:") + str(n)
        if key in options:
            raise ValueError(f"Non-unique destination for {src}: {key}")
        options[key] = row
    enabled = [k for k, r in options.items() if r.get("toggle") == 1]
    if not enabled or (not osc and len(enabled) != 1):
        raise ValueError(f"No unambiguous native output status on {src}")
    return enabled, options


def _graph(c, cards):
    # Every layer page exposes one tab per attached generator. Read all inputs
    # while visiting that layer once for its output, including shared OSCs.
    oscillators = [k for k in cards if k.startswith("osc:")]
    connections = {k: [] for k in oscillators}
    for src in cards:
        if not src.startswith("layer:"):
            continue
        selector = _header(c, src)
        head = c.one("oscillator header")
        for item in c.under(head):
            n, _ = titled(name(item))
            if n is None:
                continue
            key = "osc:" + str(n)
            if key not in connections:
                raise ValueError(f"{src} exposes an unknown {key}")
            if src not in connections[key]:
                connections[key].append(src)
        connections[src], _ = _choices(c, src, selector)
        c.reopen()
    for key in oscillators:
        if not connections[key]:
            connections[key], _ = _choices(c, key)
            c.reopen()
    for key in cards:
        if key.startswith("group:"):
            connections[key] = ["main"]
    return connections


def read_connections(c, sources=None):
    c.page("routing")
    cards = c.cards()
    if sources is None:
        return _graph(c, cards)
    links = {}
    for key in sources:
        if key == "main":
            continue
        if key.startswith("group:"):
            links[key] = ["main"]
            continue
        links[key], _ = _choices(c, key)
        c.reopen()
    return links


def delta(before, after):
    # Report native consequences, e.g. a layer whose last input disappeared.
    lost = {k: before[k] for k in before.keys() - after.keys()}
    added = sorted(after.keys() - before.keys())
    out = {}
    if lost:
        out["removed_by_plugin"] = lost
    if added:
        out["created"] = added
    return out


def snapshot(c):
    c.page("routing")
    return {**dict.fromkeys(c.cards(), None), **groups(c)}


def route(c, edit):
    src, action, want = _route_parts(edit)
    before = snapshot(c)
    old, options = _choices(c, src)
    state = old
    start = want.copy()
    changes = []
    if src.startswith("layer:"):
        if action == "connect" and want != state:
            raise ValueError(f"{src} feeds {state[0]}. Use action='set' to change its only output.")
        if want != old:
            changes = want
    else:
        if action == "connect":
            want = list(dict.fromkeys(old + want))
        if action == "disconnect":
            want = [t for t in old if t not in want]
        # Connect new branches first, so the generator never loses all inputs
        # while being moved to a different layer.
        changes = [d for d in want if d not in old] + [d for d in old if d not in want]
    if any(d not in options for d in start) and action != "disconnect":
        raise ValueError(f"{src} offers {list(options)}")
    removed = False
    for dst in changes:
        if dst not in options:
            raise ValueError(f"{src} no longer offers {dst}")
        last = state
        c.invoke(options[dst])
        now = snapshot(c)
        if src not in now:
            if want:
                raise ValueError(f"{src} was removed by NEXUS")
            state = []
            removed = True
            break
        state, options = _choices(c, src)
        if src.startswith("osc:"):
            expected = set(last) ^ {dst}
            if set(state) != expected:
                raise ValueError(f"{src}: expected {sorted(expected)}, received {state}")
        elif dst == "new_group":
            if (
                len(state) != 1
                or not state[0].startswith("group:")
                or state[0] in before
                or state[0] not in now
            ):
                raise ValueError("NEXUS did not create the requested FX group")
            want = list(state)
    if not removed:
        c.reopen()
    if set(want) != set(state):
        raise ValueError(f"{src}: expected {want}, received {state}")
    after = snapshot(c)
    return {
        "op": "route",
        "from": src,
        "before": old,
        "to": state,
        "changed": set(old) != set(state),
        **delta(before, after),
    }


def _node_key(e):
    kind = e["op"]
    key = node_id(e.get(kind), None if kind == "node" else kind)
    if not key.startswith(("osc:", "layer:")):
        raise ValueError("Address an oscillator or a layer")
    return key


def _slot(c, key):
    selector = _header(c, key)
    if key.startswith("osc:"):
        # Oscillator tabs are native buttons in 5.4.14, with no selected bit.
        # A routing card can open a layer that has several generators. Address
        # the exact numbered tab before using its shared settings panel.
        tabs = [r for r in c.under(c.one("oscillator header")) if titled(name(r))[0] is not None]
        tab = c.rows[selector["p"]]
        if not any(t is tab for t in tabs):
            raise ValueError(f"No oscillator tab for {key}")
        if len(tabs) > 1 and tab.get("toggle") != 1 and not tab.get("selected"):
            c.invoke(tab)
            selector = _selector(c, key)
            tab = c.rows[selector["p"]]
        if tab.get("toggle") == 0 or tab.get("selected") is False:
            raise ValueError(f"Expected the active oscillator {key}")


def _type(c):
    return choose(
        (r for r in c.rows if name(r).endswith(" *mode") and ".oscFrame." in r.get("aid", "")),
        "oscillator mode",
    )


def _osc_type(c, key, kind):
    _slot(c, key)
    row = _type(c)
    old = name(row).removesuffix(" *mode")
    target = words(kind)
    if norm(old) != norm(target):
        c.invoke(row)
        c.menu(target)
    result = name(_type(c)).removesuffix(" *mode")
    if norm(result) != norm(target):
        raise ValueError(f"{key} type is {result}")
    return old, result


def create(c, e):
    kind = e["op"]
    if kind not in ("osc", "layer"):
        raise ValueError("Use op=osc or layer to add a module")
    only(
        e,
        {"op", "action", "layer", "type", "params", "volume", "pan", "sample", "wave"}
        if kind == "osc"
        else {"op", "action", "params", "volume", "pan"},
    )
    before = snapshot(c)
    if kind == "osc":
        layer = node_id(e.get("layer"), "layer")
        _slot(c, layer)
        c.invoke(c.one("Add Oscillator", include=".oscillator header."))
    else:
        c.page("layers")
        c.invoke(c.one("Add Layer", include=".layer header."))
    after = snapshot(c)
    key = choose((k for k in after.keys() - before.keys() if k.startswith(kind + ":")), "new " + kind)
    receipt = {"op": kind, "action": "add", "node": key, "changed": True, **delta(before, after)}
    src = (
        key
        if kind == "osc"
        else choose((k for k in receipt["created"] if k.startswith("osc:")), "new oscillator")
    )
    dst = key if kind == "layer" else layer
    if dst not in read_connections(c, [src])[src]:
        raise ValueError(f"NEXUS did not connect {src} to {dst}")
    receipt["connection"] = {src: [dst]}
    fields = {k: e[k] for k in ("params", "volume", "pan", "sample", "wave", "type") if k in e}
    if fields:
        receipt["settings"] = node(c, {"op": "node", "node": key, **fields})["after"]
    return receipt


def delete(c, e):
    only(e, {"op", "action", e["op"]})
    key = _node_key(e)
    before = snapshot(c)
    c.invoke(_header(c, key))
    c.menu("Delete Oscillator" if key.startswith("osc:") else "Delete Layer")
    after = snapshot(c)
    if key in after:
        raise ValueError(f"NEXUS did not remove {key}")
    return {"op": e["op"], "action": "delete", "node": key, "changed": True, **delta(before, after)}


def node(c, e):
    act = e.get("action", "set")
    if act == "add":
        return create(c, e)
    if act == "delete":
        return delete(c, e)
    if act != "set":
        raise ValueError("Use set, add or delete for a generator or layer")
    key = _node_key(e)
    only(
        e,
        {"op", "action", e["op"], "volume", "vol", "pan", "params", "sample", "wave", "type", "mute", "solo"},
    )
    if "vol" in e and "volume" in e:
        raise ValueError("Supply volume once")
    old, new = {}, {}
    if "type" in e or "wave" in e:
        if not key.startswith("osc:"):
            raise ValueError("Only an oscillator has a generator type or wave")
        if "type" in e:
            old["type"], new["type"] = _osc_type(c, key, e["type"])
        if "wave" in e:
            if "type" not in e:
                _slot(c, key)

            def wave():
                return choose(
                    (x for x in c.rows if name(x).endswith(" *wave") and ".oscFrame." in x.get("aid", "")),
                    "wave",
                )

            want = words(e["wave"])
            old["wave"] = name(wave()).removesuffix(" *wave")
            if norm(old["wave"]) != norm(want):
                c.invoke(wave())
                c.menu(want)
            new["wave"] = name(wave()).removesuffix(" *wave")
            if norm(new["wave"]) != norm(want):
                raise ValueError(f"{key} wave did not change as requested")
    if "sample" in e or ("type" in new and old["type"] != new["type"]):
        if not key.startswith("osc:"):
            raise ValueError("Set a sample on an oscillator")
        if "sample" in e and not e["sample"]:
            raise ValueError("Supply a NEXUS sample name")
        sound = select_sample(c, key, e.get("sample"))
        if sound:
            old["sample"] = sound.pop("before", None)
            new["sample"] = sound
    if "params" in e:
        _slot(c, key)
        from .synth_nexus_voice import voice_params

        a, b = voice_params(c, key, e["params"])
        old["params"], new["params"] = a, b
    for field in ("volume", "vol", "pan", "mute", "solo"):
        if field not in e:
            continue
        target = "vol" if field == "volume" else field
        if field in ("mute", "solo"):
            _slot(c, key)
            marker = ".layFrame." if key.startswith("layer:") else ".oscFrame."

            def resolve(target=target, marker=marker):
                _selector(c, key)
                return c.one(target, include=marker)

            if "toggle" not in resolve():
                raise ValueError(f"{key} {field} has no readable switch here. No toggle issued.")
        else:
            c.page("routing")

            def resolve(target=target):
                return c.one(target, parent=c.card(key))

        old[field] = present(resolve())
        if field in ("mute", "solo"):
            new[field] = c.switch(resolve, flag(e[field]))
        else:
            new[field] = c.range(resolve, e[field])
    if not new:
        raise ValueError("Supply volume, pan, wave, type or a params mapping")
    return {"op": e["op"], "node": key, "before": old, "after": new, "changed": old != new}


# Generator modes that need a sample. Presence and actual available sounds
# come from the running plugin. No pathname or factory content is embedded.
def _sound(c):
    return c.one("Search for sample", include=".Sample.", optional=True)


def _selected_sample(c):
    return choose(
        (name(r) for r in c.rows_in("samples") if r.get("selected")), "current NEXUS sample", optional=True
    )


def _close_samples(c):
    c.invoke(c.one("close", include=".samples."))
    if c.one("samples", kind=50008, optional=True):
        raise ValueError("The private NEXUS sample selector did not close")


def select_sample(c, key, sample=None):
    _slot(c, key)
    button = _sound(c)
    if not button:
        if sample is not None:
            raise ValueError(f"{key} has no sample browser in the current mode")
        return None
    c.invoke(button)
    previous = _selected_sample(c)
    if sample is None and previous:
        _close_samples(c)
        return {"name": previous, "kept": True}
    if sample is None:
        # Empty sample-backed generators disappear on the next plugin load.
        # Use NEXUS' own first sample (the Next command at the empty slot).
        _close_samples(c)
        c.invoke(c.one("next", include=".Sample."))
        c.invoke(_sound(c))
        selected = _selected_sample(c)
        if not selected:
            raise ValueError(f"{key} needs a sample. Specify sample by NEXUS browser name.")
        _close_samples(c)
        return {"name": selected, "default": "first available sample"}
    if isinstance(sample, str):
        sample = {"name": sample}
    if not isinstance(sample, dict):
        raise TypeError("Use a sample name or {name, expansion}")
    only(sample, {"name", "expansion"})
    desired = words(sample.get("name"))
    if "expansion" in sample:
        expansion = words(sample["expansion"])
        entry = choose((r for r in c.rows_in("expansions") if norm(name(r)) == norm(expansion)), expansion)
        if not entry.get("selected"):
            c.invoke(entry)
            if not any(
                r.get("selected") and norm(name(r)) == norm(expansion) for r in c.rows_in("expansions")
            ):
                raise ValueError(f"Expansion {expansion} did not open")
    # Exact matching, including the optional &Category& prefix; no first-hit substitutions.
    query = desired.split("&")[-1].strip()
    c.search("samples", query)
    choices = c.rows_in("samples")
    possible = [
        r
        for r in choices
        if norm(name(r)) == norm(desired)
        or ("&" not in desired and norm(name(r).split("&")[-1]) == norm(desired))
    ]
    selected = choose(possible, desired + " sample (narrow by expansion or &Category&name)")
    source = name(selected)
    c.invoke(selected)
    if c.one("samples", kind=50008, optional=True):
        if _selected_sample(c) != source:
            raise ValueError(f"{source} did not load")
        _close_samples(c)
    # The control's title is always 'Search for sample'. Its native selection
    # is the authoritative value, not the title or the browser filter.
    c.invoke(_sound(c))
    current = _selected_sample(c)
    if current != source:
        raise ValueError(f"NEXUS selected {current!r}, expected {source!r}")
    _close_samples(c)
    info = {"name": current}
    if "expansion" in sample:
        info["expansion"] = expansion
    return {"before": previous, **info}
