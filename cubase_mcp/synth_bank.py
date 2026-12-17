"""Portable Nexus snapshots. Effect labels are supplied by the operator, not VST3 introspection."""

import json
import os
import struct
from pathlib import Path
from tempfile import TemporaryDirectory

from . import synth_nexus_graph as graph_labels, synth_nexus_macro as macro
from .synth_codec import NEXUS, sha, split

FORMAT = "nexus-rack-snapshots/1"
BASIS = "exact VST3 state matched to operator labels"
LABELS = "operator labels"
ROUTE = "full_preset_variant"


def content_id(b):
    try:
        cid, ch = split(b)
    except struct.error as exc:
        raise ValueError("Incomplete VST3 directory") from exc
    if cid != NEXUS or not ch.get(b"Comp"):
        raise ValueError("Nexus rack requires .vstpreset files with a Nexus component")
    return sha(ch[b"Comp"]) + (":" + sha(ch[b"Cont"]) if b"Cont" in ch else "")


def string(v):
    if not isinstance(v, str) or not v.strip():
        raise ValueError("Choose a nonempty label")
    return v.strip()


def _bus(value):
    if type(value) is int:
        return f"Group {value}"
    label = string(value)
    if label.casefold() in ("main", "main fx"):
        return "Main FX"
    kind, sep, name = label.partition(":")
    if sep and kind.casefold() in ("layer", "group"):
        label = string(name)
        return (
            label if label.casefold().startswith(kind.casefold() + " ") else kind.capitalize() + " " + label
        )
    return label


def _group(item, default="Main FX"):
    if "layer" in item:
        return _bus("layer:" + str(item["layer"]))
    if item.get("scope") in ("layer", "group") and "group" in item:
        return _bus(
            item["scope"]
            + ":"
            + (str(item["group"]) if type(item["group"]) is int else string(item["group"]))
        )
    return _bus(item.get("group", item.get("bus", item.get("scope", default))))


def _chains(items):
    if isinstance(items, list):
        yield None, items
    elif isinstance(items, dict):
        for bus, chain in items.items():
            if bus in ("layers", "groups") and isinstance(chain, dict):
                for label, effects in chain.items():
                    yield _bus(bus[:-1] + ":" + str(label)), effects
            else:
                yield _bus(bus), chain
    else:
        raise ValueError("Supply an ordered FX list or a mapping of bus labels to lists")


def _unique(label, reserved):
    name, n = label, 1
    while name in reserved:
        n += 1
        name = f"{label}#{n}"
    return name


def layout(items):
    entries, names = [], {}
    for bus, chain in _chains(items):
        if not isinstance(chain, list):
            raise ValueError(f"Supply the order of effects in {bus} as a list")
        for entry in chain:
            item = {"type": entry} if isinstance(entry, str) else entry
            if not isinstance(item, dict) or set(item) - {
                "ref",
                "type",
                "group",
                "bypass",
                "layer",
                "bus",
                "scope",
                "params",
            }:
                raise ValueError(
                    "Use effect names or entries with type, ref, group, bypass and optional params labels"
                )
            group = _group(item, bus or "Main FX")
            if bus is not None and group != bus:
                raise ValueError(f"Entry in {bus} also labelled {group}")
            row = dict(type=string(item.get("type")), group=group, bypass=item.get("bypass", False))
            if type(row["bypass"]) is not bool:
                raise ValueError("Bypass must be boolean")
            seen = names.setdefault(group, set())
            if "ref" in item:
                ref = string(item["ref"])
                if ref in seen:
                    raise ValueError(
                        f"Duplicate ref {ref!r} in {group}. Give each instance a ref or omit it."
                    )
                row["ref"] = ref
                seen.add(ref)
            if "params" in item:
                if not isinstance(item["params"], dict):
                    raise ValueError("Use a mapping for optional parameter labels")
                row["params"] = item["params"]
            entries.append(row)
    # Reserve all explicit names first so an earlier anonymous Delay cannot shadow a later named Delay.
    for row in entries:
        if "ref" not in row:
            seen = names[row["group"]]
            row["ref"] = _unique(row["type"], seen)
            seen.add(row["ref"])
    return sorted(entries, key=lambda row: row["group"])


def _labels(row):
    known = row.get("layout_known", row.get("fx") is not None and row.get("fx") != {})
    if type(known) is not bool or (not known and row.get("fx")):
        raise ValueError("Omit fx for unknown order or supply the actual list, including [] for known dry")
    row.update(layout_known=known, fx=layout(row.get("fx")) if known else None, basis=LABELS)
    if "graph" in row:
        row["graph"] = graph_labels.normalize(row["graph"])
    if "scene" in row:
        row["scene"] = string(row["scene"])
    if "routes" in row:
        if not isinstance(row["routes"], list):
            raise ValueError("Supply operator route labels as an array of strings")
        row["routes"] = [string(label) for label in row["routes"]]


def verify(manifest):
    if manifest.get("format") != FORMAT or manifest.get("class_id") != NEXUS:
        raise ValueError("Choose a Nexus rack snapshot bank")
    string(manifest["name"])
    macro.reference(manifest.get("macro_reference"))
    variants = manifest["variants"]
    if not isinstance(variants, list) or not variants:
        raise ValueError("Supply one or more snapshots")
    known = set()
    for i, row in enumerate(variants):
        try:
            path = Path(string(row["file"]))
            if (
                path.name != row["file"]
                or path.suffix.lower() != ".vstpreset"
                or path.drive
                or ":" in path.name
            ):
                raise ValueError("Use a preset beside the bank file")
            _labels(row)
            if "macro_key" in row and row["macro_key"] is not None:
                string(row["macro_key"])
            if "macro_values" in row:
                if row["macro_values"] != {}:
                    row["macro_values"] = macro.reference(row["macro_values"])
            string(row["id"])
            string(row["sha256"])
            name = row["name"] = string(row["name"])
            if name in known:
                raise ValueError(f"Duplicate snapshot name {name!r}. Choose distinct names.")
            known.add(name)
        except (KeyError, TypeError, ValueError, AttributeError) as exc:
            raise ValueError(f"variants[{i}] {exc}") from exc
    return manifest


def _take(job, entry):
    if "source" in entry:
        return None
    session = entry.get("editor_session", job.get("editor_session"))
    if session is None:
        raise ValueError("Provide source or editor_session for this take")
    fallback = job.get("editor_take", "final") if session == job.get("editor_session") else "final"
    return session, entry.get("editor_take", fallback)


def _source(job, entry, take):
    if "source" in entry:
        if "editor_session" in entry or "editor_take" in entry:
            raise ValueError("Use source or an editor take per variant, not both")
        src = Path(entry["source"]).resolve()
        copy = entry.get("copy", job.get("copy", False))
        if type(copy) is not bool:
            raise ValueError("Use copy=true for a standalone local snapshot")
        return src, src.read_bytes(), copy, None
    from . import synth_desk

    session, key = take
    meta, b, src, proof = synth_desk.read_take(dict(editor_session=session, editor_take=key))
    if meta["class_id"] != NEXUS:
        raise ValueError("Choose a completed Nexus editor take")
    return Path(src).resolve(), b, True, proof


def _publish(stage, dest):
    # Same-volume publication without replacing any existing file (even after a race).
    if os.name == "nt":
        stage.rename(dest)
    else:
        os.link(stage, dest)


def _same(path, digest):
    return (
        path.is_file()
        and not path.is_symlink()
        and path.resolve().parent == path.parent
        and sha(path.read_bytes()) == digest
    )


def _file(root, src, payload, copy, digest, staged, names, files, fresh):
    if src.parent == root:
        if src.suffix.casefold() != ".vstpreset":
            raise ValueError("Choose a .vstpreset source")
        names.setdefault(digest, src.name)
        return src.name
    if not copy:
        raise ValueError("Use copy=true to save a snapshot from a different folder")
    if digest in names:
        name = names[digest]
        if name in files or not src.exists() or not src.samefile(root / name):
            return name
    local = root / src.name
    if (
        src.suffix.casefold() == ".vstpreset"
        and _same(local, digest)
        and (not src.exists() or not src.samefile(local))
    ):
        names[digest] = local.name
        return local.name
    # Deterministic names allow later banks and repeated takes to share one independent local copy.
    name = "Nexus-" + digest[:32] + ".vstpreset"
    target = root / name
    if os.path.lexists(target):
        if not _same(target, digest) or (src.exists() and src.samefile(target)):
            raise FileExistsError(f"Snapshot name already belongs to another file: {name}")
    else:
        fresh(staged / name, payload)
        files[name] = digest
    names[digest] = name
    return name


def _entries(job):
    incoming = job.get("variants")
    if incoming is None:
        incoming = (
            [job] if not job.get("rack_bank") or job.get("source") or job.get("editor_session") else []
        )
    if not isinstance(incoming, list):
        raise ValueError("Provide a list of captured variants")
    if not job.get("rack_bank"):
        return incoming, None
    # Clone or extend without ever changing the source bank. old rows are copied
    # from verified files, never re-labelled with settings from the new take.
    parent = Rack(job["rack_bank"])
    inherited = []
    for row in parent.variants:
        inherited.append(
            dict(
                name=row["name"],
                source=str(parent.local_path(row)),
                copy=True,
                prepare=False,
                **{k: row[k] for k in ("fx", "scene", "graph", "routes", "layout_known") if k in row},
            )
        )
    return inherited + incoming, parent


def build(job, fresh, checkpoint=None):
    if job.get("rack_bank") and "output" not in job:
        if "variants" in job or "edits" in job:
            raise ValueError("Use rack_query or rack_compare to browse. Supply a new output for snapshots.")
        raw = Path(job["source"]).read_bytes() if job.get("source") and not job.get("rack_from") else None
        return Rack(job["rack_bank"]).report(job, raw)
    requested = Path(job["output"])
    if requested.suffix.lower() != ".json" or ":" in requested.name:
        raise ValueError("Choose a fresh .json output for the Nexus bank")
    root = requested.parent.resolve()
    path = root / requested.name
    if os.path.lexists(path):
        raise FileExistsError(f"Choose a new bank output. Already exists: {path}")
    entries, parent = _entries(job)
    if "observed_edits" in job and not (job.get("source") or job.get("editor_session")):
        raise ValueError("Provide the actual saved source or editor take with observed_edits")
    inherited = len(parent.variants) if parent else 0
    ref = job.get("macro_reference", parent.manifest.get("macro_reference") if parent else None)
    reference = macro.reference(ref)
    cached = {}
    if parent and reference and reference == parent.macro_reference:
        for prior in parent.variants:
            key = prior.get("macro_key", prior["id"])
            values = prior.get("macro_values", reference)
            if key and values:
                pair = (key, values)
                cached[prior["id"]] = pair if cached.get(prior["id"], pair) == pair else None
    prepared = []
    if not isinstance(entries, list) or not entries:
        raise ValueError("Supply a source, an editor session or one or more variants")
    rows, files, names, warnings, takes = [], {}, {}, [], {}
    learned = []
    reserved = {q["name"].strip() for q in entries if isinstance(q, dict) and isinstance(q.get("name"), str)}
    root.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=root, prefix=".rack-") as tmp:
        staged = Path(tmp)
        for i, q in enumerate(entries):
            try:
                if not isinstance(q, dict):
                    raise ValueError("Use a snapshot object")
                if checkpoint:
                    checkpoint()
                inherited_row = i < inherited
                observed = q.get("observed_edits")
                if observed is not None:
                    if not (parent and isinstance(observed, list) and observed):
                        raise ValueError(
                            "Use a parent rack_bank, from_variant and a list of observed_edits from the actual editor"
                        )
                    if "edits" in q or any(
                        k in q for k in ("graph", "fx", "layout_known", "routes", "scene")
                    ):
                        raise ValueError("Provide observed_edits or the full observed labels, not both")
                    if not all(isinstance(e, dict) and e.get("op") != "variant" for e in observed):
                        raise ValueError("Describe observed local edits relative to from_variant")
                    from . import synth_nexus_wire as wire

                    base = parent._named(string(q.get("from_variant", job.get("rack_from"))))
                    if not base.get("scene") or not base.get("graph"):
                        raise ValueError(
                            "Use a labelled scene as the base or supply the full observed labels"
                        )
                    captured = macro.resolve(
                        observed, [v for v in parent.variants if v.get("scene") == base.get("scene")], base
                    )
                    from . import synth_bank as bank

                    nodes, chain = wire._intent(bank, base, captured, 0)
                    q = dict(q, scene=base["scene"], graph=nodes, fx=chain, copy=q.get("copy", True))
                    if "routes" in base:
                        q["routes"] = base["routes"]
                prepare = q.get("prepare", job.get("prepare", False))
                take = _take(job, q)
                cache = (take, bool(prepare))
                if cache in takes:
                    src, proof, state, digest, file = takes[cache]
                else:
                    if inherited_row:
                        payload, src = parent.file(parent.variants[i])
                        proof, copy = None, True
                    else:
                        src, payload, copy, proof = _source(job, q, take)
                    state, digest = content_id(payload), sha(payload)
                    local = src
                    if prepare:
                        from . import synth_desk as desk

                        # Only on explicit request, once while authoring the bank.
                        with desk.transient() as work:
                            cid = desk._supply(work, payload)
                            proc = desk._start(work, cid, "check")
                            desk._finished(work, proc, checkpoint)
                            capture, detail = desk._capture(work, "final", payload)
                        returned = content_id(capture)
                        prepared.append(
                            dict(
                                variant=i,
                                version=detail["module"]["version"],
                                reserialized=returned != state,
                            )
                        )
                        if returned != state:
                            # Never reuse the input filename for different bytes in the same folder.
                            payload = capture
                            state, digest = returned, sha(payload)
                            local = staged / ("Nexus-" + digest[:32] + ".vstpreset")
                        copy = True
                    file = _file(root, local, payload, copy, digest, staged, names, files, fresh)
                    if take is not None:
                        takes[cache] = (src, proof, state, digest, file)
                    del payload
                if "name" in q:
                    name = q["name"]
                else:
                    default = (
                        src.stem if proof is None or src.stem in ("initial", "final") else f"Take {i + 1}"
                    )
                    name = _unique(default, reserved)
                    reserved.add(name)
                if "variants" not in job and not inherited_row:
                    name = job.get("variant_name", job.get("name", path.stem) if take is not None else name)
                row = dict(name=name, id=state, file=file, sha256=digest)
                for k in ("scene", "routes", "fx", "layout_known", "graph"):
                    if k in q or not inherited_row and k in job:
                        row[k] = q.get(k, job.get(k))
                if observed is not None and state == base["id"]:
                    raise ValueError(
                        "The supplied take still matches the starting sound. Use the changed take or params for just the knobs."
                    )
                if observed is not None and not any(row.get(k) != base.get(k) for k in ("graph", "fx")):
                    raise ValueError(
                        "No changed labels in observed_edits. Record what changed or use a named full variant."
                    )
                if inherited_row and reference == parent.macro_reference:
                    old = parent.variants[i]
                    row.update({k: old[k] for k in ("macro_key", "macro_values") if k in old})
                elif parent and reference and cached.get(state):
                    key_, current = cached[state]
                    row.update(macro_values=current, macro_key=key_)
                elif parent and reference:
                    # Preserve the new file verbatim, learn the actual starting
                    # values separately when extending a macro-aware collection.
                    try:
                        canonical, current, _ = macro._controller(
                            ((staged / file) if (staged / file).is_file() else (root / file)).read_bytes(),
                            reference,
                            checkpoint,
                        )
                        cached[state] = (content_id(canonical), current)
                        row.update(macro_values=current, macro_key=cached[state][0])
                    except (ValueError, OSError, KeyError) as ex:
                        if checkpoint:
                            checkpoint()
                        row.update(macro_values={}, macro_key=None)
                        warnings.append(dict(variant=i, macro_reference_unavailable=str(ex)))
                if observed is not None:
                    initial = (
                        rows[parent.variants.index(base)] if reference != parent.macro_reference else base
                    )
                    if row.get("macro_key", state) and row.get("macro_key", state) == initial.get(
                        "macro_key", initial["id"]
                    ):
                        raise ValueError(
                            "The supplied take still matches the starting sound. Use the changed take or params for just the knobs."
                        )
                    learned.append(
                        dict(
                            index=i,
                            base=base["name"],
                            name=name,
                            source="editor observation",
                            count=len(observed),
                        )
                    )
                if proof and proof.get("missed_parameter_flushes"):
                    warnings.append(
                        dict(
                            variant=i,
                            controller_confirmation="unconfirmed",
                            missed_parameter_flushes=proof["missed_parameter_flushes"],
                        )
                    )
                rows.append(row)
            except (ValueError, KeyError, TypeError, AttributeError, OSError) as exc:
                raise ValueError(f"variants[{i}] {exc}") from exc
        data = verify(dict(name=job.get("name", path.stem), format=FORMAT, class_id=NEXUS, variants=rows))
        if ref is not None:
            data["macro_reference"] = reference
        payload = json.dumps(data, ensure_ascii=False, indent=2, allow_nan=False).encode("utf8")
        fresh(staged / path.name, payload)
        if os.path.lexists(path):
            raise FileExistsError(f"Choose a new bank output. Already exists: {path}")
        copied = []
        for name, digest in files.items():
            try:
                _publish(staged / name, root / name)
                copied.append(name)
            except FileExistsError:
                if not _same(root / name, digest):
                    raise
        # The manifest is the commit point. Never publish references to changed sources.
        for filename, digest in {(r["file"], r["sha256"]) for r in rows}:
            if not _same(root / filename, digest):
                raise ValueError(f"Snapshot changed during bank creation: {filename}")
        _publish(staged / path.name, path)
    info = dict(
        status="saved",
        output=str(path),
        variants=len(rows),
        basis=LABELS,
        scope=ROUTE,
        plugin_verified=False,
        cubase_changed=False,
        copied=copied,
        snapshots=[{k: r[k] for k in ("name", "file", "layout_known")} for r in rows],
    )
    if learned:
        info["observed_variants"] = learned
    if inherited:
        info["inherited"] = inherited
    if prepared:
        info["native_capture"] = prepared
    if warnings:
        info["warnings"] = warnings
    if any(k in job for k in ("rack_query", "rack_compare", "rack_from")):
        try:
            info["rack_report"] = Rack(path).report(job)
        except (ValueError, TypeError, KeyError, OSError) as exc:
            info["rack_report"] = dict(status="incomplete", error=str(exc), executed=False)
    return info


def resolve_ref(items, e):
    ref = string(e["ref"])
    pool = items
    if (
        "source_group" not in e
        and e.get("action") != "move"
        and any(k in e for k in ("group", "layer", "bus", "scope"))
    ):
        pool = [v for v in pool if v["group"] == _group(e)]
    if "source_group" in e:
        group = _bus(e["source_group"])
        pool = [v for v in pool if v["group"] == group]
    exact = [v for v in pool if v["ref"] == ref]
    found = exact or [v for v in pool if v["type"].casefold() == ref.casefold()]
    if (
        e.get("action") != "move"
        and "source_group" not in e
        and any(k in e for k in ("group", "layer", "bus", "scope"))
    ):
        found = [v for v in found if v["group"] == _group(e)]
    if len(found) != 1:
        choices = [(v["group"], v["ref"]) for v in items]
        raise ValueError(f"Use a unique ref, adding source_group for repeated names: {choices}")
    return found[0]


def mutate(items, e):
    from .synth_nexus_plan import position

    e = dict(e)
    if e.get("action") == "insert":
        e["action"] = "add"
    if e.get("action") == "add" and "source_group" in e:
        # With add there is no source. Some clients use this spelling for the target.
        named = _bus(e.pop("source_group"))
        if _group(e, named) != named:
            raise ValueError("For add choose one destination group, e.g. group=3")
        if not any(k in e for k in ("group", "layer", "scope", "bus")):
            e["group"] = named
    if e["op"] != "fx" or set(e) - {
        "op",
        "ref",
        "index",
        "type",
        "action",
        "bypass",
        "group",
        "new_ref",
        "before",
        "after",
        "scope",
        "layer",
        "bus",
        "source_group",
    }:
        raise ValueError(
            "Nexus bank edits switch complete captured variants. For knob values use action=params."
        )
    act = e.get("action", "set")
    if act in ("bypass", "unbypass"):
        active = act == "bypass"
        if "bypass" in e and e["bypass"] is not active:
            raise ValueError("Bypass action and value disagree")
        e = dict(e, action="set", bypass=active)
        act = "set"
    if act not in ("add", "delete", "replace", "move", "set"):
        raise ValueError("Use fx add, delete, replace, move or set")
    items = list(items)
    if act == "add":
        new = dict(type=string(e["type"]), bypass=False, group="Main FX")
        if "ref" in e:
            new["ref"] = string(e["ref"])
        pos = None
    else:
        old = resolve_ref(items, e)
        pos = items.index(old)
        items.pop(pos)
        if act == "delete":
            if set(e) - {"op", "ref", "action", "group", "scope", "layer", "bus", "source_group"}:
                raise ValueError("Delete a rack entry by ref and optional group")
            if any(k in e for k in ("group", "layer", "bus", "scope")) and _group(e) != old["group"]:
                raise ValueError(f"Selected instance is in {old['group']}")
            return items
        new = old.copy()
        if act == "replace":
            new = dict(type=string(e["type"]), group=old["group"], bypass=False)
            if "new_ref" in e:
                new["ref"] = string(e["new_ref"])
        elif e.get("type", old["type"]) != old["type"]:
            raise ValueError("Use action=replace to change the effect type")
    group = _group(e, new["group"])
    if pos is not None and group == new["group"]:
        pos = sum(item["group"] == group for item in items[:pos])
    else:
        pos = None
    new.update(group=group, bypass=e.get("bypass", new["bypass"]))
    target = [it for it in items if it["group"] == group]
    position(e, target)
    index = e.get("index", len(target) if pos is None else pos)
    if type(index) is not int or not 0 <= index <= len(target):
        raise ValueError(f"Insert at 0..{len(target)} in {group}")
    target.insert(index, new)
    return layout([it for it in items if it["group"] != group] + target)


def named_bank(name):
    """Optional operator catalogues. Rack.preset still requires an exact hit."""
    return "@iris" if string(name).casefold().startswith("iris") else "@nexus"


def builtin(raw):
    """No directory scans, no opening a plug-in, no implicit full-sound switch."""
    key = content_id(raw)
    for alias in ("@iris", "@nexus"):
        try:
            bank = Rack(alias)
            if any(r["id"] == key for r in bank.variants):
                return alias
        except (OSError, KeyError, ValueError, TypeError):
            pass
    return None


def _meaning(row):
    return row["fx"], row.get("scene"), row.get("routes"), row.get("graph") or {}


class Rack:
    def __init__(self, filename, checkpoint=None):
        self._checkpoint = checkpoint
        self._macro_ids = {}
        if filename in ("@nexus", "@iris"):
            import os

            key = "CUBASE_MCP_NEXUS_BANK" if filename == "@nexus" else "CUBASE_MCP_IRIS_BANK"
            path = os.environ.get(key)
            if not path or not Path(path).is_absolute() or not Path(path).is_file():
                raise ValueError(
                    f"No local bank for {filename}. Use source=<preset file> without rack_from, "
                    f"or provide rack_bank=<Library.json path> or configure {key}."
                )
            filename = path
        self.path = Path(filename).resolve()
        if self.path.suffix.lower() != ".json":
            raise ValueError("Use rack_bank=<path to bank.json>")
        self.manifest = verify(json.loads(self.path.read_text(encoding="utf-8-sig")))
        self.variants = self.manifest["variants"]
        self.macro_reference = macro.reference(self.manifest.get("macro_reference"))

    def inspect(self, raw):
        value = content_id(raw)
        matches = [v for v in self.variants if v["id"] == value]
        result = dict(
            bank=self.manifest["name"],
            scope=ROUTE,
            match=bool(matches),
            basis="unknown_component",
            graph_status="unlabelled",
            layout_known=False,
        )
        values = self.macro_reference
        if not matches and values:
            normalized, values = macro.match(self, raw, value)
            if normalized:
                matches = [v for v in self.variants if v.get("macro_key", v["id"]) == normalized]
                result.update(match=bool(matches), macro_match="exact_after_restoring_reference_on_copy")
        if not matches:
            return result
        if len(matches) > 1:
            result["names"] = [v["name"] for v in matches]
            digest = sha(raw)
            matches = [v for v in matches if v["sha256"] == digest] or matches
        match = matches[0]
        if any(_meaning(v) != _meaning(match) for v in matches[1:]):
            # State equality cannot decide between conflicting operator labels.
            return dict(result, basis=LABELS, ambiguous=True, fx=None, graph_status="conflicting_labels")
        result.update({k: match[k] for k in ("name", "scene", "routes", "fx", "layout_known") if k in match})
        result.update(graph_labels.describe(match))
        result["basis"] = BASIS if match["layout_known"] else LABELS
        if "macro_match" not in result:
            values = match.get("macro_values", values)
        if values:
            result["macro_values"] = dict(values)
        if "macro_match" in result:
            result["basis"] = (
                "Exact VST3 state after restoring only reference macro values on a separate copy"
            )
        return result

    def report(self, job, raw=None):
        return graph_labels.report(self, job, raw)

    def local_path(self, row):
        f = (self.path.parent / row["file"]).resolve()
        if f.parent != self.path.parent:
            raise ValueError("A bank file moved outside its folder")
        return f

    def file(self, row):
        path = self.local_path(row)
        payload = path.read_bytes()
        if sha(payload) != row["sha256"] or content_id(payload) != row["id"]:
            raise ValueError("Rack snapshot changed on disk. Attach the current .vstpreset to a new bank.")
        return payload, path

    def preset(self, name):
        return self.file(self._named(name))

    def _named(self, name):
        rows = [v for v in self.variants if v["name"] == name]
        if not rows:
            rows = [v for v in self.variants if v["name"].casefold() == name.casefold()]
        if len(rows) != 1:
            hint = (
                " Use source=<file path> with rack_bank for a file."
                if name.casefold().endswith(".vstpreset")
                else ""
            )
            if not rows:
                raise ValueError(f"No exact snapshot named {name!r} in {self.manifest['name']}.{hint}")
            raise ValueError(f"Ambiguous snapshot name {name!r}. Specify the exact spelling.")
        return rows[0]

    def select(self, b, edits):
        if (
            self.macro_reference or any(isinstance(e, dict) and e.get("op") == "macro" for e in edits)
        ) and not (len(edits) == 1 and isinstance(edits[0], dict) and edits[0].get("op") == "variant"):
            return macro.select(self, b, edits)
        return self._select_full(b, edits)

    def _select_full(self, b, edits):
        from . import synth_nexus_wire as wire

        if wire.contains(edits):
            return wire.select(self, b, edits)
        before = self.inspect(b)
        anchor = self._named(before["name"]) if before.get("name") else None
        chain = anchor["fx"] if anchor else None
        named = False
        for i, e in enumerate(edits):
            try:
                if e.get("op") == "variant":
                    if set(e) != {"op", "name"}:
                        raise ValueError("Select a full preset with op=variant, name=<snapshot name>")
                    anchor = self._named(string(e["name"]))
                    named = True
                    chain = anchor["fx"]
                elif anchor is None:
                    if before.get("ambiguous"):
                        raise ValueError(
                            "Conflicting labels on the current sound. FX order is ambiguous."
                        )
                    raise ValueError(
                        "No exact Nexus snapshot match for the current instrument."
                    )
                elif chain is None:
                    raise ValueError(
                        f"FX order not labelled for {anchor['name']!r}."
                    )
                else:
                    chain = mutate(chain, e)
            except (KeyError, ValueError, TypeError, AttributeError) as ex:
                raise ValueError(f"edit[{i}] {ex}") from ex
        if not anchor:
            raise ValueError("Cannot locate the initial sound.")
        if chain == anchor["fx"]:
            dest = anchor
        else:
            candidates = [
                r
                for r in self.variants
                if r.get("layout_known", r.get("fx") is not None)
                and r["fx"] == chain
                and r.get("scene") == anchor.get("scene")
            ]
            if not candidates:
                raise ValueError(
                    f"Requested FX order is not captured in this scene for {anchor['name']!r}."
                )
            compatible = [r for r in candidates if graph_labels.local_change(anchor, r)]
            if not compatible:
                raise graph_labels.AmbiguousState(
                    "Matching the FX alone would change unrelated routing or nodes.",
                    [item["name"] for item in candidates], rejected_step="op=variant",
                )
            candidates = compatible
            if len({r["id"] for r in candidates}) > 1:
                raise ValueError("Several complete presets match the FX labels. No unique local change.")
            dest = candidates[0]
        data, f = self.file(dest)
        return (
            data,
            f,
            dict(
                route=ROUTE,
                origin=before.get("name"),
                named_variant=named,
                **{k: dest[k] for k in ("scene", "routes") if k in dest},
                destination=dest["name"],
                fx=dest["fx"],
                layout_known=dest["layout_known"],
                **graph_labels.describe(dest),
                scope="entire preset including non-FX settings",
                basis=BASIS if dest["layout_known"] else LABELS,
            ),
        )
