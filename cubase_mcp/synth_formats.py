"""Conversions from a specific supported synth's decoded state. Originals are read-only."""

import re

from .synth_codec import (
    PP,
    SERUM,
    VITAL,
    compact,
    decode,
    encode_xfer,
    phase_read,
    split,
    vital_read,
    vital_write,
    wrap,
    xfer,
)


def serum_file(chunks, name=None):
    meta, dsp = xfer(chunks[b"Comp"])
    control, gui = xfer(chunks[b"Cont"])
    if dsp.get("component") != "processor" or gui.get("component") != "controller":
        raise ValueError("Need a complete Serum processor/controller pair")
    if (dsp.get("productVersion"), dsp.get("version")) != (gui.get("productVersion"), gui.get("version")):
        raise ValueError("Processor and controller use different Serum formats")
    for k, v in gui.items():
        if k in ("component", "presetHasBeenEdited") or v is None:
            continue
        if k not in dsp:
            dsp[k] = v
        elif isinstance(v, dict) and isinstance(dsp[k], dict):
            for prop, val in v.items():
                if prop == "FX" and k.startswith("FXRack"):
                    fx = dsp[k].get("FX", [])
                    if len(fx) != len(val):
                        raise ValueError("Unequal processor and controller FX counts")
                    for plugin, prefs in zip(fx, val):
                        # Default hints are per controller, not part of the saved
                        # sound. Never mix them into the actual plain parameters.
                        for key, setting in prefs.items():
                            if key != "defaultPlainValues":
                                if key in plugin and plugin[key] != setting:
                                    raise ValueError(f"Inconsistent FX metadata {k}/{key}")
                                plugin[key] = setting
                elif prop in dsp[k] and dsp[k][prop] != val:
                    raise ValueError(f"Ambiguous processor/controller field {k}/{prop}")
                else:
                    dsp[k][prop] = val
        elif v != dsp[k]:
            raise ValueError(f"Ambiguous processor/controller field {k}")
    meta = {**meta, **control}
    for d in (dsp, meta):
        d.pop("component", None)
        d["fileType"] = "SerumPreset"
        if name is not None:
            d["presetName"] = name
    return encode_xfer(meta, dsp)


def serum_host(data, template):
    # A fresh controller map is constructed from the selected patch itself,
    # without inheriting macro names, FX IDs or metadata from another preset.
    m, p = xfer(data)
    if m.get("product") != "Serum2" or m.get("fileType") != "SerumPreset" or p.get("component"):
        raise ValueError("Need a native Serum 2 preset")
    cid, chunks = split(template)
    if cid != SERUM:
        raise ValueError("Choose a Serum 2 VST3 instance as target")
    _, base = xfer(chunks[b"Comp"])
    _, controllers = xfer(chunks[b"Cont"])
    if not isinstance(m.get("version"), (int, float)) or m["version"] > base["version"]:
        raise ValueError(
            f"Serum preset format {m.get('version')} is newer than target {base['version']}. Use the plugin browser or a compatible VST3 snapshot."
        )
    meta = {k: v for k, v in m.items() if k not in ("fileType", "hash")}
    version = ["version", "product", "productVersion", "url", "vendor"]
    mp = {k: meta[k] for k in version if k in meta}
    ui = {}
    for k, v in list(p.items()):
        if k in version:
            ui[k] = v
        elif k not in base and k in controllers:
            ui[k] = p.pop(k)
        elif re.fullmatch(r"FXRack[0-9]+", k) and isinstance(v, dict):
            z = {}
            for key in ("displayName", "proxyParams"):
                if key in v:
                    z[key] = v.pop(key)
            if v.get("FX"):
                z["FX"] = [
                    {key: fx.pop(key) for key in list(fx) if key.startswith("kUI")} for fx in v["FX"]
                ]
            ui[k] = z
        elif re.fullmatch(r"Macro[0-9]+", k) and isinstance(v, dict):
            # Init has no MacroN entries in Cont. A name is still UI state,
            # even if this instance has never had a named macro before.
            if "name" in v:
                ui[k] = {"name": v.pop("name")}
        elif k in controllers:
            if controllers[k] is None:
                ui[k] = None
            elif isinstance(v, dict):
                z = {}
                for key in list(v):
                    if key in ("displayName", "name", "curveDisplayName") or key.startswith("kUI"):
                        z[key] = v.pop(key)
                ui[k] = z
    # Serialize only names carried by this preset. Do not copy labels
    # from the template even if it contains more named macros.
    p.pop("fileType", None)
    p["component"] = "processor"
    ui["component"] = "controller"
    for key in ("presetAuthor", "presetDescription", "presetName"):
        if key in meta:
            ui[key] = meta[key]
    # VST3 Info/Program chunks in the old template may name other presets.
    return wrap(
        template,
        {
            b"Comp": encode_xfer(dict(mp, component="processor"), p),
            b"Cont": encode_xfer(dict(meta, component="controller"), ui),
        },
    )


def convert(raw, ext, *, template=None, name=None):
    ext = ext.lower()
    cid, _, _ = decode(raw)
    if ext == ".vstpreset":
        if raw.startswith(b"VST3"):
            return raw
        if not template or split(template)[0] != cid:
            raise ValueError("Converting into a .vstpreset needs a matching instrument template or track")
        if cid == SERUM:
            return serum_host(raw, template)
        if cid == PP:
            import struct

            phase_read(raw)
            return wrap(template, {b"Comp": struct.pack("<II", 1, len(raw)) + raw})
        if cid == VITAL:
            return wrap(template, {b"Comp": vital_write(split(template)[1][b"Comp"], vital_read(raw))})
    if not raw.startswith(b"VST3"):
        raise ValueError("Export a native file from a VST3 snapshot, or use edit for the same format")
    chunks = split(raw)[1]
    if ext == ".serumpreset" and cid == SERUM:
        return serum_file(chunks, name)
    if ext == ".vital" and cid == VITAL:
        patch = vital_read(chunks[b"Comp"])
        if name is not None:
            patch["preset_name"] = name
        return compact(patch)
    if ext == ".zip" and cid == PP:
        head, _, _ = phase_read(chunks[b"Comp"])
        return chunks[b"Comp"][len(head) :]
    raise ValueError("Unsupported file pair. Use .vstpreset snapshots to preserve an opaque plugin.")


def phase_revision(raw):
    """Alias only states with identical members and non-audio chunks. Use byte hash separately for files."""
    from .synth_codec import sha

    if raw[:4] == b"VST3":
        cid, chunks = split(raw)
        body = chunks.pop(b"Comp")
        if cid != PP:
            raise ValueError("Expected Phase Plant")
    else:
        body = raw
        chunks = {}
    _, members, _ = phase_read(body)
    return sha(
        compact(
            {
                "phase_zip": [(k, sha(v)) for k, v in members.items()],
                "others": [(k.hex(), sha(v)) for k, v in chunks.items()],
            }
        )
    )


def matching(raw, refs):
    """Compare only with exact caller-supplied snapshots. No brand-specific inference."""
    from pathlib import Path

    from .synth_codec import sha

    if not isinstance(refs, dict):
        raise ValueError("references maps labels to snapshot paths")

    def key(b):
        if b[:4] != b"VST3":
            return (None, sha(b))
        cid, ch = split(b)
        return (
            cid,
            phase_revision(b)
            if cid == PP
            else [sha(ch[b"Comp"]), sha(ch[b"Cont"]) if b"Cont" in ch else None],
        )

    known = key(raw)
    matches = []
    for name, file in refs.items():
        if known == key(Path(file).read_bytes()):
            matches.append(name)
    return matches


def serum_payload_match(component, controller, observed):
    """Prove identity of all decoded fields except controller-only save/GUI hints."""
    from .synth_codec import xfer, pack

    def canonical(b, role):
        meta, tree = xfer(b)
        if any(d.get("product") != "Serum2" or d.get("component") != role for d in (tree, meta)):
            raise ValueError("Unexpected Serum state role")
        meta.pop("hash", None)
        if role == "controller":
            tree.pop("presetHasBeenEdited", None)
            for k, v in tree.items():
                if k.startswith("FXRack") and isinstance(v, dict):
                    for item in v.get("FX", []):
                        item.pop("defaultPlainValues", None)

        def ordered(x):
            if isinstance(x, dict):
                return {k: ordered(x[k]) for k in sorted(x)}
            if isinstance(x, list):
                return [ordered(v) for v in x]
            return x

        # Value types remain distinct, including bool, signed zero, int
        # and double. No tolerance on macro names, routes or sample data.
        return pack(ordered([meta, tree]))

    return canonical(component, "processor") == canonical(observed.component, "processor") and canonical(
        controller, "controller"
    ) == canonical(observed.controller, "controller")
