"""Lossless container handling for the private synth workbench. No plugin/host calls."""

import struct, json, io, hashlib, zipfile
from pathlib import Path
import sys

if sys.version_info >= (3, 14):
    from compression import zstd
else:
    import zstandard as zstd

ZstdError = zstd.ZstdError

SERUM = "56534558667350736572756D20320000"
PP = "EEB4229B003247D2007429F2006DAB52"
NEXUS = "ABCDEF019182FAEB726546584E455855"
SPIRE = "2D929CC57005469F9B6744A937E0E8D9"
VITAL = "56535456697461766974616C00000000"
FAMILIES = {SERUM: "Serum 2", PP: "Phase Plant", NEXUS: "Nexus", SPIRE: "Spire", VITAL: "Vital"}


def sha(b):
    return hashlib.sha256(b).hexdigest()


def compact(x):
    return json.dumps(x, ensure_ascii=False, separators=(",", ":"), allow_nan=False).encode()


def fresh(p, b):
    p = Path(p).resolve()
    p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("xb") as f:
        f.write(b)
    if sha(p.read_bytes()) != sha(b):
        raise IOError(f"File readback mismatch {p}")
    return str(p)


def split(b):
    if b[:4] != b"VST3" or len(b) < 56:
        raise ValueError("Expected .vstpreset with Comp chunk")
    i = struct.unpack_from("<Q", b, 40)[0]
    if i < 48 or b[i : i + 4] != b"List":
        raise ValueError("Missing VST3 List")
    n = struct.unpack_from("<I", b, i + 4)[0]
    chunks = {}
    for j in range(n):
        tag, x, l = struct.unpack_from("<4sQQ", b, i + 8 + 20 * j)
        if x < 48 or x + l > i or tag in chunks:
            raise ValueError("Invalid or ambiguous VST3 directory")
        chunks[tag] = b[x : x + l]
    return b[8:40].decode().upper(), chunks


def wrap(head, chunks):
    body = bytearray(head[:40] + bytes(8))
    table = []
    for k, b in chunks.items():
        table.append(struct.pack("<4sQQ", k, len(body), len(b)))
        body.extend(b)
    struct.pack_into("<Q", body, 40, len(body))
    return bytes(body) + b"List" + struct.pack("<I", len(table)) + b"".join(table)


def unpack(b):
    """Definite-length CBOR types emitted by Xfer. Unknown forms fail before writing."""
    r = io.BytesIO(b)

    def take(n):
        x = r.read(n)
        if len(x) != n:
            raise ValueError("Truncated CBOR")
        return x

    def item():
        typ, a = divmod(take(1)[0], 32)
        if a > 27:
            raise ValueError("Unknown CBOR form")
        if typ == 7:
            if a in (20, 21, 22):
                return [False, True, None][a - 20]
            if a in (25, 26, 27):
                return struct.unpack(">" + {25: "e", 26: "f", 27: "d"}[a], take(1 << (a - 24)))[0]
            raise ValueError("Unsupported CBOR simple value")
        n = a if a < 24 else int.from_bytes(take(1 << (a - 24)), "big")
        if typ == 0:
            return n
        if typ == 1:
            return -1 - n
        if typ == 2:
            return take(n)
        if typ == 3:
            return take(n).decode()
        if typ == 4:
            return [item() for _ in range(n)]
        if typ == 5:
            d = {}
            for _ in range(n):
                k = item()
                if k in d:
                    raise ValueError("Duplicate CBOR key")
                d[k] = item()
            return d
        raise ValueError("Tagged CBOR not supported")

    result = item()
    if r.read(1):
        raise ValueError("Trailing CBOR data")
    return result


def pack(v):
    def h(t, n):
        if n < 24:
            return bytes([32 * t + n])
        for i, m in enumerate((1, 2, 4, 8)):
            if n < 1 << (8 * m):
                return bytes([32 * t + 24 + i]) + n.to_bytes(m, "big")
        raise ValueError("CBOR integer too large")

    if v is None:
        return b"\xf6"
    if isinstance(v, bool):
        return b"\xf5" if v else b"\xf4"
    if isinstance(v, int):
        return h(0, v) if v >= 0 else h(1, -1 - v)
    if isinstance(v, float):
        return b"\xfb" + struct.pack(">d", v)
    if isinstance(v, bytes):
        return h(2, len(v)) + v
    if isinstance(v, str):
        x = v.encode()
        return h(3, len(x)) + x
    if isinstance(v, list):
        return h(4, len(v)) + b"".join(map(pack, v))
    if isinstance(v, dict):
        return h(5, len(v)) + b"".join(pack(k) + pack(y) for k, y in v.items())
    raise ValueError(type(v).__name__)


def xfer(b):
    if not b.startswith(b"XferJson\0"):
        raise ValueError("Unsupported Serum state")
    n = 17 + struct.unpack_from("<Q", b, 9)[0]
    meta = json.loads(b[17:n])
    size, encoding = struct.unpack_from("<II", b, n)
    if encoding != 2:
        raise ValueError("Unsupported Xfer payload encoding")
    raw = zstd.decompress(b[n + 8 :])
    if len(raw) != size:
        raise ValueError("Truncated Xfer preset")
    return meta, unpack(raw)


def encode_xfer(meta, p):
    raw = pack(p)
    z = zstd.compress(raw)
    meta = dict(meta, hash=hashlib.md5(z, usedforsecurity=False).hexdigest())
    m = compact(meta)
    return b"XferJson\0" + struct.pack("<Q", len(m)) + m + struct.pack("<II", len(raw), 2) + z


def phase_read(b):
    head = b[:8]
    if b.startswith(b"PK"):
        head = b""
    elif head[:4] != b"\1\0\0\0" or struct.unpack_from("<I", head, 4)[0] != len(b) - 8:
        raise ValueError("Use a Phase Plant VST3 snapshot, not a legacy binary .phaseplant")
    with zipfile.ZipFile(io.BytesIO(b[len(head) :])) as z:
        if len(z.namelist()) != len(set(z.namelist())):
            raise ValueError("Duplicate entries in Phase Plant archive")
        files = {n: z.read(n) for n in z.namelist()}
    return head, files, json.loads(files["state.json"])


def phase_write(head, files, p):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, compact(p) if name == "state.json" else data)
    b = out.getvalue()
    return (struct.pack("<II", 1, len(b)) if head else b"") + b


def vital_read(b):
    if not b.startswith(b"VstW"):
        return json.loads(b.rstrip(b"\0").decode("utf-8-sig"))
    if b[16:20] != b"CcnK" or b[24:28] != b"FBCh":
        raise ValueError("Unsupported Vital state")
    return json.loads(b[176 : b.rindex(b"}") + 1])


def vital_write(b, p):
    if not b.startswith(b"VstW"):
        return compact(p)
    payload = compact(p) + b[b.rindex(b"}") + 1 :]
    out = bytearray(b[:176] + payload)
    struct.pack_into(">I", out, 20, len(out) - 24)
    struct.pack_into(">I", out, 172, len(payload))
    return bytes(out)


def decode(b):
    chunks = {}
    if b[:4] == b"VST3":
        cid, chunks = split(b)
        x = chunks[b"Comp"]
    else:
        x = b
        if x[:4] in (b"\x06\x00\x00\x00", b"\x05\x00\x00\x00") and not x.startswith(b"PK"):
            raise ValueError(
                "This binary .phaseplant is not the VST3 state ZIP. Load in Phase Plant, then inspect or export its track as .vstpreset."
            )
        cid = SERUM if x.startswith(b"XferJson") else PP if x.startswith(b"PK") else VITAL
    meta = {}
    if cid == SERUM:
        meta, obj = xfer(x)
        if obj.get("product") != "Serum2":
            raise ValueError("Expected Serum 2")
        if b"Cont" in chunks and chunks[b"Cont"]:
            cm, ui = xfer(chunks[b"Cont"])
            if cm.get("component") != "controller":
                raise ValueError("Unrecognized Serum 2 controller")
            names = ["Macro" + str(i) for i in range(8)]
            racks = ["FXRack" + str(i) for i in range(3)]
            # Serum 2 serializes labels in Cont and the DSP in Comp. Join
            # labels when looking at native files or the host snapshot.
            display_keys = [
                key
                for key, item in ui.items()
                if isinstance(item, dict) and "displayName" in item and isinstance(obj.get(key), dict)
            ]
            for key in display_keys:
                obj[key]["displayName"] = ui[key]["displayName"]
            for name in names:
                if "name" in ui.get(name, {}):
                    obj[name]["name"] = ui[name]["name"]
            for key in racks:
                if "proxyParams" in ui.get(key, {}):
                    if "proxyParams" in obj[key]:
                        raise ValueError(f"Conflicting controller tables in {key}")
                    obj[key]["proxyParams"] = ui[key]["proxyParams"]
                old = ui.get(key, {}).get("FX", [])
                if old and len(old) != len(obj[key]["FX"]):
                    raise ValueError("Unequal Serum rack/Cont sizes")
                for fx, prefs in zip(obj[key]["FX"], old):
                    fx["_controller"] = prefs

            def emit_both(p):
                from copy import deepcopy

                original = deepcopy(ui)
                dsp = dict(p)
                for name in names:
                    if "name" in p[name]:
                        dsp[name] = dict(p[name])
                        original.setdefault(name, {})["name"] = dsp[name].pop("name")
                for key in display_keys:
                    dsp[key] = dict(p[key])
                    original[key]["displayName"] = dsp[key].pop("displayName")
                for key in racks:
                    prefs = original.setdefault(key, {})
                    fx = [dict(item) for item in p[key]["FX"]]
                    if fx:
                        prefs["FX"] = [item.pop("_controller", {}) for item in fx]
                    else:
                        prefs.pop("FX", None)
                    dsp[key] = dict(dsp[key], FX=fx)
                    if "proxyParams" in dsp[key]:
                        prefs["proxyParams"] = dsp[key].pop("proxyParams")
                    else:
                        prefs.pop("proxyParams", None)
                return wrap(
                    b, {**chunks, b"Comp": encode_xfer(meta, dsp), b"Cont": encode_xfer(cm, original)}
                )

            return cid, obj, emit_both
        fn = lambda p: encode_xfer(meta, p)
    elif cid == VITAL:
        obj = vital_read(x)
        if "settings" not in obj:
            raise ValueError("Expected .vital or VST3 instrument state")
        fn = lambda p: vital_write(x, p)
    elif cid == PP:
        h, f, obj = phase_read(x)
        obj["_resources"] = {k: sha(v) for k, v in f.items() if k != "state.json"}

        def fn(p):
            items = {k: v for k, v in f.items() if k == "state.json" or k in p["_resources"]}
            items.update(p.get("_new_assets", {}))
            if any(k not in items or sha(items[k]) != v for k, v in p["_resources"].items()):
                raise ValueError("Embedded resource missing or changed")
            return phase_write(
                h, items, {k: v for k, v in p.items() if k not in ("_resources", "_new_assets")}
            )
    elif cid in (NEXUS, SPIRE):
        obj = {"component_sha256": sha(x), "component_bytes": len(x)}
        fn = None
    else:
        raise ValueError("Unknown VST3 class " + cid)

    def emit(p):
        if fn is None:
            raise ValueError("Opaque state; use native parameter controls")
        data = fn(p)
        return wrap(b, {**chunks, b"Comp": data}) if chunks else data

    return cid, obj, emit
