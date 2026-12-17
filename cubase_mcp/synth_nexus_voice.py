"""Per-generator controls and independent NEXUS arpeggiators."""

from .synth_nexus_controls import (
    choose,
    flag,
    label,
    name,
    node_id,
    norm,
    only,
    present,
    read_value,
    titled,
    words,
)


def _arc(c, layer):
    head = c.one("layer buttons")
    match = []
    for r in c.under(head):
        if r.get("kind") not in (50000, 50002) or not r.get("invoke"):
            continue
        n, txt = titled(name(r))
        if (layer == "main" and n is None and norm(txt) == "main") or (
            n is not None and layer == f"layer:{n}"
        ):
            match.append(r)
    return choose(match, layer + " ARP tab")


def select_arp(c, layer):
    c.page("arp")
    row = _arc(c, layer)
    if row.get("toggle") != 1:
        c.invoke(row)
    if _arc(c, layer).get("toggle") != 1:
        raise ValueError(f"ARP tab {layer} did not activate")
    return c.one("arpToggle", include=".arpeggiator.")


ARP_NUM = {"length", "gate", "octaves", "shuffle", "strum"}
ARP_OPTION = {"mode": "mode", "rate": "speed", "filter": "filter"}


def _arp_row(c, field):
    if field == "enabled":
        return c.one("arpToggle", include=".arpeggiator.")
    if field in ARP_NUM:
        return c.one(field, include=".arpeggiator.")
    suffix = " " + ARP_OPTION[field]
    return choose(
        (
            x
            for x in c.rows
            if name(x).endswith(suffix) and x.get("invoke") and ".arpeggiator." in x.get("aid", "")
        ),
        "ARP " + field,
    )


def _read_field(c, field):
    row = _arp_row(c, field)
    return name(row).removesuffix(" " + ARP_OPTION[field]) if field in ARP_OPTION else present(row)


def arp_info(c, layer):
    select_arp(c, layer)
    out = {}
    for field in ("enabled", "mode", "rate", "filter", "length", "gate", "octaves", "shuffle", "strum"):
        try:
            out[field] = _read_field(c, field)
        except ValueError:
            if field == "enabled":
                raise
    return out


def _fields(e):
    fields = {k: v for k, v in e.items() if k not in ("op", "layer", "action")}
    if "on" in fields:
        if "enabled" in fields and fields["on"] is not fields["enabled"]:
            raise ValueError("on and enabled disagree")
        fields["enabled"] = fields.pop("on")
    if "speed" in fields:
        if "rate" in fields:
            raise ValueError("Set rate once")
        fields["rate"] = fields.pop("speed")
    if "steps" in fields or "pattern" in fields:
        raise ValueError(
            "The ARP note grid does not expose individual steps. Use preset, copy_from or ARP controls."
        )
    only(fields, {"enabled", *ARP_NUM, *ARP_OPTION})
    if not fields or e.get("action", "set") != "set":
        raise ValueError("Set one or more per-layer ARP controls")
    if "enabled" in fields:
        flag(fields["enabled"])
    return fields


def _arp_menu(c, layer):
    select_arp(c, layer)
    c.invoke(c.one("menu", parent=_arc(c, layer)))
    if not c.items:
        raise ValueError(f"No native ARP menu on {layer}")


def _copy(c, source, layer):
    if source == layer:
        return
    _arp_menu(c, source)
    c.menu("Copy Arp")
    _arp_menu(c, layer)
    c.menu("Paste Arp")


def _preset_name(value):
    text = words(value)
    if "/" in text or "\\" in text or ":" in text:
        raise ValueError("Use the exact preset name visible in this NEXUS ARP browser")
    return text[:-4] if text.lower().endswith(".nap") else text


def _arp_input(e):
    changes = dict(e)
    inputs = [k for k in ("copy_from", "preset", "nap") if k in changes]
    if len(inputs) > 1:
        raise ValueError("Select one ARP source per step")
    method = changes.pop("action", "set")
    owner = node_id(e.get("layer"), "layer")
    source, preset = None, None
    if inputs:
        arg = inputs[0]
        value = changes.pop(arg)
        if arg == "copy_from" and method in ("set", "copy"):
            source = node_id(value, "layer")
        elif arg in ("nap", "preset") and method in ("load", "preset", "set", "nap"):
            preset = _preset_name(value)
        else:
            raise ValueError("ARP action and source disagree")
    elif method != "set":
        raise ValueError("Use ARP set, copy with copy_from or load with preset")
    params = _fields(changes) if (set(changes) - {"op", "layer"} or not inputs) else {}
    return owner, source, preset, params


def _arp_presets(c):
    c.invoke(c.one("Preset", include=".arpeggiator."))
    holder = c.one("presets", kind=50025)
    menu = choose((r for r in c.under(holder) if r["kind"] == 50008), "ARP preset list")
    return [r for r in c.under(menu) if r.get("kind") == 50007 and name(r)]


def _close_presets(c):
    c.invoke(c.one("close", parent=c.one("presets", kind=50025)))


def preset_names(c):
    select_arp(c, "main")
    if not c.one("Preset", include=".arpeggiator.").get("enabled"):
        # Looking up the list must never switch an ARP on, even on a copy.
        c.page("routing")
        layers = [k for k in c.cards() if k.startswith("layer:")]
        for layer in layers:
            select_arp(c, layer)
            if c.one("Preset", include=".arpeggiator.").get("enabled"):
                break
        else:
            raise ValueError("No active ARP browser; list installed names with action=arp and native=true")
    choices = [name(r) for r in _arp_presets(c)]
    _close_presets(c)
    return choices


def arp_choices(c):
    """Use an enabled tab only. An inspect never toggles Main or a layer."""
    c.page("routing")
    tabs = ["main", *(k for k in c.cards() if k.startswith("layer:"))]
    for layer in tabs:
        select_arp(c, layer)
        if all(_arp_row(c, k).get("enabled") for k in ARP_OPTION):
            break
    else:
        return {"available": False, "reason": "No active ARP menus on this sound"}
    out = {"available": True, "tab": layer}
    for k in ARP_OPTION:
        select_arp(c, layer)
        c.invoke(_arp_row(c, k))
        out[k] = [name(r) for r in c.items if r.get("enabled") and name(r) not in ("", "---")]
        c.reopen()
    return out


def _load_arp(c, preset):
    presets = _arp_presets(c)
    matches = [r for r in presets if norm(name(r)) == norm(preset)]
    if not matches:
        raise ValueError(f"No ARP preset {preset!r} here. Visible choices: {[name(r) for r in presets]}")
    item = choose(matches, preset)
    if not item.get("enabled") or item.get("offscreen"):
        raise ValueError(f"NEXUS does not expose the row for {preset!r} in this browser view")
    # Selecting a row does not load its pattern. Activate the one owned entry.
    c.view._issue(f"arppreset {c.index(item)}")
    c.refresh()
    holder = c.one("presets", kind=50025)
    actual = choose((r.get("text") for r in c.under(holder) if r["kind"] == 50004), "loaded pattern name")
    if norm(actual) != norm(preset):
        raise ValueError(f"NEXUS kept ARP {actual!r} after selecting {preset!r}")
    _close_presets(c)
    return actual


def _option_key(field, value):
    normalized = norm(value)
    # The same rhythmic unit can be shown as "1/8 T" by effects and "1/8T"
    # in the ARP menu. Match the actual choices; never infer a rate index.
    return "".join(normalized.split()) if field == "rate" else normalized


def arp(c, e):
    layer, source, preset, fields = _arp_input(e)
    switch = select_arp(c, layer)
    main_override = False
    if layer != "main" and not switch.get("enabled"):
        main = select_arp(c, "main")
        if present(main):
            # Main masks each layer. Work solely on the private copy, restoring
            # Main before serializing the patch. Never enable/disable Cubase.
            c.switch(lambda: _arp_row(c, "enabled"), False)
            main_override = True
        select_arp(c, layer)
    full = bool(source or preset)
    before = arp_info(c, layer) if full else {k: _read_field(c, k) for k in fields}
    info = {}
    if source:
        _copy(c, source, layer)
        info["copied_from"] = source
    if preset:
        if not c.one("Preset", include=".arpeggiator.").get("enabled"):
            c.switch(lambda: _arp_row(c, "enabled"), True)
            fields.setdefault("enabled", before["enabled"])
        info["loaded_preset"] = _load_arp(c, preset)
    if fields.get("enabled") is True:
        c.switch(lambda: _arp_row(c, "enabled"), True)
    elif fields.keys() - {"enabled"} and not _read_field(c, "enabled"):
        # Disabled arpeggiators hide the controls. Keep the stored toggle
        # unchanged unless it was explicitly requested.
        c.switch(lambda: _arp_row(c, "enabled"), True)
        fields["enabled"] = False
        before.setdefault("enabled", False)
    for key in ("mode", "rate", "filter", "length", "gate", "octaves", "shuffle", "strum"):
        if key not in fields:
            continue
        if key in ARP_OPTION:
            wanted = words(fields[key])
            target = _option_key(key, wanted)
            if target == _option_key(key, _read_field(c, key)):
                continue
            c.invoke(_arp_row(c, key))
            c.menu(wanted, by=lambda row, field=key, value=target: _option_key(field, name(row)) == value)
            if _option_key(key, _read_field(c, key)) != target:
                raise ValueError(f"ARP {key} did not change to {wanted}")
        else:
            c.range(lambda key=key: _arp_row(c, key), fields[key])
    if fields.get("enabled") is False:
        c.switch(lambda: _arp_row(c, "enabled"), False)
    after = arp_info(c, layer) if full else {k: _read_field(c, k) for k in fields}
    result = {"op": "arp", "layer": layer, "before": before, "after": after, **info}
    if main_override:
        select_arp(c, "main")
        c.switch(lambda: _arp_row(c, "enabled"), True)
        result.update(main_override=True, scope="layer settings stored while Main ARP takes priority")
        select_arp(c, layer)
    if full and before == after and (preset or source != layer):
        result["pattern_command"] = "accepted"
        result["changed"] = None  # The grid may differ despite identical exposed controls.
    else:
        result["changed"] = before != after
    return result


def _voice_rows(c, key):
    if key.startswith("layer:"):
        from .synth_nexus_routing import _selector

        _selector(c, key)
    marker = ".oscFrame." if key.startswith("osc:") else ".layFrame."
    result = []
    for row in c.rows:
        aid = row.get("aid", "")
        if marker not in aid or not name(row):
            continue
        group = c.rows[row["p"]]
        if name(group) in ("oscFrame", "layFrame", "Layer Matrix") or ".entries.Layer Matrix." in aid:
            continue
        title = name(row)
        if "toggle" not in row and "range" not in row:
            if row.get("kind") != 50003 or not row.get("invoke") or " " not in title:
                continue
            title = title.rsplit(" ", 1)[1]
        if title in ("*mode", "*wave", "mute", "solo"):
            continue
        result.append((name(group), title, row))
    return result


def _enum(row):
    return row.get("kind") == 50003 and row.get("invoke") and "range" not in row and "toggle" not in row


def _voice_value(row):
    return name(row).rsplit(" ", 1)[0] if _enum(row) else present(row)


def voice_snapshot(c, key):
    items = []
    for group, control, row in _voice_rows(c, key):
        info = {"value": _voice_value(row)} if _enum(row) else read_value(row)
        items.append({"param": group + "." + control, **info})
    return items


def _param(c, key, param):
    bus, _, control = words(param).rpartition(".")
    params = _voice_rows(c, key)
    filt = lambda v: label(v).strip("*")
    rows = [r for scope, k, r in params if (not bus or filt(bus) == filt(scope)) and filt(k) == filt(control)]
    if len(rows) != 1:
        options = [
            s + "." + k
            for s, k, r in params
            if (not bus or filt(s) == filt(bus))
            and (len(rows) != 0 and filt(k) == filt(control) or len(rows) == 0)
        ]
        raise ValueError(f"{key} needs a unique parameter for {param!r}. Available: {options}")
    return rows[0]


def voice_params(c, key, params):
    if not isinstance(params, dict) or not params:
        raise ValueError("Give params as {section.control: value}")
    old, new = {}, {}
    for param, value in params.items():

        def resolve(param=param):
            return _param(c, key, param)

        row = resolve()
        old[param] = _voice_value(row)
        if _enum(row):
            if norm(old[param]) != norm(words(value)):
                c.invoke(row)
                c.menu(value)
            if norm(_voice_value(resolve())) != norm(value):
                raise ValueError(f"{key} {param} did not change to {value}")
        elif "range" in row:
            c.range(resolve, value)
        else:
            c.switch(resolve, value)
        new[param] = _voice_value(resolve())
    return old, new
